#include "stdafx.h"
#include "helper.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    constexpr float originalAspect = 4.0f / 3.0f;
    constexpr wchar_t gameExecutable[] = L"METAL GEAR SOLID.exe";

    enum class HudLayout { Centered = 0, Edges = 1, CenteredOnUltrawide = 2 };
    enum class MovieSize { Original = 0, AboveSubtitles = 1, WholeScreen = 2 };

    struct Settings
    {
        bool adjustHud = true;
        bool smoothMotion = false;
        bool blurMotion = true;
        bool skipIntro = true;
        bool showCutsceneBars = false;
        int width = 1280;
        int height = 800;
        HudLayout layout = HudLayout::CenteredOnUltrawide;
        MovieSize movieSize = MovieSize::AboveSubtitles;
    };

    Settings settings;
    std::shared_ptr<spdlog::logger> logFile;
    std::filesystem::path modFolder;
}

namespace Host
{
    using Range = std::pair<std::uint8_t*, std::uint8_t*>;

    std::uint8_t* Base()
    {
        return reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    }

    std::filesystem::path PathOf(HMODULE module)
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())));
        return path;
    }

    Range Code()
    {
        const auto base = Base();
        const auto headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(
            base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        const auto text = IMAGE_FIRST_SECTION(headers);
        return { base + text->VirtualAddress, base + text->VirtualAddress + text->Misc.VirtualSize };
    }

    std::uint8_t* FindOnly(const char* feature, const char* text)
    {
        const auto [start, end] = Code();
        const auto pattern = Memory::PatternToBytes(text);
        const auto matches = [](std::uint8_t actual, int expected) { return expected < 0 || actual == expected; };
        const auto found = std::search(start, end, pattern.begin(), pattern.end(), matches);
        if (found == end || std::search(found + 1, end, pattern.begin(), pattern.end(), matches) != end)
        {
            logFile->error("{}: {}", feature, found == end ? "not found" : "found more than once");
            return nullptr;
        }
        logFile->info("{}: game+0x{:X}", feature, found - Base());
        return found;
    }

    std::uint8_t* FunctionAround(std::uint8_t* address)
    {
        DWORD64 imageBase = 0;
        const auto entry = address ? RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &imageBase, nullptr) : nullptr;
        return entry ? reinterpret_cast<std::uint8_t*>(imageBase + entry->BeginAddress) : nullptr;
    }
}

namespace Screen
{
    constexpr char readSettingPattern[] =
        "48 33 C4 48 89 44 24 50 48 8B FA 48 8B D9 48 89 54 24 48 48 8D 4C 24 28 E8 ?? ?? ?? ?? 48 8B D0 48 8B CB E8 ?? ?? ?? ?? 85 C0 78 25 48 98 48 6B";

    SafetyHookInline readSettingHook;
    decltype(&CreateWindowExA) createWindowA = nullptr;
    decltype(&CreateWindowExW) createWindowW = nullptr;
    decltype(&SetWindowPos) moveWindow = nullptr;
    decltype(&SetWindowLongA) setWindowLong = nullptr;
    HWND gameWindow = nullptr;

    POINT CenteredPosition()
    {
        MONITORINFO monitor{ .cbSize = sizeof(monitor) };
        GetMonitorInfoW(gameWindow ? MonitorFromWindow(gameWindow, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &monitor);
        const auto& area = monitor.rcMonitor;
        return { (area.left + area.right - settings.width) / 2, (area.top + area.bottom - settings.height) / 2 };
    }

    template <typename Function, typename Text>
    HWND CreateGameWindow(Function create, DWORD extendedStyle, Text className, Text title, DWORD style, int left, int top, int width, int height,
        HWND parent, HMENU menu, HINSTANCE instance, LPVOID data)
    {
        if (gameWindow || parent || !(style & WS_SYSMENU))
            return create(extendedStyle, className, title, style, left, top, width, height, parent, menu, instance, data);
        const auto position = CenteredPosition();
        gameWindow = create(0, className, title, WS_POPUP | (style & WS_VISIBLE), position.x, position.y, settings.width, settings.height,
            nullptr, menu, instance, data);
        logFile->info("Window {}x{}", settings.width, settings.height);
        return gameWindow;
    }

    HWND WINAPI CreateBorderlessA(DWORD extendedStyle, LPCSTR className, LPCSTR title, DWORD style, int left, int top, int width, int height,
        HWND parent, HMENU menu, HINSTANCE instance, LPVOID data)
    {
        return CreateGameWindow(createWindowA, extendedStyle, className, title, style, left, top, width, height, parent, menu, instance, data);
    }

    HWND WINAPI CreateBorderlessW(DWORD extendedStyle, LPCWSTR className, LPCWSTR title, DWORD style, int left, int top, int width, int height,
        HWND parent, HMENU menu, HINSTANCE instance, LPVOID data)
    {
        return CreateGameWindow(createWindowW, extendedStyle, className, title, style, left, top, width, height, parent, menu, instance, data);
    }

    BOOL WINAPI KeepWindowCentered(HWND window, HWND after, int left, int top, int width, int height, UINT flags)
    {
        if (window != gameWindow)
            return moveWindow(window, after, left, top, width, height, flags);
        const auto position = CenteredPosition();
        return moveWindow(window, after, position.x, position.y, settings.width, settings.height, flags & ~(SWP_NOSIZE | SWP_NOMOVE));
    }

    LONG WINAPI KeepWindowBorderless(HWND window, int index, LONG value)
    {
        if (window == gameWindow && index == GWL_STYLE)
            value = static_cast<LONG>(WS_POPUP | (static_cast<DWORD>(value) & WS_VISIBLE));
        return setWindowLong(window, index, value);
    }

    std::optional<std::string> Override(std::string_view name)
    {
        if (name == "WINDOW_W" || name == "SCREEN_W" || name == "LAST_CLIENT_SIZE_X")
            return std::to_string(settings.width);
        if (name == "WINDOW_H" || name == "SCREEN_H" || name == "LAST_CLIENT_SIZE_Y")
            return std::to_string(settings.height);
        if (name == "FULLSCREEN_MODE" || name == "BOOT_FULLSCREEN")
            return "0";
        return std::nullopt;
    }

    const char* ReadSetting(void* values, std::string* name)
    {
        static std::vector<std::unique_ptr<std::string>> replacements;
        const auto replacement = Override(*name);
        const auto original = readSettingHook.unsafe_call<const char*>(values, name);
        if (!replacement)
            return original;
        const auto known = std::find_if(replacements.begin(), replacements.end(), [&](const auto& text) { return *text == *replacement; });
        if (known != replacements.end())
            return (*known)->c_str();
        return replacements.emplace_back(std::make_unique<std::string>(*replacement))->c_str();
    }

    template <typename Function>
    void ReplaceImport(const char* name, Function& original, Function replacement)
    {
        original = reinterpret_cast<Function>(GetProcAddress(GetModuleHandleW(L"user32.dll"), name));
        if (!Memory::HookIAT(GetModuleHandleW(nullptr), "user32.dll", reinterpret_cast<const void*>(original), reinterpret_cast<void*>(replacement)))
            logFile->error("{} not found", name);
    }

    bool Install()
    {
        const auto readSetting = Host::FunctionAround(Host::FindOnly("Window settings", readSettingPattern));
        if (!readSetting)
            return false;
        readSettingHook = safetyhook::create_inline(readSetting, ReadSetting);
        ReplaceImport("CreateWindowExA", createWindowA, &CreateBorderlessA);
        ReplaceImport("CreateWindowExW", createWindowW, &CreateBorderlessW);
        ReplaceImport("SetWindowPos", moveWindow, &KeepWindowCentered);
        ReplaceImport("SetWindowLongA", setWindowLong, &KeepWindowBorderless);
        return true;
    }
}

namespace Picture
{
    struct Output
    {
        std::uint8_t unknown[0x10];
        int width, height;
    };

    constexpr int nativeLines = 240, drawnLines = 224;
    constexpr char renderSizePattern[] = "89 43 14 3B C1 7E 05 89 4B 14 EB 02 8B C8 44 8B";
    constexpr char projectionPattern[] = "49 0F AF D1 48 C1 FA 04 48 03 D0 48 C1 FA 0C 3B";
    constexpr char objectXPattern[] = "4D 0F AF C1 4C 03 C0 49 C1 F8 10 41 81 F8 00 FC";
    constexpr char objectYPattern[] = "49 0F AF D1 48 03 D0 48 C1 FA 10 81 FA 00 FC";

    constexpr char bufferSizePattern[] = "C7 43 10 00 0C 00 00 C7 43 14 00 08 00 00";
    constexpr int bufferWidth = 0xC00, bufferHeight = 0x800;

    SafetyHookInline renderSizeHook;
    SafetyHookMid projectionHook, objectHook;
    std::atomic<int> projections = 0;

    constexpr float exactUnit = 4096.0f;
    constexpr std::int64_t farthestExact = 0x3FFF;
    constexpr std::size_t factorCenterX = 0xE0, factorCenterY = 0xE4;

    struct Fraction { float x = 0.0f, y = 0.0f; };
    struct ExactCorner { std::uint32_t position = 0; Fraction fraction; };

    std::array<ExactCorner, 1 << 16> exactCorners;

    ExactCorner& ExactAt(std::uint32_t position) { return exactCorners[position * 2654435761u >> 16]; }

    float Aspect() { return static_cast<float>(settings.width) / static_cast<float>(settings.height); }

    int RenderHeight() { return settings.height * nativeLines / drawnLines; }
    float Narrowing() { return RenderHeight() * originalAspect / static_cast<float>(settings.width); }
    float FlatWidth() { return std::min(1.0f, Narrowing()); }
    float FlatHeight() { return std::min(1.0f, 1.0f / Narrowing()); }

    void MatchWindowSize(Output* output, int* width, int* height)
    {
        renderSizeHook.unsafe_call<void>(output, width, height);
        *width = output->width = settings.width;
        *height = output->height = RenderHeight();
    }

    bool ShowsMoreWidth() { return settings.width * 3 >= RenderHeight() * 4; }

    std::int64_t Shrink(std::int64_t distance)
    {
        const auto [shorter, longer] = std::minmax({ RenderHeight() * 4LL, settings.width * 3LL });
        return distance * shorter / longer;
    }

    void KeepExact(const SafetyHookContext& context)
    {
        const auto project = [&](std::int64_t distance, std::size_t center)
            { return (distance * static_cast<std::int64_t>(context.r9) >> 4) + *reinterpret_cast<const int*>(context.rbp + center); };
        const auto x = project(static_cast<std::int64_t>(context.rdx), factorCenterX), y = project(static_cast<int>(context.r10), factorCenterY);
        const auto wholeX = x >> 12, wholeY = y >> 12;
        if (std::max(std::abs(wholeX), std::abs(wholeY)) >= farthestExact)
            return;
        const auto position = static_cast<std::uint16_t>(wholeX) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(wholeY)) << 16;
        ExactAt(position) = { position, { static_cast<float>(x & 0xFFF) / exactUnit, static_cast<float>(y & 0xFFF) / exactUnit } };
    }

    void WidenProjection(SafetyHookContext& context)
    {
        ++projections;
        if (ShowsMoreWidth())
            context.rdx = static_cast<std::uintptr_t>(Shrink(static_cast<std::int64_t>(context.rdx)));
        else
            context.r10 = static_cast<std::uint32_t>(Shrink(static_cast<int>(context.r10)));
        KeepExact(context);
    }

    void WidenObjectX(SafetyHookContext& context) { context.r8 = static_cast<std::uintptr_t>(Shrink(static_cast<std::int64_t>(context.r8))); }

    void WidenObjectY(SafetyHookContext& context) { context.rdx = static_cast<std::uintptr_t>(Shrink(static_cast<std::int64_t>(context.rdx))); }

    bool Install()
    {
        const auto renderSize = Host::FunctionAround(Host::FindOnly("Render size", renderSizePattern));
        const auto projection = Host::FindOnly("Projection", projectionPattern);
        const auto objects = Host::FindOnly("Object projection", ShowsMoreWidth() ? objectXPattern : objectYPattern);
        const auto bufferSize = Host::FindOnly("Buffer size", bufferSizePattern);
        if (!renderSize || !projection || !objects || !bufferSize)
            return false;
        Memory::Write(bufferSize + 3, std::max(bufferWidth, settings.width));
        Memory::Write(bufferSize + 10, std::max(bufferHeight, RenderHeight()));
        renderSizeHook = safetyhook::create_inline(renderSize, MatchWindowSize);
        projectionHook = safetyhook::create_mid(projection, WidenProjection);
        objectHook = safetyhook::create_mid(objects, ShowsMoreWidth() ? WidenObjectX : WidenObjectY);
        return true;
    }
}

namespace Hud
{
    struct Vertex
    {
        std::uint32_t color;
        std::int16_t x, y, depth;
        std::uint16_t palette;
        std::int16_t u, v;
        std::uint32_t textureRange;
    };

    struct VertexBuffer
    {
        Vertex* data;
        std::size_t capacity;
        std::uint32_t length;
    };

    struct Scene
    {
        std::uint8_t unknown[0x18];
        VertexBuffer* vertices;
        std::uint32_t drawMode, textureWindow, topLeft, bottomRight, offset, mask;
        int originX, originY;
    };

    struct Processor
    {
        std::uint8_t unknown[0x90];
        Scene* scene;
    };

    enum class Side { Left, Center, Right, AcrossScreen };

    struct Box
    {
        float left = 0.0f, right = 0.0f, top = 0.0f, bottom = 0.0f;

        float Width() const { return right - left; }
        float Height() const { return bottom - top; }
        Box Union(const Box& other) const
        {
            return { std::min(left, other.left), std::max(right, other.right), std::min(top, other.top), std::max(bottom, other.bottom) };
        }
        bool Touches(const Box& other, float gapX, float gapY) const
        {
            return left <= other.right + gapX && other.left <= right + gapX && top <= other.bottom + gapY && other.top <= bottom + gapY;
        }
        bool Contains(const Box& other, float margin) const
        {
            return other.left >= left - margin && other.right <= right + margin && other.top >= top - margin && other.bottom <= bottom + margin;
        }
    };

    struct Primitive
    {
        std::uint32_t start = 0, count = 0;
        float offset = 0.0f;
        Box box, clip;
        bool isScreenSpace = false, isSolidPolygon = false, isTextured = false, isSeeThrough = false, isBlack = false, isFeedback = false, isText = false, hasDepth = false;

        bool IsPanel() const { return clip.left > 0.0f || clip.right < 320.0f; }
        bool IsFullWidth() const { return box.left <= 0.0f && box.right >= 320.0f; }
        bool TouchesEdge() const { return box.left <= 0.0f || box.right >= 320.0f; }
    };

    struct Group
    {
        Box box;
        bool isAcrossScreen = false;
    };

    constexpr char polygonPattern[] = "48 89 5C 24 18 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 D9 48 81 EC F0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 17 4C 8B B9 90 00 00 00";
    constexpr char rectanglePattern[] = "48 89 5C 24 18 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 C0 48 81 EC 40 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 10 44 8B 02";
    constexpr char linePattern[] = "48 89 54 24 10 57 48 81 EC 40 01 00 00 48 8B B9 90 00 00 00 4C 8B CA 8B 12";
    constexpr char submitPattern[] = "4C 8B DC 55 57 41 56 41 57 49 8D 6B A1 48 81 EC D8 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 17 48 83 B9 88 00 00 00 00";
    constexpr char presentPattern[] = "F3 44 0F 11 10 F3 0F 11 78 04 F3 44 0F 11 50 10 F3 0F 11 70 14 F3";
    constexpr char clipPattern[] = "0F 10 44 24 20 0F 11 04 88 44 89 5C 88 10 41 83 42 10 05";
    constexpr float width = 320.0f, lines = 224.0f, center = width / 2.0f;
    constexpr float subpixels = 16.0f;
    constexpr float ultrawideAspect = 2.0f, centeredAspect = 16.0f / 9.0f;
    constexpr float tileGap = 24.0f, lineGap = 4.0f, tallestBar = 60.0f, shortestWater = 100.0f, smallestBlurWidth = 130.0f, smallestBlurHeight = 80.0f, blurMargin = 16.0f, edgeZone = 40.0f, panelBorder = 2.0f, labelMargin = 16.0f, longLine = 200.0f, thinLine = 2.0f, centeredTolerance = 6.0f;
    constexpr std::uint32_t smoothText = 0x10, polygonKind = 0xE6, solidPolygon = 0x20;
    constexpr int fewProjections = 16;

    constexpr char renderPattern[] = "4C 8B DC 49 89 5B 18 55 56 57 41 54 41 55 41 56 41 57 49 8D AB C8 FE FF FF 48 81 EC 00 02 00 00";
    SafetyHookInline polygonHook, rectangleHook, lineHook, submitHook, renderHook;
    SafetyHookMid clipHook, presentHook;
    std::vector<Primitive> primitives;
    VertexBuffer* recordedBuffer = nullptr;
    bool isFlat = true, isFramed = false;

    int Signed(std::uint32_t value, int shift) { return static_cast<int>(value >> shift << 21) >> 21; }

    int Coordinate(std::uint32_t corner, int shift) { return static_cast<int>(corner >> shift & 0x3FF); }

    float HalfWidth()
    {
        const auto aspect = Picture::Aspect();
        if (settings.layout == HudLayout::Edges || (settings.layout == HudLayout::CenteredOnUltrawide && aspect < ultrawideAspect))
            return center;
        return std::min(center, center * std::max(centeredAspect, originalAspect) / aspect);
    }

    Side SideOf(float left, float right)
    {
        const auto isCentered = std::abs(left - (width - right)) < centeredTolerance;
        if (isFramed || isCentered || std::min(left, width - right) > edgeZone)
            return Side::Center;
        return left < width - right ? Side::Left : Side::Right;
    }

    float Place(float x, Side side)
    {
        const auto scale = Picture::Narrowing();
        if (side == Side::Left) return center - HalfWidth() + x * scale;
        if (side == Side::Right) return center + HalfWidth() - (width - x) * scale;
        return center + (x - center) * (side == Side::AcrossScreen ? std::min(1.0f, scale) : scale);
    }

    std::int16_t ToVertex(float x) { return static_cast<std::int16_t>(std::lround(x * subpixels)); }

    void Record(const Scene& scene, std::uint32_t command, std::uint32_t start)
    {
        const auto buffer = scene.vertices;
        if (buffer->length <= start || buffer->length > buffer->capacity)
            return;
        if (buffer != recordedBuffer)
            primitives.clear();
        recordedBuffer = buffer;
        const std::span vertices(buffer->data + start, buffer->length - start);
        Primitive primitive{ .start = start, .count = static_cast<std::uint32_t>(vertices.size()) };
        primitive.offset = static_cast<float>(Signed(scene.offset, 0) - scene.originX);
        primitive.clip = { static_cast<float>(Coordinate(scene.topLeft, 0) - scene.originX), static_cast<float>(Coordinate(scene.bottomRight, 0) - scene.originX + 1),
            static_cast<float>(Coordinate(scene.topLeft, 10) - scene.originY), static_cast<float>(Coordinate(scene.bottomRight, 10) - scene.originY + 1) };
        primitive.isScreenSpace = primitive.offset == 0.0f && Signed(scene.offset, 11) == scene.originY;
        primitive.isSolidPolygon = (command >> 24 & polygonKind) == solidPolygon;
        primitive.isTextured = command >> 24 & 4;
        primitive.isSeeThrough = command >> 24 & 2;
        primitive.isBlack = (vertices[0].color & 0xFFFFFF) == 0;
        primitive.isFeedback = (vertices[0].color >> 24 & 3) == 3;
        primitive.isText = vertices[0].color >> 24 & smoothText;
        const auto [left, right] = std::ranges::minmax(vertices, {}, &Vertex::x);
        const auto [top, bottom] = std::ranges::minmax(vertices, {}, &Vertex::y);
        primitive.box = { left.x / subpixels + primitive.offset, right.x / subpixels + primitive.offset, top.y / subpixels, bottom.y / subpixels };
        for (const auto& vertex : vertices)
            primitive.hasDepth |= vertex.depth != 0;
        primitives.push_back(primitive);
    }

    template <SafetyHookInline& hook>
    std::intptr_t Emit(Processor* processor, const std::uint32_t* command)
    {
        const auto scene = processor->scene;
        const auto start = scene && scene->vertices ? scene->vertices->length : 0;
        const auto firstWord = *command;
        const auto result = hook.unsafe_call<std::intptr_t>(processor, command);
        if (scene && scene->vertices)
            Record(*scene, firstWord, start);
        return result;
    }

    bool IsWidget(const Primitive& primitive)
    {
        const auto isEdgePanel = !primitive.isTextured && primitive.TouchesEdge();
        return primitive.isScreenSpace && !primitive.IsPanel() && !primitive.hasDepth && !primitive.isFeedback && !primitive.IsFullWidth() && !isEdgePanel;
    }

    bool IsFrame(const Primitive& primitive)
    {
        return primitive.isScreenSpace && primitive.isSolidPolygon && primitive.isBlack && primitive.TouchesEdge() && !primitive.IsFullWidth();
    }

    const Primitive* PanelAround(const Primitive& primitive)
    {
        const auto isBelow = [&](const Box& panel) { return primitive.isText && primitive.box.left >= panel.left - labelMargin && primitive.box.top >= panel.bottom - labelMargin && primitive.box.top <= panel.bottom + labelMargin; };
        const auto panel = std::ranges::find_if(primitives, [&](const Primitive& other) { return other.IsPanel() && (other.clip.Contains(primitive.box, panelBorder) || isBelow(other.clip)); });
        return panel == primitives.end() ? nullptr : &*panel;
    }

    std::vector<Group> FindGroups()
    {
        std::vector<Group> groups;
        for (const auto& primitive : primitives)
        {
            if (!IsWidget(primitive) || primitive.isText || PanelAround(primitive))
                continue;
            Group group{ primitive.box, primitive.box.Width() >= longLine && primitive.box.Height() <= thinLine };
            const auto touches = [&](const Group& other) { return group.box.Touches(other.box, tileGap, lineGap); };
            for (auto other = groups.begin(); (other = std::ranges::find_if(groups, touches)) != groups.end();)
            {
                group = { group.box.Union(other->box), group.isAcrossScreen || other->isAcrossScreen };
                groups.erase(other);
            }
            groups.push_back(group);
        }
        return groups;
    }

    Side GroupSide(const Primitive& primitive, const std::vector<Group>& groups)
    {
        const auto group = std::ranges::find_if(groups, [&](const Group& other) { return other.box.Contains(primitive.box, 0.0f); });
        if (group == groups.end())
            return Side::Center;
        return group->isAcrossScreen ? Side::AcrossScreen : SideOf(group->box.left, group->box.right);
    }

    const Primitive* TextBoxAround(const Primitive& text)
    {
        const Box corner{ text.box.left, text.box.left, text.box.top, text.box.bottom };
        const auto textBox = std::ranges::find_if(primitives, [&](const Primitive& other)
            { return !other.isText && IsWidget(other) && other.box.Width() >= longLine && other.box.Contains(corner, 0.0f); });
        return textBox == primitives.end() ? nullptr : &*textBox;
    }

    Side WidgetSide(const Primitive& primitive, const std::vector<Group>& groups)
    {
        if (const auto panel = PanelAround(primitive))
            return SideOf(panel->clip.left, panel->clip.right);
        if (!primitive.isText)
            return GroupSide(primitive, groups);
        const auto textBox = TextBoxAround(primitive);
        return textBox ? GroupSide(*textBox, groups) : Side::Center;
    }

    void MoveVertices(const Primitive& primitive, auto place)
    {
        for (auto& vertex : std::span(recordedBuffer->data + primitive.start, primitive.count))
            vertex.x = ToVertex(place(vertex.x / subpixels + primitive.offset) - primitive.offset);
    }

    bool IsCutsceneBar(const Primitive& primitive)
    {
        const auto touchesTop = primitive.box.top <= 0.0f, touchesBottom = primitive.box.bottom >= lines;
        return primitive.isScreenSpace && !primitive.isTextured && primitive.IsFullWidth() && touchesTop != touchesBottom && primitive.box.Height() <= tallestBar;
    }

    void PlaceInScene(const Primitive& primitive, const std::vector<Group>& groups)
    {
        if (!settings.showCutsceneBars && !isFramed && IsCutsceneBar(primitive))
            return MoveVertices(primitive, [](float) { return 0.0f; });
        if (primitive.IsPanel())
        {
            const auto side = SideOf(primitive.clip.left, primitive.clip.right);
            const auto shift = Place(primitive.offset, side) - primitive.offset;
            return MoveVertices(primitive, [&](float x) { return primitive.hasDepth ? x + shift : Place(x, side); });
        }
        if (IsWidget(primitive))
        {
            const auto side = WidgetSide(primitive, groups);
            return MoveVertices(primitive, [&](float x) { return Place(x, side); });
        }
        if (primitive.isFeedback || primitive.hasDepth || primitive.IsFullWidth())
            return;
        if (primitive.isScreenSpace && primitive.isBlack)
            return MoveVertices(primitive, [](float x) { return x <= 0.0f || x >= width ? x : Place(x, Side::Center); });
    }

    bool IsWaterStrip(const Primitive& primitive) { return primitive.isFeedback && !primitive.isScreenSpace && primitive.TouchesEdge() && primitive.box.Height() <= thinLine; }

    void StretchWater()
    {
        float reach = 0.0f;
        for (const auto& primitive : primitives)
            if (IsWaterStrip(primitive))
                reach = std::max({ reach, -primitive.box.top, primitive.box.bottom });
        if (reach < shortestWater || reach >= lines / 2.0f)
            return;
        for (const auto& primitive : primitives)
        {
            if (primitive.start + primitive.count > recordedBuffer->length)
                continue;
            const auto isBorder = !primitive.isTextured && !primitive.isScreenSpace && primitive.IsFullWidth() && (primitive.box.bottom <= -reach || primitive.box.top >= reach);
            if (isBorder)
                MoveVertices(primitive, [](float) { return 0.0f; });
            if (IsWaterStrip(primitive))
                for (auto& vertex : std::span(recordedBuffer->data + primitive.start, primitive.count))
                    vertex.y = static_cast<std::int16_t>(std::lround(vertex.y * lines / 2.0f / reach));
        }
    }

    bool IsBlurPiece(const Primitive& primitive)
    {
        const auto& box = primitive.box;
        return primitive.isFeedback && primitive.isSeeThrough && box.Width() >= smallestBlurWidth && box.Height() >= smallestBlurHeight && box.left >= -blurMargin && box.right <= width + blurMargin;
    }

    void HideBlur()
    {
        Box blur{ width, 0.0f, lines, -lines };
        for (const auto& primitive : primitives)
            if (IsBlurPiece(primitive))
                blur = blur.Union(primitive.box);
        if (blur.Width() < width - 2.0f * blurMargin)
            return;
        for (const auto& primitive : primitives)
            if (IsBlurPiece(primitive) && primitive.start + primitive.count <= recordedBuffer->length)
                MoveVertices(primitive, [](float) { return 0.0f; });
    }

    struct CommandBuffer
    {
        std::uint32_t* data;
        std::size_t capacity;
        std::uint32_t length;
    };

    struct RenderArguments
    {
        void* target;
        void* memory;
        CommandBuffer* commands;
        CommandBuffer* uploads;
        VertexBuffer* vertices;
    };

    struct Drawing
    {
        std::vector<std::uint32_t> commands, uploads;
        std::vector<Vertex> vertices;
        std::vector<Primitive> primitives;
        std::vector<Picture::Fraction> fractions;
    };

    struct Motion { float x = 0.0f, y = 0.0f, depth = 0.0f; };

    constexpr std::uint32_t emptyVertices = 12;
    constexpr float farthestMove = 60.0f, freeMove = 12.0f, fewestMatches = 0.4f, stillness = 1.5f, largestWeight = 4000.0f;
    constexpr double steadyFit = 0.9, poorFit = 0.4;
    constexpr int longestInterval = 4;

    constexpr float finestGrid = 16.0f, largestCoordinate = 32000.0f;
    constexpr char vertexScalePattern[] = "F3 44 0F 58 D0 0F 1F 80 00 00 00 00 48 8B 01 41 0F 28 CC";

    Drawing earlier, latest;
    SafetyHookMid vertexScaleHook;
    Picture::Fraction grid{ 1.0f, 1.0f };
    std::vector<Motion> motions;
    bool hasNewPicture = false, canBlend = false;
    int interval = 2, shown = 0;

    bool IsMoving(const Primitive& primitive) { return !primitive.isScreenSpace && !primitive.IsPanel() && !primitive.isFeedback && !primitive.IsFullWidth(); }

    std::uint64_t MaterialOf(const Drawing& picture, const Primitive& primitive)
    {
        std::uint64_t hash = primitive.count;
        const auto mix = [&](std::uint64_t value) { hash = (hash ^ value) * 0x100000001B3; };
        for (const auto& vertex : std::span(picture.vertices).subspan(primitive.start, std::min(primitive.count, 4u)))
        {
            mix(vertex.color >> 24);
            mix(static_cast<std::uint16_t>(vertex.u) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(vertex.v)) << 16);
            mix(vertex.palette);
            mix(vertex.textureRange);
        }
        return hash;
    }

    using CornerMotions = std::array<Motion, 3>;

    float Distance(const Vertex* from, const Vertex* to, const CornerMotions& expected)
    {
        float farthest = 0.0f;
        for (std::size_t i = 0; i < expected.size(); ++i)
            farthest = std::max({ farthest, std::abs(to[i].x - from[i].x - expected[i].x), std::abs(to[i].y - from[i].y - expected[i].y) });
        return farthest;
    }

    float LongestMove(const Primitive& primitive) { return std::clamp(std::max(primitive.box.Width(), primitive.box.Height()) / 2.0f, freeMove, farthestMove); }

    bool IsSolid(const Vertex* corners) { return corners[0].depth > 0 && corners[1].depth > 0 && corners[2].depth > 0; }

    struct Pair
    {
        const Vertex* corners;
        const std::vector<const Primitive*>* sources;
        double weight;
    };

    class CameraMotion
    {
    public:
        Motion Of(const Vertex& vertex) const
        {
            const auto moved = Moved(PointOf(vertex));
            if (moved[2] <= 0.0)
                return {};
            return { static_cast<float>(vertex.x - moved[0] / moved[2] * screenUnit), static_cast<float>(vertex.y - moved[1] / moved[2] * screenUnit), static_cast<float>(vertex.depth * (1.0 - moved[2])) };
        }

        CornerMotions OfCorners(const Vertex* corners) const { return { Of(corners[0]), Of(corners[1]), Of(corners[2]) }; }

        const Primitive* Nearest(const Pair& pair, float limit) const
        {
            const auto expected = OfCorners(pair.corners);
            const Primitive* nearest = nullptr;
            for (const auto source : *pair.sources)
                if (const auto distance = Distance(&earlier.vertices[source->start], pair.corners, expected); distance < limit)
                    nearest = source, limit = distance;
            return nearest;
        }

        double Fit(const std::vector<Pair>& pairs)
        {
            double fitted = 0.0;
            for (const auto limit : { 60.0f, 30.0f, 12.0f, 6.0f, 3.0f })
            {
                Equations equations{};
                for (std::size_t i = 0; i < 4; ++i)
                    equations[i][i] = steadiness;
                for (std::size_t i = 0; i < 3; ++i)
                    equations[i][4 + i] = steadiness;
                fitted = 0.0;
                for (const auto& pair : pairs)
                    if (const auto source = Nearest(pair, limit * subpixels))
                    {
                        fitted += pair.weight;
                        for (std::size_t i = 0; i < 3; ++i)
                            Add(equations, pair.corners[i], earlier.vertices[source->start + i], pair.weight);
                    }
                Solve(equations);
            }
            return fitted;
        }

    private:
        using Point = std::array<double, 4>;
        using Equations = std::array<std::array<double, 7>, 4>;
        static constexpr double screenUnit = 2560.0, depthUnit = 1024.0, steadiness = 0.001;

        static Point PointOf(const Vertex& vertex) { return { vertex.x / screenUnit, vertex.y / screenUnit, 1.0, depthUnit / vertex.depth }; }

        std::array<double, 3> Moved(const Point& point) const
        {
            std::array<double, 3> moved{};
            for (std::size_t row = 0; row < 4; ++row)
                for (std::size_t column = 0; column < 3; ++column)
                    moved[column] += point[row] * matrix[row][column];
            return moved;
        }

        static void Add(Equations& equations, const Vertex& to, const Vertex& from, double weight)
        {
            const auto point = PointOf(to);
            const auto closeness = static_cast<double>(from.depth) / to.depth;
            const std::array target{ from.x / screenUnit * closeness, from.y / screenUnit * closeness, closeness };
            for (std::size_t row = 0; row < 4; ++row)
            {
                for (std::size_t column = 0; column < 4; ++column)
                    equations[row][column] += weight * point[row] * point[column];
                for (std::size_t column = 0; column < 3; ++column)
                    equations[row][4 + column] += weight * point[row] * target[column];
            }
        }

        void Solve(Equations& equations)
        {
            for (std::size_t pivot = 0; pivot < 4; ++pivot)
                for (std::size_t row = 0; row < 4; ++row)
                {
                    const auto factor = equations[row][pivot] / equations[pivot][pivot];
                    for (std::size_t column = pivot; row != pivot && column < 7; ++column)
                        equations[row][column] -= factor * equations[pivot][column];
                }
            for (std::size_t row = 0; row < 4; ++row)
                for (std::size_t column = 0; column < 3; ++column)
                    matrix[row][column] = equations[row][4 + column] / equations[row][row];
        }

        std::array<std::array<double, 3>, 4> matrix{ { { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 0.0, 1.0 }, { 0.0, 0.0, 0.0 } } };
    };

    CameraMotion camera;

    void FollowCamera(const std::vector<Pair>& pairs)
    {
        double total = 0.0;
        for (const auto& pair : pairs)
            total += pair.weight;
        const auto fitted = camera.Fit(pairs);
        if (fitted >= steadyFit * total)
            return;
        CameraMotion restarted;
        const auto refitted = restarted.Fit(pairs);
        if (refitted > fitted)
            camera = restarted;
        if (std::max(fitted, refitted) < poorFit * total)
            camera = {};
    }

    std::uint32_t Position(const Vertex& vertex) { return static_cast<std::uint16_t>(vertex.x) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(vertex.y)) << 16; }

    std::vector<Picture::Fraction> FindFractions()
    {
        std::vector<Picture::Fraction> fractions(recordedBuffer->length);
        for (const auto& primitive : primitives)
            for (auto i = primitive.start; primitive.hasDepth && i < std::min(primitive.start + primitive.count, recordedBuffer->length); ++i)
                if (const auto position = Position(recordedBuffer->data[i]); Picture::ExactAt(position).position == position)
                    fractions[i] = Picture::ExactAt(position).fraction;
        return fractions;
    }

    bool FindMotions()
    {
        motions.assign(latest.vertices.size(), {});
        std::unordered_map<std::uint64_t, std::vector<const Primitive*>> candidates;
        for (const auto& primitive : earlier.primitives)
            if (IsMoving(primitive))
                candidates[MaterialOf(earlier, primitive)].push_back(&primitive);

        std::vector<const Primitive*> moving, remaining;
        std::vector<Pair> pairs;
        for (const auto& primitive : latest.primitives)
        {
            if (!IsMoving(primitive))
                continue;
            moving.push_back(&primitive);
            const auto corners = &latest.vertices[primitive.start];
            const auto found = candidates.find(MaterialOf(latest, primitive));
            if (found != candidates.end() && IsSolid(corners))
                pairs.push_back({ corners, &found->second, std::min(primitive.box.Width() * primitive.box.Height(), largestWeight) });
        }
        FollowCamera(pairs);

        std::unordered_map<std::uint32_t, Motion> cornerMotions;
        std::unordered_set<const Primitive*> taken;
        Motion drift;
        const auto match = [&](const Primitive& primitive, const Primitive& source)
        {
            taken.insert(&source);
            for (std::uint32_t i = 0; i < primitive.count; ++i)
            {
                const auto& from = earlier.vertices[source.start + i];
                const auto& to = latest.vertices[primitive.start + i];
                const auto& start = earlier.fractions[source.start + i];
                const auto& end = latest.fractions[primitive.start + i];
                const Motion motion{ static_cast<float>(to.x - from.x) + end.x - start.x, static_cast<float>(to.y - from.y) + end.y - start.y, static_cast<float>(to.depth - from.depth) };
                motions[primitive.start + i] = cornerMotions[Position(to)] = motion;
            }
            const auto& first = motions[primitive.start];
            const auto share = 1.0f / static_cast<float>(taken.size());
            drift.x += (first.x - drift.x) * share;
            drift.y += (first.y - drift.y) * share;
        };
        const auto expected = [&](const Vertex& vertex)
        {
            const auto known = cornerMotions.find(Position(vertex));
            return known != cornerMotions.end() ? known->second : vertex.depth > 0 ? camera.Of(vertex) : drift;
        };

        for (const auto primitive : moving)
        {
            const auto corners = &latest.vertices[primitive->start];
            const auto found = candidates.find(MaterialOf(latest, *primitive));
            const auto source = found != candidates.end() && IsSolid(corners) ? camera.Nearest({ corners, &found->second }, stillness * subpixels) : nullptr;
            if (source)
                match(*primitive, *source);
            else
                remaining.push_back(primitive);
        }
        const auto isKnown = [&](const Vertex& vertex) { return cornerMotions.contains(Position(vertex)); };
        const auto touchesKnown = [&](const Primitive* primitive)
        {
            const auto corners = &latest.vertices[primitive->start];
            return isKnown(corners[0]) || isKnown(corners[1]) || isKnown(corners[2]);
        };
        const auto follows = [&](const Primitive& primitive, const Primitive& source)
        {
            for (std::uint32_t i = 0; i < 3; ++i)
            {
                const auto& to = latest.vertices[primitive.start + i];
                const auto& from = earlier.vertices[source.start + i];
                const auto known = cornerMotions.find(Position(to));
                if (known != cornerMotions.end() && std::max(std::abs(to.x - from.x - known->second.x), std::abs(to.y - from.y - known->second.y)) > stillness * subpixels)
                    return false;
            }
            return true;
        };
        const auto matchNearest = [&](const Primitive* primitive)
        {
            const auto corners = &latest.vertices[primitive->start];
            const CornerMotions expectedMotions{ expected(corners[0]), expected(corners[1]), expected(corners[2]) };
            const Primitive* nearest = nullptr;
            auto limit = LongestMove(*primitive) * subpixels;
            for (const auto source : candidates[MaterialOf(latest, *primitive)])
                if (const auto distance = Distance(&earlier.vertices[source->start], corners, expectedMotions); distance < limit && !taken.contains(source) && follows(*primitive, *source))
                    nearest = source, limit = distance;
            if (nearest)
                match(*primitive, *nearest);
            return nearest != nullptr;
        };
        const auto matchTouching = [&] { return std::erase_if(remaining, [&](const Primitive* primitive) { return touchesKnown(primitive) && matchNearest(primitive); }); };

        while (matchTouching() > 0);
        std::erase_if(remaining, matchNearest);
        for (const auto primitive : remaining)
            for (auto i = primitive->start; i < primitive->start + primitive->count; ++i)
                motions[i] = expected(latest.vertices[i]);
        return !taken.empty() && static_cast<float>(taken.size()) >= fewestMatches * static_cast<float>(moving.size());
    }

    bool IsOutside(const Primitive& primitive, const Box& box)
    {
        return box.right + primitive.offset < 0.0f || box.left + primitive.offset > width || box.bottom < -lines / 2.0f || box.top > lines;
    }

    std::vector<Vertex> PictureAt(float progress)
    {
        auto vertices = latest.vertices;
        auto places = latest.fractions;
        const auto back = canBlend ? 1.0f - progress : 0.0f;
        for (std::size_t i = 0; i < vertices.size(); ++i)
        {
            const auto motion = canBlend ? motions[i] : Motion{};
            places[i] = { vertices[i].x + places[i].x - motion.x * back, vertices[i].y + places[i].y - motion.y * back };
            vertices[i].depth = static_cast<std::int16_t>(std::lround(vertices[i].depth - motion.depth * back));
        }

        Picture::Fraction farthest{ 1.0f, 1.0f };
        for (const auto& primitive : latest.primitives)
        {
            const std::span corners(places.data() + primitive.start, primitive.count);
            const auto [left, right] = std::ranges::minmax(corners, {}, &Picture::Fraction::x);
            const auto [top, bottom] = std::ranges::minmax(corners, {}, &Picture::Fraction::y);
            if (!IsOutside(primitive, { left.x / subpixels, right.x / subpixels, top.y / subpixels, bottom.y / subpixels }))
                farthest = { std::max({ farthest.x, -left.x, right.x }), std::max({ farthest.y, -top.y, bottom.y }) };
        }
        const auto finest = vertexScaleHook ? finestGrid : 1.0f;
        grid = { std::clamp(largestCoordinate / farthest.x, 1.0f, finest), std::clamp(largestCoordinate / farthest.y, 1.0f, finest) };
        const auto toGrid = [](float place, float scale) { return static_cast<std::int16_t>(std::lround(std::clamp(place * scale, -largestCoordinate, largestCoordinate))); };
        for (std::size_t i = 0; i < vertices.size(); ++i)
        {
            vertices[i].x = toGrid(places[i].x, grid.x);
            vertices[i].y = toGrid(places[i].y, grid.y);
        }
        return vertices;
    }

    void ScaleVertices(SafetyHookContext& context)
    {
        context.xmm9.f32[0] /= grid.x;
        context.xmm10.f32[0] /= grid.y;
    }

    std::intptr_t RenderPicture(void* device, RenderArguments* arguments, float progress)
    {
        auto commands = latest.commands;
        auto uploads = latest.uploads;
        auto vertices = PictureAt(progress);
        CommandBuffer commandBuffer{ commands.data(), commands.size(), static_cast<std::uint32_t>(commands.size()) };
        CommandBuffer uploadBuffer{ uploads.data(), uploads.size(), static_cast<std::uint32_t>(uploads.size()) };
        VertexBuffer vertexBuffer{ vertices.data(), vertices.size(), static_cast<std::uint32_t>(vertices.size()) };
        const auto original = *arguments;
        arguments->commands = &commandBuffer;
        arguments->uploads = &uploadBuffer;
        arguments->vertices = &vertexBuffer;
        const auto result = renderHook.unsafe_call<std::intptr_t>(device, arguments);
        grid = { 1.0f, 1.0f };
        *arguments = original;
        original.commands->length = 0;
        return result;
    }

    std::intptr_t Render(void* device, RenderArguments* arguments)
    {
        const auto isEmpty = arguments->vertices->length <= emptyVertices;
        if (hasNewPicture && !isEmpty)
        {
            hasNewPicture = false;
            latest.commands.assign(arguments->commands->data, arguments->commands->data + arguments->commands->length);
            latest.uploads.assign(arguments->uploads->data, arguments->uploads->data + arguments->uploads->length);
            latest.vertices.assign(arguments->vertices->data, arguments->vertices->data + arguments->vertices->length);
            latest.fractions.resize(latest.vertices.size());
            std::erase_if(latest.primitives, [](const Primitive& primitive) { return primitive.start + primitive.count > latest.vertices.size(); });
            canBlend = !isFlat && !earlier.primitives.empty() && FindMotions();
            interval = std::clamp(shown, 1, longestInterval);
            shown = 1;
            return RenderPicture(device, arguments, 1.0f / static_cast<float>(interval));
        }
        if (isEmpty && ++shown <= interval && canBlend)
            return RenderPicture(device, arguments, static_cast<float>(shown) / static_cast<float>(interval));
        return renderHook.unsafe_call<std::intptr_t>(device, arguments);
    }

    std::intptr_t Submit(Processor* processor, std::uintptr_t second, std::uintptr_t third)
    {
        const auto projections = Picture::projections.exchange(0);
        if (!primitives.empty() && processor->scene && processor->scene->vertices == recordedBuffer)
        {
            isFlat = projections <= fewProjections && std::ranges::none_of(primitives, &Primitive::hasDepth);
            StretchWater();
            if (!settings.blurMotion)
                HideBlur();
            isFramed = std::ranges::any_of(primitives, IsFrame);
            const auto groups = isFlat ? std::vector<Group>() : FindGroups();
            for (const auto& primitive : primitives)
                if (!isFlat && primitive.start + primitive.count <= recordedBuffer->length)
                    PlaceInScene(primitive, groups);
        }
        if (settings.smoothMotion && !primitives.empty())
        {
            std::swap(earlier, latest);
            latest.primitives = primitives;
            latest.fractions = recordedBuffer ? FindFractions() : std::vector<Picture::Fraction>();
            hasNewPicture = true;
        }
        primitives.clear();
        return submitHook.unsafe_call<std::intptr_t>(processor, second, third);
    }

    void PlaceClip(SafetyHookContext& context)
    {
        const auto command = reinterpret_cast<int*>(context.rsp + 0x20);
        auto& left = command[1];
        auto& size = command[3];
        if (isFlat || (left <= 0 && left + size >= static_cast<int>(width)))
            return;
        const auto side = SideOf(static_cast<float>(left), static_cast<float>(left + size));
        const auto right = static_cast<int>(std::ceil(Place(static_cast<float>(left + size), side)));
        left = static_cast<int>(std::floor(Place(static_cast<float>(left), side)));
        size = right - left;
    }

    void NarrowFlatPicture(SafetyHookContext& context)
    {
        if (!isFlat)
            return;
        context.xmm10.f32[0] *= Picture::FlatWidth();
        context.xmm9.f32[0] *= Picture::FlatWidth();
        context.xmm7.f32[0] *= Picture::FlatHeight();
        context.xmm6.f32[0] *= Picture::FlatHeight();
    }

    void Install()
    {
        const auto polygon = Host::FindOnly("Polygons", polygonPattern);
        const auto rectangle = Host::FindOnly("Rectangles", rectanglePattern);
        const auto line = Host::FindOnly("Lines", linePattern);
        const auto submit = Host::FindOnly("Submission", submitPattern);
        const auto present = Host::FindOnly("Presentation", presentPattern);
        const auto clip = Host::FindOnly("Clip", clipPattern);
        if (!polygon || !rectangle || !line || !submit || !present || !clip)
            return;
        polygonHook = safetyhook::create_inline(polygon, Emit<polygonHook>);
        rectangleHook = safetyhook::create_inline(rectangle, Emit<rectangleHook>);
        lineHook = safetyhook::create_inline(line, Emit<lineHook>);
        submitHook = safetyhook::create_inline(submit, Submit);
        if (const auto render = settings.smoothMotion ? Host::FindOnly("Renderer", renderPattern) : nullptr)
        {
            renderHook = safetyhook::create_inline(render, Render);
            if (const auto scale = Host::FindOnly("Vertex scale", vertexScalePattern))
                vertexScaleHook = safetyhook::create_mid(scale, ScaleVertices);
        }
        presentHook = safetyhook::create_mid(present, NarrowFlatPicture);
        clipHook = safetyhook::create_mid(clip, PlaceClip);
    }
}

namespace Scripts
{
    constexpr char loaderPattern[] =
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 83 EC 50 4D 8B E9 41 8B E8 4C 8B E2 48 8B D9 48 89 54 24 30";

    constexpr std::string_view screenSettings = R"(
SystemDataSettingScreen.get_high_resolution <- function() { return 2; }
SystemDataSettingScreen.get_size_auto <- function() { return ScreenSizeAutoIndex.FULL; }
)";

    constexpr std::string_view fillScreen = R"(
::aar_original_set2emu <- ::set2emu_screen_parameter;
function set2emu_screen_parameter(_systemdata, _emu_task, _from_option=false)
{{
  ::aar_original_set2emu(_systemdata, _emu_task, _from_option);
  if (!_systemdata || !_emu_task) return;
  local bounds = System.getScreenBounds();
  _emu_task.scaleX = bounds.width.tofloat() / _emu_task.getWidth();
  _emu_task.scaleY = bounds.height.tofloat() * {} / {} / _emu_task.getHeight();
  _emu_task.posX = 0;
  _emu_task.posY = 0;
}}
)";

    constexpr std::string_view fitMovies = R"(
::aar_original_movie_scale <- MovieManage._calc_movie_scale;
MovieManage._calc_movie_scale <- function()
{{
  local original = [m_movie_x, m_disp_width, m_movie_y, m_disp_height];
  m_movie_x = 160 + (original[0] - 160) * {0};
  m_disp_width = original[1] * {0};
  m_movie_y = 120 + (original[2] - 120) * {1};
  m_disp_height = original[3] * {1};
  local top = {2}.0, room = {3}.0;
  local wider = 320.0 / m_disp_width, taller = room / m_disp_height;
  local zoom = wider < taller ? wider : taller;
  if (zoom > 1.0)
  {{
    m_disp_width *= zoom;
    m_disp_height *= zoom;
    m_movie_x = (320.0 - m_disp_width) / 2;
    m_movie_y = top + (room - m_disp_height) / 2;
  }}
  ::aar_original_movie_scale.call(this);
  m_movie_x = original[0];
  m_disp_width = original[1];
  m_movie_y = original[2];
  m_disp_height = original[3];
}}
)";

    std::string FitMovies()
    {
        constexpr int firstLine = (Picture::nativeLines - Picture::drawnLines) / 2, firstSubtitleLine = 199;
        const int lastLine = settings.movieSize == MovieSize::WholeScreen ? firstLine + Picture::drawnLines : firstSubtitleLine;
        const int room = settings.movieSize == MovieSize::Original ? 0 : lastLine - firstLine;
        return std::format(fitMovies, Picture::FlatWidth(), Picture::FlatHeight(), firstLine, room);
    }

    constexpr std::string_view skipIntro = R"(
function check_bypass(can_menu_bypass, can_boot_attr=true) { return true; }
)";

    SafetyHookInline loadHook;

    std::string AdditionFor(std::string_view name)
    {
        const auto isScript = [name](std::string_view file) { return name.find(file) != std::string_view::npos; };
        if (isScript("systemdata_setting_screen.nut")) return std::string(screenSettings);
        if (isScript("setting_screen_sys.nut")) return std::format(fillScreen, Picture::RenderHeight(), settings.height);
        if (isScript("script/utils.nut")) return FitMovies();
        if (isScript("init_specdepend.nut") && settings.skipIntro) return std::string(skipIntro);
        return {};
    }

    std::intptr_t Load(void* machine, const char* text, int length, const char* name, std::uintptr_t raiseError)
    {
        const auto addition = text && length > 0 && name ? AdditionFor(name) : std::string();
        if (addition.empty())
            return loadHook.unsafe_call<std::intptr_t>(machine, text, length, name, raiseError);
        logFile->info("Extended {}", name);
        const auto extended = std::string(text, length).append(addition);
        return loadHook.unsafe_call<std::intptr_t>(machine, extended.data(), static_cast<int>(extended.size()), name, raiseError);
    }

    bool Install()
    {
        const auto loader = Host::FindOnly("Script loader", loaderPattern);
        if (!loader)
            return false;
        loadHook = safetyhook::create_inline(loader, Load);
        return true;
    }
}

namespace
{
    void OpenLog(HMODULE module)
    {
        const auto file = Host::PathOf(module).replace_extension(L".log");
        logFile = std::make_shared<spdlog::logger>("MGS1", std::make_shared<spdlog::sinks::basic_file_sink_mt>(file.string(), true));
        logFile->flush_on(spdlog::level::info);
    }

    bool IsMgsM2FixInstalled()
    {
        const auto gameFolder = Host::PathOf(nullptr).parent_path();
        const auto isIn = [&](const wchar_t* folder) { return std::filesystem::exists(gameFolder / folder / L"MGSM2Fix64.asi"); };
        return isIn(L"") || isIn(L"plugins") || isIn(L"scripts") || isIn(L"update");
    }

    bool ReadSettings(HMODULE module)
    {
        inipp::Ini<char> ini;
        if (std::ifstream file(Host::PathOf(module).replace_extension(L".ini")); file)
            ini.parse(file);
        ini.strip_trailing_comments();
        bool enabled = true;
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", enabled);
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        inipp::get_value(ini.sections["View"], "CutsceneBars", settings.showCutsceneBars);
        int movieSize = static_cast<int>(settings.movieSize);
        inipp::get_value(ini.sections["View"], "MovieSize", movieSize);
        settings.movieSize = movieSize == 0 || movieSize == 2 ? static_cast<MovieSize>(movieSize) : MovieSize::AboveSubtitles;
        inipp::get_value(ini.sections["Intro"], "Skip", settings.skipIntro);
        inipp::get_value(ini.sections["HUD"], "Enabled", settings.adjustHud);
        inipp::get_value(ini.sections["Graphics"], "SmoothMotion", settings.smoothMotion);
        inipp::get_value(ini.sections["Graphics"], "MotionBlur", settings.blurMotion);
        int layout = static_cast<int>(settings.layout);
        inipp::get_value(ini.sections["HUD"], "Layout", layout);
        settings.layout = layout == 0 || layout == 1 ? static_cast<HudLayout>(layout) : HudLayout::CenteredOnUltrawide;
        if (settings.width <= 0 || settings.height <= 0)
        {
            settings.width = GetSystemMetrics(SM_CXSCREEN);
            settings.height = GetSystemMetrics(SM_CYSCREEN);
        }
        return enabled;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH || _wcsicmp(Host::PathOf(nullptr).filename().c_str(), gameExecutable) != 0)
        return TRUE;
    DisableThreadLibraryCalls(module);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OpenLog(module);
    if (!ReadSettings(module))
        return TRUE;
    if (IsMgsM2FixInstalled())
    {
        logFile->info("MGSM2Fix found. It changes the same parts of the game, so this mod stays off");
        return TRUE;
    }
    if (!Screen::Install() || !Picture::Install() || !Scripts::Install())
        logFile->error("This game version is not supported");
    else if (settings.adjustHud)
        Hud::Install();
    return TRUE;
}
