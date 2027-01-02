#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <unordered_map>
#include <vector>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{
    constexpr float screenAspect = 4.0f / 3.0f;

    struct Size
    {
        int width = 0;
        int height = 0;

        bool operator==(const Size&) const = default;
    };

    HMODULE thisModule = nullptr;

    void ReportFailure(const char* message)
    {
        SPDLOG_ERROR("{}", message);
        MessageBoxA(nullptr, message, sFixName.c_str(), MB_OK | MB_ICONERROR);
    }

    std::filesystem::path ModulePath(HMODULE module)
    {
        wchar_t path[32768]{};
        const DWORD length = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
        return std::filesystem::path(std::wstring_view(path, length));
    }

    template <typename Detour>
    bool InstallHook(SafetyHookInline& hook, void* target, Detour detour, const char* name)
    {
        if (!target)
        {
            SPDLOG_ERROR("{} not found.", name);
            return false;
        }
        auto created = SafetyHookInline::create(target, reinterpret_cast<void*>(detour), SafetyHookInline::StartDisabled);
        if (!created)
        {
            SPDLOG_ERROR("Cannot hook {}: error {}.", name, static_cast<int>(created.error().type));
            return false;
        }
        hook = std::move(*created);
        if (!hook.enable())
        {
            SPDLOG_ERROR("Cannot enable {} hook.", name);
            return false;
        }
        SPDLOG_INFO("Hooked {} at {}.", name, target);
        return true;
    }
}

namespace Settings
{
    namespace
    {
        enum class LayoutMode
        {
            Original,
            Auto,
            Custom,
            Wide
        };

        enum class WideMode
        {
            Off,
            Auto,
            Always
        };

        enum class Corner
        {
            None,
            TopLeft,
            TopRight,
            BottomLeft,
            BottomRight
        };

        enum class Visibility
        {
            Never,
            Widescreen,
            Always
        };

        struct ScreenPlacement
        {
            float left;
            float top;
            float width;
        };

        struct Values
        {
            Size resolution{ 1280, 800 };
            LayoutMode layout = LayoutMode::Wide;
            WideMode wideMode = WideMode::Auto;
            float minimumSideWidth = 0.0f;
            bool showOverlay = true;
            Visibility mapVisibility = Visibility::Always;
            Visibility statusVisibility = Visibility::Widescreen;
            bool isOverlayHiddenInDialogs = true;
            bool showMapFrame = false;
            bool isSelectTakenOver = true;
            Corner mapCorner = Corner::TopRight;
            Corner statusCorner = Corner::BottomRight;
            float overlayWidth = 30.0f;
            float narrowOverlayWidth = 30.0f;
            bool isOverlayAtScreenEdge = true;
            float hudAspect = 16.0f / 9.0f;
            bool isMapAligned = true;
            float overlayOpacity = 80.0f;
            float coveringOverlayOpacity = 20.0f;
            float overlayBackgroundOpacity = 0.0f;
            bool showNeighbours = true;
            float neighbourBrightness = 100.0f;
            int toggleKey = VK_F9;
            bool doesStickLook = true;
            float lookDistance = 50.0f;
            bool doesViewStopAtRoomEdges = true;
            bool doesStickClickResizeMap = true;
            std::array<ScreenPlacement, 3> custom{ { { 0.0f, 0.0f, 75.0f }, { 75.0f, 0.0f, 25.0f }, { 75.0f, 50.0f, 25.0f } } };
            bool skipIntro = true;
            int startGame = 0;
            bool loadLatestSave = false;
            bool isArcadeWide = false;
            bool isLevelMirrored = true;
            bool isBossSealAutomatic = false;
        };

        std::mutex valuesMutex;
        Values values;
        std::atomic<int> revision = 1;
        std::filesystem::path file;
        std::filesystem::file_time_type fileTime;

        Values Get()
        {
            const std::scoped_lock lock(valuesMutex);
            return values;
        }

        enum class OverlayChoice
        {
            FromSettings,
            Status,
            Map,
            Both,
            Hidden
        };

        std::atomic<bool> isSideToggled = false;
        std::atomic<OverlayChoice> overlayChoice = OverlayChoice::FromSettings;
        std::atomic<bool> isWideSupported = false;
        std::atomic<int> mapDisplay = 1;
        std::atomic<int> mapSize = 0;
        std::atomic<bool> isMapDrawn = false;

        struct Area
        {
            float left = 0.0f;
            float top = 0.0f;
            float right = 1.0f;
            float bottom = 1.0f;

            bool operator==(const Area&) const = default;
        };

        std::atomic<Area> exploredMap;

        int ParseFunctionKey(const std::string& text)
        {
            const bool isFunctionKey = text.size() >= 2 && (text[0] == 'F' || text[0] == 'f');
            const int number = isFunctionKey ? std::atoi(text.c_str() + 1) : 0;
            return number >= 1 && number <= 24 ? VK_F1 + number - 1 : 0;
        }

        std::string LowerCase(std::string text)
        {
            std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        LayoutMode ParseLayout(const std::string& text)
        {
            const std::string name = LowerCase(text);
            if (name == "original")
                return LayoutMode::Original;
            if (name == "auto" || name == "sidebyside")
                return LayoutMode::Auto;
            return name == "custom" ? LayoutMode::Custom : LayoutMode::Wide;
        }

        WideMode ParseWideMode(const std::string& text)
        {
            constexpr std::array<const char*, 5> offWords{ "false", "no", "off", "0", "original" };
            constexpr std::array<const char*, 6> alwaysWords{ "wide", "true", "yes", "on", "1", "always" };
            const std::string name = LowerCase(text);
            if (std::ranges::find(offWords, name) != offWords.end())
                return WideMode::Off;
            return std::ranges::find(alwaysWords, name) == alwaysWords.end() ? WideMode::Auto : WideMode::Always;
        }

        Visibility ReadVisibility(std::map<std::string, std::string>& section, const char* key, Visibility fallback)
        {
            constexpr std::array<const char*, 3> names{ "never", "widescreen", "always" };
            std::string text;
            inipp::get_value(section, key, text);
            const auto found = std::ranges::find(names, LowerCase(text));
            return found == names.end() ? fallback : static_cast<Visibility>(found - names.begin());
        }

        Corner ReadCorner(std::map<std::string, std::string>& section, const char* key, Corner fallback)
        {
            constexpr std::array<const char*, 5> names{ "none", "topleft", "topright", "bottomleft", "bottomright" };
            std::string text;
            inipp::get_value(section, key, text);
            const auto found = std::ranges::find(names, LowerCase(text));
            return found == names.end() ? fallback : static_cast<Corner>(found - names.begin());
        }

        bool ReadSwitch(std::map<std::string, std::string>& section, const char* key, bool fallback)
        {
            constexpr std::array<const char*, 4> onWords{ "true", "yes", "on", "1" };
            constexpr std::array<const char*, 4> offWords{ "false", "no", "off", "0" };
            std::string text;
            inipp::get_value(section, key, text);
            text = LowerCase(text);
            if (std::ranges::find(onWords, text) != onWords.end())
                return true;
            return std::ranges::find(offWords, text) == offWords.end() && fallback;
        }

        float ReadHudAspect(std::map<std::string, std::string>& section, const char* key, float fallback)
        {
            constexpr float narrowestAspect = 4.0f / 3.0f;
            std::string text;
            inipp::get_value(section, key, text);
            if (LowerCase(text) == "screen")
                return std::numeric_limits<float>::max();
            float width = 0.0f;
            float height = 0.0f;
            const bool isRatio = std::sscanf(text.c_str(), "%f:%f", &width, &height) == 2 && width > 0.0f && height > 0.0f;
            return isRatio ? std::max(width / height, narrowestAspect) : fallback;
        }

        bool Load()
        {
            std::ifstream stream(file);
            if (!stream)
                return false;
            inipp::Ini<char> ini;
            ini.parse(stream);
            ini.strip_trailing_comments();

            Values loaded;
            std::string layout = "Wide";
            inipp::get_value(ini.sections["Resolution"], "Width", loaded.resolution.width);
            inipp::get_value(ini.sections["Resolution"], "Height", loaded.resolution.height);
            inipp::get_value(ini.sections["Layout"], "Mode", layout);
            std::string wideMode = "Auto";
            inipp::get_value(ini.sections["Layout"], "WideMode", wideMode);
            loaded.wideMode = ParseWideMode(wideMode);
            inipp::get_value(ini.sections["Layout"], "MinimumSideWidth", loaded.minimumSideWidth);
            std::string toggleKey = "F9";
            loaded.showOverlay = ReadSwitch(ini.sections["Layout"], "ShowOverlay", loaded.showOverlay);
            loaded.mapVisibility = ReadVisibility(ini.sections["Layout"], "ShowMap", loaded.mapVisibility);
            loaded.statusVisibility = ReadVisibility(ini.sections["Layout"], "ShowStatus", loaded.statusVisibility);
            loaded.isOverlayHiddenInDialogs = ReadSwitch(ini.sections["Layout"], "HideOverlayInDialogs", loaded.isOverlayHiddenInDialogs);
            loaded.showMapFrame = ReadSwitch(ini.sections["Layout"], "ShowMapFrame", loaded.showMapFrame);
            loaded.isSelectTakenOver = ReadSwitch(ini.sections["Layout"], "SelectCyclesOverlay", loaded.isSelectTakenOver);
            loaded.mapCorner = ReadCorner(ini.sections["Layout"], "MapCorner", loaded.mapCorner);
            loaded.statusCorner = ReadCorner(ini.sections["Layout"], "StatusCorner", loaded.statusCorner);
            inipp::get_value(ini.sections["Layout"], "OverlayWidth", loaded.overlayWidth);
            inipp::get_value(ini.sections["Layout"], "OverlayWidth4x3", loaded.narrowOverlayWidth);
            loaded.isOverlayAtScreenEdge = ReadSwitch(ini.sections["Layout"], "OverlayAtScreenEdge", loaded.isOverlayAtScreenEdge);
            loaded.hudAspect = ReadHudAspect(ini.sections["Layout"], "HudAspectRatio", loaded.hudAspect);
            loaded.isMapAligned = ReadSwitch(ini.sections["Layout"], "AlignMap", loaded.isMapAligned);
            inipp::get_value(ini.sections["Layout"], "OverlayOpacity", loaded.overlayOpacity);
            inipp::get_value(ini.sections["Layout"], "OverlayOpacityOverCharacter", loaded.coveringOverlayOpacity);
            inipp::get_value(ini.sections["Layout"], "OverlayBackgroundOpacity", loaded.overlayBackgroundOpacity);
            loaded.overlayOpacity = std::clamp(loaded.overlayOpacity, 0.0f, 100.0f);
            loaded.coveringOverlayOpacity = std::clamp(loaded.coveringOverlayOpacity, 0.0f, loaded.overlayOpacity);
            loaded.overlayBackgroundOpacity = std::clamp(loaded.overlayBackgroundOpacity, 0.0f, 100.0f);
            loaded.showNeighbours = ReadSwitch(ini.sections["Layout"], "ShowNeighbours", loaded.showNeighbours);
            inipp::get_value(ini.sections["Layout"], "NeighbourBrightness", loaded.neighbourBrightness);
            loaded.neighbourBrightness = std::clamp(loaded.neighbourBrightness, 0.0f, 100.0f);
            inipp::get_value(ini.sections["Layout"], "ToggleKey", toggleKey);
            loaded.toggleKey = ParseFunctionKey(toggleKey);
            loaded.doesStickLook = ReadSwitch(ini.sections["RightStick"], "LookAround", loaded.doesStickLook);
            inipp::get_value(ini.sections["RightStick"], "LookDistance", loaded.lookDistance);
            loaded.doesViewStopAtRoomEdges = ReadSwitch(ini.sections["Layout"], "StopAtRoomEdges", loaded.doesViewStopAtRoomEdges);
            loaded.doesStickClickResizeMap = ReadSwitch(ini.sections["RightStick"], "ClickResizesMap", loaded.doesStickClickResizeMap);
            loaded.lookDistance = std::clamp(loaded.lookDistance, 0.0f, 100.0f);
            loaded.overlayWidth = std::clamp(loaded.overlayWidth, 5.0f, 50.0f);
            loaded.narrowOverlayWidth = std::clamp(loaded.narrowOverlayWidth, 5.0f, 50.0f);
            constexpr std::array<const char*, 3> screenNames{ "Main", "Upper", "Lower" };
            for (std::size_t i = 0; i < screenNames.size(); ++i)
            {
                const std::string name = screenNames[i];
                auto& section = ini.sections["CustomLayout"];
                inipp::get_value(section, name + "Left", loaded.custom[i].left);
                inipp::get_value(section, name + "Top", loaded.custom[i].top);
                inipp::get_value(section, name + "Width", loaded.custom[i].width);
                loaded.custom[i].width = std::clamp(loaded.custom[i].width, 0.0f, 200.0f);
            }
            loaded.skipIntro = ReadSwitch(ini.sections["Intro"], "Skip", loaded.skipIntro);
            inipp::get_value(ini.sections["Start"], "Game", loaded.startGame);
            loaded.loadLatestSave = ReadSwitch(ini.sections["Start"], "LoadLatestSave", loaded.loadLatestSave);
            loaded.isBossSealAutomatic = ReadSwitch(ini.sections["DawnOfSorrow"], "AutoMagicSeal", loaded.isBossSealAutomatic);
            loaded.isArcadeWide = ReadSwitch(ini.sections["HauntedCastle"], "ExperimentalWide", loaded.isArcadeWide);
            loaded.isLevelMirrored = ReadSwitch(ini.sections["HauntedCastle"], "MirrorLevelEnds", loaded.isLevelMirrored);

            loaded.layout = ParseLayout(layout);
            loaded.isArcadeWide &= loaded.layout == LayoutMode::Wide && loaded.wideMode != WideMode::Off;
            loaded.minimumSideWidth = std::clamp(loaded.minimumSideWidth, 0.0f, 50.0f);
            if (loaded.startGame < 0 || loaded.startGame > 5)
                loaded.startGame = 0;

            overlayChoice = OverlayChoice::FromSettings;
            mapSize = 0;
            const std::scoped_lock lock(valuesMutex);
            values = loaded;
            SPDLOG_INFO("Settings: {}x{}, wide mode {}, layout {}, minimum side width {}%, skip intro {}, start game {}, load save {}.",
                        values.resolution.width, values.resolution.height, wideMode, layout, values.minimumSideWidth,
                        values.skipIntro, values.startGame, values.loadLatestSave);
            return true;
        }

        bool ReloadWhenChanged()
        {
            std::error_code error;
            const auto time = std::filesystem::last_write_time(file, error);
            if (error || time == fileTime)
                return false;
            if (std::filesystem::file_size(file, error) == 0 || error || !Load())
                return false;
            fileTime = time;
            ++revision;
            return true;
        }
    }
}

namespace Layout
{
    namespace
    {
        struct Screen
        {
            float centerX = 0.0f;
            float centerY = 0.0f;
            float width = 0.0f;
        };

        using Screens = std::array<Screen, 3>;

        bool IsWidePicture(Size window, const Settings::Values& settings)
        {
            using Settings::WideMode;
            constexpr float tolerance = 0.01f;
            const float aspect = static_cast<float>(window.width) / static_cast<float>(window.height);
            return settings.wideMode == WideMode::Always || (settings.wideMode == WideMode::Auto && aspect > screenAspect + tolerance);
        }

        constexpr float widescreenAspect = 16.0f / 9.0f;
        constexpr float narrowestWideAspect = 16.0f / 10.0f;

        float PictureAspect(float windowAspect, float stockAspect, const Settings::Values& settings)
        {
            using Settings::WideMode;
            if (settings.wideMode == WideMode::Off)
                return stockAspect;
            return settings.wideMode == WideMode::Always ? std::max(windowAspect, narrowestWideAspect) : windowAspect;
        }

        Screens FillWide(float width, float height, float mainWidth)
        {
            const float gap = width - mainWidth;
            const float stackedWidth = std::min(gap, height / 2.0f * screenAspect);
            const float flankingWidth = std::min(gap / 2.0f, height * screenAspect);
            if (flankingWidth > stackedWidth)
            {
                const float offset = (mainWidth + flankingWidth) / 2.0f;
                return { { { 0.0f, 0.0f, mainWidth }, { offset, 0.0f, flankingWidth }, { -offset, 0.0f, flankingWidth } } };
            }
            const float left = -(mainWidth + stackedWidth) / 2.0f;
            const float sideCenter = left + mainWidth + stackedWidth / 2.0f;
            return { { { left + mainWidth / 2.0f, 0.0f, mainWidth },
                       { sideCenter, -height / 4.0f, stackedWidth },
                       { sideCenter, height / 4.0f, stackedWidth } } };
        }

        Screens FillTall(float width, float height)
        {
            const float mainHeight = width / screenAspect;
            const float gap = height - mainHeight;
            const float pairWidth = std::min(width / 2.0f, gap * screenAspect);
            const float pairHeight = pairWidth / screenAspect;
            const float top = -(mainHeight + pairHeight) / 2.0f;
            const float pairCenter = top + pairHeight / 2.0f;
            return { { { 0.0f, top + pairHeight + mainHeight / 2.0f, width },
                       { -pairWidth / 2.0f, pairCenter, pairWidth },
                       { pairWidth / 2.0f, pairCenter, pairWidth } } };
        }

        Screens FillScreen(float width, float height, float minimumSideWidth)
        {
            if (width / height < screenAspect)
                return FillTall(width, height);
            const float largestMain = width * (1.0f - minimumSideWidth / 100.0f);
            return FillWide(width, height, std::min(height * screenAspect, largestMain));
        }

        Screens FromPlacements(float width, float height, const std::array<Settings::ScreenPlacement, 3>& placements)
        {
            Screens screens;
            for (std::size_t i = 0; i < screens.size(); ++i)
            {
                const auto& [left, top, percent] = placements[i];
                const float screenWidth = width * percent / 100.0f;
                const float screenHeight = screenWidth / screenAspect;
                screens[i] = { width * left / 100.0f + screenWidth / 2.0f - width / 2.0f,
                               height * top / 100.0f + screenHeight / 2.0f - height / 2.0f, screenWidth };
            }
            return screens;
        }

        Screen InCorner(float areaWidth, float height, float screenWidth, Settings::Corner corner)
        {
            using Settings::Corner;
            if (corner == Corner::None)
                return {};
            const bool isLeft = corner == Corner::TopLeft || corner == Corner::BottomLeft;
            const bool isTop = corner == Corner::TopLeft || corner == Corner::TopRight;
            const float x = (areaWidth - screenWidth) / 2.0f;
            const float y = (height - screenWidth / screenAspect) / 2.0f;
            return { isLeft ? -x : x, isTop ? -y : y, screenWidth };
        }

        struct ShownScreens
        {
            bool map;
            bool status;
        };

        ShownScreens OverlayScreens(float width, float height, const Settings::Values& settings)
        {
            using Settings::OverlayChoice;
            using Settings::Visibility;
            constexpr float narrowestWidescreen = 1.76f;
            const bool isWidescreen = width / height >= narrowestWidescreen;
            const auto isShown = [&](Visibility visibility) {
                return visibility == Visibility::Always || (visibility == Visibility::Widescreen && isWidescreen);
            };
            switch (Settings::overlayChoice.load())
            {
            case OverlayChoice::Status:
                return { false, true };
            case OverlayChoice::Map:
                return { true, false };
            case OverlayChoice::Both:
                return { true, true };
            case OverlayChoice::Hidden:
                return { false, false };
            default:
                return { isShown(settings.mapVisibility), isShown(settings.statusVisibility) };
            }
        }

        constexpr int mapSizes = 2;

        float MapScale(float wideness)
        {
            constexpr std::array<float, mapSizes> scales{ 2.0f, 2.5f };
            constexpr std::array<float, mapSizes> drawnMapScales{ 1.0f, 1.5f };
            constexpr float widescreenShare = screenAspect * 9.0f / 16.0f;
            const int size = Settings::mapSize;
            return (Settings::isMapDrawn ? drawnMapScales : scales)[size] * std::lerp(1.0f, widescreenShare, wideness);
        }

        std::pair<float, float> AtLeast(float smallest, float start, float end)
        {
            const float size = std::max(smallest, end - start);
            const float first = std::clamp((start + end - size) / 2.0f, 0.0f, 1.0f - size);
            return { first, first + size };
        }

        Settings::Area ExploredMap(const Settings::Values& settings)
        {
            if (!settings.isMapAligned || settings.overlayBackgroundOpacity != 0.0f)
                return {};
            constexpr float smallestShare = 0.4f;
            const Settings::Area explored = Settings::exploredMap;
            const auto [left, right] = AtLeast(smallestShare, explored.left, explored.right);
            const auto [top, bottom] = AtLeast(smallestShare, explored.top, explored.bottom);
            return { left, top, right, bottom };
        }

        Screen AlignedMap(float areaWidth, float height, float wantedWidth, const Settings::Values& settings)
        {
            using Settings::Corner;
            constexpr float edgeGapShare = 0.015f;
            const Settings::Area area = ExploredMap(settings);
            if (area == Settings::Area{} || settings.mapCorner == Corner::None)
                return InCorner(areaWidth, height, std::min(wantedWidth, areaWidth), settings.mapCorner);
            const float mapHeight = wantedWidth / screenAspect;
            const float gap = height * edgeGapShare;
            const bool isLeft = settings.mapCorner == Corner::TopLeft || settings.mapCorner == Corner::BottomLeft;
            const bool isTop = settings.mapCorner == Corner::TopLeft || settings.mapCorner == Corner::TopRight;
            const float x = areaWidth / 2.0f - gap;
            const float y = height / 2.0f - gap;
            return { isLeft ? -x - (area.left - 0.5f) * wantedWidth : x - (area.right - 0.5f) * wantedWidth,
                     isTop ? -y - (area.top - 0.5f) * mapHeight : y - (area.bottom - 0.5f) * mapHeight, wantedWidth };
        }

        struct Box
        {
            float centerX;
            float centerY;
            float width;
            float height;
        };

        Box VisibleBox(const Screen& screen, int display, const Settings::Values& settings)
        {
            const Settings::Area area = display == Settings::mapDisplay ? ExploredMap(settings) : Settings::Area{};
            const float height = screen.width / screenAspect;
            return { screen.centerX + ((area.left + area.right) / 2.0f - 0.5f) * screen.width,
                     screen.centerY + ((area.top + area.bottom) / 2.0f - 0.5f) * height,
                     (area.right - area.left) * screen.width, (area.bottom - area.top) * height };
        }

        bool DoOverlap(const Box& first, const Box& second)
        {
            constexpr float tolerance = 1.0f;
            return std::abs(first.centerX - second.centerX) + tolerance < (first.width + second.width) / 2.0f &&
                   std::abs(first.centerY - second.centerY) + tolerance < (first.height + second.height) / 2.0f;
        }

        Screens WithOverlay(float width, float height, const Settings::Values& settings)
        {
            const float centerWidth = std::min(width, height * widescreenAspect);
            const float wideness = std::clamp((width / height - screenAspect) / (widescreenAspect - screenAspect), 0.0f, 1.0f);
            const float percent = std::lerp(settings.narrowOverlayWidth, settings.overlayWidth, wideness);
            const float sideWidth = std::min(centerWidth * percent / 100.0f, height / 2.0f * screenAspect);
            const float areaWidth = settings.isOverlayAtScreenEdge ? width : std::min(width, height * settings.hudAspect);
            Screens screens;
            const float pictureHeight = std::min(height, width / PictureAspect(width / height, screenAspect, settings));
            screens[0].width = pictureHeight * screenAspect;
            const ShownScreens shown = OverlayScreens(width, height, settings);
            const int mapDisplay = Settings::mapDisplay;
            if (shown.map)
                screens[mapDisplay] = AlignedMap(areaWidth, height, sideWidth * MapScale(wideness), settings);
            if (shown.status)
                screens[3 - mapDisplay] = InCorner(areaWidth, height, sideWidth, settings.statusCorner);
            if (Settings::mapSize != 0 && DoOverlap(VisibleBox(screens[mapDisplay], mapDisplay, settings),
                                                    VisibleBox(screens[3 - mapDisplay], 3 - mapDisplay, settings)))
                screens[3 - mapDisplay] = {};
            return screens;
        }

        Screens WithoutSides(Screens screens)
        {
            screens[1].width = 0.0f;
            screens[2].width = 0.0f;
            return screens;
        }

        bool HasOverlay(Size bounds, const Settings::Values& settings)
        {
            return settings.layout == Settings::LayoutMode::Wide && Settings::isWideSupported &&
                   static_cast<float>(bounds.width) / static_cast<float>(bounds.height) >= screenAspect;
        }

        bool AreSidesVisible(bool isWide, const Settings::Values& settings)
        {
            const bool areShownAtStart = !isWide || settings.showOverlay;
            return areShownAtStart != Settings::isSideToggled;
        }

        Screens Compute(Size bounds, const Settings::Values& settings)
        {
            const float width = static_cast<float>(bounds.width);
            const float height = static_cast<float>(bounds.height);
            const bool isWide = HasOverlay(bounds, settings);
            const Screens screens = isWide ? WithOverlay(width, height, settings)
                                    : settings.layout == Settings::LayoutMode::Custom
                                        ? FromPlacements(width, height, settings.custom)
                                        : FillScreen(width, height, settings.minimumSideWidth);
            return AreSidesVisible(isWide, settings) ? screens : WithoutSides(screens);
        }

        void ChooseNextOverlay(Size bounds, const Settings::Values& settings)
        {
            using Settings::OverlayChoice;
            const bool isVisible = AreSidesVisible(true, settings);
            const ShownScreens shown =
                OverlayScreens(static_cast<float>(bounds.width), static_cast<float>(bounds.height), settings);
            const bool isMapShown = isVisible && shown.map;
            const bool isStatusShown = isVisible && shown.status;
            Settings::overlayChoice = isMapShown && isStatusShown ? OverlayChoice::Hidden
                                      : isMapShown                ? OverlayChoice::Both
                                      : isStatusShown             ? OverlayChoice::Map
                                                                  : OverlayChoice::Status;
            Settings::isSideToggled = !settings.showOverlay;
            ++Settings::revision;
        }

        void ChooseNextMapSize(Size bounds, const Settings::Values& settings)
        {
            if (Compute(bounds, settings)[Settings::mapDisplay].width <= 0.0f)
                return;
            Settings::mapSize = (Settings::mapSize + 1) % mapSizes;
            ++Settings::revision;
        }

        void ToggleSides()
        {
            if (Settings::overlayChoice.exchange(Settings::overlayChoice == Settings::OverlayChoice::Hidden
                                                     ? Settings::OverlayChoice::FromSettings
                                                     : Settings::overlayChoice.load()) != Settings::OverlayChoice::Hidden)
                Settings::isSideToggled = !Settings::isSideToggled;
            ++Settings::revision;
        }
    }
}

namespace GameWindow
{
    namespace
    {
        HWND window = nullptr;
        SafetyHookInline createWindowHook;
        SafetyHookInline setWindowLongHook;
        SafetyHookInline setWindowPosHook;
        SafetyHookInline showWindowHook;

        RECT TargetRect()
        {
            MONITORINFO monitor{ sizeof(MONITORINFO) };
            const HMONITOR handle = window ? MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY)
                                           : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
            GetMonitorInfoW(handle, &monitor);
            const RECT& area = monitor.rcMonitor;
            const Size desktop{ area.right - area.left, area.bottom - area.top };
            Size size = Settings::Get().resolution;
            if (size.width <= 0 || size.height <= 0)
                size = desktop;
            const float scale = std::min({ 1.0f, static_cast<float>(desktop.width) / size.width,
                                           static_cast<float>(desktop.height) / size.height });
            size = { static_cast<int>(std::lround(size.width * scale)), static_cast<int>(std::lround(size.height * scale)) };
            const LONG left = area.left + (desktop.width - size.width) / 2;
            const LONG top = area.top + (desktop.height - size.height) / 2;
            return { left, top, left + size.width, top + size.height };
        }

        LONG BorderlessStyle(LONG style)
        {
            return static_cast<LONG>((static_cast<DWORD>(style) & (WS_VISIBLE | WS_CLIPCHILDREN)) | WS_POPUP);
        }

        HWND WINAPI OnCreateWindow(DWORD extendedStyle, LPCSTR className, LPCSTR title, DWORD style, int x, int y,
                                   int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID parameter)
        {
            const bool isGameWindow = !window && !parent && instance == GetModuleHandleW(nullptr) && width > 0 && height > 0;
            if (isGameWindow)
            {
                const RECT target = TargetRect();
                style = static_cast<DWORD>(BorderlessStyle(static_cast<LONG>(style)));
                x = target.left;
                y = target.top;
                width = target.right - target.left;
                height = target.bottom - target.top;
            }
            const HWND created = createWindowHook.unsafe_call<HWND>(extendedStyle, className, title, style, x, y, width,
                                                                    height, parent, menu, instance, parameter);
            if (isGameWindow && created)
            {
                window = created;
                SPDLOG_INFO("Game window {}x{} at {},{}.", width, height, x, y);
            }
            return created;
        }

        LONG WINAPI OnSetWindowLong(HWND target, int index, LONG value)
        {
            if (target == window && index == GWL_STYLE)
                value = BorderlessStyle(value);
            return setWindowLongHook.unsafe_call<LONG>(target, index, value);
        }

        BOOL WINAPI OnSetWindowPos(HWND target, HWND after, int x, int y, int width, int height, UINT flags)
        {
            if (target == window && window)
            {
                const RECT rect = TargetRect();
                x = rect.left;
                y = rect.top;
                width = rect.right - rect.left;
                height = rect.bottom - rect.top;
                flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
            }
            return setWindowPosHook.unsafe_call<BOOL>(target, after, x, y, width, height, flags);
        }

        BOOL WINAPI OnShowWindow(HWND target, int command)
        {
            if (target == window && command == SW_SHOWMAXIMIZED)
                command = SW_SHOW;
            return showWindowHook.unsafe_call<BOOL>(target, command);
        }

        void ApplyResolution()
        {
            if (window)
                SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }

        bool Install()
        {
            const HMODULE user32 = GetModuleHandleW(L"user32.dll");
            const auto find = [user32](const char* name) { return reinterpret_cast<void*>(GetProcAddress(user32, name)); };
            using SetAwareness = BOOL(WINAPI*)(HANDLE);
            const auto setAwareness = reinterpret_cast<SetAwareness>(find("SetProcessDpiAwarenessContext"));
            const HANDLE perMonitorV2 = reinterpret_cast<HANDLE>(-4);
            if (!setAwareness || !setAwareness(perMonitorV2))
                SetProcessDPIAware();
            return InstallHook(createWindowHook, find("CreateWindowExA"), OnCreateWindow, "CreateWindowExA") &&
                   InstallHook(setWindowLongHook, find("SetWindowLongA"), OnSetWindowLong, "SetWindowLongA") &&
                   InstallHook(setWindowPosHook, find("SetWindowPos"), OnSetWindowPos, "SetWindowPos") &&
                   InstallHook(showWindowHook, find("ShowWindow"), OnShowWindow, "ShowWindow");
        }
    }
}

namespace GameCode
{
    namespace
    {
        std::span<const std::uint8_t> Section(const char* name, const void* module = GetModuleHandleW(nullptr))
        {
            auto* const base = static_cast<const std::uint8_t*>(module);
            const auto* const headers =
                reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
            const auto* section = IMAGE_FIRST_SECTION(headers);
            for (int i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
                if (std::strncmp(reinterpret_cast<const char*>(section->Name), name, sizeof(section->Name)) == 0)
                    return { base + section->VirtualAddress, section->Misc.VirtualSize };
            return {};
        }

        const std::uint8_t* FindString(std::string_view text)
        {
            const std::string terminated = '\0' + std::string(text) + '\0';
            const auto data = Section(".rdata");
            const auto found = std::search(data.begin(), data.end(), terminated.begin(), terminated.end(),
                                           [](std::uint8_t a, char b) { return a == static_cast<std::uint8_t>(b); });
            return found == data.end() ? nullptr : &*found + 1;
        }

        std::vector<int> ParsePattern(const char* text)
        {
            constexpr int anyByte = -1;
            std::vector<int> pattern;
            std::istringstream stream(text);
            for (std::string token; stream >> token;)
                pattern.push_back(token == "?" ? anyByte : std::stoi(token, nullptr, 16));
            return pattern;
        }

        std::uint8_t* FindOnlyMatch(const void* module, const char* name, const char* text)
        {
            const auto pattern = ParsePattern(text);
            const auto code = Section(".text", module);
            const auto matches = [](std::uint8_t byte, int wanted) { return wanted < 0 || byte == wanted; };
            const auto found = std::search(code.begin(), code.end(), pattern.begin(), pattern.end(), matches);
            if (found == code.end() ||
                std::search(found + 1, code.end(), pattern.begin(), pattern.end(), matches) != code.end())
            {
                SPDLOG_ERROR("{} {}.", name, found == code.end() ? "not found" : "is ambiguous");
                return nullptr;
            }
            return const_cast<std::uint8_t*>(&*found);
        }

        std::uint8_t* FindVariable(const void* module, const char* name, const char* text)
        {
            const std::uint8_t* const instruction = FindOnlyMatch(module, name, text);
            if (!instruction)
                return nullptr;
            const auto displacementAt = std::string_view(text).find('?') / 3;
            std::int32_t displacement;
            std::memcpy(&displacement, instruction + displacementAt, sizeof(displacement));
            return const_cast<std::uint8_t*>(instruction + displacementAt + sizeof(displacement) + displacement);
        }

        const std::uint8_t* AddressLoadedBy(const std::uint8_t* instruction)
        {
            constexpr int instructionSize = 7;
            std::int32_t displacement;
            std::memcpy(&displacement, instruction + 3, sizeof(displacement));
            return instruction + instructionSize + displacement;
        }

        const std::uint8_t* FindArgumentLoad(const std::uint8_t* value)
        {
            constexpr std::array<std::uint8_t, 3> loadSecondArgument{ 0x48, 0x8D, 0x15 };
            const auto code = Section(".text");
            for (auto at = code.begin(); value;)
            {
                at = std::search(at, code.end(), loadSecondArgument.begin(), loadSecondArgument.end());
                if (code.end() - at < 7)
                    return nullptr;
                if (AddressLoadedBy(&*at) == value)
                    return &*at;
                ++at;
            }
            return nullptr;
        }

        std::uint8_t* FunctionContaining(const std::uint8_t* address)
        {
            if (!address)
                return nullptr;
            DWORD64 base = 0;
            const RUNTIME_FUNCTION* function = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &base, nullptr);
            while (function)
            {
                const auto* const unwind = reinterpret_cast<const std::uint8_t*>(base + function->UnwindData);
                const bool isChained = (unwind[0] >> 3 & UNW_FLAG_CHAININFO) != 0;
                if (!isChained)
                    return reinterpret_cast<std::uint8_t*>(base + function->BeginAddress);
                const int codeCount = (unwind[2] + 1) & ~1;
                function = reinterpret_cast<const RUNTIME_FUNCTION*>(unwind + 4 + 2 * codeCount);
            }
            return nullptr;
        }

        std::uint8_t* FindScriptLoader()
        {
            return FunctionContaining(FindArgumentLoad(FindString("Unrecognozed ecoding")));
        }

        bool IsCode(const std::uint8_t* address)
        {
            const auto code = Section(".text");
            return address >= code.data() && address < code.data() + code.size();
        }

        std::uint8_t* FindSettingReader()
        {
            constexpr std::uint8_t callOpcode = 0xE8;
            constexpr int callSize = 5;
            constexpr int searchedBytes = 0x40;
            constexpr int readerCall = 2;
            const std::uint8_t* const nameLoad = FindArgumentLoad(FindString("LAST_CLIENT_SIZE_ENABLED"));
            int calls = 0;
            for (int i = 0; nameLoad && i < searchedBytes; ++i)
            {
                if (nameLoad[i] != callOpcode)
                    continue;
                std::int32_t displacement;
                std::memcpy(&displacement, nameLoad + i + 1, sizeof(displacement));
                const std::uint8_t* const target = nameLoad + i + callSize + displacement;
                if (IsCode(target) && ++calls == readerCall)
                    return const_cast<std::uint8_t*>(target);
            }
            return nullptr;
        }

        std::uint8_t* FindBoundMethod(std::string_view name)
        {
            constexpr std::array<std::uint8_t, 3> loadAddress{ 0x48, 0x8D, 0x05 };
            constexpr int searchedBytes = 0x60;
            const std::uint8_t* const nameLoad = FindArgumentLoad(FindString(name));
            for (int back = 7; nameLoad && back < searchedBytes; ++back)
            {
                const std::uint8_t* const at = nameLoad - back;
                if (!std::equal(loadAddress.begin(), loadAddress.end(), at))
                    continue;
                const std::uint8_t* const target = AddressLoadedBy(at);
                if (IsCode(target))
                    return const_cast<std::uint8_t*>(target);
            }
            return nullptr;
        }
    }
}

namespace GameSettings
{
    namespace
    {
        SafetyHookInline readSettingHook;

        std::optional<int> Override(std::string_view name)
        {
            const RECT target = GameWindow::TargetRect();
            if (name == "WINDOW_W" || name == "LAST_CLIENT_SIZE_X")
                return target.right - target.left;
            if (name == "WINDOW_H" || name == "LAST_CLIENT_SIZE_Y")
                return target.bottom - target.top;
            if (name == "FULLSCREEN_MODE" || name == "FULLSCREEN_TYPE_PURE" || name == "BOOT_FULLSCREEN" ||
                name == "LAST_WINDOW_POS_ENABLED")
                return 0;
            return std::nullopt;
        }

        int OnReadSetting(void* settings, std::string* name)
        {
            const std::optional<int> value = Override(*name);
            const int original = readSettingHook.unsafe_call<int>(settings, name);
            return value.value_or(original);
        }

        bool Install()
        {
            return InstallHook(readSettingHook, GameCode::FindSettingReader(), OnReadSetting, "setting reader");
        }
    }
}

namespace Neighbours
{
    namespace
    {
        using Microsoft::WRL::ComPtr;
        using Handle = std::uint64_t;
        using FindRoom = Handle (*)(int sector, int room);
        using FindWorldRoom = Handle (*)(int world, int sector, int room);
        using WorldNames = const char* const* const* const*;
        using Resolve = const std::uint8_t* (*)(Handle handle, int type);
        using FindGraphics = Handle (*)(const char* name);
        using FileData = const std::uint8_t* (*)(const std::uint8_t* files, const char* name);

        constexpr int screenWidth = 256;
        constexpr int screenHeight = 192;
        constexpr int tileSize = 16;
        constexpr int tilesPerRow = screenWidth / tileSize;
        constexpr int tilesPerColumn = screenHeight / tileSize;
        constexpr int layerCount = 4;

        struct Room
        {
            int area;
            Handle handle;
            int mapX;
            int mapY;
            int width;
            int height;
        };

        struct ScrollRate
        {
            std::int32_t x;
            std::int32_t y;
            std::int32_t kind;
        };

        struct Picture
        {
            int width = 0;
            int height = 0;
            std::vector<std::uint32_t> pixels;
        };

        struct SmallScrollRate
        {
            std::int8_t x;
            std::int8_t y;
            std::int8_t kind;
        };

        struct FileTable
        {
            const std::uint8_t* const* files = nullptr;
            const std::uint8_t* entries = nullptr;
            FileData dataOf = nullptr;
            FindGraphics findGraphics = nullptr;
            int count = 0;
            int entrySize = 0;
        };

        struct GameData
        {
            FindRoom findRoom = nullptr;
            FindWorldRoom findWorldRoom = nullptr;
            WorldNames worldNames = nullptr;
            const std::int8_t* world = nullptr;
            Resolve resolve = nullptr;
            const Handle* currentRoom = nullptr;
            FileTable fileTable;
            const ScrollRate* scrollRates = nullptr;
            const SmallScrollRate* smallScrollRates = nullptr;
            int mapPositionShift = 0;
        };

        GameData game;
        std::vector<Room> rooms;
        std::unordered_map<Handle, int> fileNumbers;
        int listedWorld = -1;
        Handle picturedRoom = 0;
        int picturedMargin = 0;
        int picturedSkyMargin = 0;

        std::mutex picturesMutex;
        constexpr std::size_t neighbourPictures = 0;
        constexpr std::size_t skyPictures = 2;
        std::array<Picture, 4> pictures;
        std::atomic<int> picturesRevision = 0;

        template <typename Value>
        Value Read(const std::uint8_t* record, int offset)
        {
            Value value;
            std::memcpy(&value, record + offset, sizeof(value));
            return value;
        }

        const std::uint8_t* Follow(const std::uint8_t* record, int offset)
        {
            constexpr int anyType = 1;
            return record ? game.resolve(Read<Handle>(record, offset), anyType) : nullptr;
        }

        int AreaOf(int sector)
        {
            constexpr int abyssStart = 10;
            constexpr int abyssEnd = 12;
            constexpr int epilogue = 16;
            if (sector >= abyssStart && sector < abyssEnd)
                return 1;
            return sector < abyssStart || sector == epilogue ? 0 : 2 + sector;
        }

        bool AddRoom(int area, Handle handle)
        {
            constexpr int layersOffset = 0x10;
            constexpr int stageOffset = 0x10;
            const std::uint8_t* const record = game.resolve(handle, 1);
            const std::uint8_t* const stage = Follow(Follow(record, layersOffset), stageOffset);
            if (!stage)
                return false;
            constexpr int mapOffset = 0x38;
            constexpr int coordinateBits = 7;
            constexpr int coordinateMask = 0x7F;
            const int position = Read<std::int32_t>(record, mapOffset) >> game.mapPositionShift;
            rooms.push_back({ area, handle, position & coordinateMask, position >> coordinateBits & coordinateMask, stage[0], stage[1] });
            return true;
        }

        void ListRooms()
        {
            constexpr int sectorCount = 17;
            constexpr int mostRooms = 80;
            rooms.clear();
            if (game.worldNames)
            {
                listedWorld = *game.world;
                const auto* const sectors = game.worldNames[listedWorld];
                for (int sector = 0; sector < sectorCount && sectors[sector]; ++sector)
                    for (int index = 0; index < mostRooms && sectors[sector][index]; ++index)
                        AddRoom(0, game.findWorldRoom(listedWorld, sector, index));
            }
            else
            {
                for (int sector = 0; sector < sectorCount; ++sector)
                    for (int index = 0; index < mostRooms; ++index)
                        if (!AddRoom(AreaOf(sector), game.findRoom(sector, index)))
                            break;
            }
            SPDLOG_INFO("{} rooms listed.", rooms.size());
        }

        struct Graphics
        {
            const std::uint8_t* pixels = nullptr;
            int size = 0;
            bool isWideIndex = false;
        };

        void ListFiles()
        {
            constexpr int graphicsNameOffset = -0x10;
            constexpr std::uint16_t graphicsKind = 1;
            const FileTable& table = game.fileTable;
            for (int number = 0; number < table.count; ++number)
            {
                const std::uint8_t* const entry = table.entries + number * table.entrySize;
                const auto* const name = Read<const char*>(entry, graphicsNameOffset);
                if (name && Read<std::uint16_t>(entry, 0) == graphicsKind)
                    fileNumbers.emplace(table.findGraphics(name), number);
            }
        }

        const std::uint8_t* FileOf(Handle graphics)
        {
            constexpr int pathOffset = 2;
            if (fileNumbers.empty())
                ListFiles();
            const auto found = fileNumbers.find(graphics);
            if (found == fileNumbers.end())
                return nullptr;
            const FileTable& table = game.fileTable;
            const std::uint8_t* const entry = table.entries + found->second * table.entrySize;
            return table.dataOf(*table.files, reinterpret_cast<const char*>(entry + pathOffset));
        }

        std::vector<Graphics> ListGraphics(const std::uint8_t* room)
        {
            constexpr int listOffset = 0x18;
            constexpr int entrySize = 16;
            constexpr int mostEntries = 32;
            constexpr int pageBytes = 0x2000;
            std::vector<Graphics> found;
            const std::uint8_t* const list = Follow(room, listOffset);
            for (int i = 0; list && i < mostEntries; ++i)
            {
                const std::uint8_t* const entry = list + i * entrySize;
                const std::uint8_t* const record = Follow(entry, 0);
                if (!record)
                    break;
                const bool isWideIndex = record[1] == 2;
                const std::uint8_t* const pixels = FileOf(Read<Handle>(entry, 0));
                found.push_back({ pixels, pageBytes * std::max<int>(1, record[1]), isWideIndex });
            }
            return found;
        }

        int FirstPalette(const std::uint8_t* room)
        {
            constexpr int choiceOffset = 0x38;
            constexpr int choiceShift = 23;
            constexpr int choiceMask = 0x1F;
            return game.worldNames ? Read<std::int32_t>(room, choiceOffset) >> choiceShift & choiceMask : 0;
        }

        std::vector<std::uint32_t> ListColors(const std::uint8_t* room)
        {
            constexpr int listOffset = 0x20;
            constexpr int entrySize = 16;
            constexpr int mostEntries = 16;
            constexpr int mostRows = 64;
            constexpr int rowBytes = 32;
            constexpr int headerBytes = 4;
            std::vector<std::uint32_t> colors;
            const std::uint8_t* const list = Follow(room, listOffset);
            for (int i = FirstPalette(room); list && i < mostEntries; ++i)
            {
                const std::uint8_t* const entry = list + i * entrySize;
                const std::uint8_t* const record = Follow(entry, 0);
                if (!record)
                    break;
                const int firstRow = entry[9];
                const int rowCount = std::min<int>(firstRow == 0 ? record[2] : entry[10], mostRows);
                const std::uint8_t* const data = record + headerBytes + firstRow * rowBytes;
                for (int color = 0; color < rowCount * rowBytes / 2; ++color)
                {
                    const std::uint32_t packed = Read<std::uint16_t>(data, color * 2);
                    const auto channel = [&](int shift) { return (packed >> shift & 31) * 255 / 31; };
                    colors.push_back(channel(0) << 16 | channel(5) << 8 | channel(10));
                }
            }
            return colors;
        }

        std::uint32_t Mix(std::uint32_t below, std::uint32_t above, std::uint32_t opacity)
        {
            constexpr std::uint32_t solid = 31;
            std::uint32_t mixed = 0;
            for (int shift = 0; shift < 24; shift += 8)
                mixed |= ((below >> shift & 0xFF) * (solid - opacity) + (above >> shift & 0xFF) * opacity) / solid << shift;
            return mixed;
        }

        int Mirrored(int value, int size)
        {
            const int phase = (value % (2 * size) + 2 * size) % (2 * size);
            return phase < size ? phase : 2 * size - 1 - phase;
        }

        struct Layer
        {
            int slot;
            const std::uint16_t* tiles;
            const std::uint32_t* definitions;
            int width;
            int height;
            int depth;
            std::uint32_t opacity;
            float rateX;
            float rateY;
        };

        std::pair<float, float> ScrollRateOf(int number)
        {
            constexpr float fixedPointOne = 4096.0f;
            constexpr float smallOne = 8.0f;
            if (game.smallScrollRates)
                return { game.smallScrollRates[number].x / smallOne, game.smallScrollRates[number].y / smallOne };
            return { game.scrollRates[number].x / fixedPointOne, game.scrollRates[number].y / fixedPointOne };
        }

        std::vector<Layer> ListLayers(const std::uint8_t* room)
        {
            constexpr int listOffset = 0x10;
            constexpr int layerSize = 0x18;
            std::vector<Layer> layers;
            const std::uint8_t* const list = Follow(room, listOffset);
            for (int i = 0; list && i < layerCount; ++i)
            {
                const std::uint8_t* const entry = list + i * layerSize;
                const std::uint8_t* const picture = Follow(entry, 0x10);
                if (!picture)
                    continue;
                const auto* const tiles = reinterpret_cast<const std::uint16_t*>(Follow(picture, 0x18));
                const auto* const definitions = reinterpret_cast<const std::uint32_t*>(Follow(picture, 8));
                if (!tiles || !definitions || !picture[0] || !picture[1])
                    continue;
                const auto [rateX, rateY] = ScrollRateOf(entry[1]);
                layers.push_back({ i, tiles, definitions, picture[0], picture[1], entry[0],
                                   std::min<std::uint32_t>(Read<std::uint16_t>(entry, 2), 31), rateX, rateY });
            }
            std::stable_sort(layers.begin(), layers.end(), [](const Layer& a, const Layer& b) { return a.depth > b.depth; });
            return layers;
        }

        constexpr int tileIndexMask = 0x3FFF;

        class RoomPainter
        {
        public:
            explicit RoomPainter(Handle handle)
            {
                const std::uint8_t* const record = game.resolve(handle, 1);
                layers = ListLayers(record);
                graphics = ListGraphics(record);
                colors = ListColors(record);
            }

            std::uint32_t PixelAt(int x, int y) const
            {
                const int cameraX = x / screenWidth * screenWidth;
                const int cameraY = y / screenHeight * screenHeight;
                std::uint32_t color = 0;
                for (const Layer& layer : layers)
                {
                    const int layerX = x - cameraX + static_cast<int>(cameraX * layer.rateX);
                    const int layerY = y - cameraY + static_cast<int>(cameraY * layer.rateY);
                    if (layerY >= layer.height * screenHeight)
                        continue;
                    const std::optional<std::uint32_t> above =
                        LayerPixel(layer, Mirrored(layerX, layer.width * screenWidth), layerY);
                    if (above)
                        color = Mix(color, *above, layer.opacity);
                }
                return color;
            }

            bool HasScenery() const
            {
                constexpr std::uint32_t pageBits = 31 << 12;
                constexpr std::size_t fewestTiles = 12;
                std::set<std::uint32_t> pages;
                std::set<int> usedTiles;
                for (const Layer& layer : layers)
                {
                    const int tileCount = layer.width * layer.height * tilesPerRow * tilesPerColumn;
                    for (const int tile : std::span(layer.tiles, tileCount))
                    {
                        const int index = tile & tileIndexMask;
                        if (index == 0)
                            continue;
                        usedTiles.insert(index);
                        pages.insert(layer.definitions[index - 1] & pageBits);
                        if (usedTiles.size() >= fewestTiles && pages.size() > 1)
                            return true;
                    }
                }
                return false;
            }

            const std::vector<Layer>& Layers() const
            {
                return layers;
            }

            std::optional<std::uint32_t> LayerPixel(const Layer& layer, int x, int y) const
            {
                constexpr int graphicsWidth = 128;
                constexpr int colorsPerRow = 16;
                const int tile = layer.tiles[y / tileSize * layer.width * tilesPerRow + x / tileSize];
                if ((tile & tileIndexMask) == 0)
                    return std::nullopt;
                const std::uint32_t definition = layer.definitions[(tile & tileIndexMask) - 1];
                const bool isFlippedX = (definition >> 17 & 1) != static_cast<std::uint32_t>(tile >> 14 & 1);
                const bool isFlippedY = (definition >> 18 & 1) != static_cast<std::uint32_t>(tile >> 15 & 1);
                const int insideX = isFlippedX ? tileSize - 1 - x % tileSize : x % tileSize;
                const int insideY = isFlippedY ? tileSize - 1 - y % tileSize : y % tileSize;
                const int sourceX = static_cast<int>(definition & 7) * tileSize + insideX;
                const int sourceY = static_cast<int>(definition >> 3 & 0x1FF) * tileSize + insideY;
                const std::size_t page = definition >> 12 & 31;
                if (page >= graphics.size() || !graphics[page].pixels)
                    return std::nullopt;
                const Graphics& source = graphics[page];
                const int position = sourceY * graphicsWidth + sourceX;
                const int byteOffset = source.isWideIndex ? position : position / 2;
                if (byteOffset >= source.size)
                    return std::nullopt;
                const int byte = source.pixels[byteOffset];
                const int index = source.isWideIndex ? byte : (position % 2 ? byte >> 4 : byte & 15);
                const std::size_t color = (definition >> 24) * colorsPerRow + index;
                if (index == 0 || color >= colors.size())
                    return std::nullopt;
                return colors[color];
            }

        private:
            std::vector<Layer> layers;
            std::vector<Graphics> graphics;
            std::vector<std::uint32_t> colors;
        };

        const Room* RoomAt(int area, int mapX, int mapY)
        {
            const auto found = std::ranges::find_if(rooms, [&](const Room& room) {
                return room.area == area && mapX >= room.mapX && mapX < room.mapX + room.width && mapY >= room.mapY &&
                       mapY < room.mapY + room.height;
            });
            return found == rooms.end() ? nullptr : &*found;
        }

        void PaintScreen(Picture& picture, int left, int top, const RoomPainter& painter, int roomX, int roomY)
        {
            constexpr std::uint32_t opaque = 0xFF000000;
            for (int y = 0; y < screenHeight; ++y)
                for (int x = std::max(0, -left); x < screenWidth && left + x < picture.width; ++x)
                    picture.pixels[static_cast<std::size_t>(top + y) * picture.width + left + x] =
                        opaque | painter.PixelAt(roomX + x, roomY + y);
        }

        Picture PaintSide(const Room& current, bool isLeft, int margin)
        {
            Picture picture{ margin, current.height * screenHeight, {} };
            picture.pixels.assign(static_cast<std::size_t>(picture.width) * picture.height, 0);
            std::vector<std::pair<const Room*, RoomPainter>> painters;
            for (int row = 0; row < current.height; ++row)
                for (int column = 0; column * screenWidth < margin; ++column)
                {
                    const int mapX = isLeft ? current.mapX - 1 - column : current.mapX + current.width + column;
                    const int mapY = current.mapY + row;
                    const Room* const room = RoomAt(current.area, mapX, mapY);
                    if (!room)
                        continue;
                    auto painter = std::ranges::find(painters, room, &std::pair<const Room*, RoomPainter>::first);
                    if (painter == painters.end())
                        painter = painters.insert(painters.end(), { room, RoomPainter(room->handle) });
                    if (!painter->second.HasScenery())
                        continue;
                    const int left = isLeft ? margin - (column + 1) * screenWidth : column * screenWidth;
                    PaintScreen(picture, left, row * screenHeight, painter->second, (mapX - room->mapX) * screenWidth,
                                (mapY - room->mapY) * screenHeight);
                }
            return picture;
        }

        struct ColumnRange
        {
            float first = 0.0f;
            float last = 0.0f;
        };

        std::atomic<ColumnRange> skyMoon;
        std::atomic<int> tileSkySlot = -1;
        std::array<std::atomic<int>, 2> skyTiles{};
        std::array<std::atomic<int>, layerCount> drawnColumns{};

        struct SkySide
        {
            float ownWidth;
            float otherWidth;
            float fadeWidth;
        };

        SkySide PlanSky(ColumnRange moon, bool isRight)
        {
            constexpr float moonGlow = 28.0f;
            constexpr float widestFade = 48.0f;
            constexpr float narrowestFade = 4.0f;
            constexpr float enoughSky = 48.0f;
            if (moon.last <= moon.first)
                return { screenWidth, screenWidth, 0.0f };
            const float leftClear = moon.first;
            const float rightClear = screenWidth - moon.last;
            const float own = isRight ? rightClear : leftClear;
            const float other = isRight ? leftClear : rightClear;
            if (own >= other || own - moonGlow >= enoughSky)
                return { std::max(1.0f, own - moonGlow), screenWidth, 0.0f };
            const float fade = std::clamp(own, narrowestFade, widestFade);
            return { std::max(fade, own), std::max(1.0f, other - moonGlow), fade };
        }

        Picture PaintSky(const RoomPainter& painter, const Layer& layer, bool isRight, int margin)
        {
            constexpr std::uint32_t opaque = 0xFF000000;
            constexpr std::uint32_t solid = 31;
            const SkySide side = PlanSky(skyMoon, isRight);
            Picture picture{ margin, layer.height * screenHeight, {} };
            picture.pixels.resize(static_cast<std::size_t>(picture.width) * picture.height);
            for (int distance = 0; distance < margin; ++distance)
            {
                const int own = Mirrored(distance, static_cast<int>(side.ownWidth));
                const int other = Mirrored(distance, static_cast<int>(side.otherWidth));
                const float progress = side.fadeWidth > 0.0f ? std::min(1.0f, distance / side.fadeWidth) : 0.0f;
                const auto share = static_cast<std::uint32_t>(progress * progress * (3.0f - 2.0f * progress) * solid);
                const int ownX = isRight ? screenWidth - 1 - own : own;
                const int otherX = isRight ? other : screenWidth - 1 - other;
                const int target = isRight ? distance : margin - 1 - distance;
                for (int y = 0; y < picture.height; ++y)
                {
                    const std::uint32_t ownColor = painter.LayerPixel(layer, ownX, y).value_or(0);
                    const std::uint32_t otherColor = share ? painter.LayerPixel(layer, otherX, y).value_or(0) : 0;
                    picture.pixels[static_cast<std::size_t>(y) * margin + target] =
                        opaque | Mix(0, Mix(ownColor, otherColor, share), layer.opacity);
                }
            }
            return picture;
        }

        int Luminance(std::optional<std::uint32_t> color)
        {
            return color ? static_cast<int>((*color >> 16 & 0xFF) + (*color >> 8 & 0xFF) + (*color & 0xFF)) : 0;
        }

        ColumnRange FindMoon(const RoomPainter& painter, const Layer& layer)
        {
            constexpr double brightDeviations = 2.0;
            constexpr double smallestDeviation = 8.0;
            constexpr double moonShare = 0.06;
            constexpr double edgeShare = 0.02;
            constexpr int smoothing = 4;
            std::vector<int> values;
            double sum = 0.0;
            double squares = 0.0;
            for (int x = 0; x < screenWidth; ++x)
                for (int y = 0; y < screenHeight; ++y)
                {
                    const int value = Luminance(painter.LayerPixel(layer, x, y));
                    values.push_back(value);
                    sum += value;
                    squares += static_cast<double>(value) * value;
                }
            const double mean = sum / values.size();
            const double deviation = std::sqrt(std::max(0.0, squares / values.size() - mean * mean));
            if (deviation < smallestDeviation)
                return {};
            const double bright = mean + brightDeviations * deviation;
            std::array<double, screenWidth> shares{};
            for (int x = 0; x < screenWidth; ++x)
            {
                const auto column = values.begin() + x * screenHeight;
                shares[x] = static_cast<double>(std::count_if(column, column + screenHeight,
                                                              [&](int value) { return value > bright; })) / screenHeight;
            }
            const auto smoothShare = [&](int x) {
                double total = 0.0;
                for (int i = std::max(0, x - smoothing); i <= std::min(screenWidth - 1, x + smoothing); ++i)
                    total += shares[i];
                return total / (2 * smoothing + 1);
            };
            int middle = 0;
            for (int x = 1; x < screenWidth; ++x)
                if (smoothShare(x) > smoothShare(middle))
                    middle = x;
            if (smoothShare(middle) < moonShare)
                return {};
            int first = middle;
            int last = middle;
            while (first > 0 && smoothShare(first - 1) > edgeShare)
                --first;
            while (last < screenWidth - 1 && smoothShare(last + 1) > edgeShare)
                ++last;
            return { static_cast<float>(first), static_cast<float>(last + 1) };
        }

        std::array<Picture, 2> PaintSkies(Handle handle, int margin)
        {
            const RoomPainter painter(handle);
            skyMoon = ColumnRange{};
            tileSkySlot = -1;
            if (painter.Layers().empty())
                return {};
            const Layer& deepest = painter.Layers().front();
            if (deepest.rateX != 0.0f || deepest.width != 1)
                return {};
            skyMoon = FindMoon(painter, deepest);
            tileSkySlot = deepest.slot;
            std::array<Picture, 2> skies;
            for (const bool isRight : { false, true })
            {
                const SkySide side = PlanSky(skyMoon, isRight);
                const bool isPainted = side.fadeWidth > 0.0f;
                skyTiles[isRight] = isPainted ? 0 : std::max(1, static_cast<int>(side.ownWidth) / tileSize);
                if (isPainted && margin > 0)
                    skies[isRight] = PaintSky(painter, deepest, isRight, margin);
            }
            return skies;
        }

        int CountDrawnColumns(const Layer& layer)
        {
            const int columns = layer.width * tilesPerRow;
            const int rows = layer.height * tilesPerColumn;
            for (int column = columns; column > 0; --column)
                for (int row = 0; row < rows; ++row)
                    if (layer.tiles[row * columns + column - 1] & tileIndexMask)
                        return column;
            return 0;
        }

        void MeasureLayers(Handle handle)
        {
            for (auto& columns : drawnColumns)
                columns = 0;
            for (const Layer& layer : ListLayers(game.resolve(handle, 1)))
                drawnColumns[layer.slot] = CountDrawnColumns(layer);
        }

        void Clear()
        {
            const std::scoped_lock lock(picturesMutex);
            pictures = {};
            picturedRoom = 0;
            picturedMargin = 0;
            picturedSkyMargin = 0;
            tileSkySlot = -1;
            ++picturesRevision;
        }

        void Update(float viewWidth, bool areShown)
        {
            if (!game.resolve)
                return;
            const int skyMargin = std::max(0, static_cast<int>(std::ceil((viewWidth - screenWidth) / 2.0f)));
            const int margin = areShown ? skyMargin : 0;
            const Handle handle = *game.currentRoom;
            if (handle == picturedRoom && margin == picturedMargin && skyMargin == picturedSkyMargin)
                return;
            if (rooms.empty() || (game.world && *game.world != listedWorld))
                ListRooms();
            MeasureLayers(handle);
            auto [leftSky, rightSky] = PaintSkies(handle, skyMargin);
            const auto current = std::ranges::find(rooms, handle, &Room::handle);
            std::array<Picture, 2> sides;
            if (margin > 0 && current != rooms.end())
                sides = { PaintSide(*current, true, margin), PaintSide(*current, false, margin) };
            const std::scoped_lock lock(picturesMutex);
            pictures = { std::move(sides[0]), std::move(sides[1]), std::move(leftSky), std::move(rightSky) };
            picturedRoom = handle;
            picturedMargin = margin;
            picturedSkyMargin = skyMargin;
            ++picturesRevision;
        }

        struct Shade
        {
            std::array<float, 3> tint;
            float brightness;
        };

        struct Placement
        {
            float left;
            float top;
            float right;
            float bottom;
            Shade shade;
            float isRight;
            float ownWidth;
            float otherWidth;
            float fadeWidth;
            float extent;
            float stockWidth;
            std::array<float, 2> padding;
        };

        constexpr std::string_view shaderSource = R"(
cbuffer Placement : register(b0)
{
    float4 edges;
    float3 tint;
    float brightness;
    float isRight;
    float ownWidth;
    float otherWidth;
    float fadeWidth;
    float extent;
    float stockWidth;
    float2 padding;
};
Texture2D picture : register(t0);
SamplerState nearest : register(s0);
struct Corner { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Corner Vertex(uint id : SV_VertexID)
{
    Corner corner;
    corner.uv = float2(id & 1, id >> 1);
    corner.position = float4(lerp(edges.xy, edges.zw, corner.uv), 0.5, 1);
    return corner;
}
float4 Pixel(Corner corner) : SV_Target
{
    float4 color = picture.Sample(nearest, corner.uv);
    return float4(saturate(color.rgb * tint + brightness), color.a);
}
float BackAndForth(float distance, float width)
{
    float phase = fmod(distance, 2 * width);
    return phase > width ? 2 * width - phase : phase;
}
float4 Column(float fromLeft, bool isMirrored, float row)
{
    float x = isMirrored ? stockWidth - fromLeft : fromLeft;
    return picture.Sample(nearest, float2(x / stockWidth, row));
}
float4 Sky(Corner corner) : SV_Target
{
    float distance = extent * (isRight > 0 ? corner.uv.x : 1 - corner.uv.x);
    float4 own = Column(BackAndForth(distance, ownWidth), isRight > 0, corner.uv.y);
    float4 other = Column(BackAndForth(distance, otherWidth), isRight <= 0, corner.uv.y);
    return fadeWidth > 0 ? lerp(own, other, smoothstep(0, fadeWidth, distance)) : own;
}
)";

        struct Renderer
        {
            ComPtr<ID3D11VertexShader> vertexShader;
            ComPtr<ID3D11PixelShader> pixelShader;
            ComPtr<ID3D11PixelShader> skyShader;
            ComPtr<ID3D11Texture2D> stockSky;
            ComPtr<ID3D11ShaderResourceView> stockSkyView;
            ComPtr<ID3D11Buffer> constants;
            ComPtr<ID3D11SamplerState> sampler;
            ComPtr<ID3D11RasterizerState> rasterizer;
            ComPtr<ID3D11DepthStencilState> depth;
            ComPtr<ID3D11BlendState> blend;
            std::array<ComPtr<ID3D11ShaderResourceView>, 4> views;
            int revision = -1;
            bool isReady = false;
            bool hasFailed = false;
        };

        Renderer renderer;

        ComPtr<ID3DBlob> CompileShader(pD3DCompile compile, const char* entry, const char* target)
        {
            ComPtr<ID3DBlob> code;
            compile(shaderSource.data(), shaderSource.size(), nullptr, nullptr, nullptr, entry, target, 0, 0, &code, nullptr);
            return code;
        }

        bool CreateRenderer(ID3D11Device* device)
        {
            const HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
            const auto compile = compiler ? reinterpret_cast<pD3DCompile>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
            if (!compile)
                return false;
            const auto vertexCode = CompileShader(compile, "Vertex", "vs_4_0");
            const auto pixelCode = CompileShader(compile, "Pixel", "ps_4_0");
            const auto skyCode = CompileShader(compile, "Sky", "ps_4_0");
            if (!vertexCode || !pixelCode || !skyCode)
                return false;
            const CD3D11_BUFFER_DESC constantsDescription(sizeof(Placement), D3D11_BIND_CONSTANT_BUFFER);
            CD3D11_SAMPLER_DESC samplerDescription(D3D11_DEFAULT);
            samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            CD3D11_RASTERIZER_DESC rasterizerDescription(D3D11_DEFAULT);
            rasterizerDescription.CullMode = D3D11_CULL_NONE;
            rasterizerDescription.ScissorEnable = TRUE;
            CD3D11_DEPTH_STENCIL_DESC depthDescription(D3D11_DEFAULT);
            depthDescription.DepthEnable = FALSE;
            const CD3D11_BLEND_DESC blendDescription(D3D11_DEFAULT);
            return SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(), nullptr,
                                                        &renderer.vertexShader)) &&
                   SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(), nullptr,
                                                       &renderer.pixelShader)) &&
                   SUCCEEDED(device->CreatePixelShader(skyCode->GetBufferPointer(), skyCode->GetBufferSize(), nullptr,
                                                       &renderer.skyShader)) &&
                   SUCCEEDED(device->CreateBuffer(&constantsDescription, nullptr, &renderer.constants)) &&
                   SUCCEEDED(device->CreateSamplerState(&samplerDescription, &renderer.sampler)) &&
                   SUCCEEDED(device->CreateRasterizerState(&rasterizerDescription, &renderer.rasterizer)) &&
                   SUCCEEDED(device->CreateDepthStencilState(&depthDescription, &renderer.depth)) &&
                   SUCCEEDED(device->CreateBlendState(&blendDescription, &renderer.blend));
        }

        void UploadPictures(ID3D11Device* device)
        {
            const std::scoped_lock lock(picturesMutex);
            if (renderer.revision == picturesRevision)
                return;
            renderer.revision = picturesRevision;
            for (std::size_t i = 0; i < pictures.size(); ++i)
            {
                const Picture& picture = pictures[i];
                renderer.views[i].Reset();
                if (picture.pixels.empty())
                    continue;
                const CD3D11_TEXTURE2D_DESC description(DXGI_FORMAT_B8G8R8A8_UNORM, picture.width, picture.height, 1, 1,
                                                        D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
                const D3D11_SUBRESOURCE_DATA data{ picture.pixels.data(), static_cast<UINT>(picture.width) * 4, 0 };
                ComPtr<ID3D11Texture2D> texture;
                if (SUCCEEDED(device->CreateTexture2D(&description, &data, &texture)))
                    device->CreateShaderResourceView(texture.Get(), nullptr, &renderer.views[i]);
            }
        }

        class SavedState
        {
        public:
            explicit SavedState(ID3D11DeviceContext* context) : context(context)
            {
                context->IAGetInputLayout(&inputLayout);
                context->IAGetPrimitiveTopology(&topology);
                context->VSGetShader(&vertexShader, nullptr, nullptr);
                context->PSGetShader(&pixelShader, nullptr, nullptr);
                context->GSGetShader(&geometryShader, nullptr, nullptr);
                context->VSGetConstantBuffers(0, 1, &vertexConstants);
                context->PSGetConstantBuffers(0, 1, &pixelConstants);
                context->PSGetShaderResources(0, 1, &view);
                context->PSGetSamplers(0, 1, &sampler);
                context->RSGetState(&rasterizer);
                context->OMGetDepthStencilState(&depth, &stencilReference);
                context->OMGetBlendState(&blend, blendFactor.data(), &sampleMask);
                context->RSGetScissorRects(&scissorCount, scissors.data());
            }

            ~SavedState()
            {
                context->IASetInputLayout(inputLayout.Get());
                context->IASetPrimitiveTopology(topology);
                context->VSSetShader(vertexShader.Get(), nullptr, 0);
                context->PSSetShader(pixelShader.Get(), nullptr, 0);
                context->GSSetShader(geometryShader.Get(), nullptr, 0);
                context->VSSetConstantBuffers(0, 1, vertexConstants.GetAddressOf());
                context->PSSetConstantBuffers(0, 1, pixelConstants.GetAddressOf());
                context->PSSetShaderResources(0, 1, view.GetAddressOf());
                context->PSSetSamplers(0, 1, sampler.GetAddressOf());
                context->RSSetState(rasterizer.Get());
                context->OMSetDepthStencilState(depth.Get(), stencilReference);
                context->OMSetBlendState(blend.Get(), blendFactor.data(), sampleMask);
                context->RSSetScissorRects(scissorCount, scissors.data());
            }

            SavedState(const SavedState&) = delete;
            SavedState& operator=(const SavedState&) = delete;

        private:
            ID3D11DeviceContext* context;
            ComPtr<ID3D11InputLayout> inputLayout;
            D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
            ComPtr<ID3D11VertexShader> vertexShader;
            ComPtr<ID3D11PixelShader> pixelShader;
            ComPtr<ID3D11GeometryShader> geometryShader;
            ComPtr<ID3D11Buffer> vertexConstants;
            ComPtr<ID3D11Buffer> pixelConstants;
            ComPtr<ID3D11ShaderResourceView> view;
            ComPtr<ID3D11SamplerState> sampler;
            ComPtr<ID3D11RasterizerState> rasterizer;
            ComPtr<ID3D11DepthStencilState> depth;
            ComPtr<ID3D11BlendState> blend;
            UINT stencilReference = 0;
            std::array<float, 4> blendFactor{};
            UINT sampleMask = 0;
            std::array<D3D11_RECT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> scissors{};
            UINT scissorCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        };

        struct View
        {
            ID3D11Device* device;
            ID3D11DeviceContext* context;
            float width;
            float roomLeft;
            float roomRight;
        };

        bool PrepareRenderer(ID3D11Device* device)
        {
            if (renderer.isReady || renderer.hasFailed)
                return renderer.isReady;
            renderer.isReady = CreateRenderer(device);
            renderer.hasFailed = !renderer.isReady;
            if (renderer.hasFailed)
                SPDLOG_ERROR("Cannot prepare the extra pictures, neighbour rooms and wide skies stay hidden.");
            return renderer.isReady;
        }

        void BindRenderer(const View& view, ID3D11PixelShader* pixelShader, float visibleLeft, float visibleRight)
        {
            constexpr float renderScale = 2.0f;
            ID3D11DeviceContext* const context = view.context;
            const D3D11_RECT visible{ std::lround(std::max(0.0f, visibleLeft) * renderScale), 0,
                                      std::lround(std::min(view.width, visibleRight) * renderScale),
                                      std::lround(screenHeight * renderScale) };
            context->RSSetScissorRects(1, &visible);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            context->VSSetShader(renderer.vertexShader.Get(), nullptr, 0);
            context->PSSetShader(pixelShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->VSSetConstantBuffers(0, 1, renderer.constants.GetAddressOf());
            context->PSSetConstantBuffers(0, 1, renderer.constants.GetAddressOf());
            context->PSSetSamplers(0, 1, renderer.sampler.GetAddressOf());
            context->RSSetState(renderer.rasterizer.Get());
            context->OMSetDepthStencilState(renderer.depth.Get(), 0);
            context->OMSetBlendState(renderer.blend.Get(), nullptr, 0xFFFFFFFF);
        }

        bool CopyStockSky(ID3D11Device* device, ID3D11DeviceContext* context, float viewWidth)
        {
            ComPtr<ID3D11RenderTargetView> targetView;
            context->OMGetRenderTargets(1, &targetView, nullptr);
            if (!targetView)
                return false;
            D3D11_RENDER_TARGET_VIEW_DESC viewDescription;
            targetView->GetDesc(&viewDescription);
            ComPtr<ID3D11Resource> target;
            targetView->GetResource(&target);
            D3D11_TEXTURE2D_DESC targetDescription;
            static_cast<ID3D11Texture2D*>(target.Get())->GetDesc(&targetDescription);
            const auto width = static_cast<UINT>(std::lround(targetDescription.Width * screenWidth / viewWidth));
            D3D11_TEXTURE2D_DESC copyDescription{};
            if (renderer.stockSky)
                renderer.stockSky->GetDesc(&copyDescription);
            if (copyDescription.Width != width || copyDescription.Height != targetDescription.Height ||
                copyDescription.Format != viewDescription.Format)
            {
                const CD3D11_TEXTURE2D_DESC description(viewDescription.Format, width, targetDescription.Height, 1, 1);
                renderer.stockSkyView.Reset();
                if (FAILED(device->CreateTexture2D(&description, nullptr, renderer.stockSky.ReleaseAndGetAddressOf())) ||
                    FAILED(device->CreateShaderResourceView(renderer.stockSky.Get(), nullptr, &renderer.stockSkyView)))
                {
                    renderer.stockSky.Reset();
                    return false;
                }
            }
            const UINT left = (targetDescription.Width - width) / 2;
            const D3D11_BOX middle{ left, 0, 0, left + width, targetDescription.Height, 1 };
            context->CopySubresourceRegion(renderer.stockSky.Get(), 0, 0, 0, 0, target.Get(), 0, &middle);
            return true;
        }

        void WidenSky(const View& view)
        {
            constexpr float stockWidth = screenWidth;
            const float extent = (view.width - stockWidth) / 2.0f;
            if (extent <= 0.0f || !PrepareRenderer(view.device) || !CopyStockSky(view.device, view.context, view.width))
                return;
            const SavedState state(view.context);
            BindRenderer(view, renderer.skyShader.Get(), view.roomLeft, view.roomRight);
            view.context->PSSetShaderResources(0, 1, renderer.stockSkyView.GetAddressOf());
            const float innerEdge = stockWidth / view.width;
            for (const bool isRight : { false, true })
            {
                const SkySide side = PlanSky(skyMoon, isRight);
                const Placement placement{ isRight ? innerEdge : -1.0f, 1.0f, isRight ? 1.0f : -innerEdge, -1.0f, {},
                                           isRight ? 1.0f : 0.0f, side.ownWidth, side.otherWidth, side.fadeWidth, extent,
                                           stockWidth, {} };
                view.context->UpdateSubresource(renderer.constants.Get(), 0, nullptr, &placement, 0, 0);
                view.context->Draw(4, 0);
            }
        }

        void DrawPictures(const View& view, std::size_t firstPicture, float innerLeft, float innerRight, float scrollY,
                          const Shade& shade)
        {
            for (std::size_t side = 0; side < 2; ++side)
            {
                const auto& picture = renderer.views[firstPicture + side];
                if (!picture)
                    continue;
                ComPtr<ID3D11Resource> resource;
                picture->GetResource(&resource);
                D3D11_TEXTURE2D_DESC description;
                static_cast<ID3D11Texture2D*>(resource.Get())->GetDesc(&description);
                const auto width = static_cast<float>(description.Width);
                const float left = (side == 0 ? innerLeft - width : innerRight) * 2.0f / view.width - 1.0f;
                const float top = 1.0f + scrollY * 2.0f / screenHeight;
                const Placement placement{ left, top, left + width * 2.0f / view.width,
                                           top - description.Height * 2.0f / screenHeight, shade };
                view.context->UpdateSubresource(renderer.constants.Get(), 0, nullptr, &placement, 0, 0);
                view.context->PSSetShaderResources(0, 1, picture.GetAddressOf());
                view.context->Draw(4, 0);
            }
        }

        void DrawRooms(const View& view, float scrollY, const Shade& shade)
        {
            if (!PrepareRenderer(view.device))
                return;
            UploadPictures(view.device);
            const SavedState state(view.context);
            BindRenderer(view, renderer.pixelShader.Get(), 0.0f, view.width);
            DrawPictures(view, neighbourPictures, view.roomLeft, view.roomRight, scrollY, shade);
        }

        void DrawSkies(const View& view, float scrollY, const Shade& shade)
        {
            if (!PrepareRenderer(view.device))
                return;
            UploadPictures(view.device);
            const SavedState state(view.context);
            BindRenderer(view, renderer.pixelShader.Get(), view.roomLeft, view.roomRight);
            const float margin = (view.width - screenWidth) / 2.0f;
            DrawPictures(view, skyPictures, margin, margin + screenWidth, scrollY, shade);
        }
    }
}

namespace ArcadeView
{
    namespace
    {
        constexpr int stockWidth = 256;
        constexpr int stockHeight = 224;
        constexpr int tileSize = 8;
        constexpr int blockTiles = 4;
        constexpr int pageTiles = 32;
        constexpr int pageSize = pageTiles * tileSize;
        constexpr int blocksPerPage = pageTiles / blockTiles;
        constexpr int layerCount = 2;
        constexpr int romBankSize = 0x2000;
        constexpr int bankedAddress = 0x6000;
        constexpr int fixedAddress = 0x8000;
        constexpr int blockBank = 6;

        struct Screen
        {
            std::int32_t width;
            std::int32_t height;
            std::uint8_t unused[0x10];
            std::int32_t pixelStep;
            std::int32_t rowStep;
            std::uint8_t unusedToo[0x18];
            std::uint8_t* pixels;
            std::uint8_t rest[0x28];
        };
        static_assert(sizeof(Screen) == 0x68);

        struct LayerFormat
        {
            int registers;
            int colorLookup;
            int spriteColorLookup;
            int spriteList;
            std::uint16_t roomMaps;
            std::uint16_t codeBlocks;
            std::uint16_t attributeBlocks;
            int positionInRam;
        };

        constexpr std::array<LayerFormat, layerCount> formats{ {
            { 0x3A0, 0x7B0, 0x5B0, 0x10, 0xFB9D, 0x6EE2, 0x7025, 0x1E68 },
            { 0x3A8, 0x17B0, 0x15B0, 0x150, 0xFCD2, 0x61AA, 0x6B50, 0x1E6E },
        } };

        struct Tile
        {
            std::uint8_t code = 0;
            std::uint8_t attributes = 0;

            bool operator==(const Tile&) const = default;
        };

        struct RoomMap
        {
            int rows = 0;
            int columns = 0;
            const std::uint8_t* pages = nullptr;
        };

        struct Position
        {
            int x = 0;
            int y = 0;
        };

        struct Stage
        {
            int map = 0;
            int bank = 0;
        };

        constexpr std::array<Stage, 9> stages{ { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 }, { 4, 4 }, { 5, 5 }, { 6, 5 }, { 7, 1 }, { 8, 0 } } };

        const std::uint8_t* bankedRom = nullptr;
        const std::uint8_t* fixedRom = nullptr;
        const std::uint8_t* workRam = nullptr;
        std::array<const std::uint8_t*, layerCount> graphics{};

        int viewWidth = stockWidth;
        std::optional<Stage> stage;
        std::array<RoomMap, layerCount> maps;
        std::array<std::vector<std::optional<Tile>>, layerCount> seenTiles;
        std::array<Position, layerCount> positions;
        std::array<Position, layerCount> levelPositions;
        std::vector<bool> visitedRows;
        std::vector<bool> isJoinedWithNext;
        std::array<std::array<bool, pageTiles>, layerCount> isEffectRow;

        SafetyHookInline frameHook;
        SafetyHookInline drawBackLayerHook;
        SafetyHookInline drawFrontLayerHook;
        SafetyHookInline drawSpritesHook;
        SafetyHookMid screenSizeHook;
        SafetyHookMid clipSizeHook;

        template <typename Value>
        Value Read(const std::uint8_t* data, std::ptrdiff_t offset)
        {
            Value value;
            std::memcpy(&value, data + offset, sizeof(value));
            return value;
        }

        int Margin()
        {
            return (viewWidth - stockWidth) / 2;
        }

        int BigEndian(const std::uint8_t* data)
        {
            return data[0] << 8 | data[1];
        }

        const std::uint8_t* InBank(int bank, int address)
        {
            return bankedRom + bank * romBankSize + (address & (romBankSize - 1));
        }

        const std::uint8_t* InRam(int address)
        {
            constexpr int ramAddress = 0x700;
            return workRam + address - ramAddress;
        }

        int TargetInBank(int bank, int address)
        {
            return BigEndian(InBank(bank, address));
        }

        RoomMap FindMap(int layer, int index)
        {
            const auto* const pointer = fixedRom + formats[layer].roomMaps - fixedAddress + index * 2;
            const auto* const map = fixedRom + BigEndian(pointer) - fixedAddress;
            const int uncountedColumns = map[0] == 1 ? 1 : 0;
            return { map[0], map[1] + uncountedColumns, map + 2 };
        }

        std::uint8_t BlockEntry(int table, int block, int entry)
        {
            constexpr int headerSize = 1;
            return *InBank(blockBank, TargetInBank(blockBank, table + block * 2) + headerSize + entry);
        }

        Tile StageTile(int bank, int layer, int page, int column, int row)
        {
            constexpr int layerHeaderSize = 4;
            constexpr int cellSize = 3;
            const int header = bankedAddress + layer * layerHeaderSize;
            const int pageList = TargetInBank(bank, TargetInBank(bank, header));
            const int cells = TargetInBank(bank, TargetInBank(bank, header + 2));
            const int blocks = TargetInBank(bank, pageList + page * 2);
            const int cell = *InBank(bank, blocks + column / blockTiles * blocksPerPage + row / blockTiles);
            const auto* const entry = InBank(bank, cells + cell * cellSize);
            const int position = row % blockTiles * blockTiles + column % blockTiles;
            return { BlockEntry(formats[layer].codeBlocks, entry[0], position),
                     BlockEntry(formats[layer].attributeBlocks, entry[1], position) };
        }

        std::optional<Tile> MapTile(const RoomMap& map, int bank, int layer, int column, int row)
        {
            if (column < 0 || row < 0 || column >= map.columns * pageTiles || row >= map.rows * pageTiles)
                return std::nullopt;
            const int page = map.pages[row / pageTiles * map.columns + column / pageTiles];
            return StageTile(bank, layer, page, column % pageTiles, row % pageTiles);
        }

        Tile LoadedTile(const std::uint8_t* video, int layer, int column, int row)
        {
            constexpr int secondPage = 0x800;
            constexpr int codes = 0x400;
            const auto* const tiles = Read<const std::uint8_t*>(video, layer * sizeof(void*));
            const auto* const tile = tiles + (column & pageTiles ? secondPage : 0) + row % pageTiles * pageTiles + column % pageTiles;
            return { tile[codes], tile[0] };
        }

        Position PositionInRam(int layer)
        {
            constexpr int verticalOffset = 3;
            const int address = formats[layer].positionInRam;
            return { BigEndian(InRam(address)), BigEndian(InRam(address + verticalOffset)) };
        }

        Position FindPosition(const std::uint8_t* video, int layer)
        {
            constexpr int firstLine = 16;
            constexpr int wrapWidth = 512;
            const auto* const registers = video + formats[layer].registers;
            const int scrollX = registers[0] | (registers[1] & 1) << 8;
            const int scrollY = registers[2] + firstLine;
            const auto [x, y] = PositionInRam(layer);
            const auto nearest = [](int position, int scroll, int wrap) {
                return position + ((scroll - position + wrap / 2) & (wrap - 1)) - wrap / 2;
            };
            return { nearest(x, scrollX, wrapWidth), nearest(y, scrollY, pageSize) };
        }

        template <typename Visit>
        void VisitVisibleTiles(const Position& position, Visit visit)
        {
            const int firstColumn = (position.x + tileSize - 1) / tileSize;
            const int firstRow = (position.y + tileSize - 1) / tileSize;
            for (int row = firstRow; row < (position.y + stockHeight) / tileSize; ++row)
                for (int column = firstColumn; column < (position.x + stockWidth) / tileSize; ++column)
                    visit(column, row);
        }

        bool IsShown(const std::uint8_t* video, Stage candidate)
        {
            constexpr int layer = 1;
            constexpr float neededShare = 0.6f;
            const RoomMap map = FindMap(layer, candidate.map);
            int matching = 0;
            int compared = 0;
            VisitVisibleTiles(positions[layer], [&](int column, int row) {
                ++compared;
                matching += MapTile(map, candidate.bank, layer, column, row) == LoadedTile(video, layer, column, row);
            });
            return matching > compared * neededShare;
        }

        std::vector<Tile> PageTiles(int page)
        {
            constexpr int layer = 1;
            std::vector<Tile> tiles;
            for (int row = 0; row < stockHeight / tileSize; ++row)
                for (int column = 0; column < pageTiles; ++column)
                    tiles.push_back(StageTile(stage->bank, layer, page, column, row));
            return tiles;
        }

        float SharedPart(const std::vector<Tile>& tiles, const std::vector<Tile>& others)
        {
            std::array<bool, 0x10000> isUsed{};
            for (const Tile& tile : others)
                isUsed[tile.code | tile.attributes << 8] = true;
            const auto shared = std::ranges::count_if(tiles, [&](Tile tile) { return isUsed[tile.code | tile.attributes << 8]; });
            return static_cast<float>(shared) / static_cast<float>(tiles.size());
        }

        void FindJoinedPages()
        {
            constexpr float neededShare = 0.22f;
            const RoomMap& map = maps[1];
            isJoinedWithNext.assign(map.rows * map.columns, false);
            for (int page = 0; page + 1 < map.rows * map.columns; ++page)
            {
                const bool isLastColumn = (page + 1) % map.columns == 0;
                if (isLastColumn || map.pages[page + 1] == 0)
                    continue;
                const std::vector<Tile> left = PageTiles(map.pages[page]);
                const std::vector<Tile> right = PageTiles(map.pages[page + 1]);
                isJoinedWithNext[page] = std::min(SharedPart(left, right), SharedPart(right, left)) >= neededShare;
            }
        }

        void EnterStage(Stage found)
        {
            stage = found;
            for (int layer = 0; layer < layerCount; ++layer)
            {
                maps[layer] = FindMap(layer, found.map);
                seenTiles[layer].assign(maps[layer].rows * maps[layer].columns * pageTiles * pageTiles, std::nullopt);
            }
            visitedRows.assign(maps[1].rows * pageTiles * maps[1].columns, false);
            FindJoinedPages();
        }

        int SegmentEnd()
        {
            constexpr int segmentEndInRam = 0x1E92;
            return BigEndian(InRam(segmentEndInRam));
        }

        bool IsHeadingSideways(const Position& previous)
        {
            static int lastEnd = 0;
            static bool isSideways = true;
            const int end = SegmentEnd();
            if (std::exchange(lastEnd, end) != end || positions[1].y != previous.y)
                isSideways = false;
            if (positions[1].x != previous.x)
                isSideways = true;
            return isSideways;
        }

        void MarkVisitedRows(bool isSideways)
        {
            const RoomMap& map = maps[1];
            const Position& position = positions[1];
            const int end = SegmentEnd();
            const bool hasEnd = isSideways && end < map.columns * pageSize;
            const int left = hasEnd ? std::min(position.x, end) : position.x;
            const int right = (hasEnd ? std::max(position.x, end) : position.x) + stockWidth - 1;
            const int lastRow = std::min((position.y + stockHeight - 1) / tileSize, map.rows * pageTiles - 1);
            for (int row = std::max(position.y / tileSize, 0); row <= lastRow; ++row)
                for (int column = std::max(left / pageSize, 0); column <= std::min(right / pageSize, map.columns - 1); ++column)
                    visitedRows[row * map.columns + column] = true;
        }

        bool IsVisited(int column, int tileRow)
        {
            const RoomMap& map = maps[1];
            return column >= 0 && tileRow >= 0 && column < map.columns && tileRow < map.rows * pageTiles &&
                   visitedRows[tileRow * map.columns + column];
        }

        struct TileColumns
        {
            int first;
            int end;
        };

        TileColumns SectionAround(const Position& position, int tileRow)
        {
            const int row = std::clamp(tileRow / pageTiles, 0, maps[1].rows - 1);
            const int middle = (position.x + stockWidth / 2) / pageSize;
            int first = middle;
            int last = middle;
            const auto isJoined = [row](int column) {
                return column >= 0 && column + 1 < maps[1].columns && isJoinedWithNext[row * maps[1].columns + column];
            };
            while (IsVisited(first - 1, tileRow) || isJoined(first - 1))
                --first;
            while (IsVisited(last + 1, tileRow) || isJoined(last))
                ++last;
            return { first * pageTiles, (last + 1) * pageTiles };
        }

        struct SectionColumn
        {
            int column;
            bool isMirrored;
        };

        std::optional<SectionColumn> InSection(const TileColumns& section, int column, bool canMirror)
        {
            bool isMirrored = false;
            while (column < section.first || column >= section.end)
            {
                if (!canMirror)
                    return std::nullopt;
                column = (column < section.first ? section.first : section.end) * 2 - 1 - column;
                isMirrored = !isMirrored;
            }
            return SectionColumn{ column, isMirrored };
        }

        std::optional<Tile> TileAt(int layer, int column, int row)
        {
            const RoomMap& map = maps[layer];
            if (row < 0 || column < 0 || column >= map.columns * pageTiles || row >= map.rows * pageTiles)
                return std::nullopt;
            const auto& seen = seenTiles[layer][row * map.columns * pageTiles + column];
            return seen ? seen : MapTile(map, stage->bank, layer, column, row);
        }

        void FindEffectRows(const std::uint8_t* video)
        {
            constexpr float neededShare = 0.5f;
            for (int layer = 0; layer < layerCount; ++layer)
            {
                std::array<int, pageTiles> matching{};
                std::array<int, pageTiles> compared{};
                VisitVisibleTiles(positions[layer], [&](int column, int row) {
                    ++compared[row & (pageTiles - 1)];
                    matching[row & (pageTiles - 1)] += TileAt(layer, column, row) == LoadedTile(video, layer, column, row);
                });
                for (int row = 0; row < pageTiles; ++row)
                    isEffectRow[layer][row] = matching[row] < compared[row] * neededShare;
            }
        }

        bool HasEffect(int layer)
        {
            return std::ranges::contains(isEffectRow[layer], true);
        }

        void FindLevelPositions()
        {
            for (int layer = 0; layer < layerCount; ++layer)
            {
                const int other = 1 - layer;
                levelPositions[layer] = positions[layer];
                if (!HasEffect(layer) || HasEffect(other))
                    continue;
                const Position own = PositionInRam(layer);
                const Position others = PositionInRam(other);
                levelPositions[layer] = { own.x + positions[other].x - others.x, own.y + positions[other].y - others.y };
            }
        }

        void RememberVisibleTiles(const std::uint8_t* video)
        {
            for (int layer = 0; layer < layerCount; ++layer)
                VisitVisibleTiles(positions[layer], [&](int column, int row) {
                    const RoomMap& map = maps[layer];
                    if (column >= 0 && row >= 0 && column < map.columns * pageTiles && row < map.rows * pageTiles &&
                        !isEffectRow[layer][row & (pageTiles - 1)])
                        seenTiles[layer][row * map.columns * pageTiles + column] = LoadedTile(video, layer, column, row);
                });
        }

        void FollowStage(const std::uint8_t* video)
        {
            constexpr int longestStep = 32;
            const Position previous = positions[1];
            for (int layer = 0; layer < layerCount; ++layer)
                positions[layer] = FindPosition(video, layer);
            const bool hasJumped = std::abs(positions[1].x - previous.x) > longestStep ||
                                   std::abs(positions[1].y - previous.y) > longestStep;
            if (!stage || !IsShown(video, *stage))
            {
                stage.reset();
                const auto found = std::ranges::find_if(stages, [video](Stage candidate) { return IsShown(video, candidate); });
                if (found == stages.end())
                    return;
                EnterStage(*found);
            }
            else if (hasJumped)
                EnterStage(*stage);
            MarkVisitedRows(IsHeadingSideways(previous));
            FindEffectRows(video);
            FindLevelPositions();
            RememberVisibleTiles(video);
        }

        std::uint32_t* PixelAt(const Screen& screen, int x, int y)
        {
            return reinterpret_cast<std::uint32_t*>(screen.pixels + static_cast<std::ptrdiff_t>(y) * screen.rowStep +
                                                    static_cast<std::ptrdiff_t>(x + Margin()) * screen.pixelStep);
        }

        int GraphicsPixel(int layer, int tile, int x, int y)
        {
            constexpr int tileBytes = 32;
            constexpr int rowBytes = 4;
            const std::uint8_t pair = graphics[layer][tile * tileBytes + y * rowBytes + (x / 2 ^ 1)];
            return x % 2 == 0 ? pair >> 4 : pair & 15;
        }

        int GraphicsTile(const std::uint8_t* video, int layer, Tile tile)
        {
            constexpr int bankOffset = 0x25B0;
            constexpr int highBank = 0x2000;
            const auto* const registers = video + formats[layer].registers;
            const int order = registers[5];
            const int attributes = tile.attributes;
            int number = tile.code | (attributes & 0x80) << 1;
            for (int bit = 0; bit < 4; ++bit)
                if (attributes >> (3 + (order >> bit * 2 & 3)) & 1)
                    number |= 0x200 << bit;
            number |= (registers[3] & 1) * highBank;
            if (layer == 1)
                number += (Read<std::int32_t>(video, bankOffset) & 2) * highBank;
            return number;
        }

        const std::uint16_t* ColorLookup(const std::uint8_t* video, int layer, int offset, int bankShift)
        {
            constexpr int colorBankMask = 0x30;
            const int bank = video[formats[layer].registers + 6] & colorBankMask;
            return reinterpret_cast<const std::uint16_t*>(video + offset + (bank << bankShift));
        }

        void DrawTile(const Screen& screen, const std::uint8_t* video, int layer, Tile tile, bool isMirrored, int left, int top,
                      int first, int end)
        {
            constexpr int palette = 0x3B0;
            constexpr int colorsPerTile = 16;
            const auto* const lookup =
                ColorLookup(video, layer, formats[layer].colorLookup, 6) + (tile.attributes & 7) * colorsPerTile;
            const auto* const colors = reinterpret_cast<const std::uint32_t*>(video + palette);
            const int number = GraphicsTile(video, layer, tile);
            for (int y = std::max(0, -top); y < std::min(tileSize, stockHeight - top); ++y)
                for (int x = std::max(0, first - left); x < std::min(tileSize, end - left); ++x)
                    if (const int pixel = GraphicsPixel(layer, number, isMirrored ? tileSize - 1 - x : x, y))
                        *PixelAt(screen, left + x, top + y) = colors[lookup[pixel]];
        }

        template <typename Draw>
        void ForEachSide(Draw draw)
        {
            draw(-Margin(), 0);
            draw(stockWidth, stockWidth + Margin());
        }

        template <typename Draw>
        void ForEachSideTile(const Position& position, Draw draw)
        {
            const auto floorToTile = [](int value) { return value >> 3; };
            for (int row = floorToTile(position.y); row <= floorToTile(position.y + stockHeight - 1); ++row)
                ForEachSide([&](int first, int end) {
                    for (int column = floorToTile(position.x + first); column <= floorToTile(position.x + end - 1); ++column)
                        draw(column, row, first, end);
                });
        }

        void DrawLevelSides(const Screen& screen, const std::uint8_t* video, int layer)
        {
            const Position& position = levelPositions[layer];
            const bool canMirror = Settings::Get().isLevelMirrored;
            ForEachSideTile(position, [&](int column, int row, int first, int end) {
                const auto source = InSection(SectionAround(positions[1], row), column, canMirror);
                if (!source)
                    return;
                if (const auto tile = TileAt(layer, source->column, row))
                    DrawTile(screen, video, layer, *tile, source->isMirrored, column * tileSize - position.x,
                             row * tileSize - position.y, first, end);
            });
        }

        void DrawEffectSides(const Screen& screen, const std::uint8_t* video, int layer)
        {
            const Position& position = positions[layer];
            const int firstShown = position.x / tileSize;
            ForEachSideTile(position, [&](int column, int row, int first, int end) {
                const int loadedRow = row & (pageTiles - 1);
                if (!isEffectRow[layer][loadedRow])
                    return;
                const int repeated = firstShown + ((column - firstShown) & (pageTiles - 1));
                DrawTile(screen, video, layer, LoadedTile(video, layer, repeated, loadedRow), false, column * tileSize - position.x,
                         row * tileSize - position.y, first, end);
            });
        }

        struct Sprite
        {
            int x;
            int y;
            int columns;
            int rows;
            int tile;
            int color;
            bool isMirrored;
            bool isFlipped;
        };

        Sprite ParseSprite(const std::uint8_t* entry, int bank)
        {
            constexpr std::array<int, 8> columns{ 2, 2, 1, 1, 4, 1, 1, 1 };
            constexpr std::array<int, 8> rows{ 2, 1, 2, 1, 4, 1, 1, 1 };
            constexpr std::array<int, 8> unusedBits{ 3, 1, 2, 0, 3, 0, 0, 0 };
            constexpr int firstNegativeLine = 0xF0;
            constexpr int firstLine = 16;
            const int size = entry[4] >> 1 & 7;
            const int number = ((entry[1] & 3) << 4 | (entry[4] & 0xC0)) << 4 | entry[0];
            const int tile = (number << 2 | (entry[1] >> 2 & 3)) & ~unusedBits[size];
            return { .x = entry[3] - (entry[4] & 1) * 256,
                     .y = entry[2] - (entry[2] >= firstNegativeLine ? 256 : 0) - firstLine,
                     .columns = columns[size],
                     .rows = rows[size],
                     .tile = tile | bank,
                     .color = entry[1] & 0xF0,
                     .isMirrored = (entry[4] & 0x10) != 0,
                     .isFlipped = (entry[4] & 0x20) != 0 };
        }

        void DrawSprite(const Screen& screen, const std::uint8_t* video, int layer, const Sprite& sprite, int left, int first, int end)
        {
            constexpr int palette = 0x3B0;
            constexpr std::array<int, 16> tileOrder{ 0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15 };
            const auto* const lookup = ColorLookup(video, layer, formats[layer].spriteColorLookup, 6) + sprite.color;
            const auto* const colors = reinterpret_cast<const std::uint32_t*>(video + palette);
            const int width = sprite.columns * tileSize;
            const int height = sprite.rows * tileSize;
            for (int y = std::max(0, -sprite.y); y < std::min(height, stockHeight - sprite.y); ++y)
                for (int x = std::max(0, first - left); x < std::min(width, end - left); ++x)
                {
                    const int sourceX = sprite.isMirrored ? width - 1 - x : x;
                    const int sourceY = sprite.isFlipped ? height - 1 - y : y;
                    const int tile = sprite.tile + tileOrder[sourceY / tileSize * 4 + sourceX / tileSize];
                    if (const int pixel = GraphicsPixel(layer, tile, sourceX % tileSize, sourceY % tileSize))
                        *PixelAt(screen, left + x, sprite.y + y) = colors[lookup[pixel]];
                }
        }

        struct SpriteRecord
        {
            int x;
            int y;
            int tile;
            int attributes;
            bool isHero;
        };

        std::array<std::vector<SpriteRecord>, 2> spriteRecords;

        void AddRecords(int first, int end, int size, bool areHero)
        {
            for (int address = first; address < end; address += size)
            {
                const auto* const record = InRam(address);
                if (record[0] != 0)
                    spriteRecords[0].push_back({ record[4] - (record[1] & 1) * 256, record[6], record[14] | record[15] << 8,
                                                 record[1], areHero });
            }
        }

        void ReadSpriteRecords()
        {
            std::swap(spriteRecords[0], spriteRecords[1]);
            spriteRecords[0].clear();
            AddRecords(0x1000, 0x1140, 0x20, true);
            AddRecords(0x14A0, 0x1800, 0x10, false);
        }

        int Distance(int first, int second, int wrap)
        {
            return std::abs(((first - second + wrap / 2) & (wrap - 1)) - wrap / 2);
        }

        bool IsOutside(const std::uint8_t* entry)
        {
            constexpr float worstMatch = 45.0f;
            constexpr int tallestObject = 56;
            constexpr int shapeAttributes = 0x3E;
            constexpr int wrapWidth = 512;
            const int x = entry[3] - (entry[4] & 1) * 256;
            const int tile = entry[0] | entry[1] << 8;
            float best = worstMatch;
            bool isOutside = false;
            for (const auto& records : spriteRecords)
                for (const SpriteRecord& record : records)
                {
                    const int height = Distance(record.y, entry[2], 256);
                    if (height > tallestObject)
                        continue;
                    const int tiles = std::abs(record.tile - tile);
                    const float mismatch = (tiles <= 15 ? 0.0f : tiles <= 64 ? 14.0f : 26.0f) +
                                           (((record.attributes ^ entry[4]) & shapeAttributes) != 0 ? 8.0f : 0.0f) + height * 0.5f;
                    for (const bool isHidden : { false, true })
                    {
                        const int distance = Distance(record.x, x + (isHidden ? 256 : 0), wrapWidth);
                        if (const float match = mismatch + distance * 0.7f; match < best)
                        {
                            best = match;
                            isOutside = !isHidden && !record.isHero;
                        }
                    }
                }
            return isOutside;
        }

        bool ReachesSides(const std::uint8_t* entry)
        {
            constexpr int widestSprite = 32;
            return (entry[4] & 1) == 0 && entry[3] > stockWidth - widestSprite;
        }

        void DrawSpriteSides(const Screen& screen, const std::uint8_t* video, int layer)
        {
            constexpr int spriteCount = 64;
            constexpr int spriteSize = 5;
            constexpr int wrapWidth = 512;
            constexpr int leftmostSprite = -128;
            constexpr int bankOffset = 0x25B0;
            constexpr int bankShift = 14;
            const int bank = layer == 0 ? (Read<std::int32_t>(video, bankOffset) & 1) << bankShift : 0;
            for (int i = 0; i < spriteCount; ++i)
            {
                const auto* const entry = video + formats[layer].spriteList + i * spriteSize;
                if (!ReachesSides(entry) && !IsOutside(entry))
                    continue;
                const Sprite sprite = ParseSprite(entry, bank);
                const int left = sprite.x < leftmostSprite ? sprite.x + wrapWidth : sprite.x;
                ForEachSide([&](int first, int end) { DrawSprite(screen, video, layer, sprite, left, first, end); });
            }
        }

        Screen StockPart(const Screen& screen)
        {
            Screen part = screen;
            part.width = stockWidth;
            part.pixels += static_cast<std::ptrdiff_t>(Margin()) * screen.pixelStep;
            return part;
        }

        bool IsWide(const Screen* screen)
        {
            return screen->width == viewWidth && viewWidth > stockWidth && screen->pixelStep == sizeof(std::uint32_t) && screen->pixels;
        }

        void ClearSides(const Screen& screen)
        {
            constexpr std::uint32_t black = 0;
            for (int y = 0; y < stockHeight; ++y)
                ForEachSide([&](int first, int end) { std::fill(PixelAt(screen, first, y), PixelAt(screen, first, y) + (end - first), black); });
        }

        void DrawLayer(SafetyHookInline& hook, const std::uint8_t* video, Screen* screen, int layer)
        {
            if (!IsWide(screen))
                return hook.unsafe_call<void>(video, screen);
            if (layer == 1)
            {
                ClearSides(*screen);
                FollowStage(video);
                ReadSpriteRecords();
            }
            Screen part = StockPart(*screen);
            hook.unsafe_call<void>(video, &part);
            if (stage)
            {
                DrawLevelSides(*screen, video, layer);
                DrawEffectSides(*screen, video, layer);
            }
        }

        void OnDrawFrontLayer(const std::uint8_t* video, Screen* screen)
        {
            DrawLayer(drawFrontLayerHook, video, screen, 0);
        }

        void OnDrawBackLayer(const std::uint8_t* video, Screen* screen)
        {
            DrawLayer(drawBackLayerHook, video, screen, 1);
        }

        void OnDrawSprites(const std::uint8_t* video, Screen* screen, int layer)
        {
            if (!IsWide(screen))
                return drawSpritesHook.unsafe_call<void>(video, screen, layer);
            Screen part = StockPart(*screen);
            drawSpritesHook.unsafe_call<void>(video, &part, layer);
            if (stage)
                DrawSpriteSides(*screen, video, layer);
        }

        void OnFrame(std::uint8_t* machine)
        {
            constexpr int memoryOffset = 0x1C0;
            constexpr int areaOffset = 0x40;
            constexpr int areaSize = 24;
            constexpr int fixedRomArea = 1;
            constexpr int workRamArea = 3;
            const auto* const memory = Read<const std::uint8_t*>(machine, memoryOffset);
            fixedRom = Read<const std::uint8_t*>(memory, areaOffset + fixedRomArea * areaSize);
            workRam = Read<const std::uint8_t*>(memory, areaOffset + workRamArea * areaSize);
            frameHook.unsafe_call<void>(machine);
        }

        int WantedWidth()
        {
            const Settings::Values settings = Settings::Get();
            if (!settings.isArcadeWide)
                return stockWidth;
            constexpr float columnStep = 4.0f;
            const RECT window = GameWindow::TargetRect();
            const float aspect = static_cast<float>(window.right - window.left) / static_cast<float>(window.bottom - window.top);
            constexpr float stockAspect = static_cast<float>(stockWidth) / stockHeight;
            const float pictureAspect = Layout::PictureAspect(aspect, stockAspect, settings);
            return std::max(stockWidth, static_cast<int>(std::ceil(stockHeight * pictureAspect / columnStep) * columnStep));
        }

        void OnScreenSize(SafetyHookContext& context)
        {
            viewWidth = WantedWidth();
            stage.reset();
            context.rcx = viewWidth;
            SPDLOG_INFO("Arcade screen {}x{}.", viewWidth, stockHeight);
        }

        void OnClipSize(SafetyHookContext& context)
        {
            context.r9 = viewWidth;
        }

        void Remove()
        {
            frameHook = {};
            drawBackLayerHook = {};
            drawFrontLayerHook = {};
            drawSpritesHook = {};
            screenSizeHook = {};
            clipSizeHook = {};
            stage.reset();
        }

        void Install(std::uint8_t* game)
        {
            constexpr int screenSizeOffset = 7;
            constexpr int clipSizeOffset = 6;
            constexpr int secondLoadOffset = 7;
            constexpr int bankLoadOffset = 4;
            const auto find = [game](const char* name, const char* code) { return GameCode::FindOnlyMatch(game, name, code); };
            auto* const frame = find("Arcade frame", "40 53 48 83 EC 20 48 8B 81 B8 01 00 00");
            auto* const frontLayer = find("Arcade front layer", "48 89 54 24 10 48 89 4C 24 08 53 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 58 48 8B 39");
            auto* const backLayer = find("Arcade back layer", "48 89 54 24 10 48 89 4C 24 08 53 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 58 48 8B 79 08");
            auto* const sprites = find("Arcade sprites", "48 89 54 24 10 53 55");
            auto* const screenSize = find("Arcade screen size", "8D 4A 20 45 8D 41 09 FF 15 ? ? ? ?");
            auto* const clipSize = find("Arcade clip size", "41 B9 00 01 00 00 C7 44 24 20 E0 00 00 00 45 33 C0");
            const auto* const graphicsLoad = find("Arcade graphics", "48 8D 0D ? ? ? ? 48 8D 05 ? ? ? ? 48 0F 45 C1");
            const auto* const bankSwitch = find("Arcade bank switch", "41 83 E0 1F 48 8D 05 ? ? ? ? 44 89 81 20 02 00 00");
            if (!frame || !frontLayer || !backLayer || !sprites || !screenSize || !clipSize || !graphicsLoad || !bankSwitch)
            {
                SPDLOG_ERROR("Unknown build of Haunted Castle, it keeps its original shape.");
                return;
            }
            graphics = { GameCode::AddressLoadedBy(graphicsLoad + secondLoadOffset), GameCode::AddressLoadedBy(graphicsLoad) };
            bankedRom = GameCode::AddressLoadedBy(bankSwitch + bankLoadOffset);
            const bool areDrawsHooked = InstallHook(frameHook, frame, OnFrame, "arcade frame") &&
                                        InstallHook(drawFrontLayerHook, frontLayer, OnDrawFrontLayer, "arcade front layer") &&
                                        InstallHook(drawBackLayerHook, backLayer, OnDrawBackLayer, "arcade back layer") &&
                                        InstallHook(drawSpritesHook, sprites, OnDrawSprites, "arcade sprites");
            if (!areDrawsHooked)
                return Remove();
            screenSizeHook = safetyhook::create_mid(screenSize + screenSizeOffset, OnScreenSize);
            clipSizeHook = safetyhook::create_mid(clipSize + clipSizeOffset, OnClipSize);
        }
    }
}

namespace RemakeView
{
    namespace
    {
        constexpr float stockWidth = 426.0f;
        constexpr float stockHeight = 240.0f;

        struct Point
        {
            float x;
            float y;
        };

        std::atomic<float> viewWidth = stockWidth;
        std::atomic<bool> isActive = false;
        bool isLayerMirrored = false;
        bool isTileMirrored = false;

        SafetyHookInline drawTilesHook;
        SafetyHookInline cameraRangeHook;
        SafetyHookInline drawCameraHook;
        SafetyHookInline updateSkyHook;
        SafetyHookInline drawMotionsHook;
        const std::uint8_t* engine = nullptr;
        std::uint8_t* const* renderer = nullptr;

        using Rectangle = std::array<float, 4>;
        void (*setClip)(std::uint8_t* renderer, const Rectangle* clip) = nullptr;

        struct SkyLayer
        {
            const void* layer;
            const void* map;

            auto operator<=>(const SkyLayer&) const = default;
        };

        std::set<SkyLayer> skyLayers;
        SafetyHookInline isBoxNearHook;
        std::array<SafetyHookInline, 2> isCircleNearHooks;
        SafetyHookMid tileNumberHook;
        SafetyHookMid tileFlipHook;
        SafetyHookMid areaRightHook;
        SafetyHookMid areaLeftHook;
        SafetyHookMid wakeLeftHook;
        SafetyHookMid wakeRightHook;

        bool IsScreenSize(std::array<float, 2> size)
        {
            return size == std::array<float, 2>{ stockWidth, stockHeight };
        }

        bool IsWanted(const Settings::Values& settings)
        {
            return settings.layout == Settings::LayoutMode::Wide && settings.wideMode != Settings::WideMode::Off;
        }

        float WantedWidth()
        {
            const Settings::Values settings = Settings::Get();
            if (!IsWanted(settings))
                return stockWidth;
            const RECT window = GameWindow::TargetRect();
            const float aspect = static_cast<float>(window.right - window.left) / static_cast<float>(window.bottom - window.top);
            constexpr float narrowestWidth = 320.0f;
            const float pictureAspect = Layout::PictureAspect(aspect, stockWidth / stockHeight, settings);
            return std::max(narrowestWidth, std::ceil(stockHeight * pictureAspect / 2.0f) * 2.0f);
        }

        float HiddenAtEachSide()
        {
            return std::max(0.0f, (stockWidth - viewWidth) / 2.0f);
        }

        float ShownAtEachSide()
        {
            return isActive ? std::max(0.0f, (viewWidth - stockWidth) / 2.0f) : 0.0f;
        }

        void OnDrawTiles(std::uint8_t* layer, int pass)
        {
            constexpr int repeatsOffset = 0x1D8;
            const std::uint8_t repeats = layer[repeatsOffset];
            isLayerMirrored = isActive && repeats == 0 && Settings::Get().isLevelMirrored;
            if (isLayerMirrored)
                layer[repeatsOffset] = 1;
            drawTilesHook.unsafe_call<void>(layer, pass);
            layer[repeatsOffset] = repeats;
            isLayerMirrored = false;
        }

        void OnTileNumber(SafetyHookContext& context)
        {
            const auto columns = static_cast<int>(context.rcx);
            const auto repetition = static_cast<int>(context.r8);
            const auto column = static_cast<int>(context.rdx);
            isTileMirrored = isLayerMirrored && repetition % 2 != 0;
            if (isTileMirrored)
                context.r9 = static_cast<std::uint32_t>(static_cast<int>(context.r9) + columns - 1 - 2 * column);
        }

        void OnTileFlip(SafetyHookContext& context)
        {
            constexpr std::uint32_t horizontalFlip = 1;
            if (isTileMirrored)
                context.r8 ^= horizontalFlip;
        }

        const std::uint8_t* CurrentMap()
        {
            constexpr int mapOffset = 0x318;
            return engine ? *reinterpret_cast<const std::uint8_t* const*>(engine + mapOffset) : nullptr;
        }

        void OnUpdateSky(std::uint8_t* sky)
        {
            constexpr int motionOffset = 0x30;
            constexpr int ownerOffset = 0x8;
            constexpr int layerOffset = 0x28;
            const auto* const motion = *reinterpret_cast<const std::uint8_t**>(sky + motionOffset);
            if (motion)
                skyLayers.insert({ *reinterpret_cast<const std::uint8_t* const*>(motion + ownerOffset) - layerOffset, CurrentMap() });
            updateSkyHook.unsafe_call<void>(sky);
        }

        void DrawAndKeepMotions(std::uint8_t* layer, int pass)
        {
            constexpr int countOffset = 0x88;
            auto& count = *reinterpret_cast<std::uint64_t*>(layer + countOffset);
            const std::uint64_t original = count;
            drawMotionsHook.unsafe_call<void>(layer, pass);
            count = original;
        }

        void DrawMirroredPart(std::uint8_t* layer, int pass, float edge, const Rectangle& clip)
        {
            constexpr int matrixEndOffset = 0x78;
            constexpr int matrixSize = 12;
            constexpr int horizontalOffset = 3;
            float* const matrix = *reinterpret_cast<float**>(*renderer + matrixEndOffset) - matrixSize;
            const std::array<float, 4> row{ matrix[0], matrix[1], matrix[2], matrix[horizontalOffset] };
            for (int i = 0; i < horizontalOffset; ++i)
                matrix[i] = -row[i];
            matrix[horizontalOffset] = 2.0f * edge - row[horizontalOffset];
            setClip(*renderer, &clip);
            DrawAndKeepMotions(layer, pass);
            std::ranges::copy(row, matrix);
        }

        void OnDrawMotions(std::uint8_t* layer, int pass)
        {
            constexpr float skyHalfWidth = 216.0f;
            constexpr int clipOffset = 0xC0;
            const float half = viewWidth / 2.0f;
            if (!isActive || half <= skyHalfWidth || !Settings::Get().isLevelMirrored || !skyLayers.contains({ layer, CurrentMap() }))
                return drawMotionsHook.unsafe_call<void>(layer, pass);
            const Rectangle clip = *reinterpret_cast<const Rectangle*>(*renderer + clipOffset);
            const float left = half - skyHalfWidth;
            const float right = half + skyHalfWidth;
            DrawMirroredPart(layer, pass, -skyHalfWidth, { clip[0], clip[1], left, clip[3] });
            DrawMirroredPart(layer, pass, skyHalfWidth, { right, clip[1], clip[2], clip[3] });
            const Rectangle middle{ left, clip[1], right, clip[3] };
            setClip(*renderer, &middle);
            drawMotionsHook.unsafe_call<void>(layer, pass);
            setClip(*renderer, &clip);
        }

        Point* OnCameraRange(std::uint8_t* world, Point* result, Point target)
        {
            constexpr int widthOffset = 0xA8;
            engine = world;
            Point* const camera = cameraRangeHook.unsafe_call<Point*>(world, result, target);
            const auto mapWidth = static_cast<float>(*reinterpret_cast<const std::int32_t*>(CurrentMap() + widthOffset));
            if (HiddenAtEachSide() > 0.0f && mapWidth > viewWidth)
                result->x = std::clamp(target.x, viewWidth / 2.0f, mapWidth - viewWidth / 2.0f);
            return camera;
        }

        struct Camera
        {
            std::uint8_t node[0x48];
            Point position;
            Point scale;
            float rotation;
            std::array<float, 4> clip;
        };

        bool IsHud(const Camera* camera)
        {
            constexpr int hudCameraOffset = 0xE8;
            return engine && *reinterpret_cast<const Camera* const*>(engine + hudCameraOffset) == camera;
        }

        struct HudPart
        {
            float left;
            float top;
            float right;
            float bottom;
            float shift;
        };

        float HudShiftToSide()
        {
            const float hudWidth = std::min<float>(viewWidth, stockHeight * Settings::Get().hudAspect);
            return std::max(0.0f, std::floor((hudWidth - stockWidth) / 2.0f));
        }

        std::array<HudPart, 9> HudParts(float hidden, float toSide)
        {
            constexpr float edgeGap = 4.0f;
            constexpr float scoreLeft = 36.0f;
            constexpr float timeRight = 389.0f;
            constexpr float stageLeft = 28.0f;
            constexpr float freeAfterScore = 11.0f;
            constexpr float firstRowEnd = 19.0f;
            constexpr float healthRowEnd = 36.0f;
            constexpr float playerHealthRight = 175.0f;
            constexpr float enemyHealthLeft = 250.0f;
            constexpr float lastRowStart = 220.0f;
            constexpr float livesLeft = 149.0f;
            constexpr float weaponLeft = 187.0f;
            constexpr float timeLeft = 300.0f;
            const auto shiftFor = [hidden, toSide](float distanceToEdge) {
                return std::max(0.0f, hidden + edgeGap - distanceToEdge) - toSide;
            };
            const float scoreShift = shiftFor(scoreLeft);
            return { { { 0.0f, 0.0f, livesLeft, firstRowEnd, scoreShift },
                       { livesLeft, 0.0f, weaponLeft, firstRowEnd, std::max(-toSide, scoreShift - freeAfterScore) },
                       { weaponLeft, 0.0f, timeLeft, firstRowEnd, 0.0f },
                       { timeLeft, 0.0f, stockWidth, firstRowEnd, -shiftFor(stockWidth - timeRight) },
                       { 0.0f, firstRowEnd, playerHealthRight, healthRowEnd, -toSide },
                       { playerHealthRight, firstRowEnd, enemyHealthLeft, healthRowEnd, 0.0f },
                       { enemyHealthLeft, firstRowEnd, stockWidth, healthRowEnd, toSide },
                       { 0.0f, healthRowEnd, stockWidth, lastRowStart, 0.0f },
                       { 0.0f, lastRowStart, stockWidth, stockHeight, shiftFor(stageLeft) } } };
        }

        void OnDrawCamera(Camera* camera, int pass)
        {
            const float hidden = isActive ? HiddenAtEachSide() : 0.0f;
            const float toSide = isActive ? HudShiftToSide() : 0.0f;
            if ((hidden == 0.0f && toSide == 0.0f) || !IsHud(camera))
                return drawCameraHook.unsafe_call<void>(camera, pass);
            const Point position = camera->position;
            const auto clip = camera->clip;
            for (const HudPart& part : HudParts(hidden, toSide))
            {
                camera->position.x = position.x - part.shift;
                camera->clip = { part.left, part.top, part.right, part.bottom };
                drawCameraHook.unsafe_call<void>(camera, pass);
            }
            camera->position = position;
            camera->clip = clip;
        }

        void OnAreaRight(SafetyHookContext& context)
        {
            context.xmm2.f32[0] += HiddenAtEachSide();
        }

        void OnAreaLeft(SafetyHookContext& context)
        {
            context.xmm1.f32[0] -= HiddenAtEachSide();
        }

        void OnWakeLeft(SafetyHookContext& context)
        {
            context.xmm2.f32[0] -= ShownAtEachSide();
        }

        void OnWakeRight(SafetyHookContext& context)
        {
            context.xmm3.f32[0] += ShownAtEachSide();
        }

        bool OnIsBoxNear(void* world, const Point* center, Point halfSize)
        {
            halfSize.x += ShownAtEachSide();
            return isBoxNearHook.unsafe_call<bool>(world, center, halfSize);
        }

        template <int index>
        bool OnIsCircleNear(void* world, const Point* center, float radius)
        {
            Point nearest = *center;
            const float shown = ShownAtEachSide();
            if (shown > 0.0f)
            {
                const auto cameraOf = (*static_cast<Point* (***)(void*, int)>(world))[11];
                const float cameraX = cameraOf(world, 0)->x;
                const float distance = nearest.x - cameraX;
                nearest.x = cameraX + (std::abs(distance) <= shown ? 0.0f : distance - std::copysign(shown, distance));
            }
            return isCircleNearHooks[index].unsafe_call<bool>(world, &nearest, radius);
        }

        float Enter()
        {
            viewWidth = WantedWidth();
            isActive = IsWanted(Settings::Get());
            SPDLOG_INFO("Haunted Castle Revisited screen {}x{}.", viewWidth.load(), stockHeight);
            return viewWidth;
        }

        void Leave()
        {
            viewWidth = stockWidth;
            isActive = false;
            engine = nullptr;
            skyLayers.clear();
        }

        bool Install()
        {
            const HMODULE exe = GetModuleHandleW(nullptr);
            const auto find = [exe](const char* name, const char* code) { return GameCode::FindOnlyMatch(exe, name, code); };
            auto* const drawTiles = find("Tile layer",
                                         "48 8B C4 48 89 58 18 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 28 FF FF FF 48 81 EC A0 01 00 00 "
                                         "0F 29 70 B8 0F 29 78 A8 44 0F 29 40 98 44 0F 29 48 88 44 0F 29 90 78 FF FF FF");
            auto* const tileNumber = find("Tile number", "44 89 4C 24 58 48 8B 86 E8 00 00 00");
            auto* const tileFlip = find("Tile flip", "44 89 44 24 40 66 0F 6E C2");
            auto* const cameraRange = find("Camera range", "48 89 5C 24 08 57 48 83 EC 50 F3 0F 10 0D ? ? ? ?");
            auto* const drawCamera = find("Camera drawing", "48 8B C4 48 89 58 18 55 56 57 48 8D 68 C8");
            auto* const updateSky = find("Sky update", "48 89 5C 24 10 55 48 8B EC 48 83 EC 60 0F 29 74 24 50 48 8B 05 ? ? ? ? 48 33 C4 48 89 45 E8");
            auto* const drawMotions = find("Motion drawing", "48 89 5C 24 10 57 48 83 EC 30 48 8B F9 4C 8B 89 88 00 00 00");
            auto* const clip = find("Clip", "4C 8B DC 53 48 81 EC A0 00 00 00");
            const auto* const rendererLoad = find("Renderer", "48 8B D9 8B F2 48 8B 0D ? ? ? ? E8 ? ? ? ? F3 0F 10 5B 54");
            auto* const areaRight = find("Camera area right", "F3 0F 5C 15 ? ? ? ? F3 0F 10 08");
            auto* const areaLeft = find("Camera area left", "F3 0F 5F CF 0F 28 FA");
            auto* const wakeLeft = find("Wake range left", "F3 0F 10 65 A3 0F 28 FC");
            auto* const wakeRight = find("Wake range right", "F3 0F 58 25 ? ? ? ? 48 8B 8E 28 01 00 00");
            auto* const isBoxNear = find("Box range", "40 53 48 83 EC 20 48 8B 01 48 8B DA 33 D2 4C 89 44 24 30 FF 50 58");
            auto* const isCircleNear = find("Circle range", "40 53 48 83 EC 40 48 8B 01 48 8B DA");
            auto* const isShotNear = find("Shot range", "40 53 48 83 EC 30 48 8B 01 48 8B DA");
            if (!drawTiles || !tileNumber || !tileFlip || !cameraRange || !drawCamera || !updateSky || !drawMotions || !clip || !rendererLoad || !areaRight || !areaLeft || !wakeLeft || !wakeRight ||
                !isBoxNear || !isCircleNear || !isShotNear)
                return false;
            constexpr int rendererLoadOffset = 5;
            renderer = reinterpret_cast<std::uint8_t* const*>(GameCode::AddressLoadedBy(rendererLoad + rendererLoadOffset));
            setClip = reinterpret_cast<decltype(setClip)>(clip);
            constexpr int subtractionSize = 8;
            tileNumberHook = safetyhook::create_mid(tileNumber, OnTileNumber);
            tileFlipHook = safetyhook::create_mid(tileFlip, OnTileFlip);
            areaRightHook = safetyhook::create_mid(areaRight + subtractionSize, OnAreaRight);
            areaLeftHook = safetyhook::create_mid(areaLeft, OnAreaLeft);
            wakeLeftHook = safetyhook::create_mid(wakeLeft, OnWakeLeft);
            wakeRightHook = safetyhook::create_mid(wakeRight, OnWakeRight);
            return tileNumberHook && tileFlipHook && areaRightHook && areaLeftHook && wakeLeftHook && wakeRightHook &&
                   InstallHook(cameraRangeHook, cameraRange, OnCameraRange, "camera range") &&
                   InstallHook(drawCameraHook, drawCamera, OnDrawCamera, "camera drawing") &&
                   InstallHook(isBoxNearHook, isBoxNear, OnIsBoxNear, "box range") &&
                   InstallHook(isCircleNearHooks[0], isCircleNear, OnIsCircleNear<0>, "circle range") &&
                   InstallHook(isCircleNearHooks[1], isShotNear, OnIsCircleNear<1>, "shot range") &&
                   InstallHook(updateSkyHook, updateSky, OnUpdateSky, "sky update") &&
                   InstallHook(drawMotionsHook, drawMotions, OnDrawMotions, "motion drawing") &&
                   InstallHook(drawTilesHook, drawTiles, OnDrawTiles, "tile layer");
        }
    }
}

namespace BossSeals
{
    namespace
    {
        SafetyHookMid sealStartHook;
        std::uintptr_t automaticSeal = 0;

        void OnSealStart(SafetyHookContext& context)
        {
            constexpr std::uint32_t bossSeal = 1;
            if (static_cast<std::uint32_t>(context.rbp) == bossSeal && Settings::Get().isBossSealAutomatic)
                context.rip = automaticSeal;
        }

        void Remove()
        {
            sealStartHook = {};
        }

        void Install(std::uint8_t* game)
        {
            constexpr int jumpDistanceOffset = 9;
            auto* const sealStart = GameCode::FindOnlyMatch(
                game, "Magic seal", "44 38 35 ? ? ? ? 0F 85 ? ? ? ? 44 38 35 ? ? ? ? 0F 85 ? ? ? ? 4C 8D 05 ? ? ? ? 48 8D 94 24 80 00 00 00");
            if (!sealStart)
            {
                SPDLOG_ERROR("Unknown build of Dawn of Sorrow, AutoMagicSeal is off.");
                return;
            }
            std::int32_t distance = 0;
            std::memcpy(&distance, sealStart + jumpDistanceOffset, sizeof(distance));
            automaticSeal = reinterpret_cast<std::uintptr_t>(sealStart + jumpDistanceOffset + sizeof(distance) + distance);
            sealStartHook = safetyhook::create_mid(sealStart, OnSealStart);
            if (sealStartHook)
                SPDLOG_INFO("Magic seals are ready.");
            else
                SPDLOG_ERROR("Cannot hook the magic seals, AutoMagicSeal is off.");
        }
    }
}

namespace WideView
{
    namespace
    {
        constexpr float stockWidth = 256.0f;
        constexpr float stockHeight = 192.0f;
        constexpr float renderScale = 2.0f;
        constexpr int tileSize = 16;

        using Register = std::uintptr_t SafetyHookContext::*;

        struct Operand
        {
            Register location = nullptr;
            int stackOffset = 0;

            int Get(const SafetyHookContext& context) const
            {
                return location ? static_cast<int>(context.*location) : *reinterpret_cast<const int*>(context.rsp + stackOffset);
            }

            void Set(SafetyHookContext& context, int value) const
            {
                if (location)
                    context.*location = static_cast<std::uint32_t>(value);
                if (stackOffset)
                    *reinterpret_cast<int*>(context.rsp + stackOffset) = value;
            }
        };

        struct TileRange
        {
            const char* code;
            Register layer;
            Operand first;
            Operand last;
            Operand columns;
            Operand firstRow;
            Operand lastRow;
            Operand rows;
            Operand positionX;
            Operand positionY;
        };

        struct TileColumn
        {
            const char* code;
            int drawOffset;
            Register layer;
            Register column;
            Operand columns;
            Register tiles;
            const char* mirrorCode;
        };

        struct Hud
        {
            const char* code;
            Register object;
            int positionOffset;
        };

        struct HudWidgets
        {
            const char* position;
            const char* leftEdge;
            const char* members;
        };

        struct TouchPoint
        {
            const char* code;
            Register x;
        };

        struct RoomCode
        {
            const char* findRoom;
            const char* resolve;
            const char* currentRoom;
            const char* worldNames;
            const char* world;
            const char* scrollRates;
            const char* smallScrollRates;
            int fileEntrySize;
            int mapPositionShift;
        };

        struct CameraTarget
        {
            const char* code;
            Register position;
        };

        struct GameProfile
        {
            std::wstring_view module;
            int layerSize;
            TileRange tileRange;
            TileRange wrappedTileRange;
            TileColumn tileColumn;
            Hud hud;
            HudWidgets hudWidgets;
            TouchPoint touchPoint;
            CameraTarget cameraTarget;
            const char* screenRange;
            const char* skyLayer;
            const char* stageLayer;
            const char* roomWidth;
            const char* gameMode;
            const char* playState;
            const char* shownPage;
            const char* stageTint;
            const char* stageColor;
            const char* camera;
            const char* curvedLayer;
            const char* curvedLayerPlace;
            const char* firstSceneHalf;
            const char* secondSceneHalf;
            std::vector<const char*> rectangles;
            std::uint8_t playingMode;
            std::uint8_t runningState;
            std::vector<std::uint8_t> roomStates;
            std::uint8_t mapPage;
            std::uint8_t statusPage;
            const char* wantedPage;
            RoomCode rooms;
            std::optional<std::uint8_t> drawnMapPage;
            std::optional<std::int8_t> drawnMapWorld;
            std::optional<std::uint8_t> titleMode;
            const char* emblemSwitch = nullptr;
        };

        using Context = SafetyHookContext;

        const std::array<GameProfile, 3> profiles{ {
            { L"dra01.dll",
              0x78,
              { "3B AC 24 A0 00 00 00 0F 8D ? ? ? ? 0F 1F 84 00 00 00 00 00", &Context::rdi, { &Context::rsi, 0xB8 },
                { &Context::r14 }, { &Context::r15 }, { &Context::rbp }, { nullptr, 0xA0 }, { nullptr, 0x30 },
                { &Context::r12 }, { nullptr, 0xB0 } },
              { "3B B4 24 B0 00 00 00 0F 8D ? ? ? ? 0F 29 74 24 50", &Context::r14, { nullptr, 0xB8 }, { &Context::r12 }, {},
                { &Context::rsi }, { nullptr, 0xB0 }, {}, { nullptr, 0x24 }, { nullptr, 0x20 } },
              { "85 DB 0F 88 ? ? ? ? 41 3B DF 0F 8D", 0x14, &Context::rdi, &Context::rbx, { &Context::r15 }, &Context::rsi, nullptr },
              { "48 0F BF 05 ? ? ? ? 85 C0 74 ? 48 8B C8", &Context::rbx, 0x2C },
              {},
              { "44 0F BF 15 ? ? ? ? 44 0F BF 0D", &Context::rsi },
              { "41 03 ? 04 4C 8B D8 ? 8B ?", &Context::r14 },
              nullptr,
              "44 88 4C 24 20 44 88 44 24 18 89 54 24 10",
              "48 8B 3D ? ? ? ? 4C 8B F1 8B DF 75",
              "66 89 15 ? ? ? ? 41 8B D0 41 B8 C0 00 00 00",
              "0F B6 05 ? ? ? ? 41 FF 94 C6",
              "44 0F B6 1D ? ? ? ? 41 83 FB 06 0F 87",
              "0F B6 0D ? ? ? ? 48 8D 1D ? ? ? ? 0F B6 05",
              "0F BE 0D ? ? ? ? B8 43 08 21 84 44 0F BE 5F 3A",
              nullptr,
              "8B 15 ? ? ? ? 45 33 F6 8B 15",
              "40 53 55 56 57 41 54 41 55 41 56 41 57 48 81 EC 98 00 00 00 48 63 C1",
              "44 8B C7 33 D2 33 C9 E8 ? ? ? ? 48 8D 3D",
              nullptr,
              nullptr,
              { "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 48 89 78 20 41 54 41 56 41 57 48 81 EC A0 00 00 00",
                "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 40 80 3D ? ? ? ? 00" },
              2,
              2,
              {},
              0,
              1,
              nullptr,
              { "48 83 EC 28 48 8D 05 ? ? ? ? 85 C9 7E", "40 53 48 83 EC 20 48 8B C1 48 8B D9 48 C1 E8 30",
                "48 8B 0D ? ? ? ? 8B DF 89 1D", nullptr, nullptr,
                "F2 0F 10 84 88 ? ? ? ? 8B 84 88 ? ? ? ? F2 0F 11 43 D4", nullptr, 0x38, 16 },
              {},
              {},
              {},
              "0F B6 05 ? ? ? ? 85 DB 0F 44 C7 88 05 ? ? ? ? 83 3D" },
            { L"dra02.dll",
              0x68,
              { "3B AC 24 B0 00 00 00 0F 8D ? ? ? ? 90", &Context::rsi, { &Context::rdi, 0xC8 }, { &Context::r14 },
                { &Context::r15 }, { &Context::rbp }, { nullptr, 0xB0 }, { nullptr, 0x40 }, { &Context::r12 }, { nullptr, 0xC0 } },
              { "3B B4 24 D0 00 00 00 0F 8D ? ? ? ? 0F 29 74 24 70", &Context::r15, { nullptr, 0xD8 }, { &Context::r12 }, {},
                { &Context::rsi }, { nullptr, 0xD0 }, {}, { nullptr, 0x44 }, { nullptr, 0x40 } },
              { "85 DB 0F 88 ? ? ? ? 41 3B DF 0F 8D", 0x14, &Context::rsi, &Context::rbx, { &Context::r15 }, &Context::rdi, nullptr },
              { "48 0F BF 05 ? ? ? ? 85 C0 74 ? 48 8B C8", &Context::rcx, 0x30 },
              {},
              { "44 0F BF 0D ? ? ? ? 44 0F BF 05", &Context::r14 },
              { "41 03 ? 04 4C 8B D8 ? 8B ?", &Context::r14 },
              "48 83 EC 38 F7 05 ? ? ? ? 00 20 00 00 44 8B D2",
              nullptr,
              "48 8B 3D ? ? ? ? 4C 8B F1 8B DF 75",
              "66 89 15 ? ? ? ? 41 8B D0 41 B8 C0 00 00 00",
              "44 0F B6 1D ? ? ? ? 43 FF 94 DF",
              "44 0F B6 1D ? ? ? ? 41 83 FB 06 0F 87",
              "0F B6 05 ? ? ? ? 48 8D 0D ? ? ? ? 83 0D ? ? ? ? 04",
              "0F BE 0D ? ? ? ? 44 0F BE 46 38 44 0F AF D9",
              nullptr,
              "8B 05 ? ? ? ? 89 45 30 8B 05",
              nullptr,
              nullptr,
              "45 33 C0 41 89 51 30 48 8D 05",
              "B9 00 20 FF FF 41 89 49 30",
              { "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 60 80 3D ? ? ? ? 00",
                "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 30 44 0F BF 49 04",
                "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 40 8B 44 24 70" },
              2,
              2,
              {},
              0,
              1,
              nullptr,
              { "48 83 EC 28 48 63 C1 48 8D 0D ? ? ? ? 48 63 D2 48 8B 04 C1 49 63 C8 48 8B 04 D0",
                "48 89 5C 24 18 56 48 83 EC 20 48 8B C1 48 8B D9",
                "48 89 35 ? ? ? ? 8B 4F 38 81 E2 FF FF 0F 00 03 C2",
                "48 8D 0D ? ? ? ? 48 63 D2 48 8B 04 C1 49 63 C8 48 8B 04 D0", "0F B6 05 ? ? ? ? 48 8B 04 C1 48 8B 0D",
                "F2 0F 10 84 88 ? ? ? ? 8B 84 88 ? ? ? ? F2 0F 11 43 D4", nullptr, 0x30, 7 } },
            { L"dra03.dll",
              0x68,
              { "41 8B 4F 14 B8 00 00 00 07 81 E9 00 80 00 00", &Context::r15, { nullptr, 0x24 }, { nullptr, 0x20 },
                { nullptr, 0xB8 }, { &Context::r12, 0xC8 }, { &Context::r14, 0x30 }, { nullptr, 0xB0 }, { nullptr, 0x2C },
                { nullptr, 0x28 } },
              {},
              { "85 FF 0F 88 ? ? ? ? 8B F7 3B BC 24 B8 00 00 00", 0x17, &Context::r15, &Context::rdi, { nullptr, 0xB8 },
                nullptr, "F7 C6 FF 3F 00 00 0F 84 ? ? ? ? 40 80 FD 01" },
              {},
              { "66 89 5E 08 03 C2 45 8B E1 C1 F8 0C 66 89 46 0A", "85 C0 7E ? 41 81 FB 00 01 00 00 7D",
                "4F 0F BF 8C 2A ? ? ? ? 43 8B 8C 8D ? ? ? ? 8B C1" },
              { "44 0F BF 0D ? ? ? ? 44 0F BF 05", &Context::r14 },
              { "8B 13 8D 8F 00 00 FA FF 03 4B 04", &Context::rbx },
              nullptr,
              nullptr,
              "48 8D 0D ? ? ? ? 42 8B 8C 99 A0 01 00 00",
              nullptr,
              "89 05 ? ? ? ? F6 C3 02 74 ? 8B 05",
              "8B 05 ? ? ? ? 48 8B 5C 24 20 89 05",
              "48 63 05 ? ? ? ? 83 F8 FF 0F 84",
              nullptr,
              "44 0F B7 05 ? ? ? ? 41 F7 DC C1 F8 10",
              "8B 05 ? ? ? ? 89 41 30 8B 05",
              nullptr,
              nullptr,
              nullptr,
              nullptr,
              { "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 40 0F 29 74 24 30",
                "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 30 44 0F BF 49 04",
                "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 40 8B 44 24 70" },
              8,
              1,
              { 1, 2, 3, 7 },
              5,
              7,
              "89 3D ? ? ? ? 85 DB 75 ? E8",
              { "48 83 EC 28 48 63 C1 48 8D 0D ? ? ? ? 48 63 D2 48 8B 04 C1 49 63 C8 48 8B 04 D0",
                "40 53 48 83 EC 20 4C 8B C9 44 0F B6 D2 49 C1 E9 30", "48 89 3D ? ? ? ? C6 84 24 A6 00 00 00 03",
                "48 8D 0D ? ? ? ? 48 63 D2 48 8B 04 C1 49 63 C8 48 8B 04 D0", "0F B6 05 ? ? ? ? 48 8B 04 C1 48 0F BE 0D",
                nullptr,
                "A0 00 00 00 89 43 E4 0F B6 46 08 88 43 FC C6 43 FD 00 0F B6 46 09 66 89 43 0E 8B 45 08 48 8D 2D ? ? ? ?", 0x30,
                7 },
              8,
              1,
              7 },
        } };

        const GameProfile* profile = nullptr;

        SafetyHookInline createScreenHook;
        SafetyHookInline drawScreenHook;
        SafetyHookInline graphicsCommandHook;
        SafetyHookMid tileRangeHook;
        SafetyHookMid wrappedTileRangeHook;
        std::array<SafetyHookMid, 2> rewindCopyHooks;
        SafetyHookMid screenOrderHook;
        SafetyHookMid hudPositionHook;
        SafetyHookMid roomWidthHook;
        SafetyHookMid tileColumnHook;
        SafetyHookMid tileMirrorHook;
        bool isTileMirrored = false;
        SafetyHookMid skyLayerHook;
        SafetyHookMid touchPointHook;
        SafetyHookMid cameraTargetHook;
        SafetyHookMid screenRangeHook;
        SafetyHookMid padHook;
        std::vector<SafetyHookMid> rectangleHooks;
        std::vector<SafetyHookMid> spriteRangeHooks;

        std::atomic<float> viewWidth = stockWidth;
        float targetViewWidth = stockWidth;
        bool isDrawingMain = false;
        bool isClippedToRoom = false;
        std::array<double, 4> screenEdges{};
        std::uint8_t* drawTile = nullptr;
        std::atomic<int> skyFramesLeft = 0;
        std::atomic<int> waterFramesLeft = 0;
        std::atomic<int> hudFramesLeft = 0;
        std::uint8_t* graphicsDevice = nullptr;
        bool areNeighboursDrawn = false;
        bool isSkyMatrix = false;
        bool isStageMatrix = false;
        bool isBackdropMatrix = false;
        float waterSheetDepth = 0.0f;
        int waterSheetFramesLeft = 0;
        bool isUntextured = false;
        std::array<void*, 4> matrixArguments{};
        bool isTileSkyDrawn = false;
        std::atomic<int> tileSkyFramesLeft = 0;
        std::atomic<float> tileSkyTop = 0.0f;
        const std::uint8_t* gameMode = nullptr;

        const std::uint8_t* playState = nullptr;

        bool IsPlaying()
        {
            if (!gameMode || *gameMode != profile->playingMode)
                return false;
            const auto& states = profile->roomStates;
            return states.empty() || std::ranges::find(states, *playState) != states.end();
        }

        const std::uint8_t* shownPage = nullptr;
        const std::uint8_t* wantedPage = nullptr;
        const std::uint8_t* emblemSwitch = nullptr;
        const std::int8_t* stageTintBlue = nullptr;
        const std::uint16_t* stageColor = nullptr;
        const std::int32_t* screenBrightness = nullptr;
        const std::int16_t* hudMembers = nullptr;
        const std::uint32_t* hudHandles = nullptr;
        SafetyHookMid widgetPositionHook;
        SafetyHookMid widgetLeftEdgeHook;
        SafetyHookMid interfaceSpriteHook;
        const std::uint8_t* stageLayer = nullptr;
        std::atomic<float> roomWidth = stockWidth;
        std::atomic<float> roomHeight = stockHeight;
        bool isDrawingOverlay = false;
        bool isOverlayBackground = false;
        bool isBackgroundHidden = false;
        bool isMapFrameHidden = false;
        bool isMapFrame = false;
        float overlayBackgroundDepth = 0.0f;
        const float* overlayMatrices = nullptr;
        bool isMeasuringMap = false;
        int overlayDisplay = 0;
        SafetyHookMid clearColorHook;
        SafetyHookMid pointerHook;
        std::atomic<int> pointerX = 0;

        struct Point
        {
            float x = 0.0f;
            float y = 0.0f;
        };

        std::atomic<Point> stagePosition;
        std::atomic<Point> characterPosition;
        std::atomic<Point> look;
        std::atomic<Point> lookFromExactCamera;
        std::atomic<Point> stickLook;
        Point matrixOffset;

        bool IsLooking()
        {
            const Point offset = look;
            return offset.x != 0.0f || offset.y != 0.0f;
        }

        float Margin()
        {
            return (viewWidth - stockWidth) / 2.0f;
        }

        using DrawObject = void (*)(void* object);

        SafetyHookInline setPerspectiveHook;
        SafetyHookInline curvedLayerHook;
        SafetyHookMid curvedLayerPlaceHook;
        int curvedLayerPlace = 0;
        std::array<SafetyHookMid, 2> drawObjectHooks;
        const std::int32_t* cameraPosition = nullptr;
        DrawObject objectBeingDrawn = nullptr;
        std::unordered_set<DrawObject> sceneObjects;
        std::array<SafetyHookMid, 2> sceneHalfHooks;

        std::uint32_t SceneHalfPosition(std::int64_t start)
        {
            constexpr std::int64_t unitsPerCameraUnit = 0xA2AAAAA;
            constexpr std::int64_t rounding = 0x80000000;
            return static_cast<std::uint32_t>(start + ((rounding - cameraPosition[0] * unitsPerCameraUnit) >> 32));
        }

        void OnFirstSceneHalf(SafetyHookContext& context)
        {
            constexpr std::int64_t start = 0xE000;
            context.rdx = SceneHalfPosition(start);
        }

        void OnSecondSceneHalf(SafetyHookContext& context)
        {
            constexpr std::int64_t start = 0x24D55;
            context.rcx = SceneHalfPosition(start);
        }

        void OnSetPerspective(float fieldOfView, float aspect, float nearest, float farthest)
        {
            if (objectBeingDrawn)
                sceneObjects.insert(objectBeingDrawn);
            setPerspectiveHook.unsafe_call<void>(fieldOfView, aspect, nearest, farthest);
        }

        class ShiftedPosition
        {
        public:
            ShiftedPosition(const std::int32_t* position, Point offset)
                : position(const_cast<std::int32_t*>(position)), stock{ position[0], position[1] }
            {
                constexpr float fixedPointOne = 4096.0f;
                this->position[0] += static_cast<int>(offset.x * fixedPointOne);
                this->position[1] += static_cast<int>(offset.y * fixedPointOne);
            }

            ~ShiftedPosition()
            {
                std::ranges::copy(stock, position);
            }

            ShiftedPosition(const ShiftedPosition&) = delete;
            ShiftedPosition& operator=(const ShiftedPosition&) = delete;

        private:
            std::int32_t* position;
            std::array<std::int32_t, 2> stock;
        };

        float OffsetInsideRoom(float offset, float camera)
        {
            const float left = -camera + Margin();
            const float right = roomWidth - stockWidth - camera - Margin();
            return left < right ? std::clamp(offset, left, right) : std::round((left + right) / 2.0f);
        }

        void FollowCamera()
        {
            constexpr float fixedPointOne = 4096.0f;
            const Point wanted = stickLook;
            Point offset = wanted;
            Point exactOffset = wanted;
            if (cameraPosition && IsPlaying() && viewWidth > stockWidth && Settings::Get().doesViewStopAtRoomEdges)
            {
                const float exactCamera = cameraPosition[0] / fixedPointOne;
                const float camera = std::trunc(exactCamera);
                offset.x = OffsetInsideRoom(wanted.x, camera);
                const bool isViewHeld = offset.x != wanted.x;
                exactOffset.x = isViewHeld ? offset.x + camera - exactCamera : offset.x;
            }
            look = offset;
            lookFromExactCamera = exactOffset;
        }

        template <Register object>
        void OnDrawObject(SafetyHookContext& context)
        {
            constexpr int callSize = 5;
            if (!objectBeingDrawn)
                FollowCamera();
            const auto drawObject = reinterpret_cast<DrawObject>(context.rax);
            void* const drawn = reinterpret_cast<void*>(context.*object);
            const bool isScene = IsLooking() && IsPlaying() && sceneObjects.contains(drawObject);
            const DrawObject outer = std::exchange(objectBeingDrawn, drawObject);
            {
                std::optional<ShiftedPosition> shifted;
                if (isScene)
                    shifted.emplace(cameraPosition, lookFromExactCamera.load());
                drawObject(drawn);
            }
            objectBeingDrawn = outer;
            context.rip += callSize;
        }

        Point ExactLayerPosition(const std::uint8_t* layer)
        {
            constexpr int positionOffset = 0xC;
            constexpr float fixedPointOne = 4096.0f;
            const auto* const position = reinterpret_cast<const std::int32_t*>(layer + positionOffset);
            return { position[0] / fixedPointOne, position[1] / fixedPointOne };
        }

        Point LayerPosition(const std::uint8_t* layer)
        {
            const Point position = ExactLayerPosition(layer);
            return { std::trunc(position.x), std::trunc(position.y) };
        }

        float RoomLeft()
        {
            return Margin() + stagePosition.load().x - look.load().x;
        }

        float WantedWidth()
        {
            const Settings::Values settings = Settings::Get();
            if (settings.layout != Settings::LayoutMode::Wide || !Settings::isWideSupported)
                return stockWidth;
            const RECT window = GameWindow::TargetRect();
            const float aspect = static_cast<float>(window.right - window.left) / static_cast<float>(window.bottom - window.top);
            const float pictureAspect = Layout::PictureAspect(aspect, stockWidth / stockHeight, settings);
            return std::max(stockWidth, std::ceil(stockHeight * pictureAspect / 2.0f) * 2.0f);
        }

        void OnCreateScreen(std::uint8_t* screen, std::array<float, 2> size)
        {
            constexpr int displayOffset = 0xB0;
            const bool isDualScreenGame = size == std::array<float, 2>{ stockWidth * renderScale, stockHeight * renderScale };
            if (RemakeView::IsScreenSize(size))
                size[0] = RemakeView::Enter();
            else
                RemakeView::Leave();
            if (isDualScreenGame && *reinterpret_cast<int*>(screen + displayOffset) == 0)
            {
                viewWidth = WantedWidth();
                size[0] = viewWidth * renderScale;
                SPDLOG_INFO("Main screen {}x{}.", size[0], size[1]);
            }
            createScreenHook.unsafe_call<void>(screen, size);
        }

        float ScreenBrightness()
        {
            constexpr float brightestScreen = 16.0f;
            return screenBrightness ? std::clamp(*screenBrightness / brightestScreen, -1.0f, 1.0f) : 0.0f;
        }

        void ApplyOverlayOpacity(std::uint8_t* screen, float opacity)
        {
            constexpr int pictureOffset = 0x118;
            constexpr int colorOffset = 0x128;
            constexpr int pictureColorOffset = 0xE0;
            constexpr std::uint32_t alphaMask = 0xFF;
            auto* const picture = *reinterpret_cast<std::uint8_t**>(screen + pictureOffset);
            if (!picture)
                return;
            const std::uint32_t color = *reinterpret_cast<const std::uint32_t*>(screen + colorOffset);
            const auto alpha = static_cast<std::uint32_t>((color & alphaMask) * opacity / 100.0f);
            *reinterpret_cast<std::uint32_t*>(picture + pictureColorOffset) = (color & ~alphaMask) | alpha;
        }

        bool IsMapShown()
        {
            return shownPage && (*shownPage == profile->mapPage || profile->drawnMapPage == *shownPage);
        }

        void FollowShownPage()
        {
            if (!shownPage || (!IsMapShown() && *shownPage != profile->statusPage))
                return;
            const int display = IsMapShown() ? 1 : 2;
            if (Settings::mapDisplay.exchange(display) != display)
                ++Settings::revision;
            const std::int8_t* const world = Neighbours::game.world;
            const bool isDrawn = IsMapShown() ? profile->drawnMapPage == *shownPage : world && profile->drawnMapWorld == *world;
            if (Settings::isMapDrawn.exchange(isDrawn) != isDrawn)
                ++Settings::revision;
        }

        Size WindowSize()
        {
            const RECT window = GameWindow::TargetRect();
            return { window.right - window.left, window.bottom - window.top };
        }

        void OnCameraTarget(SafetyHookContext& context)
        {
            constexpr float fixedPointOne = 4096.0f;
            const auto* const position = reinterpret_cast<const std::int32_t*>(context.*profile->cameraTarget.position);
            characterPosition = Point{ position[0] / fixedPointOne, position[1] / fixedPointOne };
        }

        bool CoversCharacter(int display, const Settings::Values& settings)
        {
            constexpr float halfWidth = 16.0f;
            constexpr float halfHeight = 30.0f;
            constexpr float headToCenter = 22.0f;
            const Size window = WindowSize();
            const Layout::Screens screens = Layout::Compute(window, settings);
            const Layout::Screen panel = screens[display];
            const float scale = screens[0].width / stockWidth;
            const Point character = characterPosition;
            const Point room = stagePosition;
            const Point offset = look;
            const float x = (character.x + room.x - offset.x - stockWidth / 2.0f) * scale;
            const float y = (character.y + room.y - offset.y + headToCenter - stockHeight / 2.0f) * scale;
            const Layout::Box box = Layout::VisibleBox(panel, display, settings);
            return std::abs(x - box.centerX) < box.width / 2.0f + halfWidth * scale &&
                   std::abs(y - box.centerY) < box.height / 2.0f + halfHeight * scale;
        }

        bool IsPageUseful()
        {
            return !shownPage || IsMapShown() || *shownPage == profile->statusPage;
        }

        bool IsEmblemInsteadOfMap(int display)
        {
            return emblemSwitch && *emblemSwitch != 0 && shownPage && *shownPage == profile->statusPage &&
                   display == Settings::mapDisplay;
        }

        float OverlayOpacity(int display, const Settings::Values& settings)
        {
            constexpr float fadeMilliseconds = 250.0f;
            static std::array<float, 3> coverings{};
            static std::array<float, 3> visibilities{};
            static std::array<ULONGLONG, 3> lastTimes{};
            const ULONGLONG now = GetTickCount64();
            const float step = static_cast<float>(now - std::exchange(lastTimes[display], now)) / fadeMilliseconds;
            const auto approach = [&](float& value, bool isRising) {
                value = std::clamp(value + (isRising ? step : -step), 0.0f, 1.0f);
            };
            const bool isEnlarged = display == Settings::mapDisplay && Settings::mapSize != 0;
            approach(coverings[display], !isEnlarged && CoversCharacter(display, settings));
            const bool isDialogOpen = settings.isOverlayHiddenInDialogs && (hudFramesLeft == 0 || !IsPageUseful());
            approach(visibilities[display], !isDialogOpen);
            if ((settings.isOverlayHiddenInDialogs && !IsPageUseful()) || (wantedPage && *wantedPage != *shownPage) ||
                IsEmblemInsteadOfMap(display))
                return 0.0f;
            const float opacity = std::lerp(settings.overlayOpacity, settings.coveringOverlayOpacity, coverings[display]);
            return opacity * visibilities[display] * std::min(1.0f + ScreenBrightness(), 1.0f);
        }

        class MapMeasurement
        {
        public:
            void BeforeDraw(ID3D11Device* device, ID3D11DeviceContext* context, float depth)
            {
                constexpr float deepestMarkerDepth = 0.2f;
                if (!target)
                    context->OMGetRenderTargets(1, &target, nullptr);
                if (depth >= deepestMarkerDepth)
                    areRoomsDrawn = true;
                else if (areRoomsDrawn)
                    Copy(device, context);
            }

            void Finish(ID3D11Device* device, ID3D11DeviceContext* context)
            {
                Copy(device, context);
                if (isCopied && !isCopiedNow)
                    Read(context);
                target.Reset();
                areRoomsDrawn = false;
                isCopiedNow = false;
            }

        private:
            void Copy(ID3D11Device* device, ID3D11DeviceContext* context)
            {
                constexpr ULONGLONG intervalMilliseconds = 100;
                const ULONGLONG now = GetTickCount64();
                if (isCopied || !target || now - lastTime < intervalMilliseconds)
                    return;
                lastTime = now;
                Microsoft::WRL::ComPtr<ID3D11Resource> resource;
                target->GetResource(&resource);
                Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
                D3D11_TEXTURE2D_DESC description;
                if (FAILED(resource.As(&texture)))
                    return;
                texture->GetDesc(&description);
                if (!copy || static_cast<int>(description.Width) != size.width ||
                    static_cast<int>(description.Height) != size.height)
                {
                    const bool isReadable = description.SampleDesc.Count == 1 && IsFourBytes(description.Format);
                    const CD3D11_TEXTURE2D_DESC wanted(description.Format, description.Width, description.Height, 1, 1, 0,
                                                 D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
                    if (!isReadable || FAILED(device->CreateTexture2D(&wanted, nullptr, copy.ReleaseAndGetAddressOf())))
                        return;
                    size = { static_cast<int>(description.Width), static_cast<int>(description.Height) };
                }
                context->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, texture.Get(), 0, nullptr);
                isCopied = true;
                isCopiedNow = true;
            }

            static bool IsFourBytes(DXGI_FORMAT format)
            {
                return format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
                       format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
                       format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
            }

            void Read(ID3D11DeviceContext* context)
            {
                constexpr int alphaShift = 24;
                D3D11_MAPPED_SUBRESOURCE pixels;
                if (FAILED(context->Map(copy.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &pixels)))
                    return;
                const int step = std::max(1, size.height / static_cast<int>(stockHeight));
                int left = size.width;
                int top = size.height;
                int right = 0;
                int bottom = 0;
                for (int y = 0; y < size.height; y += step)
                {
                    const auto* const row = reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(pixels.pData) +
                                                                                   static_cast<std::size_t>(y) * pixels.RowPitch);
                    for (int x = 0; x < size.width; x += step)
                    {
                        if (row[x] >> alphaShift == 0)
                            continue;
                        left = std::min(left, x);
                        top = std::min(top, y);
                        right = std::max(right, x + step);
                        bottom = std::max(bottom, y + step);
                    }
                }
                context->Unmap(copy.Get(), 0);
                isCopied = false;
                const auto width = static_cast<float>(size.width);
                const auto height = static_cast<float>(size.height);
                const Settings::Area area{ left / width, top / height, right / width, bottom / height };
                if (right != 0 && Settings::exploredMap.exchange(area) != area)
                    ++Settings::revision;
            }

            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> copy;
            Size size{};
            bool isCopied = false;
            ULONGLONG lastTime = 0;
            bool isCopiedNow = false;
            bool areRoomsDrawn = false;
        };

        MapMeasurement mapMeasurement;

        ID3D11Device* GraphicsDevice()
        {
            constexpr int deviceOffset = 0x1B0;
            return graphicsDevice ? *reinterpret_cast<ID3D11Device**>(graphicsDevice + deviceOffset) : nullptr;
        }

        ID3D11DeviceContext* GraphicsContext()
        {
            constexpr int contextOffset = 0x1B8;
            return graphicsDevice ? *reinterpret_cast<ID3D11DeviceContext**>(graphicsDevice + contextOffset) : nullptr;
        }

        void OnDrawScreen(std::uint8_t* task)
        {
            constexpr int displayOffset = 0x34;
            constexpr int screenOffset = 0x28;
            const int display = *reinterpret_cast<int*>(task + displayOffset);
            const Settings::Values settings = Settings::Get();
            const bool isOverlay = display != 0 && Layout::HasOverlay(WindowSize(), settings);
            isBackgroundHidden = settings.overlayBackgroundOpacity < 100.0f;
            isMapFrameHidden = !settings.showMapFrame && display == Settings::mapDisplay;
            isDrawingOverlay = isOverlay && (isBackgroundHidden || isMapFrameHidden);
            isMapFrame = false;
            isOverlayBackground = false;
            overlayBackgroundDepth = 0.0f;
            overlayMatrices = nullptr;
            overlayDisplay = display;
            if (display != 0)
                ApplyOverlayOpacity(*reinterpret_cast<std::uint8_t**>(task + screenOffset),
                                    !isOverlay ? 100.0f : IsPlaying() ? OverlayOpacity(display, settings) : 0.0f);
            if (display == 0)
            {
                FollowShownPage();
                hudFramesLeft = std::max(0, hudFramesLeft - 1);
            }
            if (display == 0)
                FollowCamera();
            isDrawingMain = display == 0 && Settings::isWideSupported && settings.layout == Settings::LayoutMode::Wide;
            if (isDrawingMain)
            {
                isClippedToRoom = false;
                isSkyMatrix = false;
                areNeighboursDrawn = false;
                isTileSkyDrawn = false;
                tileSkyFramesLeft = std::max(0, tileSkyFramesLeft - 1);
                skyFramesLeft = std::max(0, skyFramesLeft - 1);
                waterFramesLeft = std::max(0, waterFramesLeft - 1);
                waterSheetFramesLeft = std::max(0, waterSheetFramesLeft - 1);
                screenEdges = { 0.0, 0.0, viewWidth * renderScale, stockHeight * renderScale };
            }
            isMeasuringMap = isDrawingOverlay && settings.isMapAligned && settings.overlayBackgroundOpacity == 0.0f &&
                             display == Settings::mapDisplay && shownPage && IsPageUseful() && IsPlaying() && GraphicsDevice() && GraphicsContext();
            drawScreenHook.unsafe_call<void>(task);
            if (isMeasuringMap)
                mapMeasurement.Finish(GraphicsDevice(), GraphicsContext());
            isMeasuringMap = false;
            isDrawingMain = false;
            isDrawingOverlay = false;
        }

        constexpr int setScissor = 10;

        long long ApplyScissor()
        {
            std::array<double, 4> edges = screenEdges;
            if (isClippedToRoom)
            {
                const double roomLeft = RoomLeft();
                edges[0] = std::max(edges[0], roomLeft * renderScale);
                edges[2] = std::max(edges[0], std::min(edges[2], (roomLeft + roomWidth) * renderScale));
            }
            return graphicsCommandHook.unsafe_call<long long>(setScissor, reinterpret_cast<void**>(edges.data()));
        }

        void ClipToRoom(bool isStage)
        {
            const bool isClipped = isStage && IsPlaying();
            if (isClipped == isClippedToRoom)
                return;
            isClippedToRoom = isClipped;
            ApplyScissor();
        }

        constexpr int setMatrices = 15;
        constexpr int projectionRow = 32;

        using ScreenRows = std::array<float, 8>;

        long long SetMatricesWithRows(void** arguments, const ScreenRows& row)
        {
            auto* const target = static_cast<float*>(arguments[0]) + projectionRow;
            ScreenRows stock;
            std::copy_n(target, stock.size(), stock.begin());
            std::copy(row.begin(), row.end(), target);
            const long long result = graphicsCommandHook.unsafe_call<long long>(setMatrices, arguments);
            std::copy(stock.begin(), stock.end(), target);
            return result;
        }

        bool IsStageProjection(const float* matrices)
        {
            return std::abs(matrices[projectionRow]) > 1.0f;
        }

        bool IsPerspective(const float* matrices)
        {
            constexpr int depthToPerspective = projectionRow + 14;
            return matrices[depthToPerspective] != 0.0f;
        }

        bool IsScreenAligned(const float* matrices)
        {
            constexpr float tolerance = 0.00001f;
            constexpr float screenLeft = -1.0f / 32.0f;
            constexpr float screenTop = -3.0f / 128.0f;
            return matrices[0] == 1.0f && matrices[5] == 1.0f && std::abs(matrices[3] - screenLeft) < tolerance &&
                   std::abs(matrices[7] - screenTop) < tolerance;
        }

        bool IsTileLayer(const float* matrices)
        {
            constexpr float farthestShake = 8.0f / 4096.0f;
            constexpr float screenLeft = -1.0f / 32.0f;
            constexpr float screenTop = -3.0f / 128.0f;
            return matrices[0] == 1.0f && matrices[5] == 1.0f && std::abs(matrices[3] - screenLeft) <= farthestShake &&
                   std::abs(matrices[7] - screenTop) <= farthestShake;
        }

        bool IsScreenEffect(const float* matrices)
        {
            return matrices[11] == 0.0f && IsScreenAligned(matrices);
        }

        struct Mesh
        {
            std::array<std::byte, 0x18> header;
            const float* vertices;
            const float* verticesEnd;
        };

        struct Extent
        {
            float left;
            float top;
            float right;
            float bottom;
        };

        constexpr int floatsPerVertex = 11;

        std::optional<Extent> MeshExtent(const Mesh& mesh, const float* matrices, float pixelsPerUnit, float centerX, float centerY)
        {
            const auto floatCount = mesh.verticesEnd - mesh.vertices;
            if (!mesh.vertices || floatCount <= 0 || floatCount % floatsPerVertex != 0)
                return std::nullopt;
            constexpr float farAway = std::numeric_limits<float>::max();
            Extent extent{ farAway, farAway, -farAway, -farAway };
            for (std::ptrdiff_t i = 0; i < floatCount; i += floatsPerVertex)
            {
                const float x = (mesh.vertices[i] * matrices[0] + matrices[3]) * pixelsPerUnit + centerX;
                const float y = (mesh.vertices[i + 1] * matrices[5] + matrices[7]) * pixelsPerUnit + centerY;
                extent = { std::min(extent.left, x), std::min(extent.top, y), std::max(extent.right, x), std::max(extent.bottom, y) };
            }
            return extent;
        }

        std::optional<Extent> ScreenExtent(const Mesh& mesh, const float* matrices)
        {
            constexpr float pixelsPerUnit = 4096.0f;
            return MeshExtent(mesh, matrices, pixelsPerUnit, stockWidth / 2.0f, stockHeight / 2.0f);
        }

        bool IsPickup(const float* matrices)
        {
            constexpr float pickupDepth = 0.22f;
            constexpr float tolerance = 0.001f;
            return std::abs(matrices[11] - pickupDepth) < tolerance;
        }

        bool IsDamageNumber(const Mesh& mesh)
        {
            constexpr int floatsPerQuad = 6 * floatsPerVertex;
            constexpr int mostDigits = 12;
            constexpr float digitSize = 8.0f;
            constexpr float healthBarBottom = 16.0f;
            const auto floatCount = mesh.verticesEnd - mesh.vertices;
            if (!mesh.vertices || floatCount <= 0 || floatCount % floatsPerQuad != 0 || floatCount > mostDigits * floatsPerQuad)
                return false;
            for (const float* quad = mesh.vertices; quad != mesh.verticesEnd; quad += floatsPerQuad)
            {
                float left = quad[0];
                float right = quad[0];
                float top = quad[1];
                float bottom = quad[1];
                for (const float* vertex = quad; vertex != quad + floatsPerQuad; vertex += floatsPerVertex)
                {
                    left = std::min(left, vertex[0]);
                    right = std::max(right, vertex[0]);
                    top = std::min(top, vertex[1]);
                    bottom = std::max(bottom, vertex[1]);
                }
                if (right - left != digitSize || bottom - top != digitSize || top < healthBarBottom)
                    return false;
            }
            return true;
        }

        bool CoversPage(const Mesh& mesh, const float* matrices)
        {
            const auto extent = MeshExtent(mesh, matrices, 1.0f, 0.0f, 0.0f);
            return extent && extent->left <= 0.0f && extent->top <= 0.0f && extent->right >= stockWidth && extent->bottom >= stockHeight;
        }

        constexpr float fogColumnWidth = stockWidth / 2.0f;

        bool IsFogColumn(const Extent& extent)
        {
            constexpr float tolerance = 0.1f;
            return std::abs(extent.top) < tolerance && std::abs(extent.bottom - stockHeight) < tolerance &&
                   std::abs(extent.right - extent.left - fogColumnWidth) < tolerance;
        }

        bool CoversStockWidth(const Extent& extent)
        {
            constexpr float tolerance = 0.1f;
            return std::abs(extent.left) < tolerance && std::abs(extent.right - stockWidth) < tolerance;
        }

        bool IsSky(const float* matrices)
        {
            constexpr float nearestSkyDepth = 0.4f;
            return skyFramesLeft > 0 && !IsStageProjection(matrices) && matrices[11] > nearestSkyDepth;
        }

        constexpr float clipSize = 2.0f;

        ScreenRows StockRows(const float* matrices)
        {
            ScreenRows rows;
            std::copy_n(matrices + projectionRow, rows.size(), rows.begin());
            return rows;
        }

        ScreenRows WideRows(const float* matrices, Point offset)
        {
            constexpr int columns = 4;
            constexpr int perspectiveRow = projectionRow + 3 * columns;
            ScreenRows rows = StockRows(matrices);
            for (int i = 0; i < columns; ++i)
            {
                const float perspective = matrices[perspectiveRow + i];
                rows[i] = rows[i] * stockWidth / viewWidth - offset.x * clipSize / viewWidth * perspective;
                rows[columns + i] += offset.y * clipSize / stockHeight * perspective;
            }
            return rows;
        }

        std::optional<Neighbours::View> CurrentView()
        {
            auto* const device = GraphicsDevice();
            auto* const context = GraphicsContext();
            if (!device || !context)
                return std::nullopt;
            const float roomLeft = IsPlaying() ? RoomLeft() : 0.0f;
            return Neighbours::View{ device, context, viewWidth, roomLeft, IsPlaying() ? roomLeft + roomWidth : viewWidth.load() };
        }

        long long DrawSky(int command, void** arguments)
        {
            const std::array<double, 4> stockEdges = screenEdges;
            screenEdges = { 0.0, 0.0, viewWidth * renderScale, stockHeight * renderScale };
            ApplyScissor();
            const long long result = graphicsCommandHook.unsafe_call<long long>(command, arguments);
            screenEdges = stockEdges;
            ApplyScissor();
            if (const auto view = CurrentView())
                Neighbours::WidenSky(*view);
            return result;
        }

        constexpr int setTexture = 13;
        constexpr int draw = 17;

        bool ShowsMap(int display)
        {
            return shownPage && display == Settings::mapDisplay;
        }

        long long OnOverlayCommand(int command, void** arguments)
        {
            constexpr float nearestBackgroundDepth = 0.25f;
            constexpr float nearestMapBackgroundDepth = 0.3f;
            constexpr float mapFrameDepth = 0.22f;
            constexpr float tolerance = 0.001f;
            if (command == setMatrices && arguments[0])
            {
                const auto* const matrices = static_cast<const float*>(arguments[0]);
                overlayMatrices = matrices;
                const float depth = matrices[11];
                if (overlayBackgroundDepth == 0.0f)
                    overlayBackgroundDepth = depth;
                const float nearestDepth = ShowsMap(overlayDisplay) ? nearestMapBackgroundDepth : nearestBackgroundDepth;
                isOverlayBackground = !IsStageProjection(matrices) && depth > nearestDepth &&
                                      depth == overlayBackgroundDepth;
                isMapFrame = !IsStageProjection(matrices) && std::abs(depth - mapFrameDepth) < tolerance;
            }
            if (command == draw && isMeasuringMap && overlayMatrices)
                mapMeasurement.BeforeDraw(GraphicsDevice(), GraphicsContext(), overlayMatrices[11]);
            constexpr float deepestTableDepth = 0.05f;
            const bool isDrawnMapTable = command == draw && overlayMatrices && ShowsMap(overlayDisplay) && IsPageUseful() &&
                                         overlayMatrices[11] < deepestTableDepth &&
                                         CoversPage(*static_cast<const Mesh*>(arguments[0]), overlayMatrices);
            if (command == draw && ((isBackgroundHidden && (isOverlayBackground || isDrawnMapTable)) || (isMapFrameHidden && isMapFrame)))
                return 0;
            return graphicsCommandHook.unsafe_call<long long>(command, arguments);
        }

        void OnClearColor(SafetyHookContext& context)
        {
            constexpr int alphaOffset = 0x28;
            graphicsDevice = reinterpret_cast<std::uint8_t*>(context.rcx);
            constexpr float solid = 255.0f;
            if (isDrawingOverlay)
                *reinterpret_cast<int*>(context.rsp + alphaOffset) =
                    static_cast<int>(Settings::Get().overlayBackgroundOpacity / 100.0f * solid);
        }

        Neighbours::Shade NeighbourShade(float opacity)
        {
            constexpr float brightestTint = 31.0f;
            constexpr int colorBits = 5;
            constexpr int colorMask = 0x1F;
            const auto channel = [&](int index) {
                const float level = stageTintBlue ? stageTintBlue[index]
                                    : stageColor  ? *stageColor >> (index + 2) * colorBits & colorMask
                                                  : brightestTint;
                return opacity * std::clamp(level / brightestTint, 0.0f, 1.0f);
            };
            return { { channel(-2), channel(-1), channel(0) }, opacity * ScreenBrightness() };
        }

        void DrawNeighbours()
        {
            areNeighboursDrawn = true;
            const Settings::Values settings = Settings::Get();
            const auto view = CurrentView();
            if (settings.showNeighbours && view && IsPlaying())
                Neighbours::DrawRooms(*view, look.load().y - stagePosition.load().y, NeighbourShade(settings.neighbourBrightness / 100.0f));
        }

        void DrawTileSky()
        {
            constexpr int positionOffset = 0x10;
            constexpr float fixedPointOne = 4096.0f;
            isTileSkyDrawn = true;
            const int slot = Neighbours::tileSkySlot;
            const auto view = CurrentView();
            if (tileSkyFramesLeft == 0 || slot < 0 || !view || !IsPlaying())
                return;
            Neighbours::DrawSkies(*view, look.load().y - tileSkyTop, NeighbourShade(1.0f));
        }

        long long DrawAcrossView(int command, void** arguments, const Extent& extent)
        {
            constexpr int columns = 4;
            const auto* const matrices = static_cast<const float*>(matrixArguments[0]);
            const bool coversStockHeight = extent.top <= 0.0f && extent.bottom >= stockHeight;
            const ScreenRows shown = WideRows(matrices, matrixOffset);
            ScreenRows stretched = StockRows(matrices);
            if (!coversStockHeight)
                std::copy(shown.begin() + columns, shown.end(), stretched.begin() + columns);
            SetMatricesWithRows(matrixArguments.data(), stretched);
            const long long result = graphicsCommandHook.unsafe_call<long long>(command, arguments);
            SetMatricesWithRows(matrixArguments.data(), shown);
            return result;
        }

        bool IsDistantScenery(const float* matrices)
        {
            constexpr float farthestTileDepth = -7.0f;
            return matrices[11] < farthestTileDepth;
        }

        int HudShift(float aspect)
        {
            return static_cast<int>((std::min<float>(viewWidth, stockHeight * aspect) - stockWidth) / 2.0f);
        }

        constexpr float widescreen = 16.0f / 9.0f;

        int HudShift()
        {
            return HudShift(std::min(Settings::Get().hudAspect, widescreen));
        }

        int HudShiftBeyondWidescreen()
        {
            return std::max(0, HudShift(Settings::Get().hudAspect) - HudShift(widescreen));
        }

        bool IsInFrontOfWorld(const float* matrices)
        {
            constexpr float nearestWorldDepth = -2.0f;
            return matrices[11] > nearestWorldDepth && !IsScreenAligned(matrices);
        }

        bool IsBackdrop(const float* matrices)
        {
            constexpr float nearestBackdropDepth = -60.0f;
            return IsStageProjection(matrices) && !IsPerspective(matrices) && matrices[11] < nearestBackdropDepth;
        }

        enum class SheetKind
        {
            None,
            Stretched,
            Repeated,
            ScreenBackdrop,
            FogColumn
        };

        long long DrawCopies(int command, void** arguments, float distance, bool areMirrored)
        {
            constexpr int columns = 4;
            const long long result = graphicsCommandHook.unsafe_call<long long>(command, arguments);
            const int copies = static_cast<int>(std::ceil((Margin() + std::abs(matrixOffset.x)) / distance));
            const ScreenRows middle = WideRows(static_cast<const float*>(matrixArguments[0]), matrixOffset);
            for (int copy = -copies; copy <= copies; ++copy)
            {
                if (copy == 0)
                    continue;
                ScreenRows rows = middle;
                if (areMirrored && copy % 2 != 0)
                    std::transform(rows.begin(), rows.begin() + columns, rows.begin(), std::negate<>());
                rows[3] += copy * clipSize * distance / viewWidth;
                SetMatricesWithRows(matrixArguments.data(), rows);
                graphicsCommandHook.unsafe_call<long long>(command, arguments);
            }
            SetMatricesWithRows(matrixArguments.data(), middle);
            return result;
        }

        long long DrawRepeated(int command, void** arguments)
        {
            return DrawCopies(command, arguments, stockWidth, false);
        }

        long long DrawInRoom(int command, void** arguments)
        {
            const auto* const matrices = static_cast<const float*>(matrixArguments[0]);
            SetMatricesWithRows(matrixArguments.data(), WideRows(matrices, look.load()));
            const long long result = graphicsCommandHook.unsafe_call<long long>(command, arguments);
            SetMatricesWithRows(matrixArguments.data(), WideRows(matrices, matrixOffset));
            return result;
        }

        bool IsTitleScreen()
        {
            return gameMode && profile->titleMode == *gameMode;
        }

        long long DrawMirroredAtEdge(int command, void** arguments, bool isRight)
        {
            constexpr int columns = 4;
            const ScreenRows shown = WideRows(static_cast<const float*>(matrixArguments[0]), matrixOffset);
            ScreenRows rows = shown;
            std::transform(rows.begin(), rows.begin() + columns, rows.begin(), std::negate<>());
            rows[3] += (isRight ? clipSize : -clipSize) * stockWidth / viewWidth;
            SetMatricesWithRows(matrixArguments.data(), rows);
            const long long result = graphicsCommandHook.unsafe_call<long long>(command, arguments);
            SetMatricesWithRows(matrixArguments.data(), shown);
            return result;
        }

        long long DrawTitlePiece(int command, void** arguments, float depth, const Extent& extent)
        {
            constexpr float skyDepth = -5.6667f;
            constexpr float skyWidth = 512.0f;
            constexpr float cloudBankDepth = -5.6172f;
            constexpr float forestDepth = -5.4546f;
            constexpr float mirroredTreesWidth = 32.0f;
            const auto isAt = [&](float pieceDepth) { return std::abs(depth - pieceDepth) < 0.01f; };
            if (isAt(skyDepth))
                return DrawCopies(command, arguments, skyWidth, false);
            if (isAt(forestDepth) && extent.left <= 0.0f)
                DrawMirroredAtEdge(command, arguments, false);
            if (isAt(cloudBankDepth) && extent.right >= stockWidth)
                DrawMirroredAtEdge(command, arguments, true);
            if (isAt(forestDepth) && extent.right >= stockWidth)
            {
                const std::array<double, 4> stockEdges = screenEdges;
                screenEdges[2] = std::min<double>(screenEdges[2], (Margin() + stockWidth + mirroredTreesWidth) * renderScale);
                ApplyScissor();
                DrawMirroredAtEdge(command, arguments, true);
                screenEdges = stockEdges;
                ApplyScissor();
            }
            return graphicsCommandHook.unsafe_call<long long>(command, arguments);
        }

        long long DrawScreenBackdrop(int command, void** arguments, const Extent& extent, SheetKind kind)
        {
            constexpr float fogWidth = 3.0f * fogColumnWidth;
            const bool startsAboveScreen = extent.top <= 0.0f;
            const Point worldOffset = std::exchange(matrixOffset, Point{ 0.0f, startsAboveScreen ? 0.0f : matrixOffset.y });
            const auto* const matrices = static_cast<const float*>(matrixArguments[0]);
            SetMatricesWithRows(matrixArguments.data(), WideRows(matrices, matrixOffset));
            const long long result = kind == SheetKind::FogColumn ? DrawCopies(command, arguments, fogWidth, false)
                                                                  : DrawCopies(command, arguments, stockWidth, true);
            matrixOffset = worldOffset;
            SetMatricesWithRows(matrixArguments.data(), WideRows(matrices, matrixOffset));
            return result;
        }

        bool IsPartnerIcon(const float* matrices, const std::optional<Extent>& extent)
        {
            constexpr float frameDepth = -1.05f;
            constexpr float faceDepth = -1.1f;
            constexpr float tolerance = 0.01f;
            constexpr float iconBottom = 32.0f;
            return extent && extent->bottom < iconBottom && !IsPerspective(matrices) &&
                   matrices[11] < frameDepth + tolerance && matrices[11] > faceDepth - tolerance;
        }

        long long DrawPartnerIcon(int command, void** arguments)
        {
            const auto* const matrices = static_cast<const float*>(matrixArguments[0]);
            ClipToRoom(false);
            SetMatricesWithRows(matrixArguments.data(), WideRows(matrices, { static_cast<float>(HudShiftBeyondWidescreen()), 0.0f }));
            const long long result = graphicsCommandHook.unsafe_call<long long>(command, arguments);
            SetMatricesWithRows(matrixArguments.data(), WideRows(matrices, matrixOffset));
            ClipToRoom(true);
            return result;
        }

        SheetKind FindSheetKind(const float* matrices, const std::optional<Extent>& extent)
        {
            constexpr float stripScale = 32.0f;
            constexpr int framesShown = 3;
            const bool isInWorld = !IsPerspective(matrices) && !IsDistantScenery(matrices) && !IsInFrontOfWorld(matrices);
            if (extent && isInWorld && !isUntextured && !IsScreenAligned(matrices) && IsFogColumn(*extent))
                return SheetKind::FogColumn;
            if (!extent || !CoversStockWidth(*extent))
                return SheetKind::None;
            if (isUntextured)
            {
                if (!IsScreenAligned(matrices))
                {
                    waterSheetDepth = matrices[11];
                    waterSheetFramesLeft = framesShown;
                }
                return SheetKind::Stretched;
            }
            if (matrices[0] == stripScale && IsDistantScenery(matrices))
                return SheetKind::Stretched;
            const bool isWaterSurface = waterSheetFramesLeft > 0 && matrices[11] == waterSheetDepth;
            if (isWaterSurface)
                return SheetKind::Repeated;
            return isInWorld && !IsTileLayer(matrices) ? SheetKind::ScreenBackdrop : SheetKind::None;
        }

        long long OnGraphicsCommand(int command, void** arguments)
        {
            if (isDrawingOverlay)
                return OnOverlayCommand(command, arguments);
            if (!isDrawingMain)
                return graphicsCommandHook.unsafe_call<long long>(command, arguments);
            if (command == setMatrices && arguments[0])
            {
                const auto* const matrices = static_cast<const float*>(arguments[0]);
                isSkyMatrix = IsSky(matrices);
                isStageMatrix = IsStageProjection(matrices);
                isBackdropMatrix = IsBackdrop(matrices);
                std::copy_n(arguments, matrixArguments.size(), matrixArguments.begin());
                const bool isInRoom = isStageMatrix && (waterFramesLeft > 0 || !IsScreenEffect(matrices));
                ClipToRoom(isSkyMatrix || isBackdropMatrix || isInRoom);
                const bool isTileLayer = IsTileLayer(matrices) && !isBackdropMatrix;
                const bool isFlatWorld = !IsPerspective(matrices) && !IsInFrontOfWorld(matrices) &&
                                         (isTileLayer || !IsDistantScenery(matrices));
                matrixOffset = isInRoom && isFlatWorld ? look.load() : Point{};
                return SetMatricesWithRows(arguments, WideRows(matrices, matrixOffset));
            }
            if (command == draw && !areNeighboursDrawn)
                DrawNeighbours();
            if (command == draw && isStageMatrix && !isTileSkyDrawn)
                DrawTileSky();
            if (command == draw && isSkyMatrix)
                return DrawSky(command, arguments);
            if (command == setTexture)
                isUntextured = arguments[0] == nullptr;
            if (command == draw && !isStageMatrix && matrixArguments[0] && IsLooking() && IsPlaying() &&
                (IsPickup(static_cast<const float*>(matrixArguments[0])) || IsDamageNumber(*static_cast<const Mesh*>(arguments[0]))))
                return DrawInRoom(command, arguments);
            if (command == draw && isBackdropMatrix)
                return DrawRepeated(command, arguments);
            if (command == draw && isStageMatrix)
            {
                const auto* const matrices = static_cast<const float*>(matrixArguments[0]);
                const auto extent = ScreenExtent(*static_cast<const Mesh*>(arguments[0]), matrices);
                if (extent && IsTitleScreen())
                    return DrawTitlePiece(command, arguments, matrices[11], *extent);
                if (IsPlaying() && HudShiftBeyondWidescreen() > 0 && IsPartnerIcon(matrices, extent))
                    return DrawPartnerIcon(command, arguments);
                const SheetKind kind = FindSheetKind(matrices, extent);
                if (kind == SheetKind::Stretched)
                    return DrawAcrossView(command, arguments, *extent);
                if (kind == SheetKind::Repeated)
                    return DrawRepeated(command, arguments);
                if (kind == SheetKind::ScreenBackdrop || kind == SheetKind::FogColumn)
                    return DrawScreenBackdrop(command, arguments, *extent, kind);
            }
            if (command == setScissor)
            {
                std::copy_n(reinterpret_cast<const double*>(arguments), screenEdges.size(), screenEdges.begin());
                auto& edges = screenEdges;
                const double margin = (viewWidth - stockWidth) / 2.0 * renderScale;
                const double fullWidth = stockWidth * renderScale;
                edges[0] = edges[0] <= 64.0 ? 0.0 : edges[0] + margin;
                edges[2] = edges[2] >= fullWidth - 64.0 ? viewWidth * renderScale : edges[2] + margin;
                return ApplyScissor();
            }
            return graphicsCommandHook.unsafe_call<long long>(command, arguments);
        }

        void OnRewindCopy(SafetyHookContext& context)
        {
            constexpr int pitchOffset = 0x40;
            constexpr std::size_t bytesPerPixel = 4;
            constexpr std::size_t storedPitch = static_cast<std::size_t>(stockWidth * renderScale) * bytesPerPixel;
            const std::size_t pitch = *reinterpret_cast<std::uint32_t*>(context.rdi + pitchOffset);
            if (viewWidth <= stockWidth)
                return;
            const auto margin = static_cast<std::size_t>((viewWidth - stockWidth) / 2.0f * renderScale) * bytesPerPixel;
            auto* target = reinterpret_cast<std::uint8_t*>(context.rcx);
            const auto* source = reinterpret_cast<const std::uint8_t*>(context.rdx) + margin;
            for (int row = 0; row < static_cast<int>(stockHeight * renderScale); ++row, target += storedPitch, source += pitch)
                std::memcpy(target, source, storedPitch);
            context.r8 = 0;
        }

        int ExtraTiles()
        {
            if (viewWidth <= stockWidth)
                return 0;
            return static_cast<int>(std::ceil(Margin() / tileSize)) + 1;
        }

        int SlotOf(std::uintptr_t layer)
        {
            return static_cast<int>((reinterpret_cast<const std::uint8_t*>(layer) - stageLayer) / profile->layerSize);
        }

        Point ScrollRate(const std::uint8_t* layer)
        {
            constexpr int scrollRateOffset = 0x18;
            constexpr float fixedPointOne = 4096.0f;
            const auto* const rate = reinterpret_cast<const std::int32_t*>(layer + scrollRateOffset);
            return { rate[0] / fixedPointOne, rate[1] / fixedPointOne };
        }

        float LayerOffset(float layerPosition, float exactOffset, float rate)
        {
            constexpr float tolerance = 1.0f / 64.0f;
            const float moved = layerPosition - exactOffset * rate;
            return std::trunc(layerPosition) - std::trunc(moved + std::copysign(tolerance, moved));
        }

        void ShiftRange(SafetyHookContext& context, const Operand& first, const Operand& last, const Operand& position,
                        float offset, float ownOffset)
        {
            if (offset == 0.0f)
                return;
            first.Set(context, first.Get(context) + static_cast<int>(std::floor(ownOffset / tileSize)));
            last.Set(context, last.Get(context) + static_cast<int>(std::ceil(ownOffset / tileSize)));
            position.Set(context, position.Get(context) + static_cast<int>(offset - ownOffset));
        }

        void OnPlaceCurvedLayer(SafetyHookContext& context)
        {
            context.rcx = static_cast<std::uint32_t>(curvedLayerPlace);
        }

        void OnDrawCurvedLayer(int slot)
        {
            constexpr int positionOffset = 0xC;
            constexpr int columnsDrawn = 23;
            constexpr float pieceWidth = static_cast<float>(columnsDrawn * tileSize);
            constexpr float unitsPerPixel = 4096.0f / 28.0f;
            FollowCamera();
            const std::uint8_t* const layer = stageLayer + static_cast<std::ptrdiff_t>(slot) * profile->layerSize;
            const Point offset = IsPlaying() ? lookFromExactCamera.load() : Point{};
            const Point rate = ScrollRate(layer);
            const int pieces = static_cast<int>(std::ceil(Margin() / stockWidth));
            for (int piece = -pieces; piece <= pieces; ++piece)
            {
                const float distance = static_cast<float>(piece) * pieceWidth;
                const ShiftedPosition shifted(reinterpret_cast<const std::int32_t*>(layer + positionOffset),
                                              { -offset.x * rate.x - distance, -offset.y * rate.y });
                curvedLayerPlace = static_cast<int>(std::lround(distance * unitsPerPixel));
                curvedLayerHook.unsafe_call<void>(slot);
            }
            curvedLayerPlace = 0;
        }

        void WidenRange(SafetyHookContext& context, const TileRange& range)
        {
            FollowCamera();
            const int extra = ExtraTiles();
            range.first.Set(context, range.first.Get(context) - extra);
            range.last.Set(context, range.last.Get(context) + extra);
            const Point offset = look;
            const Point exactOffset = lookFromExactCamera;
            const auto* const layer = reinterpret_cast<const std::uint8_t*>(context.*range.layer);
            const Point position = ExactLayerPosition(layer);
            const Point rate = ScrollRate(layer);
            ShiftRange(context, range.first, range.last, range.positionX, offset.x, LayerOffset(position.x, exactOffset.x, rate.x));
            ShiftRange(context, range.firstRow, range.lastRow, range.positionY, offset.y, LayerOffset(position.y, exactOffset.y, rate.y));
        }

        void OnTileRange(SafetyHookContext& context)
        {
            constexpr int framesShown = 3;
            const TileRange& range = profile->tileRange;
            const std::uintptr_t layer = context.*range.layer;
            if (SlotOf(layer) == Neighbours::tileSkySlot)
            {
                tileSkyFramesLeft = framesShown;
                const auto* const sky = reinterpret_cast<const std::uint8_t*>(layer);
                tileSkyTop = LayerPosition(sky).y + look.load().y * (1.0f - ScrollRate(sky).y);
            }
            if (reinterpret_cast<const std::uint8_t*>(layer) == stageLayer)
            {
                stagePosition = LayerPosition(stageLayer);
                roomWidth = static_cast<float>(range.columns.Get(context) * tileSize);
                roomHeight = static_cast<float>(range.rows.Get(context) * tileSize);
                Neighbours::Update(viewWidth, Settings::Get().showNeighbours);
            }
            WidenRange(context, range);
        }

        bool FillsStockView(const std::uint8_t* layer, int columns)
        {
            return static_cast<float>(columns * tileSize) >= stockWidth + ScrollRate(layer).x * (roomWidth - stockWidth);
        }

        struct ExtendedColumn
        {
            int source;
            bool isMirrored;
        };

        int DrawnColumns(const std::uint8_t* layer, int slot, int columns)
        {
            if (slot < 0 || slot >= static_cast<int>(Neighbours::drawnColumns.size()))
                return columns;
            const int drawn = std::min<int>(Neighbours::drawnColumns[slot], columns);
            return drawn > 0 && FillsStockView(layer, drawn) ? drawn : columns;
        }

        std::optional<ExtendedColumn> ExtendColumn(std::uintptr_t layer, int column, int storedColumns)
        {
            if (viewWidth <= stockWidth || storedColumns <= 0)
                return std::nullopt;
            const int columns = DrawnColumns(reinterpret_cast<const std::uint8_t*>(layer), SlotOf(layer), storedColumns);
            if (column >= 0 && column < columns)
                return std::nullopt;
            if (!FillsStockView(reinterpret_cast<const std::uint8_t*>(layer), columns))
                return std::nullopt;
            const bool isRight = column >= columns;
            const int usable = SlotOf(layer) == Neighbours::tileSkySlot ? Neighbours::skyTiles[isRight].load() : columns;
            if (usable == 0)
                return std::nullopt;
            const int distance = isRight ? column - columns : -1 - column;
            const int inside = Neighbours::Mirrored(distance, usable);
            return ExtendedColumn{ isRight ? columns - 1 - inside : inside, distance / usable % 2 == 0 };
        }

        constexpr int mirroredTile = 0x4000;

        void OnTileColumn(SafetyHookContext& context)
        {
            const TileColumn& code = profile->tileColumn;
            const int column = static_cast<int>(context.*code.column);
            const auto extended = ExtendColumn(context.*code.layer, column, code.columns.Get(context));
            if (!extended)
                return;
            const int tile = reinterpret_cast<const std::uint16_t*>(context.*code.tiles)[extended->source - column];
            if ((tile & Neighbours::tileIndexMask) == 0)
                return;
            context.rax = static_cast<std::uint32_t>(extended->isMirrored ? tile ^ mirroredTile : tile);
            context.rip = reinterpret_cast<std::uintptr_t>(drawTile);
        }

        void OnTileColumnNumber(SafetyHookContext& context)
        {
            const TileColumn& code = profile->tileColumn;
            const auto extended =
                ExtendColumn(context.*code.layer, static_cast<int>(context.*code.column), code.columns.Get(context));
            isTileMirrored = extended && extended->isMirrored;
            if (!extended)
                return;
            context.rsi = static_cast<std::uint32_t>(extended->source);
            context.rip = reinterpret_cast<std::uintptr_t>(drawTile);
        }

        void OnTileMirror(SafetyHookContext& context)
        {
            if (isTileMirrored && (context.rsi & Neighbours::tileIndexMask) != 0)
            {
                context.rsi ^= mirroredTile;
                context.r14 ^= mirroredTile;
            }
            isTileMirrored = false;
        }

        void OnWrappedTileRange(SafetyHookContext& context)
        {
            WidenRange(context, profile->wrappedTileRange);
        }

        void OnScreenOrder(SafetyHookContext& context)
        {
            context.rax = context.rbp & 0xFFFFFFFF;
        }

        class PadButton
        {
        public:
            bool IsTaken(bool isDown, bool canTake, const auto& press)
            {
                const bool isPressed = isDown && !wasDown;
                wasDown = isDown;
                if (isPressed)
                {
                    isTaken = canTake;
                    if (isTaken)
                        press();
                }
                return isTaken && isDown;
            }

        private:
            bool wasDown = false;
            bool isTaken = false;
        };

        bool IsButtonDown(const std::uint8_t* padSystem, std::uint32_t button)
        {
            constexpr int padsOffset = 0x18;
            constexpr int padCountOffset = 0x20;
            constexpr int buttonsOffset = 8;
            const auto* const* const pads = *reinterpret_cast<const std::uint8_t* const* const*>(padSystem + padsOffset);
            const auto count = *reinterpret_cast<const std::uint32_t*>(padSystem + padCountOffset);
            for (std::uint32_t i = 0; pads && i < count; ++i)
                if (pads[i] && *reinterpret_cast<const std::uint32_t*>(pads[i] + buttonsOffset) & button)
                    return true;
            return false;
        }

        Point StickPosition(std::uint64_t keys)
        {
            constexpr float farthest = 127.0f;
            constexpr float deadZone = 0.15f;
            const auto axis = [&](int shift) {
                const float value = std::clamp(static_cast<std::int8_t>(keys >> shift) / farthest, -1.0f, 1.0f);
                return std::abs(value) < deadZone ? 0.0f : (value - std::copysign(deadZone, value)) / (1.0f - deadZone);
            };
            return { axis(16), axis(24) };
        }

        float LimitToRoom(float offset, float camera, float roomSize, float screenSize)
        {
            return std::clamp(offset, std::min(0.0f, -camera), std::max(0.0f, roomSize - screenSize - camera));
        }

        void MoveLook(Point stick, const Settings::Values& settings)
        {
            using Clock = std::chrono::steady_clock;
            constexpr float slowestFrame = 0.05f;
            constexpr float settlingSeconds = 0.12f;
            static Clock::time_point lastTime;
            static Point exact;
            const Clock::time_point now = Clock::now();
            const float seconds = std::min(std::chrono::duration<float>(now - std::exchange(lastTime, now)).count(), slowestFrame);
            const float step = 1.0f - std::exp(-seconds / settlingSeconds);
            const Point room = stagePosition;
            const auto move = [&](float& value, float direction, float layerPosition, float roomSize, float screenSize) {
                const float wanted = direction * settings.lookDistance / 100.0f * screenSize;
                const float target = LimitToRoom(wanted, -layerPosition, roomSize, screenSize);
                value = LimitToRoom(std::lerp(value, target, step), -layerPosition, roomSize, screenSize);
            };
            if (!IsPlaying())
                exact = {};
            move(exact.x, stick.x, room.x, roomWidth, stockWidth);
            move(exact.y, stick.y, room.y, roomHeight, stockHeight);
            stickLook = Point{ std::round(exact.x), std::round(exact.y) };
        }

        bool IsTouchCursorUsed(bool isTouching, bool isStickMoved)
        {
            constexpr ULONGLONG idleMilliseconds = 1500;
            static ULONGLONG lastUse = 0;
            const ULONGLONG now = GetTickCount64();
            const bool isActive = lastUse != 0 && now - lastUse < idleMilliseconds;
            if (isTouching || (isActive && isStickMoved))
                lastUse = now;
            return isTouching || isActive;
        }

        void OnPad(SafetyHookContext& context)
        {
            constexpr std::uint64_t select = 0x200;
            constexpr std::uint64_t pointing = 0x1000;
            constexpr std::uint64_t touch = 0x4000;
            constexpr std::uint64_t cursorSpeed = 0x8000;
            constexpr std::uint64_t stickKeys = 0xFFFF0000;
            constexpr std::uint32_t leftStickClick = 0x40000;
            constexpr std::uint32_t rightStickClick = 0x80000;
            static PadButton selectButton;
            static PadButton stickButton;
            if (context.r9 != 0)
                return;
            const Settings::Values settings = Settings::Get();
            const Size window = WindowSize();
            const bool isInControl = IsPlaying() && hudFramesLeft > 0 && Layout::HasOverlay(window, settings);

            if (selectButton.IsTaken(context.rdi & select, isInControl && settings.isSelectTakenOver,
                                     [&] { Layout::ChooseNextOverlay(window, settings); }))
                context.rdi &= ~select;

            const auto* const padSystem = reinterpret_cast<const std::uint8_t*>(context.rbx);
            if (stickButton.IsTaken(IsButtonDown(padSystem, rightStickClick), isInControl && settings.doesStickClickResizeMap,
                                    [&] { Layout::ChooseNextMapSize(window, settings); }) &&
                !IsButtonDown(padSystem, leftStickClick))
                context.rdi &= ~cursorSpeed;

            const bool isPointing = context.rdi & pointing;
            const Point stick = isPointing ? Point{} : StickPosition(context.rdi);
            const bool isCursorUsed = IsTouchCursorUsed(isPointing || context.rdi & touch, stick.x != 0.0f || stick.y != 0.0f);
            const bool canLook = isInControl && settings.doesStickLook && Layout::IsWidePicture(window, settings) && !isCursorUsed;
            MoveLook(canLook ? stick : Point{}, settings);
            if (canLook)
                context.rdi &= ~stickKeys;
        }

        void OnRectangle(SafetyHookContext& context)
        {
            using Corner = std::array<std::int16_t, 4>;
            static thread_local std::array<Corner, 2> wideCorners;
            const std::array<std::uintptr_t*, 2> corners{ &context.rcx, &context.rdx };
            if (viewWidth <= stockWidth && !IsLooking())
                return;
            for (std::size_t i = 0; i < corners.size(); ++i)
                std::memcpy(wideCorners[i].data(), reinterpret_cast<const void*>(*corners[i]), sizeof(Corner));
            auto& leftCorner = wideCorners[0][0] < wideCorners[1][0] ? wideCorners[0] : wideCorners[1];
            auto& rightCorner = wideCorners[0][0] < wideCorners[1][0] ? wideCorners[1] : wideCorners[0];
            const bool isFullScreen = leftCorner[0] <= 0 && rightCorner[0] >= static_cast<int>(stockWidth);
            if (!isFullScreen)
                return;
            std::int16_t& top = leftCorner[1] < rightCorner[1] ? leftCorner[1] : rightCorner[1];
            std::int16_t& bottom = leftCorner[1] < rightCorner[1] ? rightCorner[1] : leftCorner[1];
            constexpr int framesShown = 3;
            if (top > 0 || bottom < static_cast<int>(stockHeight) - 1)
                waterFramesLeft = framesShown;
            const Point offset = look;
            if (top <= 0)
                top -= static_cast<std::int16_t>(std::abs(offset.y));
            if (bottom >= static_cast<int>(stockHeight) - 1)
                bottom += static_cast<std::int16_t>(std::abs(offset.y));
            const auto extra = static_cast<std::int16_t>(viewWidth - stockWidth + std::abs(offset.x));
            leftCorner[0] -= extra;
            rightCorner[0] += extra;
            for (std::size_t i = 0; i < corners.size(); ++i)
                *corners[i] = reinterpret_cast<std::uintptr_t>(wideCorners[i].data());
        }

        constexpr int lastTouchX = static_cast<int>(stockWidth) - 1;

        void OnPointer(SafetyHookContext& context)
        {
            const int x = static_cast<std::int16_t>(context.r12);
            pointerX = x;
            const int margin = static_cast<int>((viewWidth - stockWidth) / 2.0f);
            if (margin > 0 && IsPlaying() && x >= -margin && x <= lastTouchX + margin)
                context.r12 = static_cast<std::uint32_t>(std::clamp(x, 0, lastTouchX));
        }

        void OnTouchPoint(SafetyHookContext& context)
        {
            if (viewWidth <= stockWidth || !IsPlaying() || (playState && *playState != profile->runningState))
                return;
            const Register x = profile->touchPoint.x;
            int touched = static_cast<std::int16_t>(context.*x);
            if (touched == std::clamp(pointerX.load(), 0, lastTouchX))
                touched = pointerX;
            context.*x = static_cast<std::uint16_t>(touched + static_cast<int>(look.load().x));
        }

        void OnSkyLayer(SafetyHookContext&)
        {
            constexpr int framesShown = 3;
            skyFramesLeft = framesShown;
        }

        void OnRoomWidth(SafetyHookContext& context)
        {
            roomWidth = static_cast<std::int16_t>(context.rdx) + stockWidth;
        }

        constexpr int hudFramesShown = 4;

        void OnHudPosition(SafetyHookContext& context)
        {
            auto* const position = reinterpret_cast<int*>(context.*profile->hud.object + profile->hud.positionOffset);
            const bool isAboveScreen = position[1] < 0;
            if (!isAboveScreen)
                hudFramesLeft = hudFramesShown;
            position[0] -= HudShift();
        }

        void OnInterfaceSprite(SafetyHookContext& context)
        {
            constexpr int hudRight = 200;
            constexpr int hudBottom = 32;
            const bool isOnMainScreen = static_cast<std::uint32_t>(context.r14) == 0;
            const int left = static_cast<int>(context.r15);
            const int top = static_cast<int>(context.r13);
            if (isOnMainScreen && IsPlaying() && hudFramesLeft > 0 && left < hudRight && top < hudBottom)
                context.r15 = static_cast<std::uint32_t>(left - HudShiftBeyondWidescreen());
        }

        bool IsHudWidget(std::uint32_t handle)
        {
            for (const std::int16_t* member = hudMembers; *member >= 0; ++member)
                if (hudHandles[*member] == handle)
                    return true;
            return false;
        }

        void OnWidgetPosition(SafetyHookContext& context)
        {
            constexpr int firstHandleOffset = 0x580;
            const std::uint32_t firstHandle = *reinterpret_cast<const std::uint32_t*>(context.rdi + firstHandleOffset);
            if (!IsPlaying() || !IsHudWidget(firstHandle + static_cast<std::uint32_t>(context.r14)))
                return;
            hudFramesLeft = hudFramesShown;
            context.rbx = static_cast<std::uint32_t>(static_cast<int>(context.rbx) - HudShift());
        }

        void OnWidgetLeftEdge(SafetyHookContext& context)
        {
            const int right = static_cast<int>(context.rax);
            if (IsPlaying() && right <= 0 && right > -HudShift())
                context.rax = 1;
        }

        template <int stockRange, bool isVertical>
        void OnSpriteRange(SafetyHookContext& context)
        {
            const Point offset = look;
            const float margin = isVertical ? std::abs(offset.y) : Margin() + std::abs(offset.x);
            if (margin <= 0.0f)
                return;
            const float position = static_cast<float>(static_cast<int>(context.rax));
            if (position >= -margin && position <= stockRange + margin)
                context.rax = static_cast<std::uint32_t>(std::clamp(static_cast<int>(position), 0, stockRange));
        }

        void OnScreenRange(SafetyHookContext& context)
        {
            const int left = static_cast<int>(context.rdx);
            const int right = static_cast<int>(context.r9);
            if (left > 0 || right < static_cast<int>(stockWidth))
                return;
            constexpr int bottomOffset = 0x28;
            const Point offset = look;
            const int margin = static_cast<int>(Margin() + std::abs(offset.x));
            const int verticalMargin = static_cast<int>(std::abs(offset.y));
            context.rdx = static_cast<std::uint32_t>(left - margin);
            context.r9 = static_cast<std::uint32_t>(right + margin);
            context.r8 = static_cast<std::uint32_t>(static_cast<int>(context.r8) - verticalMargin);
            *reinterpret_cast<int*>(context.rsp + bottomOffset) += verticalMargin;
        }

        template <int border, bool isVertical>
        void HookSpriteRange(std::uint8_t* game)
        {
            constexpr int stockRange = static_cast<int>(isVertical ? stockHeight : stockWidth) + 2 * border;
            constexpr std::array<std::uint8_t, 8> rangeTest{ 0x83, 0xC0, border, 0x3D, stockRange & 0xFF, stockRange >> 8, 0, 0 };
            constexpr int compareOffset = 3;
            const auto code = GameCode::Section(".text", game);
            auto* const end = game + (code.data() + code.size() - game);
            for (auto* at = game + (code.data() - game); (at = std::search(at, end, rangeTest.begin(), rangeTest.end())) != end; ++at)
                spriteRangeHooks.push_back(safetyhook::create_mid(at + compareOffset, OnSpriteRange<stockRange, isVertical>));
        }

        void HookSpriteRanges(std::uint8_t* game)
        {
            spriteRangeHooks.clear();
            HookSpriteRange<16, false>(game);
            HookSpriteRange<16, true>(game);
            HookSpriteRange<32, false>(game);
            HookSpriteRange<32, true>(game);
            HookSpriteRange<64, false>(game);
            HookSpriteRange<64, true>(game);
        }

        void RemoveGameHooks()
        {
            Settings::isWideSupported = false;
            tileRangeHook = {};
            wrappedTileRangeHook = {};
            hudPositionHook = {};
            widgetPositionHook = {};
            widgetLeftEdgeHook = {};
            interfaceSpriteHook = {};
            spriteRangeHooks.clear();
            shownPage = nullptr;
            wantedPage = nullptr;
            emblemSwitch = nullptr;
            stageTintBlue = nullptr;
            stageColor = nullptr;
            screenBrightness = nullptr;
            gameMode = nullptr;
            playState = nullptr;
            stageLayer = nullptr;
            Neighbours::game = {};
            Neighbours::rooms.clear();
            Neighbours::fileNumbers.clear();
            Neighbours::Clear();
            roomWidthHook = {};
            cameraTargetHook = {};
            screenRangeHook = {};
            padHook = {};
            tileColumnHook = {};
            tileMirrorHook = {};
            skyLayerHook = {};
            touchPointHook = {};
            drawObjectHooks = {};
            setPerspectiveHook = {};
            curvedLayerHook = {};
            curvedLayerPlaceHook = {};
            sceneHalfHooks = {};
            sceneObjects.clear();
            cameraPosition = nullptr;
            rectangleHooks.clear();
            roomWidth = stockWidth;
            roomHeight = stockHeight;
            look = Point{};
            lookFromExactCamera = Point{};
            stickLook = Point{};
            profile = nullptr;
        }

        bool Hook(SafetyHookMid& hook, std::uint8_t* game, const char* name, const char* code, safetyhook::MidHookFn destination)
        {
            if (!code)
                return true;
            auto* const target = GameCode::FindOnlyMatch(game, name, code);
            if (target)
                hook = safetyhook::create_mid(target, destination);
            return static_cast<bool>(hook);
        }

        template <typename Value>
        bool Locate(const Value*& variable, std::uint8_t* game, const char* name, const char* code)
        {
            variable = code ? reinterpret_cast<const Value*>(GameCode::FindVariable(game, name, code)) : nullptr;
            return !code || variable != nullptr;
        }

        bool LocateVariables(std::uint8_t* game)
        {
            const bool isComplete = Locate(stageLayer, game, "Stage layer", profile->stageLayer) &&
                                    Locate(gameMode, game, "Game mode", profile->gameMode) &&
                                    Locate(playState, game, "Play state", profile->playState) &&
                                    Locate(shownPage, game, "Shown page", profile->shownPage) &&
                                    Locate(wantedPage, game, "Wanted page", profile->wantedPage) &&
                                    Locate(stageTintBlue, game, "Stage tint", profile->stageTint) &&
                                    Locate(stageColor, game, "Stage colour", profile->stageColor) &&
                                    Locate(cameraPosition, game, "Camera", profile->camera) &&
                                    Locate(screenBrightness, game, "Screen brightness",
                                           "66 0F 6E 05 ? ? ? ? 0F 5B C0 F3 0F 59 C1 F3 0F 11 80 98 01 00 00");
            return isComplete;
        }

        bool LocateHudWidgets(std::uint8_t* game)
        {
            constexpr int membersOffset = 5;
            constexpr int handlesOffset = 13;
            if (!profile->hudWidgets.members)
                return true;
            const auto* const code = GameCode::FindOnlyMatch(game, "HUD widgets", profile->hudWidgets.members);
            if (!code)
                return false;
            hudMembers = reinterpret_cast<const std::int16_t*>(game + Neighbours::Read<std::int32_t>(code, membersOffset));
            hudHandles = reinterpret_cast<const std::uint32_t*>(game + Neighbours::Read<std::int32_t>(code, handlesOffset));
            return true;
        }

        template <Register object>
        bool HookDrawObject(SafetyHookMid& hook, std::uint8_t* game, const char* name, const char* code)
        {
            constexpr int callOffset = 9;
            if (auto* const target = GameCode::FindOnlyMatch(game, name, code))
                hook = safetyhook::create_mid(target + callOffset, OnDrawObject<object>);
            return static_cast<bool>(hook);
        }

        bool HookCurvedLayer(std::uint8_t* game)
        {
            constexpr int callOffset = 7;
            if (!profile->curvedLayer)
                return true;
            auto* const place = GameCode::FindOnlyMatch(game, "Curved layer place", profile->curvedLayerPlace);
            auto* const draw = GameCode::FindOnlyMatch(game, "Curved layer", profile->curvedLayer);
            if (place)
                curvedLayerPlaceHook = safetyhook::create_mid(place + callOffset, OnPlaceCurvedLayer);
            return curvedLayerPlaceHook && InstallHook(curvedLayerHook, draw, OnDrawCurvedLayer, "curved layer");
        }

        bool HookSceneHalf(SafetyHookMid& hook, std::uint8_t* game, const char* name, const char* code, int offset,
                           safetyhook::MidHookFn destination)
        {
            if (!code)
                return true;
            if (auto* const target = GameCode::FindOnlyMatch(game, name, code))
                hook = safetyhook::create_mid(target + offset, destination);
            return static_cast<bool>(hook);
        }

        bool HookScenes(std::uint8_t* game)
        {
            auto* const setPerspective = GameCode::FindOnlyMatch(
                game, "Perspective", "48 83 EC 58 F3 0F 59 05 ? ? ? ? 0F 29 74 24 40 0F 28 F3 0F 29 7C 24 30 0F 28 F9 F3 0F 59 05");
            return HookSceneHalf(sceneHalfHooks[0], game, "First scene half", profile->firstSceneHalf, 3, OnFirstSceneHalf) &&
                   HookSceneHalf(sceneHalfHooks[1], game, "Second scene half", profile->secondSceneHalf, 5, OnSecondSceneHalf) &&
                   HookCurvedLayer(game) && HookDrawObject<&Context::rbx>(drawObjectHooks[0], game, "Object drawing",
                                                 "48 89 1F 48 83 C7 08 EB ? 48 8B CB FF D0") &&
                   HookDrawObject<&Context::r10>(drawObjectHooks[1], game, "Sorted object drawing",
                                                 "41 8B 4A 04 E8 ? ? ? ? 49 8B CA FF D0") &&
                   InstallHook(setPerspectiveHook, setPerspective, OnSetPerspective, "perspective");
        }

        bool HookDrawing(std::uint8_t* game)
        {
            const TileColumn& column = profile->tileColumn;
            auto* const columnCode = GameCode::FindOnlyMatch(game, "Tile column", column.code);
            drawTile = columnCode + column.drawOffset;
            for (const char* const code : profile->rectangles)
                if (!Hook(rectangleHooks.emplace_back(), game, "Rectangle", code, OnRectangle))
                    return false;
            HookSpriteRanges(game);
            auto* const executable = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
            Hook(padHook, executable, "Pad", "41 8B 4E 0C 48 8B B4 24 B8 00 00 00 C6 05 ? ? ? ? 01", OnPad);
            return columnCode && LocateHudWidgets(game) &&
                   Hook(widgetPositionHook, game, "Widget position", profile->hudWidgets.position, OnWidgetPosition) &&
                   Hook(widgetLeftEdgeHook, game, "Widget left edge", profile->hudWidgets.leftEdge, OnWidgetLeftEdge) &&
                   Hook(interfaceSpriteHook, game, "Interface sprite",
                        "41 81 FD C0 00 00 00 72 07 41 81 ED 00 01 00 00 BB 08 00 00 00", OnInterfaceSprite) &&
                   Hook(tileColumnHook, game, "Tile column", column.code, column.tiles ? OnTileColumn : OnTileColumnNumber) &&
                   Hook(tileMirrorHook, game, "Tile mirror", column.mirrorCode, OnTileMirror) &&
                   Hook(tileRangeHook, game, "Tile range", profile->tileRange.code, OnTileRange) &&
                   Hook(wrappedTileRangeHook, game, "Wrapped tile range", profile->wrappedTileRange.code, OnWrappedTileRange) &&
                   Hook(hudPositionHook, game, "HUD position", profile->hud.code, OnHudPosition) &&
                   Hook(roomWidthHook, game, "Room width", profile->roomWidth, OnRoomWidth) &&
                   Hook(cameraTargetHook, game, "Camera target", profile->cameraTarget.code, OnCameraTarget) &&
                   Hook(screenRangeHook, game, "Screen range", profile->screenRange, OnScreenRange) &&
                   Hook(touchPointHook, game, "Touch point", profile->touchPoint.code, OnTouchPoint) &&
                   Hook(skyLayerHook, game, "Sky layer", profile->skyLayer, OnSkyLayer);
        }

        template <typename Function>
        bool LocateFunction(Function& function, std::uint8_t* game, const char* name, const char* code)
        {
            function = reinterpret_cast<Function>(GameCode::FindOnlyMatch(game, name, code));
            return function != nullptr;
        }

        const std::uint8_t* FindAfter(const std::uint8_t* start, std::initializer_list<std::uint8_t> bytes)
        {
            constexpr int longestDistance = 0x80;
            const auto* const end = start + longestDistance;
            const auto* const found = std::search(start, end, bytes.begin(), bytes.end());
            return found == end ? nullptr : found;
        }

        bool LocateFiles(std::uint8_t* game, Neighbours::FileTable& table)
        {
            const auto* const loader = GameCode::FindOnlyMatch(
                game, "File loader", "48 8B 35 ? ? ? ? 48 8B DA 48 8B D1 48 8B F9 48 8B CE E8");
            if (!loader)
                return false;
            const auto* const count = FindAfter(loader, { 0x48, 0x3D });
            const auto* const names = FindAfter(loader, { 0x48, 0x8D, 0x0D });
            const auto* const dataCall = FindAfter(loader, { 0x4C, 0x89, 0x74, 0x24, 0x48, 0xE8 });
            if (!count || !names || !dataCall)
                return false;
            constexpr int countOffset = 2;
            constexpr int callOffset = 6;
            table.files = reinterpret_cast<const std::uint8_t* const*>(GameCode::AddressLoadedBy(loader));
            table.entries = GameCode::AddressLoadedBy(names);
            table.count = Neighbours::Read<std::int32_t>(count, countOffset);
            table.entrySize = profile->rooms.fileEntrySize;
            const auto distance = Neighbours::Read<std::int32_t>(dataCall, callOffset);
            table.dataOf = reinterpret_cast<Neighbours::FileData>(
                const_cast<std::uint8_t*>(dataCall + callOffset + sizeof(distance) + distance));
            return LocateFunction(table.findGraphics, game, "Find graphics",
                                  "48 83 EC 28 4C 8B C1 48 8D 54 24 38 48 8B 0D ? ? ? ? 48 81 C1 D0 0B 00 00 E8");
        }

        bool LocateScrollRates(std::uint8_t* game, Neighbours::GameData& data)
        {
            constexpr int tableOffset = 5;
            const RoomCode& code = profile->rooms;
            if (code.smallScrollRates)
                return Locate(data.smallScrollRates, game, "Scroll rates", code.smallScrollRates);
            const auto* const rates = GameCode::FindOnlyMatch(game, "Scroll rates", code.scrollRates);
            if (rates)
                data.scrollRates =
                    reinterpret_cast<const Neighbours::ScrollRate*>(game + Neighbours::Read<std::uint32_t>(rates, tableOffset));
            return rates != nullptr;
        }

        bool LocateRooms(std::uint8_t* game, Neighbours::GameData& data)
        {
            const RoomCode& code = profile->rooms;
            const void* const* names = nullptr;
            const bool isComplete =
                (code.worldNames ? LocateFunction(data.findWorldRoom, game, "Find room", code.findRoom)
                                 : LocateFunction(data.findRoom, game, "Find room", code.findRoom)) &&
                LocateFunction(data.resolve, game, "Resolve handle", code.resolve) &&
                Locate(data.currentRoom, game, "Current room", code.currentRoom) &&
                Locate(names, game, "Room names", code.worldNames) && Locate(data.world, game, "World", code.world) &&
                LocateScrollRates(game, data) && LocateFiles(game, data.fileTable);
            data.worldNames = reinterpret_cast<Neighbours::WorldNames>(names);
            data.mapPositionShift = code.mapPositionShift;
            return isComplete;
        }

        void PrepareNeighbours(std::uint8_t* game)
        {
            Neighbours::GameData data;
            if (LocateRooms(game, data))
                Neighbours::game = data;
            else
                SPDLOG_ERROR("Neighbour rooms are off for this build of the game.");
        }

        void InstallGameHooks(std::uint8_t* game)
        {
            if (!LocateVariables(game) || !HookDrawing(game) || !HookScenes(game))
            {
                SPDLOG_ERROR("Unknown build of this game, Wide is off and Auto is used.");
                RemoveGameHooks();
                return;
            }
            if (!Locate(emblemSwitch, game, "Map emblem", profile->emblemSwitch))
                SPDLOG_ERROR("The cross shown without a map stays visible.");
            PrepareNeighbours(game);
            Settings::isWideSupported = true;
            ++Settings::revision;
            SPDLOG_INFO("Wide is ready, {} sprite tests.", spriteRangeHooks.size());
        }

        struct LoadedModuleName
        {
            USHORT length;
            USHORT capacity;
            const wchar_t* text;
        };

        struct ModuleNotification
        {
            ULONG flags;
            const LoadedModuleName* path;
            const LoadedModuleName* name;
            void* base;
            ULONG size;
        };

        void CALLBACK OnModuleNotification(ULONG reason, const ModuleNotification* module, void*)
        {
            constexpr ULONG loaded = 1;
            const std::wstring_view name(module->name->text, module->name->length / sizeof(wchar_t));
            if (name == L"ac_dracula.dll")
            {
                ArcadeView::Remove();
                if (reason == loaded && Settings::Get().isArcadeWide)
                    ArcadeView::Install(static_cast<std::uint8_t*>(module->base));
                return;
            }
            const auto found = std::ranges::find(profiles, name, &GameProfile::module);
            if (found == profiles.end())
                return;
            RemoveGameHooks();
            BossSeals::Remove();
            if (reason != loaded)
                return;
            if (name == L"dra01.dll")
                BossSeals::Install(static_cast<std::uint8_t*>(module->base));
            profile = &*found;
            InstallGameHooks(static_cast<std::uint8_t*>(module->base));
        }

        void WatchGameModules()
        {
            using Register = LONG(NTAPI*)(ULONG, decltype(&OnModuleNotification), void*, void**);
            const auto registerNotification =
                reinterpret_cast<Register>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification"));
            void* cookie = nullptr;
            if (registerNotification)
                registerNotification(0, OnModuleNotification, nullptr, &cookie);
        }

        bool Install()
        {
            const HMODULE exe = GetModuleHandleW(nullptr);
            auto* const createScreen = GameCode::FindOnlyMatch(
                exe, "Screen creation", "48 89 5C 24 20 55 56 57 41 56 41 57 48 83 EC 40");
            auto* const drawScreen = GameCode::FindOnlyMatch(
                exe, "Screen drawing", "40 53 48 83 EC 30 0F B6 51 30 48 8B D9 84 D2");
            auto* const graphicsCommand = GameCode::FindOnlyMatch(
                exe, "Graphics commands",
                "48 89 5C 24 08 48 89 74 24 18 48 89 7C 24 20 55 41 54 41 55 41 56 41 57 48 8D 6C 24 C9 48 81 EC D0 00 00 00");
            auto* const rewindCopy = GameCode::FindOnlyMatch(
                exe, "Rewind copy", "E8 ? ? ? ? 48 8B CF E8 ? ? ? ? 48 8B 7C 24 48");
            auto* const rewindStart = GameCode::FindOnlyMatch(
                exe, "Rewind start", "E8 ? ? ? ? 48 8B CF E8 ? ? ? ? 48 8B 8C EB B0 04 00 00");
            auto* const pointer = GameCode::FindOnlyMatch(
                exe, "Pointer", "66 41 3B FC 7F ? B9 00 01 00 00 66 44 3B E1");
            auto* const clearColor = GameCode::FindOnlyMatch(
                exe, "Clear colour", "8B 41 68 89 44 24 20 44 8B 49 64 44 8B 41 60");
            auto* const screenOrder = GameCode::FindOnlyMatch(
                exe, "Screen order", "4C 8B B4 C3 B0 04 00 00 4C 8B BB F0 00 00 00");
            if (!createScreen || !drawScreen || !graphicsCommand || !rewindCopy || !rewindStart || !screenOrder ||
                !clearColor || !pointer)
                return false;
            rewindCopyHooks = { safetyhook::create_mid(rewindCopy, OnRewindCopy),
                                safetyhook::create_mid(rewindStart, OnRewindCopy) };
            pointerHook = safetyhook::create_mid(pointer, OnPointer);
            clearColorHook = safetyhook::create_mid(clearColor, OnClearColor);
            screenOrderHook = safetyhook::create_mid(screenOrder, OnScreenOrder);
            const bool isInstalled = rewindCopyHooks[0] && rewindCopyHooks[1] && screenOrderHook && clearColorHook && pointerHook &&
                                     InstallHook(createScreenHook, createScreen, OnCreateScreen, "screen creation") &&
                                     InstallHook(drawScreenHook, drawScreen, OnDrawScreen, "screen drawing") &&
                                     InstallHook(graphicsCommandHook, graphicsCommand, OnGraphicsCommand, "graphics commands");
            if (isInstalled)
                WatchGameModules();
            return isInstalled;
        }
    }
}

namespace Scripts
{
    namespace
    {
        constexpr int queryBase = 0x41415200;

        enum Query
        {
            Revision,
            LayoutEnabled,
            FirstScreenValue,
            IsArcadeWide = 11,
            PictureAspect,
            QueryCount
        };

        constexpr int valuesPerScreen = 3;
        constexpr int screenCount = 3;
        static_assert(FirstScreenValue + screenCount * valuesPerScreen == IsArcadeWide);
        constexpr float fixedPointScale = 100.0f;

        constexpr int dualScreenGameCount = 3;

        constexpr std::string_view layoutScript = R"(
::aar_original_set2emu <- ::set2emu_screen_parameter;
::aar_watcher <- null;

function aar_query(_query, _bounds = null)
{
  local size = _bounds ? (_bounds.width.tointeger() * 65536 + _bounds.height.tointeger()) : 0;
  return ::g_emu_task.getRamValue(0x41415200 + _query, size);
}

function aar_watch()
{
  local revision = ::aar_query(0);
  while (true) {
    for (local i = 0; i < 3; i++) wait(0);
    if (::g_emu_task && ::g_systemdata && ::g_emu_task.initialized && revision != ::aar_query(0)) {
      revision = ::aar_query(0);
      ::g_systemdata.get_value(SystemDataValueIndex.SETTING_SCREEN).update_system(true);
    }
  }
}

function aar_mirror(_setting_screen)
{
  local prof = ::get_current_title_prof();
  if (!("screen_setting_type_ds" in prof) || !prof["screen_setting_type_ds"]) return 0;
  if (_setting_screen.get_size_auto() != ScreenSizeAutoIndex.MANUAL) return 0;
  local x = _setting_screen.get_pos_x(0);
  return x == -320 ? 1 : (x == 320 ? -1 : 0);
}

::aar_view <- "";

function aar_recreate(_emu_task, _bounds)
{
  local view = _bounds.width + "x" + _bounds.height + ":" + ::aar_query(1) + ":" + ::g_emu_task.getEmuModuleNum();
  if (view == ::aar_view) return;
  ::aar_view = view;
  _emu_task.forceRecreateView();
}

function aar_fill_height(_emu_task)
{
  local bounds = System.getScreenBounds();
  local aspect = ::aar_query(12, bounds) / 10000.0;
  local scale = min(bounds.height * 1.0, bounds.width / aspect) / _emu_task.getHeight();
  _emu_task.setScaleX(scale, 0);
  _emu_task.setScaleY(scale, 0);
  _emu_task.setPosX(0, 0);
  _emu_task.setPosY(0, 0);
}

function aar_apply_layout(_systemdata, _emu_task)
{
  if (!::aar_watcher) ::aar_watcher = fork(::aar_watch);
  if (!::aar_query(1)) return;
  local module = ::g_emu_task.getEmuModuleNum();
  if (module >= 3) {
    local is_wide = module == 3 ? ::aar_query(11) : ::aar_query(1) == 3;
    if (is_wide) ::aar_fill_height(_emu_task);
    return;
  }
  local mirror = ::aar_mirror(_systemdata.get_value(SystemDataValueIndex.SETTING_SCREEN));
  if (mirror == 0) return;
  if (::aar_query(1) == 3) mirror = 1;
  local bounds = System.getScreenBounds();
  for (local no = 0; no < 3; no++) {
    local x = ::aar_query(2 + no * 3, bounds) / 100.0;
    local y = ::aar_query(3 + no * 3, bounds) / 100.0;
    local scale = ::aar_query(4 + no * 3, bounds) / 100.0 / _emu_task.getWidth();
    _emu_task.setScaleX(scale, no);
    _emu_task.setScaleY(scale, no);
    _emu_task.setPosX(x * mirror, no);
    _emu_task.setPosY(y, no);
  }
  ::aar_recreate(_emu_task, bounds);
}

function set2emu_screen_parameter(_systemdata, _emu_task)
{
  ::aar_original_set2emu(_systemdata, _emu_task);
  if (_systemdata && _emu_task && _emu_task.initialized) ::aar_apply_layout(_systemdata, _emu_task);
}
)";

        constexpr std::string_view skipIntroScript = R"(
function check_bypass(can_menu_bypass, can_boot_attr=true)
{
  return true;
}
)";

        constexpr std::string_view startGameScript = R"(
::aar_start_game <- "STORY_GAME_NUMBER";

function util_get_launch_intent_id()
{
  return s_prohibit_launch ? "" : ::aar_start_game;
}

function util_clear_launch_intent_id()
{
  ::aar_start_game = "";
}
)";

        constexpr std::string_view startArcadeGameScript = R"(
function MenuGrandSelect::_check_auto_launch()
{
  if (::util_get_launch_intent_id() == "") return null;
  local number = GAME_NUMBER - 1;
  ::g_emu_task.setEmuModuleNum(number);
  local title = m_config["DevName"][number];
  title["regionTag"] <- m_region[number];
  return title;
}
)";

        constexpr std::string_view startWithoutSaveScript = R"(
function _play_standalone_check_auto_launch_load_game(session, _title_control)
{
  ::util_clear_launch_intent_id();
}
)";

        using LoadScript = int (*)(void* machine, const char* text, int length, const char* name, int raiseErrors);
        using GetRamValue = int (*)(void* task, int size, int address);

        SafetyHookInline loadScriptHook;
        SafetyHookInline getRamValueHook;

        std::string AdditionFor(std::string_view name)
        {
            const Settings::Values settings = Settings::Get();
            const auto isScript = [name](std::string_view file) { return name.find(file) != std::string_view::npos; };
            if (isScript("setting_screen_sys.nut"))
                return std::string(layoutScript);
            if (isScript("init_specdepend.nut") && settings.skipIntro)
                return std::string(skipIntroScript);
            if (settings.startGame == 0)
                return {};
            const auto withGameNumber = [&settings](std::string_view source)
            {
                std::string script(source);
                constexpr std::string_view placeholder = "GAME_NUMBER";
                script.replace(script.find(placeholder), placeholder.size(), std::to_string(settings.startGame));
                return script;
            };
            if (isScript("system/script/utils.nut"))
                return withGameNumber(startGameScript);
            if (isScript("mode_title_select_dra.nut") && settings.startGame > dualScreenGameCount)
                return withGameNumber(startArcadeGameScript);
            if (isScript("play_standalone.nut") && !settings.loadLatestSave)
                return std::string(startWithoutSaveScript);
            return {};
        }

        int OnLoadScript(void* machine, const char* text, int length, const char* name, int raiseErrors)
        {
            const std::string addition = name && text && length > 0 ? AdditionFor(name) : std::string();
            if (addition.empty())
                return loadScriptHook.unsafe_call<int>(machine, text, length, name, raiseErrors);

            const std::string extended = std::string(text, static_cast<std::size_t>(length)) + addition;
            const int result = loadScriptHook.unsafe_call<int>(machine, extended.data(), static_cast<int>(extended.size()),
                                                               name, raiseErrors);
            if (result < 0)
            {
                SPDLOG_ERROR("Extended script {} does not compile, using the original.", name);
                return loadScriptHook.unsafe_call<int>(machine, text, length, name, raiseErrors);
            }
            SPDLOG_INFO("Extended script {}.", name);
            return result;
        }

        int Answer(int query, Size bounds)
        {
            const Settings::Values settings = Settings::Get();
            if (query == Revision)
                return Settings::revision;
            if (query == LayoutEnabled)
                return static_cast<int>(settings.layout);
            if (query == IsArcadeWide)
                return settings.isArcadeWide ? 1 : 0;
            if (query == PictureAspect && bounds.width > 0 && bounds.height > 0)
            {
                constexpr float remakeAspect = 426.0f / 240.0f;
                const float windowAspect = static_cast<float>(bounds.width) / static_cast<float>(bounds.height);
                const float aspect = Layout::PictureAspect(windowAspect, remakeAspect, settings);
                return static_cast<int>(std::max(aspect, screenAspect) * 10000.0f);
            }
            const int index = query - FirstScreenValue;
            if (index >= screenCount * valuesPerScreen || bounds.width <= 0 || bounds.height <= 0)
                return 0;
            const Layout::Screen screen = Layout::Compute(bounds, settings)[index / valuesPerScreen];
            const std::array<float, valuesPerScreen> fields{ screen.centerX, screen.centerY, screen.width };
            return static_cast<int>(std::lround(fields[index % valuesPerScreen] * fixedPointScale));
        }

        int OnGetRamValue(void* task, int size, int address)
        {
            const int query = size - queryBase;
            if (query >= 0 && query < QueryCount)
                return Answer(query, { address >> 16 & 0xFFFF, address & 0xFFFF });
            return getRamValueHook.unsafe_call<int>(task, size, address);
        }

        bool Install()
        {
            return InstallHook(getRamValueHook, GameCode::FindBoundMethod("getRamValue"), OnGetRamValue, "getRamValue") &&
                   InstallHook(loadScriptHook, GameCode::FindScriptLoader(), OnLoadScript, "script loader");
        }
    }
}

namespace
{
    void InitializeLog()
    {
        const auto path = ModulePath(thisModule).replace_extension(L".log");
        auto logger = spdlog::basic_logger_mt(sFixName, path.string(), true);
        logger->flush_on(spdlog::level::info);
        spdlog::set_default_logger(std::move(logger));
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
        SPDLOG_INFO("{} v{} loaded.", sFixName, sFixVersion);
    }

    bool IsToggleKeyPressed()
    {
        static bool wasDown = false;
        const int key = Settings::Get().toggleKey;
        const bool isDown = key != 0 && GetForegroundWindow() == GameWindow::window && (GetAsyncKeyState(key) & 0x8000) != 0;
        const bool isPressed = isDown && !wasDown;
        wasDown = isDown;
        return isPressed;
    }

    DWORD WINAPI WatchSettings(void*)
    {
        constexpr DWORD pollMilliseconds = 30;
        constexpr int pollsPerReload = 33;
        for (int poll = 1;; ++poll)
        {
            Sleep(pollMilliseconds);
            if (IsToggleKeyPressed())
            {
                Layout::ToggleSides();
            }
            if (poll % pollsPerReload != 0)
                continue;
            const Size previous = Settings::Get().resolution;
            if (Settings::ReloadWhenChanged() && Settings::Get().resolution != previous)
                GameWindow::ApplyResolution();
        }
    }

    bool IsGame()
    {
        const auto executable = ModulePath(nullptr);
        return _wcsicmp(executable.filename().c_str(), L"game.exe") == 0 &&
               std::filesystem::exists(executable.parent_path() / L"emu_integration.dll");
    }

    void Initialize()
    {
        InitializeLog();
        Settings::file = ModulePath(thisModule).replace_extension(L".ini");
        if (!Settings::ReloadWhenChanged())
            SPDLOG_WARN("{} not readable, using the defaults.", Settings::file.filename().string());

        const bool isReady = Scripts::Install() && GameWindow::Install() && GameSettings::Install();
        if (!isReady)
        {
            ReportFailure("Unsupported game version.");
            return;
        }
        if (!RemakeView::Install())
            SPDLOG_ERROR("Unknown build of Haunted Castle Revisited, it may not fill the screen.");
        if (!WideView::Install())
            SPDLOG_ERROR("Unknown build of the collection, Wide is off and Auto is used.");
        if (const HANDLE watcher = CreateThread(nullptr, 0, WatchSettings, nullptr, 0, nullptr))
            CloseHandle(watcher);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    thisModule = module;
    if (IsGame())
        Initialize();
    return TRUE;
}
