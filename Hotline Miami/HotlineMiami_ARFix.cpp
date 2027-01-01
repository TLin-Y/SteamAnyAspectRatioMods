#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <atomic>
#include <cmath>

#if !defined(_M_IX86)
#error Hotline Miami is a 32-bit game. Compile this project as x86.
#endif

namespace
{
    constexpr const char* FixName = "HotlineMiami_ARFix";
    constexpr const wchar_t* GameExe = L"HotlineGL.exe";

    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path FixFolder;

    struct Settings
    {
        bool enabled = true;
        int width = 0;
        int height = 0;
        std::atomic<double> fov = 1.0;
        std::atomic<bool> scanlines = true;
        std::atomic<int> layout = 2;
    } settings;

    std::filesystem::path IniPath() { return FixFolder / (std::string(FixName) + ".ini"); }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        std::filesystem::path exe(path);
        FixFolder = exe.parent_path();
        return _wcsicmp(exe.filename().c_str(), GameExe) == 0;
    }

    void StartLog()
    {
        try {
            auto logger = spdlog::basic_logger_mt(FixName, (FixFolder / (std::string(FixName) + ".log")).string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    double ClampedFov(double value) { return std::isfinite(value) ? std::clamp(value, 1.0, 3.0) : 1.0; }

    void ReadConfig(bool liveOnly)
    {
        std::ifstream file(IniPath());
        if (!file) { if (!liveOnly) spdlog::warn("INI not found, using defaults"); return; }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        double fov = settings.fov;
        inipp::get_value(ini.sections["View"], "FOV", fov);
        fov = ClampedFov(fov);
        if (fov != settings.fov) spdlog::info("FOV {}", fov);
        settings.fov = fov;
        bool scanlines = settings.scanlines;
        inipp::get_value(ini.sections["View"], "Scanlines", scanlines);
        if (scanlines != settings.scanlines) spdlog::info("Scanlines {}", scanlines);
        settings.scanlines = scanlines;
        int layout = settings.layout;
        inipp::get_value(ini.sections["HUD"], "Layout", layout);
        layout = std::clamp(layout, 0, 2);
        if (layout != settings.layout) spdlog::info("HUD layout {}", layout);
        settings.layout = layout;
        if (liveOnly) return;
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", settings.enabled);
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        spdlog::info("Enabled {}, Resolution {}x{}", settings.enabled, settings.width, settings.height);
    }

    namespace LiveConfig
    {
        ULONGLONG nextCheck = 0;
        FILETIME lastWrite{};

        void Poll()
        {
            const ULONGLONG now = GetTickCount64();
            if (now < nextCheck) return;
            nextCheck = now + 1000;
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (!GetFileAttributesExW(IniPath().c_str(), GetFileExInfoStandard, &data)) return;
            if (CompareFileTime(&data.ftLastWriteTime, &lastWrite) == 0) return;
            const bool first = lastWrite.dwLowDateTime == 0 && lastWrite.dwHighDateTime == 0;
            lastWrite = data.ftLastWriteTime;
            if (!first) ReadConfig(true);
        }
    }

    namespace Code
    {
        struct Range { std::uint8_t* begin = nullptr; std::uint8_t* end = nullptr; };

        Range Section(const char* name)
        {
            auto base = reinterpret_cast<std::uint8_t*>(exeModule);
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
            auto section = IMAGE_FIRST_SECTION(nt);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
                if (std::strncmp(reinterpret_cast<const char*>(section->Name), name, 8) == 0)
                    return { base + section->VirtualAddress, base + section->VirtualAddress + section->Misc.VirtualSize };
            return {};
        }

        std::vector<std::uint8_t*> Scan(const Range& range, const char* pattern)
        {
            auto bytes = Memory::PatternToBytes(pattern);
            std::vector<std::uint8_t*> hits;
            if (!range.begin || bytes.empty()) return hits;
            for (auto at = range.begin; at + bytes.size() <= range.end; ++at) {
                size_t i = 0;
                while (i < bytes.size() && (bytes[i] < 0 || at[i] == bytes[i])) ++i;
                if (i == bytes.size()) hits.push_back(at);
            }
            return hits;
        }

        std::vector<std::uint8_t*> ScanBytes(const Range& range, const void* data, size_t size)
        {
            std::vector<std::uint8_t*> hits;
            for (auto at = range.begin; range.begin && at + size <= range.end; ++at)
                if (std::memcmp(at, data, size) == 0) hits.push_back(at);
            return hits;
        }

        std::uint8_t* FindOnce(const char* name, const Range& range, const char* pattern)
        {
            auto hits = Scan(range, pattern);
            if (hits.size() == 1) {
                spdlog::info("{} at {:#x}", name, reinterpret_cast<std::uintptr_t>(hits[0]));
                return hits[0];
            }
            spdlog::error("{}: {} matches", name, hits.size());
            return nullptr;
        }

        std::uint8_t* FindOnce(const char* name, const char* pattern) { return FindOnce(name, Section(".text"), pattern); }

        template <typename T> T Read(const std::uint8_t* at) { T value; std::memcpy(&value, at, sizeof(T)); return value; }

        std::uint8_t* CallTarget(std::uint8_t* call) { return call + 5 + Read<std::int32_t>(call + 1); }
    }

    namespace App
    {
        std::uint8_t** instance = nullptr;
        std::uint32_t renderWidthField = 0;
        std::uint32_t renderHeightField = 0;
        std::uint32_t viewManagerField = 0;
        std::uint32_t surfaceTargetField = 0;

        std::uint8_t* Ptr() { return instance ? *instance : nullptr; }
        int RenderWidth() { return Code::Read<int>(Ptr() + renderWidthField); }
        int RenderHeight() { return Code::Read<int>(Ptr() + renderHeightField); }

        bool DrawingToScreen()
        {
            auto app = Ptr();
            if (!app || !viewManagerField || !surfaceTargetField) return false;
            auto manager = *reinterpret_cast<std::uint8_t**>(app + viewManagerField);
            return manager && *reinterpret_cast<std::uint32_t*>(manager + surfaceTargetField) == 0;
        }
    }

    namespace Room
    {
        constexpr const char* BuiltinRegistration =
            "B9 ?? ?? ?? ?? C6 45 FC 03 E8 ?? ?? ?? ?? 8D 45 B4 50 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8D 4D B4 51 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8D 55 B4 52 B9";
        constexpr int WidthOperand = 19;
        constexpr int HeightOperand = 33;

        std::uintptr_t widthGlobal = 0;
        std::uintptr_t heightGlobal = 0;

        double Number(std::uintptr_t global)
        {
            auto variant = *reinterpret_cast<std::uint8_t**>(global + 4);
            if (!variant) return 0;
            const auto type = *reinterpret_cast<std::uint32_t*>(variant + 4);
            if (type == 1) return *reinterpret_cast<int*>(variant + 8);
            if (type == 0) return *reinterpret_cast<double*>(variant + 8);
            return 0;
        }

        double Width() { return Number(widthGlobal); }
        double Height() { return Number(heightGlobal); }

        bool Find()
        {
            auto at = Code::FindOnce("Room size registration", BuiltinRegistration);
            if (!at) return false;
            widthGlobal = Code::Read<std::uint32_t>(at + WidthOperand);
            heightGlobal = Code::Read<std::uint32_t>(at + HeightOperand);
            return true;
        }
    }

    namespace RenderSize
    {
        constexpr const char* FitPattern =
            "8B 9E ?? ?? ?? ?? 57 8B FB 89 7D FC DB 45 FC 89 BE ?? ?? ?? ?? D9 5D FC D9 45 FC DD 05 ?? ?? ?? ?? D8 F9 "
            "DD 05 ?? ?? ?? ?? DC C1 D9 C9 E8 ?? ?? ?? ?? D9 E8 D9 9E ?? ?? ?? ?? D1 FF 89 7D FC DB 45 FC 89 45 F8 89 86";
        constexpr int WindowWidthOperand = 2;
        constexpr int RenderWidthOperand = 17;
        constexpr int AspectOperand = 29;
        constexpr int StoreHeightOffset = 66;
        constexpr int RenderHeightOperand = 71;

        std::uint8_t* site = nullptr;
        std::uint32_t windowHeightField = 0;
        SafetyHookMid hook;

        bool Find()
        {
            site = Code::FindOnce("Render size fit", FitPattern);
            if (!site) return false;
            const double aspect = **reinterpret_cast<double* const*>(site + AspectOperand);
            if (std::fabs(aspect - 16.0 / 9.0) > 1e-4) {
                spdlog::error("Render size fit: unexpected aspect {}", aspect);
                return false;
            }
            windowHeightField = Code::Read<std::uint32_t>(site + WindowWidthOperand) + 4;
            App::renderWidthField = Code::Read<std::uint32_t>(site + RenderWidthOperand);
            App::renderHeightField = Code::Read<std::uint32_t>(site + RenderHeightOperand);
            if (App::renderHeightField != App::renderWidthField + 4) {
                spdlog::error("Render size fit: unexpected fields {:#x} {:#x}", App::renderWidthField, App::renderHeightField);
                return false;
            }
            return true;
        }

        bool Install()
        {
            hook = safetyhook::create_mid(site + StoreHeightOffset, [](SafetyHookContext& ctx) {
                ctx.eax = *reinterpret_cast<std::uint32_t*>(ctx.esi + windowHeightField);
            });
            return static_cast<bool>(hook);
        }
    }

    namespace View
    {
        constexpr double DesignWidth = 1200.0 * 1.1377777777777778;
        constexpr double DesignHeight = DesignWidth * 9.0 / 16.0;

        constexpr const char* PortPattern = "8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 89 45 E8 DB 45 E8 DC 65 C4 DC A5 5C FF FF FF E8";
        constexpr const char* PortStores[] = {
            "DC 75 DC 8B 45 EC 89 75 FC DD 5D A8",
            "DC 75 DC 8B 45 EC 89 75 FC DD 9D 5C FF FF FF",
            "DC 75 DC 8B 45 EC 89 75 FC DD 5D B8",
            "DC 75 DC 8B 45 EC 89 75 FC DD 5D C4",
        };
        constexpr const char* CameraPattern =
            "DB 45 E4 8B 7D D4 8B 17 8B 42 04 D9 5D E8 DB 45 A4 8B CF D9 5D E4 D9 45 E4 DC 0D ?? ?? ?? ?? DD 55 A8 "
            "D9 9F C4 00 00 00 FF D0 D9 45 E8 8B 17 D8 75 E4 8B 42 04 8B CF D9 9F C0 00 00 00 FF D0";
        constexpr int CameraAspectCall = 61;
        constexpr const char* CenterPattern =
            "D9 45 E8 DC 0D ?? ?? ?? ?? 8B 5D C0 8D 85 1C FF FF FF 8D B3 ?? ?? ?? ?? 50 D9 5D F0 8B CE D9 45 F0 "
            "DA 45 D8 D9 5D B0 DD 45 A8 D9 E0 D9 5D D8 D9 45 D8 DA 65 D0";

        enum Local : int { PortX = 0x58, PortY = 0xa4, PortW = 0x48, PortH = 0x3c, ViewW = 0x1c, ViewH = 0x5c, ViewX = 0x28, ViewY = 0x30 };

        struct Rect { double x = 0, y = 0, w = 0, h = 0; };

        std::uint8_t* portSite = nullptr;
        std::uint8_t* cameraSite = nullptr;
        SafetyHookMid portHook;
        SafetyHookMid cameraHook;
        bool widened = false;
        float cameraW = 0, cameraH = 0;
        Rect stockPort;
        Rect viewport;

        struct Visible
        {
            bool valid = false;
            int stockW = 0, stockH = 0;
            int offsetX = 0, offsetY = 0;
            int width = 0, height = 0;
            Rect viewport;
        };
        Visible visible;
        std::uint32_t serial = 0;

        double& Real(std::uintptr_t ebp, Local at) { return *reinterpret_cast<double*>(ebp - at); }
        int& Int(std::uintptr_t ebp, Local at) { return *reinterpret_cast<int*>(ebp - at); }

        void Widen(std::uintptr_t ebp, double rtW, double rtH)
        {
            int& vx = Int(ebp, ViewX);
            int& vy = Int(ebp, ViewY);
            int& vw = Int(ebp, ViewW);
            int& vh = Int(ebp, ViewH);
            const double unitPx = stockPort.w / vw / settings.fov;
            const double fullW = rtW / unitPx, fullH = rtH / unitPx;
            const double left = vx + vw / 2.0 - fullW / 2, top = vy + vh / 2.0 - fullH / 2;
            const double cx = vx + vw / 2.0, cy = vy + vh / 2.0;
            const double portW = vw * settings.fov / 2, portH = vh * settings.fov / 2;
            const double minX = std::min(0.0, cx - portW), minY = std::min(0.0, cy - portH);
            const double maxX = std::max(Room::Width(), cx + portW), maxY = std::max(Room::Height(), cy + portH);
            const int nx = int(std::floor(std::max(left, minX))), ny = int(std::floor(std::max(top, minY)));
            const int nw = std::max(vw, int(std::ceil(std::min(left + fullW, maxX))) - nx);
            const int nh = std::max(vh, int(std::ceil(std::min(top + fullH, maxY))) - ny);
            viewport = { (nx - left) * unitPx, (ny - top) * unitPx, nw * unitPx, nh * unitPx };
            visible = { true, vw, vh, nx - vx, ny - vy, nw, nh, viewport };
            cameraW = float(nw);
            cameraH = float(nh);
            vx = nx; vy = ny; vw = nw; vh = nh;
        }

        void FitPort(SafetyHookContext& ctx)
        {
            LiveConfig::Poll();
            ++serial;
            const double rtW = App::RenderWidth(), rtH = App::RenderHeight();
            if (rtW <= 0 || rtH <= 0) return;
            const double k = DesignWidth / rtW;
            double& px = Real(ctx.ebp, PortX);
            double& py = Real(ctx.ebp, PortY);
            double& pw = Real(ctx.ebp, PortW);
            double& ph = Real(ctx.ebp, PortH);
            const Rect design{ px * k, py * k, pw * k, ph * k };
            const double s = std::min(rtW / DesignWidth, rtH / DesignHeight);
            const double ox = (rtW - DesignWidth * s) / 2, oy = (rtH - DesignHeight * s) / 2;
            stockPort = { design.x * s + ox, design.y * s + oy, design.w * s, design.h * s };
            viewport = stockPort;
            widened = std::fabs(design.x) < 1 && std::fabs(design.y) < 1 && std::fabs(design.w - DesignWidth) < 2 &&
                std::fabs(design.h - DesignHeight) < 2 && Int(ctx.ebp, ViewW) > 0 && Int(ctx.ebp, ViewH) > 0;
            if (widened) Widen(ctx.ebp, rtW, rtH);
            else visible.valid = false;
            px = viewport.x; py = viewport.y; pw = viewport.w; ph = viewport.h;
        }

        void SetCamera(SafetyHookContext& ctx)
        {
            if (!widened) return;
            auto camera = reinterpret_cast<std::uint8_t*>(ctx.edi);
            *reinterpret_cast<float*>(camera + 0xc4) = cameraH * 0.5f;
            *reinterpret_cast<float*>(camera + 0xc0) = cameraW / cameraH;
        }

        bool Find()
        {
            portSite = Code::FindOnce("View port", PortPattern);
            if (!portSite) return false;
            const Code::Range before{ portSite - 0x300, portSite };
            for (auto store : PortStores)
                if (Code::Scan(before, store).size() != 1) { spdlog::error("View port: store {} not found once", store); return false; }
            auto getter = Code::CallTarget(portSite + 6);
            if (getter[0] != 0x8B || getter[1] != 0x81 || getter[6] != 0xC3 ||
                Code::Read<std::uint32_t>(getter + 2) != App::renderHeightField) {
                spdlog::error("View port: render height getter mismatch");
                return false;
            }
            App::instance = Code::Read<std::uint8_t**>(portSite + 2);
            cameraSite = Code::FindOnce("View camera", { portSite, portSite + 0x200 }, CameraPattern);
            return cameraSite && Code::FindOnce("View center", { cameraSite, cameraSite + 0x200 }, CenterPattern);
        }

        bool Install()
        {
            portHook = safetyhook::create_mid(portSite, FitPort);
            cameraHook = safetyhook::create_mid(cameraSite + CameraAspectCall, SetCamera);
            return portHook && cameraHook;
        }
    }

    namespace Hud
    {
        constexpr const char* OrthoPattern =
            "55 8B EC 81 EC 9C 00 00 00 8B 0D ?? ?? ?? ?? 56 57 8B B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B F0 A1 ?? ?? ?? ?? "
            "8B 88 ?? ?? ?? ?? E8 ?? ?? ?? ?? DD 45 18 8B 16 D9 5D FC DD 45 20 8B 42 04 D9 5D 1C 8B CE D9 45 1C DC 0D ?? ?? ?? ?? DD 55 A4 D9 9E C4 00 00 00";
        constexpr int ViewManagerOperand = 37;
        constexpr const char* ResetTargetPattern =
            "56 8B F1 83 BE ?? ?? ?? ?? 00 74 ?? A1 ?? ?? ?? ?? 8B 88 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? C7 86 ?? ?? ?? ?? 00 00 00 00 5E C3";
        constexpr int ResetTargetOperand = 5;
        constexpr int ResetManagerOperand = 19;
        constexpr int ResetClearOperand = 41;

        constexpr const char* RectanglePattern =
            "55 8B EC DD 45 18 A1 ?? ?? ?? ?? DD 45 08 83 EC 08 D8 D1 56 8B B0 ?? ?? ?? ?? DF E0 F6 C4 05 7A 05 DD 55 08 "
            "EB 07 D9 C9 DD 55 08 D9 C9 DD 45 20 DD 45 10 D8 D1";
        constexpr const char* GradientRectanglePattern =
            "55 8B EC DD 45 18 A1 ?? ?? ?? ?? DD 45 08 83 EC 54 D8 D1 53 8B 98 ?? ?? ?? ?? 56 57 DF E0 F6 C4 05 7A 04 D9 C0 "
            "EB 02 D9 C1 D9 5D F4 DD 45 20 DD 45 10 D8 D1";

        struct Canvas
        {
            bool active = false;
            std::uint32_t serial = 0;
            double left = 0, top = 0, right = 0, bottom = 0;
            double screenLeft = 0, screenTop = 0, screenRight = 0, screenBottom = 0;
        };

        SafetyHookMid hook;
        SafetyHookMid rectangleHook;
        SafetyHookMid gradientRectangleHook;
        Canvas canvas;

        void Ortho(SafetyHookContext& ctx)
        {
            canvas.active = false;
            auto args = reinterpret_cast<double*>(ctx.esp + 4);
            const auto& port = View::stockPort;
            const auto& vp = View::viewport;
            if (!View::widened || !App::DrawingToScreen() || port.w <= 0 || port.h <= 0 || args[2] <= 0 || args[3] <= 0) return;
            const double ux = args[2] / port.w, uy = args[3] / port.h;
            Canvas c{ true, View::serial, args[0], args[1], args[0] + args[2], args[1] + args[3] };
            args[0] += (vp.x - port.x) * ux;
            args[1] += (vp.y - port.y) * uy;
            args[2] = vp.w * ux;
            args[3] = vp.h * uy;
            c.screenLeft = args[0];
            c.screenTop = args[1];
            c.screenRight = args[0] + args[2];
            c.screenBottom = args[1] + args[3];
            canvas = c;
        }

        void Stretch(double& value, double low, double high, double screenLow, double screenHigh)
        {
            if (value < low - 0.5) value = std::min(value, screenLow);
            else if (value > high + 0.5) value = std::max(value, screenHigh);
        }

        bool Remapping() { return canvas.active && canvas.serial == View::serial && View::widened && App::DrawingToScreen(); }

        bool EdgesX() { return settings.layout == 0; }
        bool EdgesY() { return settings.layout != 1; }

        double Anchor(double value, double low, double high, double screenLow, double screenHigh)
        {
            const double middle = (low + high) / 2, keep = (high - low) * 0.2;
            if (value < middle - keep) return value + (screenLow - low);
            if (value > middle + keep) return value + (screenHigh - high);
            return value;
        }

        void AnchorX(double& x) { if (EdgesX()) x = Anchor(x, canvas.left, canvas.right, canvas.screenLeft, canvas.screenRight); }
        void AnchorY(double& y) { if (EdgesY()) y = Anchor(y, canvas.top, canvas.bottom, canvas.screenTop, canvas.screenBottom); }

        void StretchOrAnchorX(double& x)
        {
            if (x < canvas.left - 0.5 || x > canvas.right + 0.5) Stretch(x, canvas.left, canvas.right, canvas.screenLeft, canvas.screenRight);
            else AnchorX(x);
        }

        void StretchOrAnchorY(double& y)
        {
            if (y < canvas.top - 0.5 || y > canvas.bottom + 0.5) Stretch(y, canvas.top, canvas.bottom, canvas.screenTop, canvas.screenBottom);
            else AnchorY(y);
        }

        void Rectangle(SafetyHookContext& ctx)
        {
            if (!Remapping()) return;
            auto args = reinterpret_cast<double*>(ctx.esp + 4);
            StretchOrAnchorX(args[0]);
            StretchOrAnchorX(args[2]);
            StretchOrAnchorY(args[1]);
            StretchOrAnchorY(args[3]);
        }

        constexpr const char* SpritePositionPattern =
            "55 8B EC 8B 81 C4 18 00 00 D9 45 0C 8B D0 C1 E2 04 2B D0 8B 81 C0 18 00 00 D9 5C D0 48 D9 45 10 8D 04 D0 D9 E0 D9 58 4C 5D C2 0C 00";
        constexpr const char* TextPattern =
            "55 8B EC 8B 45 18 83 78 10 00 74 ?? DD 45 10 50 A1 ?? ?? ?? ?? D9 5D 18 D9 45 18 8B 88 ?? ?? ?? ?? 83 EC 08 D9 5C 24 04 DD 45 08";
        constexpr const char* TextTransformedPattern =
            "55 8B EC 8B 4D 18 83 79 10 00 74 ?? D9 EE DD 45 1C D8 D1 DF E0 F6 C4 05 7B ?? DD 45 24 D8 D2 DF E0 DD DA F6 C4 05 7B ?? DD 45 2C";
        constexpr const char* TrianglePattern =
            "55 8B EC 83 EC 40 A1 ?? ?? ?? ?? 53 56 57 8B B8 ?? ?? ?? ?? 8B CF E8 ?? ?? ?? ?? 8B 5D 38 8B F0 D9 46 0C";

        SafetyHookMid spriteHook;
        SafetyHookMid textHook;
        SafetyHookMid textTransformedHook;
        SafetyHookMid triangleHook;
        Code::Range tiled;

        void SpritePosition(SafetyHookContext& ctx)
        {
            if (settings.layout == 1 || !Remapping()) return;
            const auto caller = *reinterpret_cast<std::uint8_t**>(ctx.esp);
            if (caller >= tiled.begin && caller < tiled.end) return;
            auto& x = *reinterpret_cast<float*>(ctx.esp + 8);
            auto& y = *reinterpret_cast<float*>(ctx.esp + 12);
            double dx = x, dy = y;
            AnchorX(dx);
            AnchorY(dy);
            x = float(dx);
            y = float(dy);
        }

        void Text(SafetyHookContext& ctx)
        {
            if (settings.layout == 1 || !Remapping()) return;
            auto args = reinterpret_cast<double*>(ctx.esp + 4);
            AnchorX(args[0]);
            AnchorY(args[1]);
        }

        void Triangle(SafetyHookContext& ctx)
        {
            if (settings.layout == 1 || !Remapping()) return;
            auto args = reinterpret_cast<double*>(ctx.esp + 4);
            for (int i = 0; i < 6; i += 2) {
                StretchOrAnchorX(args[i]);
                StretchOrAnchorY(args[i + 1]);
            }
        }

        bool Install()
        {
            auto ortho = Code::FindOnce("Ortho projection", OrthoPattern);
            auto reset = Code::FindOnce("Surface reset", ResetTargetPattern);
            if (!ortho || !reset) return false;
            App::viewManagerField = Code::Read<std::uint32_t>(ortho + ViewManagerOperand);
            App::surfaceTargetField = Code::Read<std::uint32_t>(reset + ResetTargetOperand);
            if (Code::Read<std::uint32_t>(reset + ResetManagerOperand) != App::viewManagerField ||
                Code::Read<std::uint32_t>(reset + ResetClearOperand) != App::surfaceTargetField) {
                spdlog::error("Surface reset: field mismatch");
                return false;
            }
            hook = safetyhook::create_mid(ortho, Ortho);
            if (auto rectangle = Code::FindOnce("Draw rectangle", RectanglePattern))
                rectangleHook = safetyhook::create_mid(rectangle, Rectangle);
            if (auto gradient = Code::FindOnce("Draw gradient rectangle", GradientRectanglePattern))
                gradientRectangleHook = safetyhook::create_mid(gradient, Rectangle);
            if (auto sprite = Code::FindOnce("Sprite position", SpritePositionPattern))
                spriteHook = safetyhook::create_mid(sprite, SpritePosition);
            if (auto text = Code::FindOnce("Draw text", TextPattern))
                textHook = safetyhook::create_mid(text, Text);
            if (auto text = Code::FindOnce("Draw text transformed", TextTransformedPattern))
                textTransformedHook = safetyhook::create_mid(text, Text);
            if (auto triangle = Code::FindOnce("Draw triangle", TrianglePattern))
                triangleHook = safetyhook::create_mid(triangle, Triangle);
            return static_cast<bool>(hook);
        }
    }

    namespace SpriteTable
    {
        int Index(const std::string& name)
        {
            std::ifstream wad(FixFolder / "HotlineMiami_GL.wad", std::ios::binary);
            auto u32 = [&wad]() { std::uint32_t value = 0; wad.read(reinterpret_cast<char*>(&value), 4); return value; };
            u32();
            const auto entries = u32();
            std::uint32_t size = 0, offset = 0;
            for (std::uint32_t i = 0; i < entries && wad; ++i) {
                std::string entry(u32(), '\0');
                wad.read(entry.data(), entry.size());
                const auto entrySize = u32(), entryOffset = u32();
                if (entry == "GL/hotline_sprites.bin") { size = entrySize; offset = entryOffset; }
            }
            if (!wad || !size) return -1;
            wad.seekg(wad.tellg() + std::streamoff(offset));
            std::string data(size, '\0');
            if (!wad.read(data.data(), size)) return -1;

            constexpr size_t NameOffset = 56;
            const auto at = data.find(name + '\0');
            if (at == std::string::npos || at < NameOffset) return -1;
            const auto record = reinterpret_cast<const std::uint8_t*>(data.data()) + at - NameOffset;
            const int index = Code::Read<int>(record);
            const auto count = Code::Read<std::uint32_t>(reinterpret_cast<const std::uint8_t*>(data.data()));
            if (index < 0 || std::uint32_t(index) >= count || 4 + 4 * size_t(count) > data.size()) return -1;
            if (Code::Read<int>(reinterpret_cast<const std::uint8_t*>(data.data()) + 4 + 4 * index) < 0) return -1;
            return index;
        }
    }

    namespace TiledSprite
    {
        constexpr const char* DrawPattern =
            "55 8B EC 83 EC 3C 57 8B 7D 08 85 FF 0F 84 ?? ?? ?? ?? 8B CF E8 ?? ?? ?? ?? 85 C0 0F 88 ?? ?? ?? ?? "
            "A1 ?? ?? ?? ?? 8B 88 ?? ?? ?? ?? 56 8B B0 ?? ?? ?? ?? 89 4D 08 6A 00 8B CF E8";
        constexpr int IndexGetterCall = 20;
        constexpr const char* AreaPattern =
            "DA 4B 04 8B 4D 08 D9 5D EC E8 ?? ?? ?? ?? DA 4B 08 8B 47 08 D9 5D FC DB 40 04 D9 5D 08 DB 40 08 D9 5D F4";
        constexpr const char* LoopPattern =
            "D9 45 F0 D9 55 F0 D9 45 F4 D8 45 FC DD 55 DC D8 D1 DF E0 DD D9 F6 C4 41 0F 85 ?? ?? ?? ?? "
            "D9 45 08 D8 45 EC DD 55 E4 D9 45 F8";

        enum Local : int { TileW = 0x8, TileH = -0xc, StartX = -0x8, StartY = -0x10, AreaW = -0x14, AreaH = -0x4 };

        SafetyHookMid drawHook;
        SafetyHookMid loopHook;
        std::uint32_t indexField = 0;
        int scanlines = -1;

        float& At(std::uintptr_t ebp, Local at) { return *reinterpret_cast<float*>(ebp + at); }

        void SkipScanlines(SafetyHookContext& ctx)
        {
            if (settings.scanlines || scanlines < 0) return;
            auto sprite = *reinterpret_cast<std::uint8_t**>(ctx.esp + 4);
            if (!sprite || Code::Read<int>(sprite + indexField) != scanlines) return;
            ctx.eip = *reinterpret_cast<std::uint32_t*>(ctx.esp);
            ctx.esp += 4;
        }

        void CoverScreen(SafetyHookContext& ctx)
        {
            if (!Hud::Remapping()) return;
            const auto& c = Hud::canvas;
            const float tileW = At(ctx.ebp, TileW), tileH = At(ctx.ebp, TileH);
            if (tileW <= 0 || tileH <= 0) return;
            float& x = At(ctx.ebp, StartX);
            float& y = At(ctx.ebp, StartY);
            if (x > c.screenLeft) x -= std::ceil((x - float(c.screenLeft)) / tileW) * tileW;
            if (y > c.screenTop) y -= std::ceil((y - float(c.screenTop)) / tileH) * tileH;
            At(ctx.ebp, AreaW) = std::max(At(ctx.ebp, AreaW), float(c.screenRight));
            At(ctx.ebp, AreaH) = std::max(At(ctx.ebp, AreaH), float(c.screenBottom));
        }

        bool Install()
        {
            auto draw = Code::FindOnce("Draw sprite tiled", DrawPattern);
            if (!draw) return false;
            const Code::Range body{ draw, draw + 0x400 };
            Hud::tiled = body;
            auto area = Code::FindOnce("Draw sprite tiled area", body, AreaPattern);
            auto loop = Code::FindOnce("Draw sprite tiled loop", body, LoopPattern);
            auto getter = Code::CallTarget(draw + IndexGetterCall);
            if (!area || !loop || getter[0] != 0x8B || getter[1] != 0x41 || getter[3] != 0xC3) {
                spdlog::error("Draw sprite tiled: layout mismatch");
                return false;
            }
            indexField = getter[2];
            scanlines = SpriteTable::Index("Interface/sprScanlines");
            if (scanlines < 0) spdlog::warn("Scanlines sprite not found");
            else spdlog::info("Scanlines sprite {}", scanlines);
            drawHook = safetyhook::create_mid(draw, SkipScanlines);
            loopHook = safetyhook::create_mid(loop, CoverScreen);
            return drawHook && loopHook;
        }
    }

    namespace Splash
    {
        constexpr const char* DrawPattern =
            "55 8B EC 83 EC 08 56 8B F1 8B 06 85 C0 0F 88 ?? ?? ?? ?? 83 F8 01 0F 8D ?? ?? ?? ?? 8B 4C 86 04 57 6A 00 6A 00 E8";
        constexpr int ShownOffset = 28;
        constexpr int WidthGetterCall = 72;
        constexpr const char* DoneEpilogue = "5F 5E 8B E5 5D C2 04 00";

        SafetyHookMid beginHook;
        SafetyHookMid endHook;
        int savedWidth = 0, savedHeight = 0;

        int& Field(std::uint32_t offset) { return *reinterpret_cast<int*>(App::Ptr() + offset); }

        void Begin(SafetyHookContext&)
        {
            const int w = App::RenderWidth(), h = App::RenderHeight();
            if (w <= 0 || h <= 0) return;
            savedWidth = w;
            savedHeight = h;
            const double fitW = std::min(double(w), h * 16.0 / 9.0);
            Field(App::renderWidthField) = int(std::lround(fitW));
            Field(App::renderHeightField) = int(std::lround(fitW * 9.0 / 16.0));
        }

        void End(SafetyHookContext&)
        {
            if (!savedWidth) return;
            Field(App::renderWidthField) = savedWidth;
            Field(App::renderHeightField) = savedHeight;
            savedWidth = savedHeight = 0;
        }

        bool Install()
        {
            auto draw = Code::FindOnce("Splash draw", DrawPattern);
            if (!draw) return false;
            auto done = Code::FindOnce("Splash draw end", { draw, draw + 0x100 }, DoneEpilogue);
            auto getter = draw[WidthGetterCall] == 0xE8 ? Code::CallTarget(draw + WidthGetterCall) : nullptr;
            if (!done || !getter || getter[0] != 0x8B || getter[1] != 0x81 || getter[6] != 0xC3 ||
                Code::Read<std::uint32_t>(getter + 2) != App::renderWidthField) {
                spdlog::error("Splash draw: layout mismatch");
                return false;
            }
            beginHook = safetyhook::create_mid(draw + ShownOffset, Begin);
            endHook = safetyhook::create_mid(done, End);
            return beginHook && endHook;
        }
    }

    namespace Mouse
    {
        constexpr const char* MapPattern =
            "A1 ?? ?? ?? ?? 8B 88 ?? ?? ?? ?? 8B 90 ?? ?? ?? ?? 8B 45 84 89 4D 88 8B 88 ?? ?? ?? ?? 89 4D B0 DB 45 B0 89 55 80 "
            "8B 90 ?? ?? ?? ?? DA 75 88 89 55 84 8B 35 ?? ?? ?? ?? 8B 1E D9 5D B0 DB 45 84 DA 75 80 D9 5D 88 "
            "DB 45 B4 D8 4D B0 DA 45 A4 D9 5D B0 DB 45 90 D8 4D 88 DA 45 9C";
        constexpr int MapOffset = 70;

        enum Local : int { FracX = 0x50, FracY = 0x78, ViewW = 0x4c, ViewX = 0x5c, ViewH = 0x70, ViewY = 0x64 };

        SafetyHookMid hook;

        float& Frac(std::uintptr_t ebp, Local at) { return *reinterpret_cast<float*>(ebp - at); }
        int& Int(std::uintptr_t ebp, Local at) { return *reinterpret_cast<int*>(ebp - at); }

        void Map(SafetyHookContext& ctx)
        {
            const auto& v = View::visible;
            if (!v.valid || v.viewport.w <= 0 || v.viewport.h <= 0) return;
            if (Int(ctx.ebp, ViewW) != v.stockW || Int(ctx.ebp, ViewH) != v.stockH) return;
            const double rtW = App::RenderWidth(), rtH = App::RenderHeight();
            float& fx = Frac(ctx.ebp, FracX);
            float& fy = Frac(ctx.ebp, FracY);
            fx = float(std::clamp((fx * rtW - v.viewport.x) / v.viewport.w, 0.0, 1.0));
            fy = float(std::clamp((fy * rtH - v.viewport.y) / v.viewport.h, 0.0, 1.0));
            Int(ctx.ebp, ViewX) += v.offsetX;
            Int(ctx.ebp, ViewY) += v.offsetY;
            Int(ctx.ebp, ViewW) = v.width;
            Int(ctx.ebp, ViewH) = v.height;
        }

        constexpr const char* WindowMousePattern =
            "55 8B EC 83 EC 0C A1 ?? ?? ?? ?? 8B 88 ?? ?? ?? ?? 8B 80 ?? ?? ?? ?? 8B 80 ?? ?? ?? ?? 89 45 FC 85 C0 89 4D F4 "
            "C7 45 F8 00 00 00 00 8D 45 FC 7F 03 8D 45 F8 3B 08 7D 03 8D 45 F4 DB 00 8B E5 5D C3";
        constexpr int WindowFieldOperand = 13;
        constexpr int LoadOffset = 59;

        SafetyHookMid windowXHook;
        SafetyHookMid windowYHook;

        int Remap(int raw, int windowSize, double vpPos, double vpSize, int offset, int visibleSize, int stockSize)
        {
            const double frac = std::clamp((raw - vpPos) / vpSize, 0.0, 1.0);
            return int(std::lround((offset + frac * visibleSize) * windowSize / stockSize));
        }

        void WindowMouse(SafetyHookContext& ctx, bool vertical)
        {
            const auto& v = View::visible;
            if (!v.valid || v.viewport.w <= 0 || v.viewport.h <= 0 || v.stockW <= 0 || v.stockH <= 0) return;
            const int raw = *reinterpret_cast<int*>(ctx.ebp - 4);
            const int windowSize = *reinterpret_cast<int*>(ctx.ebp - 0xc);
            *reinterpret_cast<int*>(ctx.eax) = vertical
                ? Remap(raw, windowSize, v.viewport.y, v.viewport.h, v.offsetY, v.height, v.stockH)
                : Remap(raw, windowSize, v.viewport.x, v.viewport.w, v.offsetX, v.width, v.stockW);
        }

        bool Install()
        {
            auto at = Code::FindOnce("Mouse mapping", MapPattern);
            auto getters = Code::Scan(Code::Section(".text"), WindowMousePattern);
            std::uint8_t* getX = nullptr;
            std::uint8_t* getY = nullptr;
            for (auto g : getters) {
                const auto field = Code::Read<std::uint32_t>(g + WindowFieldOperand);
                if (field == RenderSize::windowHeightField - 4) getX = getX ? reinterpret_cast<std::uint8_t*>(1) : g;
                else if (field == RenderSize::windowHeightField) getY = getY ? reinterpret_cast<std::uint8_t*>(1) : g;
            }
            if (!at || !getX || !getY || getX == reinterpret_cast<std::uint8_t*>(1) || getY == reinterpret_cast<std::uint8_t*>(1)) {
                spdlog::error("Mouse: mapping {} window getters {}", static_cast<const void*>(at), getters.size());
                return false;
            }
            spdlog::info("Window mouse getters at {:#x} {:#x}", reinterpret_cast<std::uintptr_t>(getX), reinterpret_cast<std::uintptr_t>(getY));
            hook = safetyhook::create_mid(at + MapOffset, Map);
            windowXHook = safetyhook::create_mid(getX + LoadOffset, [](SafetyHookContext& ctx) { WindowMouse(ctx, false); });
            windowYHook = safetyhook::create_mid(getY + LoadOffset, [](SafetyHookContext& ctx) { WindowMouse(ctx, true); });
            return hook && windowXHook && windowYHook;
        }
    }

    namespace Window
    {
        constexpr const char* ConfigFormat = "width=%i\r\nheight=%i\r\nwindowed=%i";

        std::vector<SafetyHookMid> configHooks;
        int width = 0, height = 0;
        HWND window = nullptr;

        using SetWindowLongAFn = LONG(WINAPI*)(HWND, int, LONG);
        using SetWindowPosFn = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
        SetWindowLongAFn originalSetWindowLongA = nullptr;
        SetWindowPosFn originalSetWindowPos = nullptr;

        RECT MonitorRect(HMONITOR monitor)
        {
            MONITORINFO info{ sizeof(info) };
            if (GetMonitorInfoW(monitor, &info)) return info.rcMonitor;
            return { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        }

        void ClampToMonitor(const RECT& rc)
        {
            const double mw = rc.right - rc.left, mh = rc.bottom - rc.top;
            if (width <= mw && height <= mh) return;
            const double scale = std::min(mw / width, mh / height);
            width = std::max(1, int(width * scale));
            height = std::max(1, int(height * scale));
        }

        LONG WINAPI HookSetWindowLongA(HWND hwnd, int index, LONG value)
        {
            if (index == GWL_STYLE && (value & WS_CAPTION) == WS_CAPTION) {
                window = hwnd;
                value = (value & WS_VISIBLE) | WS_POPUP;
            }
            return originalSetWindowLongA(hwnd, index, value);
        }

        BOOL WINAPI HookSetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags)
        {
            if (hwnd == window && !(flags & SWP_NOSIZE)) {
                const RECT rc = MonitorRect(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY));
                x = rc.left + (rc.right - rc.left - width) / 2;
                y = rc.top + (rc.bottom - rc.top - height) / 2;
                cx = width;
                cy = height;
                flags |= SWP_FRAMECHANGED;
                spdlog::info("Window borderless {}x{} at {},{}", cx, cy, x, y);
            }
            return originalSetWindowPos(hwnd, after, x, y, cx, cy, flags);
        }

        void** ImportSlot(const char* dll, const char* function)
        {
            auto base = reinterpret_cast<std::uint8_t*>(exeModule);
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
            auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
            for (auto desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name; ++desc) {
                if (_stricmp(reinterpret_cast<char*>(base + desc->Name), dll) != 0) continue;
                auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->OriginalFirstThunk);
                auto slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk);
                for (; names->u1.AddressOfData; ++names, ++slots) {
                    if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
                    auto entry = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
                    if (std::strcmp(entry->Name, function) == 0) return reinterpret_cast<void**>(&slots->u1.Function);
                }
            }
            return nullptr;
        }

        template <typename Fn> bool PatchImport(const char* function, Fn detour, Fn& original)
        {
            void** slot = ImportSlot("USER32.dll", function);
            if (!slot) { spdlog::error("Import {} not found", function); return false; }
            DWORD old;
            VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old);
            original = reinterpret_cast<Fn>(*slot);
            *slot = reinterpret_cast<void*>(detour);
            VirtualProtect(slot, sizeof(void*), old, &old);
            return true;
        }

        void OverrideConfig(SafetyHookContext& ctx)
        {
            auto args = reinterpret_cast<int**>(ctx.esp);
            *args[2] = width;
            *args[3] = height;
            *args[4] = 1;
        }

        bool Install()
        {
            constexpr int useGameSize = 1;
            if (settings.width == useGameSize) {
                spdlog::info("Window: using the size chosen in the launcher");
                return true;
            }
            const RECT monitor = MonitorRect(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));
            const bool forced = settings.width > 0 && settings.height > 0;
            width = forced ? settings.width : monitor.right - monitor.left;
            height = forced ? settings.height : monitor.bottom - monitor.top;
            ClampToMonitor(monitor);
            std::vector<std::uint8_t*> calls;
            for (auto format : Code::ScanBytes(Code::Section(".rdata"), ConfigFormat, std::strlen(ConfigFormat))) {
                std::uint8_t push[5] = { 0x68 };
                const auto address = reinterpret_cast<std::uint32_t>(format);
                std::memcpy(push + 1, &address, 4);
                for (auto site : Code::ScanBytes(Code::Section(".text"), push, sizeof(push))) {
                    auto call = site + 5;
                    if (call[0] == 0x53) ++call;
                    if (call[0] == 0xFF && call[1] == 0x15) calls.push_back(call + 6);
                }
            }
            if (calls.empty()) { spdlog::error("Window: config reader not found"); return false; }
            if (!PatchImport("SetWindowLongA", &HookSetWindowLongA, originalSetWindowLongA) ||
                !PatchImport("SetWindowPos", &HookSetWindowPos, originalSetWindowPos))
                return false;
            for (auto at : calls) configHooks.push_back(safetyhook::create_mid(at, OverrideConfig));
            spdlog::info("Window: {}x{}, {} config readers", width, height, calls.size());
            return true;
        }
    }

    void SetDpiAware()
    {
        using Fn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        auto user32 = GetModuleHandleW(L"user32.dll");
        auto setContext = user32 ? reinterpret_cast<Fn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
        if (!(setContext && setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))) SetProcessDPIAware();
    }

    void Init()
    {
        StartLog();
        spdlog::info("{} {}", FixName, VERSION_STRING);
        ReadConfig(false);
        if (!settings.enabled) return;
        SetDpiAware();
        const bool found = Room::Find() && RenderSize::Find() && View::Find();
        const bool installed = found && RenderSize::Install() && View::Install();
        if (!installed) {
            RenderSize::hook = {};
            View::portHook = {};
            View::cameraHook = {};
            spdlog::error("Aspect ratio fix disabled");
            MessageBoxA(nullptr, "Hotline Miami AR Fix could not find the game code it needs. The game runs without the fix.", FixName, MB_ICONWARNING);
            return;
        }
        const bool hud = Hud::Install();
        const bool tiled = TiledSprite::Install();
        const bool splash = Splash::Install();
        const bool mouse = Mouse::Install();
        const bool window = Window::Install();
        spdlog::info("Aspect ratio on, HUD {}, Tiled {}, Splash {}, Mouse {}, Window {}", hud, tiled, splash, mouse, window);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (!IsGameProcess()) return TRUE;
        Init();
    }
    return TRUE;
}
