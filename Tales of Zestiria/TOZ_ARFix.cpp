#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <d3d9.h>
#include <intrin.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace
{
    constexpr float WideAspect = 16.0f / 9.0f;
    constexpr float CanvasHalfWidth = 640.0f;
    constexpr float CanvasHalfHeight = 360.0f;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    auto* exeBase = reinterpret_cast<std::uint8_t*>(exeModule);
    std::filesystem::path fixFolder;

    enum HudLayout { Edges = 0, Centered = 1, EdgesUnlessWide = 2 };

    struct Settings
    {
        int width = 1280;
        int height = 800;
        float fov = 1.0f;
        int hudLayout = EdgesUnlessWide;
        int skipIntro = 1;
        std::string voice = "English";
    } settings;

    std::filesystem::path IniPath() { return fixFolder / "TOZ_ARFix.ini"; }

    void OpenLog()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        fixFolder = std::filesystem::path(path).remove_filename();
        try {
            spdlog::set_default_logger(spdlog::basic_logger_mt("TOZ", (fixFolder / "TOZ_ARFix.log").string(), true));
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    Settings ReadSettings()
    {
        Settings read;
        std::ifstream file(IniPath());
        if (!file) { spdlog::warn("INI not found, using defaults"); return read; }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["Resolution"], "Width", read.width);
        inipp::get_value(ini.sections["Resolution"], "Height", read.height);
        inipp::get_value(ini.sections["FOV"], "Multiplier", read.fov);
        inipp::get_value(ini.sections["HUD"], "Layout", read.hudLayout);
        inipp::get_value(ini.sections["Intro"], "Skip", read.skipIntro);
        inipp::get_value(ini.sections["Audio"], "Voice", read.voice);
        if (!(read.fov >= 0.5f && read.fov <= 2.0f)) read.fov = 1.0f;
        if (read.hudLayout < Edges || read.hudLayout > EdgesUnlessWide) read.hudLayout = EdgesUnlessWide;
        if (read.width <= 0 || read.height <= 0) std::tie(read.width, read.height) = Util::GetPhysicalDesktopDimensions();
        spdlog::info("{}x{}, FOV {}, HUD layout {}, skip intro {}, voice {}", read.width, read.height, read.fov, read.hudLayout, read.skipIntro, read.voice);
        return read;
    }

    void ReloadChangedSettings()
    {
        static std::filesystem::file_time_type seen{};
        static ULONGLONG nextCheck = 0;
        if (GetTickCount64() < nextCheck) return;
        nextCheck = GetTickCount64() + 1000;
        std::error_code error;
        auto written = std::filesystem::last_write_time(IniPath(), error);
        if (error || written == seen) return;
        bool firstCheck = seen == std::filesystem::file_time_type{};
        seen = written;
        if (firstCheck) return;
        auto changed = ReadSettings();
        settings.fov = changed.fov;
        settings.hudLayout = changed.hudLayout;
    }

    float Aspect() { return float(settings.width) / float(settings.height); }
    float WiderThanCanvas() { return std::max(1.0f, Aspect() / WideAspect); }
    float TallerThanCanvas() { return std::max(1.0f, WideAspect / Aspect()); }

    namespace Code
    {
        std::span<std::uint8_t> Text()
        {
            auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(exeBase + reinterpret_cast<PIMAGE_DOS_HEADER>(exeBase)->e_lfanew);
            auto section = IMAGE_FIRST_SECTION(nt);
            return {exeBase + section->VirtualAddress, section->Misc.VirtualSize};
        }

        std::uint8_t* FindOne(const char* name, const char* pattern)
        {
            auto bytes = Memory::PatternToBytes(pattern);
            auto text = Text();
            std::uint8_t* found = nullptr;
            int matches = 0;
            for (size_t i = 0; i + bytes.size() <= text.size(); ++i) {
                size_t j = 0;
                while (j < bytes.size() && (bytes[j] < 0 || text[i + j] == bytes[j])) ++j;
                if (j == bytes.size()) { found = text.data() + i; ++matches; }
            }
            if (matches != 1) { spdlog::error("{}: {} matches, expected 1", name, matches); return nullptr; }
            spdlog::info("{}: exe+{:x}", name, found - exeBase);
            return found;
        }

        template <typename T> T* Operand(std::uint8_t* at) { return *reinterpret_cast<T**>(at); }

        std::vector<SafetyHookMid> hooks;

        bool Hook(std::uint8_t* at, safetyhook::MidHookFn callback)
        {
            hooks.push_back(safetyhook::create_mid(at, callback));
            if (!hooks.back()) spdlog::error("Hook at exe+{:x} failed", at - exeBase);
            return bool(hooks.back());
        }

        template <typename T> T& Stack(safetyhook::Context& ctx, int offset) { return *reinterpret_cast<T*>(ctx.esp + offset); }
        template <typename T> T& Local(safetyhook::Context& ctx, int offset) { return *reinterpret_cast<T*>(ctx.ebp + offset); }
    }

    namespace Window
    {
        HWND game = nullptr;
        SafetyHookInline create, setLong, setPos;

        RECT Placement(HWND window)
        {
            MONITORINFO info{sizeof(info)};
            GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info);
            auto monitor = info.rcMonitor;
            int monitorWidth = monitor.right - monitor.left, monitorHeight = monitor.bottom - monitor.top;
            double scale = std::min({1.0, double(monitorWidth) / settings.width, double(monitorHeight) / settings.height});
            int width = int(std::lround(settings.width * scale)), height = int(std::lround(settings.height * scale));
            constexpr int ScreenSizeSlack = 4;
            if (monitorWidth - width <= ScreenSizeSlack && monitorHeight - height <= ScreenSizeSlack) return monitor;
            int x = monitor.left + (monitorWidth - width) / 2, y = monitor.top + (monitorHeight - height) / 2;
            return {x, y, x + width, y + height};
        }

        BOOL WINAPI SetPos(HWND window, HWND after, int x, int y, int width, int height, UINT flags)
        {
            if (window == game) {
                auto place = Placement(window);
                x = place.left;
                y = place.top;
                width = place.right - place.left;
                height = place.bottom - place.top;
                flags &= ~(SWP_NOSIZE | SWP_NOMOVE);
            }
            return setPos.stdcall<BOOL>(window, after, x, y, width, height, flags);
        }

        LONG WINAPI SetLong(HWND window, int index, LONG value)
        {
            if (window == game && index == GWL_STYLE) value = LONG(WS_POPUP | (DWORD(value) & WS_VISIBLE));
            return setLong.stdcall<LONG>(window, index, value);
        }

        HWND WINAPI Create(DWORD exStyle, LPCSTR className, LPCSTR title, DWORD style, int x, int y, int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
        {
            HWND window = create.stdcall<HWND>(exStyle, className, title, style, x, y, width, height, parent, menu, instance, param);
            if (!game && window && !parent && (style & WS_CAPTION) == WS_CAPTION) {
                game = window;
                SetWindowLongA(window, GWL_STYLE, LONG(style));
                SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOZORDER);
            }
            return window;
        }

        bool Install()
        {
            auto user32 = GetModuleHandleW(L"user32.dll");
            create = safetyhook::create_inline(GetProcAddress(user32, "CreateWindowExA"), &Create);
            setLong = safetyhook::create_inline(GetProcAddress(user32, "SetWindowLongA"), &SetLong);
            setPos = safetyhook::create_inline(GetProcAddress(user32, "SetWindowPos"), &SetPos);
            return create && setLong && setPos;
        }
    }

    namespace Screen
    {
        constexpr int WidthOffset = 0x14, HeightOffset = 0x18, FullscreenOffset = 0x2D;
        std::uint8_t* device = nullptr;

        void DeviceSettingsCopied(safetyhook::Context&)
        {
            *reinterpret_cast<int*>(device + WidthOffset) = settings.width;
            *reinterpret_cast<int*>(device + HeightOffset) = settings.height;
            device[FullscreenOffset] = 0;
        }

        void OptionsApplied(safetyhook::Context& ctx)
        {
            ctx.eax = settings.width;
            ctx.esi = settings.height;
            ctx.ecx &= ~0xFFu;
        }

        bool Install()
        {
            auto copied = Code::FindOne("Device settings", "8B 75 08 B9 0D 00 00 00 BF ?? ?? ?? ?? F3 A5 83 3D");
            auto options = Code::FindOne("Options menu", "8B 70 04 8B 00 38 0D ?? ?? ?? ?? 75 18 39 05");
            if (!copied || !options) return false;
            device = Code::Operand<std::uint8_t>(copied + 9);
            return Code::Hook(copied + 15, &DeviceSettingsCopied) && Code::Hook(options + 5, &OptionsApplied);
        }
    }

    namespace Camera
    {
        void Perspective(safetyhook::Context& ctx)
        {
            auto& fov = Code::Stack<float>(ctx, 8);
            auto& aspect = Code::Stack<float>(ctx, 12);
            if (std::fabs(aspect - WideAspect) > 0.01f || fov >= 3.1f) return;
            fov = 2.0f * std::atan(std::tan(fov * 0.5f) * TallerThanCanvas() * settings.fov);
            aspect = Aspect();
        }

        bool Install()
        {
            auto perspective = Code::FindOne("Perspective", "55 8B EC 83 EC 3C 8B 45 08 D9 45 0C 89 45 F4 D9 5D CC D9 45 10");
            return perspective && Code::Hook(perspective, &Perspective);
        }
    }

    namespace Canvas
    {
        void Orthographic(safetyhook::Context& ctx)
        {
            auto* sides = &Code::Stack<float>(ctx, 8);
            if (std::fabs(sides[0]) != CanvasHalfWidth || std::fabs(sides[2]) != CanvasHalfHeight) return;
            sides[0] *= WiderThanCanvas();
            sides[1] *= WiderThanCanvas();
            sides[2] *= TallerThanCanvas();
            sides[3] *= TallerThanCanvas();
        }

        void WorldPositionProjected(safetyhook::Context& ctx)
        {
            auto* position = reinterpret_cast<float*>(ctx.eax);
            position[0] *= WiderThanCanvas();
            position[1] *= TallerThanCanvas();
        }

        bool Install()
        {
            auto ortho = Code::FindOne("Orthographic", "55 8B EC 83 EC 54 8B 45 08 D9 45 0C D9 5D B4");
            auto project = Code::FindOne("World to canvas", "D9 05 ?? ?? ?? ?? 8B 45 08 D9 44 24 3C 83 C4 04 D9 C0 DE CA D9 C9 D9 18 D9 05 ?? ?? ?? ?? D9 44 24 3C D9 C0 DE CA D9 C9 D9 58 04 D9 EE");
            constexpr int StoredOffset = 43;
            return ortho && project && Code::Hook(ortho, &Orthographic) && Code::Hook(project + StoredOffset, &WorldPositionProjected);
        }
    }

    namespace Intro
    {
        constexpr std::uintptr_t ZeroFlag = 0x40;
        constexpr int VoiceChosenState = 11;

        bool logosShowing = true;

        void LogosStart(safetyhook::Context& ctx)
        {
            if (settings.skipIntro) ctx.eflags &= ~ZeroFlag;
        }

        void TitleStart(safetyhook::Context& ctx)
        {
            logosShowing = false;
            if (settings.skipIntro) ctx.eflags |= ZeroFlag;
        }

        bool Install()
        {
            auto logos = Code::FindOne("Logos", "8B 41 28 32 D2 38 10 74 11 83 79 18 FF 75 1B C7 41 18 06 00 00 00");
            auto movie = Code::FindOne("Opening movie", "8B 4E 28 83 79 08 00 75 13 83 7E 18 FF 75 1E C7 46 18 03 00 00 00");
            return logos && movie && Code::Hook(logos + 7, &LogosStart) && Code::Hook(movie + 7, &TitleStart);
        }
    }

    namespace FullScreenQuads
    {
        constexpr int QuadCorners = 4;
        constexpr int MaxStride = 64;
        constexpr float EdgeTolerance = 0.004f;
        constexpr int TintRegister = 4;
        constexpr int MaxRegisters = 256;

        struct Matrix { float m[4][4]; };

        Matrix transform{};
        float tint[4]{1, 1, 1, 1};
        bool movieIsNext = false;
        bool drawsToCanvasTexture = false;
        const std::uint32_t* formatStrides = nullptr;
        IDirect3DDevice9** device = nullptr;

        void ViewportSet(safetyhook::Context& ctx)
        {
            ReloadChangedSettings();
            float width = float(Code::Stack<int>(ctx, 12)), height = float(Code::Stack<int>(ctx, 16));
            drawsToCanvasTexture = height > 0 && std::fabs(width / height - WideAspect) < 0.01f;
        }

        bool IsCanvasProjection(const Matrix& matrix)
        {
            constexpr float CanvasDepthScale = 1e-3f, CanvasDepthCentre = 0.5f;
            auto& m = matrix.m;
            return m[0][3] == 0 && m[1][3] == 0 && m[2][3] == 0 && m[3][3] == 1
                && std::fabs(m[2][2]) < CanvasDepthScale && std::fabs(m[3][2] - CanvasDepthCentre) < 0.1f;
        }

        Matrix StretchedToScreen(Matrix matrix)
        {
            for (auto& row : matrix.m) {
                row[0] *= WiderThanCanvas();
                row[1] *= TallerThanCanvas();
            }
            return matrix;
        }

        void ConstantsUploaded(safetyhook::Context& ctx)
        {
            auto firstRegister = Code::Stack<int>(ctx, 4);
            auto& data = Code::Stack<const float*>(ctx, 8);
            auto registerCount = Code::Stack<int>(ctx, 12);
            if (firstRegister <= TintRegister && firstRegister + registerCount > TintRegister)
                std::memcpy(tint, data + (TintRegister - firstRegister) * 4, sizeof(tint));
            if (firstRegister != 0 || registerCount < 4) return;
            std::memcpy(&transform, data, sizeof(transform));
            if (!drawsToCanvasTexture || registerCount > MaxRegisters || !IsCanvasProjection(transform)) return;

            transform = StretchedToScreen(transform);
            static float adjusted[MaxRegisters * 4];
            std::memcpy(adjusted, data, registerCount * 4 * sizeof(float));
            std::memcpy(adjusted, &transform, sizeof(transform));
            data = adjusted;
        }

        void MovieTexturesBound(safetyhook::Context&) { movieIsNext = true; }

        bool IsFlat()
        {
            auto& m = transform.m;
            return m[0][1] == 0 && m[0][3] == 0 && m[1][0] == 0 && m[1][3] == 0 && m[3][3] == 1 && m[0][0] != 0 && m[1][1] != 0;
        }

        struct Axis
        {
            float scale, offset, canvasEdge, low = FLT_MAX, high = -FLT_MAX;

            float OnScreen(float position) const { return position * scale + offset; }
            void Include(float position)
            {
                low = std::min(low, OnScreen(position));
                high = std::max(high, OnScreen(position));
            }
            bool TouchesLow() const { return low <= -canvasEdge + EdgeTolerance; }
            bool TouchesHigh() const { return high >= canvasEdge - EdgeTolerance; }
            bool CoversCanvas() const { return TouchesLow() && TouchesHigh(); }
            bool IsHalfCanvas() const
            {
                return (TouchesLow() && std::fabs(high) < EdgeTolerance) || (TouchesHigh() && std::fabs(low) < EdgeTolerance);
            }
            bool IsAtLow(float position) const { return OnScreen(position) <= low + EdgeTolerance; }
            bool IsAtHigh(float position) const { return OnScreen(position) >= high - EdgeTolerance; }
            float ToMesh(float onScreen) const { return (onScreen - offset) / scale; }
            float StretchedLow() const { return ToMesh(TouchesLow() ? std::min(low / canvasEdge, -1.0f) : low); }
            float StretchedHigh() const { return ToMesh(TouchesHigh() ? std::max(high / canvasEdge, 1.0f) : high); }
            float ScreenLow() const { return ToMesh(std::min(low, -1.0f)); }
            float ScreenHigh() const { return ToMesh(std::max(high, 1.0f)); }
        };

        D3DSURFACE_DESC BoundTexture()
        {
            D3DSURFACE_DESC surface{};
            IDirect3DBaseTexture9* texture = nullptr;
            if (FAILED((*device)->GetTexture(0, &texture)) || !texture) return surface;
            if (texture->GetType() == D3DRTYPE_TEXTURE) static_cast<IDirect3DTexture9*>(texture)->GetLevelDesc(0, &surface);
            texture->Release();
            return surface;
        }

        enum class Picture { Background, Overlay, TintedCapture };

        Picture CurrentPicture()
        {
            auto surface = BoundTexture();
            bool white = tint[0] == 1 && tint[1] == 1 && tint[2] == 1;
            if (surface.Usage & D3DUSAGE_RENDERTARGET) return white ? Picture::Background : Picture::TintedCapture;
            return surface.Format == D3DFMT_DXT1 && !Intro::logosShowing ? Picture::Background : Picture::Overlay;
        }

        struct Mesh
        {
            const std::uint8_t* vertices;
            const std::uint16_t* indices;
            int format;
            int vertexCount;
            int indexCount;
            D3DPRIMITIVETYPE type;
        };

        bool IsCounterClockwise(const Mesh& mesh, int stride, const Axis& x, const Axis& y)
        {
            auto at = [&](int corner) {
                auto* position = reinterpret_cast<const float*>(mesh.vertices + mesh.indices[corner] * stride);
                return std::pair{x.OnScreen(position[0]), y.OnScreen(position[1])};
            };
            auto [ax, ay] = at(0);
            auto [bx, by] = at(1);
            auto [cx, cy] = at(2);
            return (bx - ax) * (cy - ay) - (cx - ax) * (by - ay) > 0;
        }

        void StretchToScreen(Mesh& mesh, const std::uint8_t* const (&corner)[2][2], int stride, const Axis& x, const Axis& y)
        {
            alignas(16) static std::uint8_t vertices[QuadCorners * MaxStride];
            std::memcpy(vertices, mesh.vertices, QuadCorners * stride);
            for (int row = 0; row < 2; ++row) {
                for (int column = 0; column < 2; ++column) {
                    auto* position = reinterpret_cast<float*>(vertices + (corner[row][column] - mesh.vertices));
                    position[0] = column ? x.StretchedHigh() : x.StretchedLow();
                    position[1] = row ? y.StretchedHigh() : y.StretchedLow();
                }
            }
            mesh.vertices = vertices;
        }

        bool IsIllustration(const Axis& x, const Axis& y)
        {
            constexpr float ProportionTolerance = 0.03f, ThinnestIllustration = 0.33f;
            auto surface = BoundTexture();
            if (!surface.Width || !surface.Height) return false;
            float picture = float(surface.Width) / float(surface.Height);
            float drawn = (x.high - x.low) * Aspect() / (y.high - y.low);
            bool thin = std::min(picture, 1 / picture) < ThinnestIllustration;
            return !thin && std::fabs(drawn / picture - 1) < ProportionTolerance;
        }

        void MoveToBottomEdge(Mesh& mesh, int stride, const Axis& y)
        {
            alignas(16) static std::uint8_t vertices[QuadCorners * MaxStride];
            std::memcpy(vertices, mesh.vertices, QuadCorners * stride);
            float gap = std::max(y.low + 1.0f, 0.0f);
            for (int i = 0; i < QuadCorners; ++i) {
                auto* position = reinterpret_cast<float*>(vertices + i * stride);
                position[1] = y.ToMesh(y.OnScreen(position[1]) - gap);
            }
            mesh.vertices = vertices;
        }

        void SampleInsideEdge(std::uint8_t* vertex, const std::uint8_t* opposite, int stride)
        {
            constexpr float Inset = 0.001f;
            constexpr int SmallestTexturedVertex = 20;
            if (stride < SmallestTexturedVertex) return;
            int coordinates = stride - 2 * int(sizeof(float));
            auto* own = reinterpret_cast<float*>(vertex + coordinates);
            auto* other = reinterpret_cast<const float*>(opposite + coordinates);
            for (int i = 0; i < 2; ++i) own[i] += (other[i] - own[i]) * Inset;
        }

        void ExtendEdgesToScreen(Mesh& mesh, const std::uint8_t* const (&corner)[2][2], int stride, const Axis& x, const Axis& y)
        {
            constexpr int Lines = 4, Cells = Lines - 1, IndicesPerCell = 6;
            alignas(16) static std::uint8_t vertices[Lines * Lines * MaxStride];
            static std::uint16_t indices[Cells * Cells * IndicesPerCell];
            const float columns[Lines]{x.ScreenLow(), x.ToMesh(x.low), x.ToMesh(x.high), x.ScreenHigh()};
            const float rows[Lines]{y.ScreenLow(), y.ToMesh(y.low), y.ToMesh(y.high), y.ScreenHigh()};
            for (int row = 0; row < Lines; ++row) {
                for (int column = 0; column < Lines; ++column) {
                    auto* vertex = vertices + (row * Lines + column) * stride;
                    std::memcpy(vertex, corner[row / 2][column / 2], stride);
                    SampleInsideEdge(vertex, corner[1 - row / 2][1 - column / 2], stride);
                    reinterpret_cast<float*>(vertex)[0] = columns[column];
                    reinterpret_cast<float*>(vertex)[1] = rows[row];
                }
            }
            bool counterClockwise = IsCounterClockwise(mesh, stride, x, y);
            auto* next = indices;
            for (int row = 0; row < Cells; ++row) {
                for (int column = 0; column < Cells; ++column) {
                    auto first = std::uint16_t(row * Lines + column);
                    const int offsets[IndicesPerCell]{0, 1, Lines, Lines, 1, Lines + 1};
                    for (int i = 0; i < IndicesPerCell; ++i) *next++ = std::uint16_t(first + offsets[counterClockwise ? i : IndicesPerCell - 1 - i]);
                }
            }
            mesh = {vertices, indices, mesh.format, Lines * Lines, int(std::size(indices)), D3DPT_TRIANGLELIST};
        }

        void DrawMesh(safetyhook::Context& ctx)
        {
            if (std::exchange(movieIsNext, false) || drawsToCanvasTexture) return;
            auto& mesh = Code::Stack<Mesh>(ctx, 4);
            constexpr int WordsPerFormat = 7;
            int stride = int(formatStrides[mesh.format * WordsPerFormat]);
            if (mesh.vertexCount != QuadCorners || stride > MaxStride || !IsFlat()) return;

            Axis x{transform.m[0][0], transform.m[3][0], 1.0f / WiderThanCanvas()};
            Axis y{transform.m[1][1], transform.m[3][1], 1.0f / TallerThanCanvas()};
            auto position = [&](int i) { return reinterpret_cast<const float*>(mesh.vertices + i * stride); };
            for (int i = 0; i < QuadCorners; ++i) {
                x.Include(position(i)[0]);
                y.Include(position(i)[1]);
            }
            bool coversBoth = x.CoversCanvas() && y.CoversCanvas();
            bool isQuarter = x.IsHalfCanvas() && y.IsHalfCanvas();
            if (!x.CoversCanvas() && !y.CoversCanvas() && !isQuarter) return;

            const std::uint8_t* corner[2][2]{};
            for (int i = 0; i < QuadCorners; ++i) {
                bool right = x.IsAtHigh(position(i)[0]), top = y.IsAtHigh(position(i)[1]);
                if ((right || x.IsAtLow(position(i)[0])) && (top || y.IsAtLow(position(i)[1]))) corner[top][right] = mesh.vertices + i * stride;
            }
            if (!corner[0][0] || !corner[0][1] || !corner[1][0] || !corner[1][1]) return;
            auto picture = CurrentPicture();
            if (picture == Picture::TintedCapture) return;
            if (picture == Picture::Overlay && !coversBoth && !isQuarter && IsIllustration(x, y)) {
                if (y.CoversCanvas()) MoveToBottomEdge(mesh, stride, y);
                return;
            }
            if (!coversBoth || picture == Picture::Background) StretchToScreen(mesh, corner, stride, x, y);
            else ExtendEdgesToScreen(mesh, corner, stride, x, y);
        }

        struct Model
        {
            std::uint8_t header[0x10];
            int vertexCount;
        };

        SafetyHookInline drawModel;

        bool IsLightSheet(const Model& model)
        {
            constexpr int MaxVertices = 9;
            constexpr UINT MaxGradientSize = 64;
            if (model.vertexCount > MaxVertices || drawsToCanvasTexture || !IsCanvasProjection(transform)) return false;
            auto surface = BoundTexture();
            return surface.Format == D3DFMT_DXT1 && surface.Width <= MaxGradientSize && surface.Height <= MaxGradientSize;
        }

        void __fastcall DrawModel(const Model* model)
        {
            if (!IsLightSheet(*model)) { drawModel.unsafe_fastcall(model); return; }
            constexpr int MatrixRegisters = 4;
            auto stretched = StretchedToScreen(transform);
            (*device)->SetVertexShaderConstantF(0, &stretched.m[0][0], MatrixRegisters);
            drawModel.unsafe_fastcall(model);
            (*device)->SetVertexShaderConstantF(0, &transform.m[0][0], MatrixRegisters);
        }

        bool Install()
        {
            auto model = Code::FindOne("Model draw", "A1 ?? ?? ?? ?? 8B 10 8B 92 48 01 00 00 56 8B 71 2C 56 8B 71 10 8B 49 28");
            auto viewport = Code::FindOne("Viewport", "55 8B EC 83 E4 F8 83 EC 30 A1 ?? ?? ?? ?? 33 C4 89 44 24 2C 8B 45 08 D9 45 18 8B 4D 0C D9 5C 24 24");
            auto upload = Code::FindOne("Matrix upload", "A1 ?? ?? ?? ?? 8B 08 56 8B 35 ?? ?? ?? ?? C1 EA 04 52 8B 55 0C 52 8B 55 08 0F B6 14 16 52 50 8B 81 78 01 00 00 FF D0");
            auto movie = Code::FindOne("Movie textures", "8B 15 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8B 08 52 6A 00 50 8B 81 04 01 00 00 FF D0 8B 15 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8B 08 52 6A 01 50");
            auto mesh = Code::FindOne("Mesh draw", "55 8B EC 83 7D 18 00 0F 84 ?? ?? ?? ?? 53 56 57 8B 7D 10 8D 04 FD 00 00 00 00 2B C7 8B 1C 85");
            if (!model || !viewport || !upload || !movie || !mesh) return false;
            constexpr int UploadCallOffset = 37, StridesOffset = 31;
            device = Code::Operand<IDirect3DDevice9*>(upload + 1);
            formatStrides = Code::Operand<std::uint32_t>(mesh + StridesOffset);
            drawModel = safetyhook::create_inline(model, &DrawModel);
            return drawModel && Code::Hook(viewport, &ViewportSet) && Code::Hook(upload + UploadCallOffset, &ConstantsUploaded) && Code::Hook(movie, &MovieTexturesBound) && Code::Hook(mesh, &DrawMesh);
        }
    }

    namespace BattleHud
    {
        enum class Side { Left = -1, Middle = 0, Right = 1 };

        struct Widget
        {
            const char* name;
            Side side;
            const char* pattern;
            void(__fastcall* draw)(void* self);
            SafetyHookInline original;
        };

        thread_local const Widget* drawing = nullptr;
        thread_local bool composingPanel = false;
        thread_local bool effectMoved = false;

        template <int Index> void __fastcall Draw(void* self);

        Widget widgets[]{
            {"Party status", Side::Left, "55 8B EC 83 E4 F0 81 EC 34 01 00 00 A1 ?? ?? ?? ?? 33 C4 89 84 24 30 01 00 00 53 8B D9 80 BB 82 17 00 00 00", &Draw<0>},
            {"Combo", Side::Right, "55 8B EC 83 E4 F8 51 80 79 58 00 53 56 57 74 1B 8D 71 30 BB 02 00 00 00", &Draw<1>},
            {"Gauges", Side::Right, "55 8B EC 83 E4 F0 83 EC 74 80 3D ?? ?? ?? ?? 00 53 8B 1D ?? ?? ?? ?? 56 8B F1 57 89 74 24 10 74 1D", &Draw<2>},
            {"Arte name", Side::Middle, "55 8B EC 83 E4 F0 81 EC A4 00 00 00 80 3D ?? ?? ?? ?? 00 53 56 57 8B D9 74 22", &Draw<3>},
        };

        template <int Index> void __fastcall Draw(void* self)
        {
            drawing = &widgets[Index];
            widgets[Index].original.unsafe_fastcall(self);
            drawing = nullptr;
        }

        bool ReachesEdges()
        {
            return settings.hudLayout == Edges || (settings.hudLayout == EdgesUnlessWide && Aspect() < WideAspect);
        }

        void MoveToEdge(float* position, Side side)
        {
            if (!ReachesEdges()) return;
            position[0] += int(side) * CanvasHalfWidth * (WiderThanCanvas() - 1);
            position[1] += std::copysign(CanvasHalfHeight * (TallerThanCanvas() - 1), position[1]);
        }

        void MoveMatrix(std::uintptr_t matrix)
        {
            constexpr int Translation = 12;
            if (drawing && !composingPanel) MoveToEdge(reinterpret_cast<float*>(matrix) + Translation, drawing->side);
        }

        void SpritePlaced(safetyhook::Context& ctx) { if (!effectMoved) MoveMatrix(ctx.eax); }

        void EffectPlaced(safetyhook::Context& ctx)
        {
            constexpr int EffectMatrix = 0x100;
            MoveMatrix(ctx.ebx + EffectMatrix);
            effectMoved = true;
        }

        void EffectDrawn(safetyhook::Context&) { effectMoved = false; }

        void PanelComposeStarted(safetyhook::Context&) { composingPanel = true; }
        void PanelComposeEnded(safetyhook::Context&) { composingPanel = false; }

        void PortraitPositionRead(safetyhook::Context& ctx) { MoveToEdge(reinterpret_cast<float*>(ctx.eax), Side::Left); }

        void MenuCursorPlaced(safetyhook::Context& ctx) { MoveToEdge(&Code::Stack<float>(ctx, 0x1C), Side::Left); }

        bool Install()
        {
            struct { const char* name; const char* pattern; int offset; safetyhook::MidHookFn handler; std::uint8_t* address = nullptr; } hooks[]{
                {"Sprite matrix", "B9 10 00 00 00 8B F8 F3 A5 8B 4D FC 89 50 40 8B 55 F8 89 58 44 5B 5F 89 50 48 89 48 4C", 9, &SpritePlaced},
                {"Effect matrix", "8B 5B 18 8D BB 00 01 00 00 D9 5D 1C F3 A5 8B CB E8", 14, &EffectPlaced},
                {"Effect end", "F3 A5 8B CB E8 ?? ?? ?? ?? 5F 5E 5B 8B E5 5D C2 18 00", 9, &EffectDrawn},
                {"Panel compose start", "8D 54 24 3C D9 54 24 44 D9 EE D9 5C 24 48 D9 1C 24 52 E8", 0, &PanelComposeStarted},
                {"Panel compose end", "8D 94 24 E0 00 00 00 52 8D 44 24 4C 50 E8", 0, &PanelComposeEnded},
                {"Portrait position", "8B 51 18 8B 49 1C 5F 5E 89 10 89 48 04 5B 5D C2 08 00", 13, &PortraitPositionRead},
                {"Menu cursor", "D9 44 24 1C D9 5C 24 30 83 C4 0C D9 44 24 14 8D 54 24 24 52", 0, &MenuCursorPlaced},
            };
            std::uint8_t* draws[std::size(widgets)]{};
            for (auto& hook : hooks)
                if (!(hook.address = Code::FindOne(hook.name, hook.pattern))) return false;
            for (std::size_t i = 0; i < std::size(widgets); ++i)
                if (!(draws[i] = Code::FindOne(widgets[i].name, widgets[i].pattern))) return false;
            for (std::size_t i = 0; i < std::size(widgets); ++i)
                if (!(widgets[i].original = safetyhook::create_inline(draws[i], widgets[i].draw))) return false;
            for (auto& hook : hooks)
                if (!Code::Hook(hook.address + hook.offset, hook.handler)) return false;
            return true;
        }
    }

    namespace Pointer
    {
        SafetyHookInline getMouseState;
        std::uint8_t* cameraRead = nullptr;

        int ToCanvas(int at, int size, float scale) { return int(std::lround(size * 0.5f + (at - size * 0.5f) * scale)); }

        std::uint32_t __cdecl GetMouseState(int* x, int* y)
        {
            auto buttons = getMouseState.unsafe_ccall<std::uint32_t>(x, y);
            if (_ReturnAddress() == cameraRead) return buttons;
            if (x) *x = ToCanvas(*x, settings.width, WiderThanCanvas());
            if (y) *y = ToCanvas(*y, settings.height, TallerThanCanvas());
            return buttons;
        }

        bool Install()
        {
            auto camera = Code::FindOne("Mouse camera", "FF 15 ?? ?? ?? ?? 8B 9F 80 20 00 00 8D 97 7C 20 00 00");
            auto sdl = GetModuleHandleW(L"SDL2.dll");
            if (!camera || !sdl) return false;
            constexpr int CallLength = 6;
            cameraRead = camera + CallLength;
            getMouseState = safetyhook::create_inline(GetProcAddress(sdl, "SDL_GetMouseState"), &GetMouseState);
            return bool(getMouseState);
        }
    }

    namespace Voice
    {
        enum Language { Japanese = 0, English = 1 };

        void(__fastcall* choose)(int language) = nullptr;
        std::uintptr_t setNextState = 0;

        void AnswerPrompt(safetyhook::Context& ctx)
        {
            choose(_stricmp(settings.voice.c_str(), "Japanese") == 0 ? Japanese : English);
            ctx.eax = Intro::VoiceChosenState;
            ctx.eip = setNextState;
        }

        bool Install()
        {
            auto prompt = Code::FindOne("Voice prompt", "8B 0D ?? ?? ?? ?? 8B 51 28 80 BA 3C 07 00 00 00 74 13 83 7E 18 FF 75 1E C7 46 18 0A 00 00 00 C6 46 25 00 5E C3 8B 46 10 40 83 7E 18 FF");
            auto answer = Code::FindOne("Voice answer", "33 C9 39 0D ?? ?? ?? ?? 0F 94 C1 E8 ?? ?? ?? ?? 8B 46 10");
            if (!prompt || !answer) return false;
            constexpr int NextStateOffset = 41, CallOffset = 12;
            setNextState = reinterpret_cast<std::uintptr_t>(prompt) + NextStateOffset;
            choose = reinterpret_cast<decltype(choose)>(Memory::GetRelativeAddr(answer + CallOffset));
            return Code::Hook(prompt, &AnswerPrompt);
        }
    }

    void Install()
    {
        if (!Screen::Install() || !Camera::Install() || !Canvas::Install()) {
            spdlog::error("Unsupported game version, the aspect ratio fix is off");
            Code::hooks.clear();
            return;
        }
        if (!Window::Install()) spdlog::error("Borderless window not available");
        if (!FullScreenQuads::Install()) spdlog::error("Full-screen backgrounds not available");
        if (!BattleHud::Install()) spdlog::error("Battle HUD layout not available");
        if (!Pointer::Install()) spdlog::error("Mouse pointer correction not available");
        if (!Intro::Install()) spdlog::error("Intro skip not available");
        if (_stricmp(settings.voice.c_str(), "Ask") != 0 && !Voice::Install()) spdlog::error("Voice selection not available");
        spdlog::info("Ready");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(module);
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (_wcsicmp(std::filesystem::path(path).filename().c_str(), L"Tales of Zestiria.exe") != 0) return TRUE;
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
    OpenLog();
    spdlog::info("{} v{}", FIX_NAME, VERSION_STRING);
    settings = ReadSettings();
    Install();
    return TRUE;
}
