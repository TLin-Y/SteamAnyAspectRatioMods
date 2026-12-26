#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <cmath>

#if !defined(_M_IX86)
#error Noita is a 32-bit game. Compile this project as x86.
#endif

namespace
{
    constexpr const char* FixName = "Noita_ARFix";
    constexpr const wchar_t* GameExe = L"noita.exe";
    constexpr double StockAspect = 16.0 / 9.0;
    constexpr int StockCanvasWidth = 1280;
    constexpr int StockCanvasHeight = 720;
    constexpr int StockViewWidth = 427;
    constexpr int StockViewHeight = 242;
    constexpr int ViewHeightMargin = 1;
    constexpr float MaxTextSize = 1.5f;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path FixFolder;

    struct Settings
    {
        bool enabled = true;
        int width = 1280;
        int height = 800;
        double hudMaxRatio = StockAspect;
        float textSize = 1.0f;
    } settings;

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
        spdlog::info("{} {}", FixName, VERSION_STRING);
    }

    double ParseRatio(const std::string& text)
    {
        char* separator = nullptr;
        const double width = std::strtod(text.c_str(), &separator);
        const double height = *separator == ':' ? std::strtod(separator + 1, nullptr) : 1.0;
        const double ratio = width / height;
        return std::isfinite(ratio) && ratio > 0.0 ? ratio : 0.0;
    }

    void ReadConfig()
    {
        std::ifstream file(FixFolder / (std::string(FixName) + ".ini"));
        if (!file) spdlog::warn("INI not found, using defaults");
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", settings.enabled);
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        std::string hudMaxRatio;
        if (inipp::get_value(ini.sections["HUD"], "MaxRatio", hudMaxRatio)) settings.hudMaxRatio = ParseRatio(hudMaxRatio);
        inipp::get_value(ini.sections["Text"], "Size", settings.textSize);
        settings.textSize = std::isfinite(settings.textSize) ? std::clamp(settings.textSize, 1.0f, MaxTextSize) : 1.0f;
        spdlog::info("Enabled {}, Resolution {}x{}, HUD ratio {:.2f}, Text size {}",
            settings.enabled, settings.width, settings.height, settings.hudMaxRatio, settings.textSize);
    }

    void SetDpiAware()
    {
        using SetContextFn = BOOL(WINAPI*)(HANDLE);
        auto user32 = GetModuleHandleW(L"user32.dll");
        auto setContext = user32 ? reinterpret_cast<SetContextFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
        if (!setContext || !setContext(reinterpret_cast<HANDLE>(-4))) SetProcessDPIAware();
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

        std::vector<int> Bytes(const void* data, size_t size)
        {
            auto from = static_cast<const std::uint8_t*>(data);
            return { from, from + size };
        }

        std::vector<std::uint8_t*> FindAll(const Range& range, const std::vector<int>& bytes)
        {
            std::vector<std::uint8_t*> matches;
            for (auto at = range.begin; at && at + bytes.size() <= range.end; ++at) {
                size_t i = 0;
                while (i < bytes.size() && (bytes[i] < 0 || at[i] == bytes[i])) ++i;
                if (i == bytes.size()) matches.push_back(at);
            }
            return matches;
        }

        std::uint8_t* FindOnce(const char* name, const Range& range, const std::vector<int>& bytes)
        {
            const auto matches = FindAll(range, bytes);
            if (matches.size() == 1) {
                spdlog::info("{} at {:#x}", name, reinterpret_cast<std::uintptr_t>(matches[0]));
                return matches[0];
            }
            spdlog::error("{}: {} matches", name, matches.size());
            return nullptr;
        }

        std::uint8_t* FindOnce(const char* name, const char* pattern)
        {
            return FindOnce(name, Section(".text"), Memory::PatternToBytes(pattern));
        }

        Range FunctionAround(std::uint8_t* inside)
        {
            const std::uint8_t paddedPrologue[] = { 0xCC, 0x55, 0x8B, 0xEC };
            const auto text = Section(".text");
            const auto isStart = [&](std::uint8_t* at) { return std::memcmp(at, paddedPrologue, sizeof(paddedPrologue)) == 0; };
            auto begin = inside, end = inside;
            while (begin > text.begin && !isStart(begin)) --begin;
            while (end + sizeof(paddedPrologue) < text.end && !isStart(end)) ++end;
            return { begin, end };
        }

        template <typename T> T Read(const std::uint8_t* at) { T value; std::memcpy(&value, at, sizeof(T)); return value; }

        std::vector<int> WithAddress(std::vector<int> opcode, const void* address)
        {
            const auto operand = Bytes(&address, sizeof(address));
            opcode.insert(opcode.end(), operand.begin(), operand.end());
            return opcode;
        }
    }

    namespace View
    {
        int screenWidth = 0, screenHeight = 0;
        int canvasWidth = StockCanvasWidth, canvasHeight = StockCanvasHeight;
        int width = StockViewWidth, height = StockViewHeight;

        void Choose()
        {
            const int monitorWidth = GetSystemMetrics(SM_CXSCREEN), monitorHeight = GetSystemMetrics(SM_CYSCREEN);
            const bool useMonitor = settings.width <= 0 || settings.height <= 0;
            screenWidth = useMonitor ? monitorWidth : settings.width;
            screenHeight = useMonitor ? monitorHeight : settings.height;

            const double aspect = double(screenWidth) / screenHeight;
            if (aspect > StockAspect) {
                canvasWidth = int(std::lround(StockCanvasHeight * aspect));
                width = int(std::lround(StockViewWidth * aspect / StockAspect));
            } else {
                canvasHeight = int(std::lround(StockCanvasWidth / aspect));
            }
            height = int(std::ceil(width / aspect)) + ViewHeightMargin;
            spdlog::info("Screen {}x{} on a {}x{} monitor, canvas {}x{}, view {}x{}",
                screenWidth, screenHeight, monitorWidth, monitorHeight, canvasWidth, canvasHeight, width, height);
        }

        int HudWidth()
        {
            if (settings.hudMaxRatio <= 0.0) return canvasWidth;
            return std::clamp(int(std::lround(StockCanvasHeight * settings.hudMaxRatio)), StockCanvasWidth, canvasWidth);
        }

        float VisibleHeight() { return float(width) * screenHeight / screenWidth; }
    }

    namespace MagicNumbers
    {
        template <typename T> T* Find(const char* valueName)
        {
            auto name = Code::FindOnce(valueName, Code::Section(".rdata"), Code::Bytes(valueName, std::strlen(valueName) + 1));
            if (!name) return nullptr;

            auto lookup = Code::WithAddress({ 0xBA }, name);
            for (int b : Memory::PatternToBytes("8B CF E8 ?? ?? ?? ?? 84 C0 74 ?? 68")) lookup.push_back(b);
            const auto operand = lookup.size();
            auto at = Code::FindOnce("Magic number lookup", Code::Section(".text"), lookup);
            return at ? Code::Read<T*>(at + operand) : nullptr;
        }

        struct Entry
        {
            const char* name;
            int* value = nullptr;
            SafetyHookMid storeHook;
        };

        Entry width{ "VIRTUAL_RESOLUTION_X" };
        Entry height{ "VIRTUAL_RESOLUTION_Y" };

        bool Install(Entry& entry, safetyhook::MidHookFn onStore)
        {
            entry.value = Find<int>(entry.name);
            if (!entry.value) return false;

            auto store = Code::FindOnce("Magic number store", Code::Section(".text"), Code::WithAddress({ 0xA3 }, entry.value));
            if (!store) return false;
            entry.storeHook = safetyhook::create_mid(store, onStore);
            return bool(entry.storeHook);
        }

        bool Install()
        {
            return Install(width, [](SafetyHookContext& ctx) { ctx.eax = View::width; })
                && Install(height, [](SafetyHookContext& ctx) { ctx.eax = View::height; });
        }

        void Apply()
        {
            *width.value = View::width;
            *height.value = View::height;
        }
    }

    namespace Shared
    {
        constexpr size_t RowStepOperand = 2;

        struct Sites
        {
            std::uint8_t* rowStep = Code::FindOnce("Tooltip row step", "C7 05 ?? ?? ?? ?? 00 00 00 41 80 BC 01 91 00 00 00 00");
            float* rowStepValue = rowStep ? Code::Read<float*>(rowStep + RowStepOperand) : nullptr;
            std::uint8_t* logLine = Code::FindOnce("Message log line", "F3 0F 59 05 ?? ?? ?? ?? F3 0F 11 8D ?? ?? ?? ?? F3 0F 58 D0 F3 0F 11 95");
        };

        const Sites& ReadBeforeHooking()
        {
            static const Sites sites;
            return sites;
        }
    }

    namespace Hud
    {
        constexpr size_t GuiGraphics = 0x88;
        constexpr size_t GraphicsScale = 0x2B0;

        struct Position
        {
            const char* name;
            float direction;
            float* value = nullptr;
            float original = 0.0f;
            float moved = NAN;

            void Move(float margin)
            {
                if (*value != moved) original = *value;
                *value = moved = original + direction * margin;
            }
        };

        Position positions[] = {
            { "UI_BARS_POS_X", 1.0f },
            { "UI_INVENTORY_BACKGROUND_POSITION_X", 1.0f },
            { "UI_BARS2_OFFSET_X", -1.0f },
        };
        float margin = 0.0f;
        SafetyHookMid layoutHook;
        SafetyHookMid logHook;

        void UpdateMargin(std::uintptr_t gui)
        {
            const auto graphics = *reinterpret_cast<std::uintptr_t*>(gui + GuiGraphics);
            const float scale = *reinterpret_cast<float*>(graphics + GraphicsScale);
            if (!(scale > 0.0f)) return;
            margin = (View::canvasWidth - View::HudWidth()) / 2.0f / scale;
            for (auto& position : positions) position.Move(margin);
        }

        bool Install()
        {
            if (View::HudWidth() == View::canvasWidth) return true;
            const auto& sites = Shared::ReadBeforeHooking();
            if (!sites.rowStep || !sites.logLine) return false;
            for (auto& position : positions) {
                position.value = MagicNumbers::Find<float>(position.name);
                if (!position.value) return false;
            }
            layoutHook = safetyhook::create_mid(sites.rowStep, [](SafetyHookContext& ctx) { UpdateMargin(ctx.esi); });
            logHook = safetyhook::create_mid(sites.logLine, [](SafetyHookContext& ctx) {
                ctx.xmm1.f32[0] = ctx.xmm1.f32[0] * View::HudWidth() / View::canvasWidth + margin;
            });
            spdlog::info("HUD in the middle {} of {}", View::HudWidth(), View::canvasWidth);
            return layoutHook && logHook;
        }
    }

    namespace Text
    {
        constexpr size_t LoadedScale = 10;
        constexpr size_t LoadedSmoothScale = 12;
        constexpr size_t LoadedMeasureScale = 5;
        constexpr size_t SpellColumnSum = 29;
        constexpr size_t WandColumnSum = 40;
        constexpr size_t ScaledLogLine = 16;
        constexpr size_t RowStepStored = 10;
        constexpr size_t CardOffsetSum = 8;
        constexpr float RowStep = 8.0f;
        constexpr size_t FrameWidthOperand = 6;
        constexpr size_t FrameCount = 2;
        constexpr float FrameWidth = 96.0f;
        constexpr int MaxCallDepth = 6;
        constexpr const char* FixedLayoutLabels[] = { "$menuoptions_heading_window", "$menuoptions_configurecontrols_binding_primary" };

        SafetyHookMid drawHook;
        SafetyHookMid smoothDrawHook;
        SafetyHookMid measureHook;
        SafetyHookMid spellColumnHook;
        SafetyHookMid wandColumnHook;
        SafetyHookMid logLineHook;
        SafetyHookMid rowStepHook;
        SafetyHookMid cardColumnHook;
        SafetyHookMid cardRowHook;
        std::vector<Code::Range> fixedLayouts;
        float* rowStep = nullptr;

        bool InFixedLayout(std::uintptr_t frame)
        {
            const auto stackBase = reinterpret_cast<std::uintptr_t>(reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase);
            for (int depth = 0; depth < MaxCallDepth && frame + 8 <= stackBase; ++depth) {
                const auto caller = reinterpret_cast<std::uintptr_t*>(frame);
                const auto returnAddress = reinterpret_cast<std::uint8_t*>(caller[1]);
                for (const auto& layout : fixedLayouts)
                    if (returnAddress >= layout.begin && returnAddress < layout.end) return true;
                if (caller[0] <= frame) return false;
                frame = caller[0];
            }
            return false;
        }

        void Scale(float& scale, std::uintptr_t frame)
        {
            if (!InFixedLayout(frame)) scale *= settings.textSize;
        }

        std::uint8_t* FindLabel(const char* label)
        {
            return Code::FindOnce(label, Code::Section(".rdata"), Code::Bytes(label, std::strlen(label) + 1));
        }

        std::uint8_t* FindCardOffset(const char* label)
        {
            auto text = FindLabel(label);
            if (!text) return nullptr;
            return Code::FindOnce("Wand card offset", Code::Section(".text"), Code::WithAddress(Memory::PatternToBytes("F3 0F 58 05 ?? ?? ?? ?? 68"), text));
        }

        bool FindFixedLayouts()
        {
            for (auto label : FixedLayoutLabels) {
                auto text = FindLabel(label);
                if (!text) return false;
                const auto uses = Code::FindAll(Code::Section(".text"), Code::WithAddress({ 0x68 }, text));
                if (uses.empty()) return false;
                for (auto use : uses) fixedLayouts.push_back(Code::FunctionAround(use));
            }
            return true;
        }

        bool Install()
        {
            if (settings.textSize == 1.0f) return true;
            auto draw = Code::FindOnce("Text draw", "F3 0F 10 45 20 F3 0F 10 55 24 8B 55 14 8B 7D 08 8B 75 28");
            auto smoothDraw = Code::FindOnce("Smooth font draw", "84 C0 75 0F F3 0F 10 05 ?? ?? ?? ?? F3 0F 11 45 84 EB 05 F3 0F 10 45 84");
            auto measure = Code::FindOnce("Text measure", "F3 0F 10 55 AC 0F 28 C2 F3 0F 59 55 B4 F3 0F 59 C1");
            const auto& sites = Shared::ReadBeforeHooking();
            auto cardColumn = FindCardOffset("$inventory_shuffle");
            auto cardRow = FindCardOffset("$inventory_actionspercast");
            auto spellColumn = Code::FindOnce("Spell value column", "F3 0F 10 80 A0 00 00 00 A1 ?? ?? ?? ?? F3 0F 11 85 ?? ?? ?? ?? F3 0F 58 05 ?? ?? ?? ?? 8A 94");
            auto wandColumn = Code::FindOnce("Wand value column", "F3 0F 10 87 A0 00 00 00 69 15 ?? ?? ?? ?? B4 00 00 00 8B 0D ?? ?? ?? ?? F3 0F 11 85 ?? ?? ?? ?? F3 0F 58 05 ?? ?? ?? ?? 0F B6 84 0A");
            const auto frames = Code::FindAll(Code::Section(".text"), Memory::PatternToBytes("C7 85 ?? ?? ?? ?? 00 00 C0 42"));
            spdlog::info("Tooltip frames: {}", frames.size());
            if (frames.size() != FrameCount || !draw || !smoothDraw || !measure || !sites.rowStep || !cardColumn || !cardRow || !spellColumn || !wandColumn || !sites.logLine || !FindFixedLayouts()) return false;

            for (auto frame : frames) Memory::Write(frame + FrameWidthOperand, FrameWidth * settings.textSize);
            rowStep = sites.rowStepValue;
            rowStepHook = safetyhook::create_mid(sites.rowStep + RowStepStored, [](SafetyHookContext&) { *rowStep = RowStep * settings.textSize; });
            cardColumnHook = safetyhook::create_mid(cardColumn + CardOffsetSum, [](SafetyHookContext& ctx) { ctx.xmm0.f32[0] += RowStep * (settings.textSize - 1.0f); });
            cardRowHook = safetyhook::create_mid(cardRow + CardOffsetSum, [](SafetyHookContext& ctx) { ctx.xmm0.f32[0] += RowStep * (settings.textSize - 1.0f); });
            drawHook = safetyhook::create_mid(draw + LoadedScale, [](SafetyHookContext& ctx) { Scale(ctx.xmm2.f32[0], ctx.ebp); });
            smoothDrawHook = safetyhook::create_mid(smoothDraw + LoadedSmoothScale, [](SafetyHookContext& ctx) { Scale(ctx.xmm0.f32[0], ctx.ebp); });
            measureHook = safetyhook::create_mid(measure + LoadedMeasureScale, [](SafetyHookContext& ctx) { Scale(ctx.xmm2.f32[0], ctx.ebp); });
            spellColumnHook = safetyhook::create_mid(spellColumn + SpellColumnSum, [](SafetyHookContext& ctx) { ctx.xmm0.f32[0] *= settings.textSize; });
            wandColumnHook = safetyhook::create_mid(wandColumn + WandColumnSum, [](SafetyHookContext& ctx) { ctx.xmm0.f32[0] *= settings.textSize; });
            logLineHook = safetyhook::create_mid(sites.logLine + ScaledLogLine, [](SafetyHookContext& ctx) { ctx.xmm0.f32[0] *= settings.textSize; });
            return drawHook && smoothDrawHook && measureHook && spellColumnHook && wandColumnHook && logLineHook
                && rowStepHook && cardColumnHook && cardRowHook;
        }
    }

    namespace Platform
    {
        SafetyHookMid sizeHook;

        bool Install()
        {
            auto at = Code::FindOnce("Canvas size setter", "55 8B EC F3 0F 10 45 08 8B 01 F3 0F 11 41 0C F3 0F 10 45 0C F3 0F 11 41 10 FF 50 1C");
            if (!at) return false;
            sizeHook = safetyhook::create_mid(at, [](SafetyHookContext& ctx) {
                auto args = reinterpret_cast<float*>(ctx.esp) + 1;
                spdlog::info("Canvas {}x{} replaced", args[0], args[1]);
                args[0] = float(View::canvasWidth);
                args[1] = float(View::canvasHeight);
                MagicNumbers::Apply();
            });
            return bool(sizeHook);
        }
    }

    namespace Window
    {
        constexpr int Windowed = 0;
        constexpr std::uint32_t WidthField = 0x9C;
        constexpr std::uint32_t HeightField = 0xA0;
        SafetyHookMid createHook;
        SafetyHookMid resizeHook;

        bool Install()
        {
            auto create = Code::FindOnce("Window creation", "55 8B EC 83 E4 F8 8B 45 18 83 EC 1C A3 ?? ?? ?? ?? 8B 45 08 53 56 8B 75 0C");
            auto resize = Code::FindOnce("Windowed resize", "8B 9E 9C 00 00 00 33 FF 8B 86 A0 00 00 00");
            if (!create || !resize) return false;
            createHook = safetyhook::create_mid(create, [](SafetyHookContext& ctx) {
                auto args = reinterpret_cast<int*>(ctx.esp) + 1;
                spdlog::info("Window {}x{}, mode {}", args[0], args[1], args[4]);
                if (args[4] != Windowed) return;
                args[0] = View::screenWidth;
                args[1] = View::screenHeight;
            });
            resizeHook = safetyhook::create_mid(resize, [](SafetyHookContext& ctx) {
                auto graphics = reinterpret_cast<std::uint8_t*>(ctx.esi);
                *reinterpret_cast<int*>(graphics + WidthField) = View::screenWidth;
                *reinterpret_cast<int*>(graphics + HeightField) = View::screenHeight;
            });
            return createHook && resizeHook;
        }
    }

    namespace Lighting
    {
        constexpr float StockCentering = (StockViewWidth - StockViewWidth * 9.0f / 16.0f) / 2.0f;
        constexpr size_t LoadedDelta = 16;
        SafetyHookMid skyHook;
        SafetyHookMid fogHook;

        float Centering() { return (View::width - View::VisibleHeight()) / 2.0f; }
        float SkyShift() { return Centering() - StockCentering; }
        float FogShift() { return Centering() - StockCentering * View::width / StockViewWidth; }

        bool Install()
        {
            auto sky = Code::FindOnce("Skylight offset", "F3 0F 10 86 04 01 00 00 F3 0F 10 8E 08 01 00 00 51 FF B5");
            auto fog = Code::FindOnce("Fog offset", "F3 0F 10 86 1C 01 00 00 F3 0F 10 8E 20 01 00 00 51 8D 8D");
            if (!sky || !fog) return false;
            skyHook = safetyhook::create_mid(sky + LoadedDelta, [](SafetyHookContext& ctx) { ctx.xmm1.f32[0] += SkyShift(); });
            fogHook = safetyhook::create_mid(fog + LoadedDelta, [](SafetyHookContext& ctx) { ctx.xmm1.f32[0] += FogShift(); });
            spdlog::info("Skylight shift {:.1f}, fog shift {:.1f}", SkyShift(), FogShift());
            return skyHook && fogHook;
        }
    }

    void Install()
    {
        StartLog();
        ReadConfig();
        if (!settings.enabled) return;
        SetDpiAware();
        View::Choose();
        if (!MagicNumbers::Install() || !Platform::Install()) {
            MagicNumbers::width.storeHook = {};
            MagicNumbers::height.storeHook = {};
            spdlog::error("Unsupported game version");
            return;
        }
        if (!Window::Install()) spdlog::error("Window size fix off");
        if (!Lighting::Install()) spdlog::error("Lighting fix off");
        if (!Hud::Install()) spdlog::error("HUD position off");
        if (!Text::Install()) spdlog::error("Text size off");
        spdlog::info("Ready");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (IsGameProcess()) Install();
    }
    return TRUE;
}
