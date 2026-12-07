// Custom resolution and HUD fixes adapted from WO3UFix by Lyall (https://codeberg.org/Lyall/WO3UFix), MIT License, Copyright (c) 2025 Lyall.
#include "stdafx.h"
#include "version.h"
#include "helper.hpp"

#ifdef _DEBUG
    #define SPDLOG_ACTIVE_LEVEL SPDLOG_LEVEL_DEBUG
#else
    #define SPDLOG_ACTIVE_LEVEL SPDLOG_LEVEL_INFO
#endif

#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <windows.h>
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

HMODULE exeModule = GetModuleHandle(NULL);
HMODULE thisModule;

inipp::Ini<char> ini;
std::string sConfigFile = "WO3U_ARFix.ini"; 

std::shared_ptr<spdlog::logger> logger;
std::string sLogFile = "WO3U_ARFix.log";
std::filesystem::path ExePath;

float fFOVPercent = 100.0f;

std::pair<int, int> DesktopDimensions = { 0, 0 };
constexpr float fNativeAspect = 16.0f / 9.0f;
float fAspectRatio = 16.0f / 9.0f;
float fAspectMultiplier = 1.0f;
float fHUDWidth = 1920.0f;
float fHUDWidthOffset = 0.0f;
float fHUDHeight = 1080.0f;
float fHUDHeightOffset = 0.0f;

bool bCustomResolution = true;
int iCustomResX = 0;
int iCustomResY = 0;
bool bFixHUD = true;
bool bHudToEdges = true;
bool bDefog = true;
bool bFrameRate = true;
int iFPSCap = 60;
bool bUnlock30FPS = true;

int iCurrentResX = 0;
int iCurrentResY = 0;
std::uint8_t* HUD_1920 = nullptr;
std::uint8_t* HUD_1080 = nullptr;
std::uint8_t* HUD_1280 = nullptr;
std::uint8_t* HUD_720 = nullptr;
const std::uint32_t* Begin2DCommand = nullptr;
std::string sExeName = "WO3U.exe";

template<typename T>
T GetConfigAndLog(inipp::Ini<char>& ini, const std::string& section, const std::string& key, T defaultValue) {
    T value = defaultValue;
    inipp::get_value(ini.sections[section], key, value);
    SPDLOG_INFO("Config Parse: [{}]: {} = {}", section, key, value);
    return value;
}

void Logging() {
    WCHAR gameExePath[_MAX_PATH] = {0};
    GetModuleFileNameW(exeModule, gameExePath, MAX_PATH);
    ExePath = gameExePath;
    ExePath = ExePath.remove_filename();

    try {
        std::ofstream file(ExePath / sLogFile, std::ios::trunc);
        if (file.is_open()) file.close();

        logger = std::make_shared<spdlog::logger>("WO3U_Fix", std::make_shared<spdlog::sinks::rotating_file_sink_st>((ExePath / sLogFile).string(), 10 * 1024 * 1024, 1));
        spdlog::set_default_logger(logger);
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
        spdlog::flush_on(spdlog::level::debug);
        spdlog::set_level(spdlog::level::debug); 
        
        SPDLOG_INFO("Warriors Orochi 3 Ultimate Final AR & FOV Fix Initialized");
    }
    catch (...) {}
}

void Configuration() {
    std::ifstream iniFile(ExePath / sConfigFile);
    if (!iniFile) {
        SPDLOG_WARN("Config file {} not found! Using hardcoded defaults.", (ExePath / sConfigFile).string());
        return;
    }
    
    ini.parse(iniFile);
    ini.strip_trailing_comments();
    
    fFOVPercent = GetConfigAndLog(ini, "FOV", "FOVPercent", 100.0f);
    if (fFOVPercent < 50.0f || fFOVPercent > 200.0f) {
        SPDLOG_ERROR("FOVPercent must be 50 to 200; using 100.");
        fFOVPercent = 100.0f;
    }

    bCustomResolution = GetConfigAndLog(ini, "Custom Resolution", "Enabled", true);
    iCustomResX = GetConfigAndLog(ini, "Custom Resolution", "Width", 0);
    iCustomResY = GetConfigAndLog(ini, "Custom Resolution", "Height", 0);
    bFixHUD = GetConfigAndLog(ini, "Fix HUD", "Enabled", true);
    bHudToEdges = GetConfigAndLog(ini, "Fix HUD", "HudToEdges", true);
    bDefog = GetConfigAndLog(ini, "Fix HUD", "Defog", true);
    bFrameRate = GetConfigAndLog(ini, "Frame Rate", "Enabled", true);
    iFPSCap = GetConfigAndLog(ini, "Frame Rate", "FPSCap", 60);
    if (iFPSCap < 30 || iFPSCap > 60) {
        SPDLOG_ERROR("FPSCap must be 30 to 60; using 60.");
        iFPSCap = 60;
    }
    bUnlock30FPS = GetConfigAndLog(ini, "Frame Rate", "Unlock30FPS", true);
}

void CalculateAspectRatio(bool bLog)
{
    if (iCurrentResX <= 0 || iCurrentResY <= 0)
        return;

    fAspectRatio = static_cast<float>(iCurrentResX) / iCurrentResY;
    fAspectMultiplier = fAspectRatio / fNativeAspect;

    fHUDWidth = static_cast<float>(iCurrentResY) * fNativeAspect;
    fHUDHeight = static_cast<float>(iCurrentResY);
    fHUDWidthOffset = (static_cast<float>(iCurrentResX) - fHUDWidth) / 2.0f;
    fHUDHeightOffset = 0.0f;

    if (fAspectRatio < fNativeAspect) {
        fHUDWidth = static_cast<float>(iCurrentResX);
        fHUDHeight = static_cast<float>(iCurrentResX) / fNativeAspect;
        fHUDWidthOffset = 0.0f;
        fHUDHeightOffset = (static_cast<float>(iCurrentResY) - fHUDHeight) / 2.0f;
    }

    if (bLog) {
        SPDLOG_INFO("----------");
        SPDLOG_INFO("Current Resolution: Resolution: {:d}x{:d}", iCurrentResX, iCurrentResY);
        SPDLOG_INFO("Current Resolution: fAspectRatio: {}", fAspectRatio);
        SPDLOG_INFO("Current Resolution: fAspectMultiplier: {}", fAspectMultiplier);
        SPDLOG_INFO("Current Resolution: fHUDWidth: {}", fHUDWidth);
        SPDLOG_INFO("Current Resolution: fHUDHeight: {}", fHUDHeight);
        SPDLOG_INFO("Current Resolution: fHUDWidthOffset: {}", fHUDWidthOffset);
        SPDLOG_INFO("Current Resolution: fHUDHeightOffset: {}", fHUDHeightOffset);
        SPDLOG_INFO("----------");
    }
}

float ScreenLeftOnCanvas() {
    return std::min(0.0f, (1280.0f - 720.0f * fAspectRatio) / 2.0f);
}

float ScreenTopOnCanvas() {
    return std::min(0.0f, (720.0f - 1280.0f / fAspectRatio) / 2.0f);
}

void Resolution()
{
    if (bCustomResolution)
    {
        if (iCustomResX <= 0 || iCustomResY <= 0) {
            DesktopDimensions = Util::GetPhysicalDesktopDimensions();
            iCustomResX = DesktopDimensions.first;
            iCustomResY = DesktopDimensions.second;
            spdlog::info("Custom Resolution: Desktop Resolution: {}x{}", DesktopDimensions.first, DesktopDimensions.second);
        }

        std::uint8_t* CustomResolutionHorScanResult = Memory::PatternScan(exeModule, "80 07 00 00 00 0A 00 00 00 0F 00 00");
        std::uint8_t* CustomResolutionVertScanResult = Memory::PatternScan(exeModule, "C7 ?? ?? A0 05 00 00 C7 ?? ?? 70 08 00 00 83 ?? 09 73 ??");
        if (CustomResolutionHorScanResult && CustomResolutionVertScanResult) {
            SPDLOG_INFO("Custom Resolution: Horizontal: Address is {:s}+{:x}", sExeName, CustomResolutionHorScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
            Memory::Write(CustomResolutionHorScanResult + 0x8, iCustomResX);
            SPDLOG_INFO("Custom Resolution: Vertical: Address is {:s}+{:x}", sExeName, CustomResolutionVertScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
            Memory::Write(CustomResolutionVertScanResult + 0xA, iCustomResY);
            SPDLOG_INFO("Custom Resolution: Replaced 3840x2160 with {}x{}", iCustomResX, iCustomResY);
        }
        else {
            SPDLOG_ERROR("Custom Resolution: Pattern scan(s) failed.");
        }

        std::uint8_t* ResolutionStringScanResult = Memory::PatternScan(exeModule, "4C ?? ?? F3 ?? 0F ?? ?? ?? ?? 41 ?? 01 49 ?? ?? E8 ?? ?? ?? ?? 44 ?? ?? 75 ??");
        if (ResolutionStringScanResult) {
            spdlog::info("Resolution String: Address is {:s}+{:x}", sExeName, ResolutionStringScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
	        
            static bool bChangedResString = false;
            static std::string sTargetResolution = "3840 x 2160";
            static std::string sNewResolution = std::to_string(iCustomResX) + " x " + std::to_string(iCustomResY);
            
            static SafetyHookMid ResolutionStringMidHook{};
            ResolutionStringMidHook = safetyhook::create_mid(ResolutionStringScanResult,
                [](SafetyHookContext& ctx) {
                    if (!ctx.rax || bChangedResString) return;

                    char* str = (char*)ctx.rax;
                    if (strncmp(str, sTargetResolution.c_str(), sTargetResolution.size()) == 0 && sNewResolution.size() <= strlen(str)) {
                        SPDLOG_INFO("Resolution String: Changed {} to {}", str, sNewResolution);
                        strncpy_s(str, strlen(str) + 1, sNewResolution.c_str(), sNewResolution.size());
                        str[sNewResolution.size()] = '\0';
                        bChangedResString = true;
                    }
                });
        }
        else {
            SPDLOG_ERROR("Resolution String: Pattern scan failed.");
        } 
    }
        
    std::uint8_t* CurrentResolutionScanResult = Memory::PatternScan(exeModule, "0F ?? ?? ?? ?? ?? ?? 0F ?? ?? ?? ?? ?? ?? 0F ?? ?? ?? ?? ?? ?? 48 8B ?? ?? ?? ?? ?? 48 85 ?? 74 ??");
    if (CurrentResolutionScanResult) {
        SPDLOG_INFO("Current Resolution: Address is {:s}+{:x}", sExeName, CurrentResolutionScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid CurrentResolutionMidHook{};
        CurrentResolutionMidHook = safetyhook::create_mid(CurrentResolutionScanResult,
            [](SafetyHookContext& ctx) {
                int iResX = ctx.xmm0.u32[3];
                int iResY = ctx.xmm1.u32[0];
                
                if (iResX != iCurrentResX || iResY != iCurrentResY) {
                    iCurrentResX = iResX;
                    iCurrentResY = iResY;
                    CalculateAspectRatio(true);
                }

                if (bFixHUD) {
                    if (HUD_1920 && HUD_1080 && HUD_1280 && HUD_720) {
                        if (fAspectRatio > fNativeAspect) {
                            Memory::Write(HUD_1920, 1080.0f * fAspectRatio);
                            Memory::Write(HUD_1080, 1080.0f);
                            Memory::Write(HUD_1280, 720.0f * fAspectRatio);
                            Memory::Write(HUD_720,  720.0f);
                        }
                        else {
                            Memory::Write(HUD_1920, 1920.0f);
                            Memory::Write(HUD_1080, 1920.0f / fAspectRatio);
                            Memory::Write(HUD_1280, 1280.0f);
                            Memory::Write(HUD_720,  1280.0f / fAspectRatio);
                        }
                    }
                }
            });
    }
    else {
        SPDLOG_ERROR("Current Resolution: Pattern scan failed.");
    }  
}

std::int32_t ScreenCaptureRects[6]{};
template<int I> void FitScreenCapture(SafetyHookContext& ctx) {
    auto* rect = reinterpret_cast<float*>(ctx.rbx + ScreenCaptureRects[I]);
    if (fAspectRatio > fNativeAspect) {
        rect[0] = ScreenLeftOnCanvas();
        rect[2] = static_cast<float>(iCurrentResX) + ScreenLeftOnCanvas();
    }
    else if (fAspectRatio < fNativeAspect) {
        rect[1] = ScreenTopOnCanvas();
        ctx.xmm0.f32[0] = static_cast<float>(iCurrentResY) + ScreenTopOnCanvas();
    }
}
safetyhook::MidHookFn ScreenCaptureFits[] = { FitScreenCapture<0>, FitScreenCapture<1>, FitScreenCapture<2>, FitScreenCapture<3>, FitScreenCapture<4>, FitScreenCapture<5> };

bool DrawingToScreen(void* context) {
    auto* recorder = static_cast<std::uint8_t*>(context);
    return *reinterpret_cast<void**>(recorder + 0xA8) == *reinterpret_cast<void**>(recorder + 0x2980);
}

bool MoveClipToEdge(SafetyHookContext& ctx);

void HUD()
{
    std::uint8_t* HUD_1920ScanResult = Memory::PatternScan(exeModule, "F3 0F ?? ?? ?? ?? ?? ?? F3 0F ?? ?? ?? ?? ?? ?? F3 0F ?? ?? ?? 0F 57 ?? F3 0F ?? ?? ?? E8 ?? ?? ?? ??");
    std::uint8_t* HUD_1280ScanResult = Memory::PatternScan(exeModule, "F3 0F ?? ?? ?? ?? ?? ?? 48 8B ?? F3 0F ?? ?? ?? ?? ?? ?? 48 8B ?? ?? ?? ?? ?? F3 0F ?? ?? ?? ?? F3 0F ?? ?? ?? ??");
    if (HUD_1920ScanResult) {
        SPDLOG_INFO("HUD Size: 1920x1080: Address is {:s}+{:x}", sExeName, HUD_1920ScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        HUD_1920 = Memory::GetRelativeAddr(HUD_1920ScanResult + 0x4);
        HUD_1080 = Memory::GetRelativeAddr(HUD_1920ScanResult + 0xC);
        SPDLOG_INFO("HUD Size: 1280x720: Address is {:s}+{:x}", sExeName, HUD_1280ScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        HUD_1280 = Memory::GetRelativeAddr(HUD_1280ScanResult + 0x4);
        HUD_720  = Memory::GetRelativeAddr(HUD_1280ScanResult + 0xF);
    }
    else {
        SPDLOG_ERROR("HUD Size: Pattern scan(s) failed.");
    }

    std::uint8_t* Begin2DScanResult = Memory::PatternScan(exeModule, "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 80 B9 ?? ?? ?? ?? 00 48 8B D9");
    std::uint8_t* Begin2DCommandScanResult = nullptr;
    for (std::uint8_t* handler : Memory::PatternScanAll(exeModule, "40 53 48 83 EC 20 48 8B DA E8 ?? ?? ?? ?? 48 8D 43 04 48 83 C4 20 5B C3")) {
        if (Begin2DScanResult && Memory::GetRelativeAddr(handler + 0xA) == Begin2DScanResult)
            Begin2DCommandScanResult = handler;
    }
    if (Begin2DCommandScanResult) {
        SPDLOG_INFO("HUD: Begin 2D Command: Address is {:s}+{:x}", sExeName, Begin2DCommandScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid Begin2DCommandMidHook{};
        Begin2DCommandMidHook = safetyhook::create_mid(Begin2DCommandScanResult,
            [](SafetyHookContext& ctx) {
                Begin2DCommand = reinterpret_cast<const std::uint32_t*>(ctx.rdx);
            });
    }
    else {
        SPDLOG_ERROR("HUD: Begin 2D Command: Pattern scan failed.");
    }

    std::uint8_t* HUDOffsetScanResult = Memory::PatternScan(exeModule, "0F 5B ?? F3 0F ?? ?? 66 0F ?? ?? ?? 8B ?? ?? ?? ?? ?? 44 ?? ?? 0F ?? ?? ?? 0F B7 ?? 41 ?? ?? ??");
    std::uint8_t* HUDOffsetTransitionScanResult = Memory::PatternScan(exeModule, "0F 5B ?? F3 0F ?? ?? 66 0F ?? ?? ?? 0F ?? ?? ?? 0F B7 ?? 4A ?? ?? ?? ?? ?? ?? ?? 41 ?? ??");
    if (HUDOffsetScanResult && HUDOffsetTransitionScanResult) {
        SPDLOG_INFO("HUD: Offset: Address is {:s}+{:x}", sExeName, HUDOffsetScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid HUDOffsetMidHook{};
        HUDOffsetMidHook = safetyhook::create_mid(HUDOffsetScanResult,
            [](SafetyHookContext& ctx) {
                const std::uint32_t* command = std::exchange(Begin2DCommand, nullptr);
                bool worldOverlay = command && (command[1] & 0xFFFF) == 0x18;
                if (*reinterpret_cast<int*>(ctx.rbx + 0x8C) == 0 && !worldOverlay) {
                    if (fAspectRatio > fNativeAspect)
                        ctx.xmm2.f32[0] = -1.0f / fAspectMultiplier;
                    else if (fAspectRatio < fNativeAspect)
                        ctx.xmm3.f32[0] = 1.0f * fAspectMultiplier;
                }
            });

        SPDLOG_INFO("HUD: Offset: Transition: Address is {:s}+{:x}", sExeName, HUDOffsetTransitionScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid HUDOffsetTransitionMidHook{};
        HUDOffsetTransitionMidHook = safetyhook::create_mid(HUDOffsetTransitionScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    ctx.xmm2.f32[0] = -1.0f / fAspectMultiplier;
                else if (fAspectRatio < fNativeAspect)
                    ctx.xmm3.f32[0] = 1.0f * fAspectMultiplier;
            });
    }
    else {
        SPDLOG_ERROR("HUD: Offset: Pattern scan(s) failed.");
    }  

    std::uint8_t* MenuPositionScanResult = Memory::PatternScan(exeModule, "F3 0F ?? ?? F3 0F ?? ?? ?? E8 ?? ?? ?? ?? 8B ?? ?? E8 ?? ?? ?? ?? 66 ?? ?? ?? ??");
    if (MenuPositionScanResult) {
        SPDLOG_INFO("HUD: Menu Position: Address is {:s}+{:x}", sExeName, MenuPositionScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid MenuPositionHorMidHook{};
        MenuPositionHorMidHook = safetyhook::create_mid(MenuPositionScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    ctx.xmm7.f32[0] = fHUDWidth;
            });

        static SafetyHookMid MenuPositionVerMidHook{};
        MenuPositionVerMidHook = safetyhook::create_mid(MenuPositionScanResult + 0x1F,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio < fNativeAspect)
                    ctx.xmm10.f32[0] = fHUDHeight;
            });
    }
    else {
        SPDLOG_ERROR("HUD: Menu Position: Pattern scan failed.");
    } 

    auto ScreenCaptureScanResults = Memory::PatternScanAll(exeModule, "0F 5B C0 F3 0F 58 C1 F3 0F 11 83 ?? ?? ?? ?? E8");
    if (ScreenCaptureScanResults.empty() || ScreenCaptureScanResults.size() > std::size(ScreenCaptureFits)) {
        SPDLOG_ERROR("HUD: Screen Capture: Pattern scan found {} matches.", ScreenCaptureScanResults.size());
    }
    else {
        static std::vector<SafetyHookMid> ScreenCaptureMidHooks;
        for (std::size_t i = 0; i < ScreenCaptureScanResults.size(); i++) {
            std::uint8_t* store = ScreenCaptureScanResults[i] + 7;
            SPDLOG_INFO("HUD: Screen Capture: Address is {:s}+{:x}", sExeName, store - reinterpret_cast<std::uint8_t*>(exeModule));
            ScreenCaptureRects[i] = *reinterpret_cast<std::int32_t*>(store + 4) - 0xC;
            ScreenCaptureMidHooks.push_back(safetyhook::create_mid(store, ScreenCaptureFits[i]));
        }
    }

    std::uint8_t* ConfirmationDialogPositionScanResult = Memory::PatternScan(exeModule, "0F ?? ?? 48 8B ?? ?? ?? ?? ?? ?? F3 0F ?? ?? F3 0F ?? ?? ?? ?? F3 0F ?? ?? ?? ?? F3 0F ?? ?? ?? ?? ?? ??");
    if (ConfirmationDialogPositionScanResult) {
        SPDLOG_INFO("HUD: Confirmation Dialog Position: Address is {:s}+{:x}", sExeName, ConfirmationDialogPositionScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid ConfirmationDialogPositionMidHook{};
        ConfirmationDialogPositionMidHook = safetyhook::create_mid(ConfirmationDialogPositionScanResult,
            [](SafetyHookContext& ctx) {
                ctx.xmm4.f32[0] = 1280.0f;
                ctx.xmm5.f32[0] = 720.0f;
            });
    }
    else {
        SPDLOG_ERROR("HUD: Confirmation Dialog Position: Pattern scan failed.");
    } 

    std::uint8_t* TipsDialogPositionScanResult = Memory::PatternScan(exeModule, "0F 28 ?? 48 8B ?? ?? F3 0F ?? ?? ?? F3 0F ?? ?? ?? ?? ?? ?? F3 0F ?? ?? ?? F3 0F ?? ?? F3 0F ?? ?? ?? ?? ?? ??");
    if (TipsDialogPositionScanResult) {
        SPDLOG_INFO("HUD: Tips Dialog Position: Address is {:s}+{:x}", sExeName, TipsDialogPositionScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid TipsDialogPositionMidHook{};
        TipsDialogPositionMidHook = safetyhook::create_mid(TipsDialogPositionScanResult,
            [](SafetyHookContext& ctx) {
                ctx.xmm4.f32[0] = 1280.0f;
                ctx.xmm5.f32[0] = 720.0f;
            });
    }
    else {
        SPDLOG_ERROR("HUD: Tips Dialog Position: Pattern scan failed.");
    } 

    std::uint8_t* OptionsMenuBGScanResult = Memory::PatternScan(exeModule, "81 ?? ?? ?? ?? ?? FF FF FF ?? F3 0F ?? ?? ?? ?? F3 0F ?? ?? ?? ??");
    if (OptionsMenuBGScanResult) {
        SPDLOG_INFO("HUD: Options Menu BG: Address is {:s}+{:x}", sExeName, OptionsMenuBGScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid OptionsMenuBGMidHook{};
        OptionsMenuBGMidHook = safetyhook::create_mid(OptionsMenuBGScanResult,
            [](SafetyHookContext& ctx) {
                ctx.xmm4.f32[0] = 1280.0f;
                ctx.xmm0.f32[0] = 720.0f;
            });
    }
    else {
        SPDLOG_ERROR("HUD: Options Menu BG: Pattern scan failed.");
    } 

    std::uint8_t* FreeModeMenuBGScanResult = Memory::PatternScan(exeModule, "48 C7 ?? ?? ?? 00 00 00 00 48 8D ?? ?? 48 8B ?? ?? ?? 0F 57 ??");
    if (FreeModeMenuBGScanResult) {
        SPDLOG_INFO("HUD: Free Mode Menu BG: Address is {:s}+{:x}", sExeName, FreeModeMenuBGScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid FreeModeMenuBGMidHook{};
        FreeModeMenuBGMidHook = safetyhook::create_mid(FreeModeMenuBGScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    ctx.rdx = static_cast<int>(fHUDWidth);
                else if (fAspectRatio < fNativeAspect)
                    ctx.rsi = static_cast<int>(fHUDHeight);
            });
    }
    else {
        SPDLOG_ERROR("HUD: Free Mode Menu BG: Pattern scan failed.");
    }

    std::uint8_t* DuelModeMenuBGScanResult = Memory::PatternScan(exeModule, "66 0F ?? ?? 48 8B ?? ?? ?? 66 0F ?? ?? 0F 5B ?? 48 89 ?? ?? 0F 5B ??");
    if (DuelModeMenuBGScanResult) {
        SPDLOG_INFO("HUD: Duel Mode Menu BG: Address is {:s}+{:x}", sExeName, DuelModeMenuBGScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid DuelModeMenuBGMidHook{};
        DuelModeMenuBGMidHook = safetyhook::create_mid(DuelModeMenuBGScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    ctx.rdi = static_cast<int>(fHUDWidth);
                else if (fAspectRatio < fNativeAspect)
                    ctx.rbp = static_cast<int>(fHUDHeight);
            });
    }
    else {
        SPDLOG_ERROR("HUD: Duel Mode Menu BG: Pattern scan failed.");
    }

    std::uint8_t* PreparationsMenuBGScanResult = Memory::PatternScan(exeModule, "66 0F ?? ?? 48 8B ?? 66 0F ?? ?? 48 8D ?? ?? ?? 0F 5B ?? 0F 5B ??");
    if (PreparationsMenuBGScanResult) {
        SPDLOG_INFO("HUD: Preparations Menu BG: Address is {:s}+{:x}", sExeName, PreparationsMenuBGScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid PreparationsMenuBGMidHook{};
        PreparationsMenuBGMidHook = safetyhook::create_mid(PreparationsMenuBGScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    ctx.rdx = static_cast<int>(fHUDWidth);
                else if (fAspectRatio < fNativeAspect)
                    ctx.rdi = static_cast<int>(fHUDHeight);
            });
    }
    else {
        SPDLOG_ERROR("HUD: Preparations Menu BG: Pattern scan failed.");
    }

    std::uint8_t* LoadingMenuBGScanResult = Memory::PatternScan(exeModule, "66 0F ?? ?? 48 8B ?? ?? ?? 48 89 ?? ?? 66 0F ?? ?? 0F 5B ?? 48 C7 ?? ?? ?? 00 00 00 00");
    if (LoadingMenuBGScanResult) {
        SPDLOG_INFO("HUD: Loading Menu BG: Address is {:s}+{:x}", sExeName, LoadingMenuBGScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid LoadingMenuBGMidHook{};
        LoadingMenuBGMidHook = safetyhook::create_mid(LoadingMenuBGScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    ctx.rdx = static_cast<int>(fHUDWidth);
                else if (fAspectRatio < fNativeAspect)
                    ctx.rsi = static_cast<int>(fHUDHeight);
            });
    }
    else {
        SPDLOG_ERROR("HUD: Loading Menu BG: Pattern scan failed.");
    }

    std::uint8_t* NowLoadingBarScanResult = Memory::PatternScan(exeModule, "49 89 ?? ?? 48 8B ?? ?? F3 0F ?? ?? ?? C7 ?? ?? 00 80 2A 44");
    if (NowLoadingBarScanResult) {
        SPDLOG_INFO("HUD: Now Loading Bar: Address is {:s}+{:x}", sExeName, NowLoadingBarScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid NowLoadingBarMidHook{};
        NowLoadingBarMidHook = safetyhook::create_mid(NowLoadingBarScanResult,
            [](SafetyHookContext& ctx) {
                ctx.xmm4.f32[0] = 1280.0f;
            });
    }
    else {
        SPDLOG_ERROR("HUD: Now Loading Bar: Pattern scan failed.");
    }

    std::uint8_t* HUDClippingScanResult = Memory::PatternScan(exeModule, "C7 ?? 14 00 01 00 49 8B ?? ?? ?? ?? ?? 89 ?? ?? 49 8B ?? ?? ?? ?? ??");
    if (HUDClippingScanResult) {
        SPDLOG_INFO("HUD: Clipping: Address is {:s}+{:x}", sExeName, HUDClippingScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid HUDClippingMidHook{};
        HUDClippingMidHook = safetyhook::create_mid(HUDClippingScanResult,
            [](SafetyHookContext& ctx) {
                if (!DrawingToScreen(reinterpret_cast<void*>(ctx.r10)))
                    return;
                if (fAspectRatio > fNativeAspect)
                    ctx.rcx = static_cast<int>(static_cast<float>(ctx.rcx) + fHUDWidthOffset);
                else if (fAspectRatio < fNativeAspect && !MoveClipToEdge(ctx))
                    ctx.r9 = static_cast<int>(static_cast<float>(ctx.r9) + fHUDHeightOffset);
            });
    }
    else {
        SPDLOG_ERROR("HUD: Clipping: Pattern scan failed.");
    }

    std::uint8_t* GauntletCharacterSelectorScanResult = Memory::PatternScan(exeModule, "F3 0F ?? ?? ?? ?? ?? ?? C6 ?? ?? ?? ?? ?? 02 81 ?? ?? ?? ?? ?? FF FF EB FF");
    if (GauntletCharacterSelectorScanResult) {
        SPDLOG_INFO("HUD: Gauntlet Character Selector: Address is {:s}+{:x}", sExeName, GauntletCharacterSelectorScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid GauntletCharacterSelectorMidHook{};
        GauntletCharacterSelectorMidHook = safetyhook::create_mid(GauntletCharacterSelectorScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect) {
                    *reinterpret_cast<float*>(ctx.rdi + 0x9A48) = ScreenLeftOnCanvas();
                    *reinterpret_cast<float*>(ctx.rdi + 0x9A50) = static_cast<float>(iCurrentResX) + ScreenLeftOnCanvas();
                }
                else if (fAspectRatio < fNativeAspect) {
                    *reinterpret_cast<float*>(ctx.rdi + 0x9A4C) = ScreenTopOnCanvas();
                    ctx.xmm6.f32[0] = static_cast<float>(iCurrentResY) + ScreenTopOnCanvas();
                }
            });
    }
    else {
        SPDLOG_ERROR("HUD: Gauntlet Character Selector: Pattern scan failed.");
    }

    std::uint8_t* GauntletMovieSubtitlesScanResult = Memory::PatternScan(exeModule, "F3 0F ?? ?? ?? ?? ?? ?? 45 0F ?? ?? 44 ?? ?? ?? 0F 84 ?? ?? ?? ?? E8 ?? ?? ?? ??");
    if (GauntletMovieSubtitlesScanResult) {
        SPDLOG_INFO("HUD: Gauntlet Movie Subtitles: Address is {:s}+{:x}", sExeName, GauntletMovieSubtitlesScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid GauntletMovieSubtitlesMidHook{};
        GauntletMovieSubtitlesMidHook = safetyhook::create_mid(GauntletMovieSubtitlesScanResult,
            [](SafetyHookContext& ctx) {
                ctx.xmm8.f32[0] = 1280.0f;
            });
    }
    else {
        SPDLOG_ERROR("HUD: Gauntlet Movie Subtitles: Pattern scan failed.");
    }

    std::uint8_t* AnnouncementsScanResult = Memory::PatternScan(exeModule, "8B ?? 80 ?? 00 66 0F ?? ?? 0F 5B ?? F3 41 ?? ?? ?? F3 41 ?? ?? ??");
    if (AnnouncementsScanResult) {
        SPDLOG_INFO("HUD: Announcements: Address is {:s}+{:x}", sExeName, AnnouncementsScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid AnnouncementsMidHook{};
        AnnouncementsMidHook = safetyhook::create_mid(AnnouncementsScanResult + 0x2,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    ctx.rcx = static_cast<int>(fHUDWidth);
            });
    }
    else {
        SPDLOG_ERROR("HUD: Announcements: Pattern scan failed.");
    }
    
    std::uint8_t* FadesScanResult = Memory::PatternScan(exeModule, "48 89 ?? ?? 81 ?? ?? ?? ?? ?? FF 03 ?? ?? 7D ?? 48 8B ?? ?? ?? ?? ?? 48 8D ?? ?? 48 89 ?? 48 8B ?? ?? ?? ?? ??");
    if (FadesScanResult) {
        SPDLOG_INFO("HUD: Fades: Address is {:s}+{:x}", sExeName, FadesScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid FadesMidHook{};
        FadesMidHook = safetyhook::create_mid(FadesScanResult + 0x4,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect) {
                    *reinterpret_cast<float*>(ctx.rdi + 0x38) = ScreenLeftOnCanvas();
                    *reinterpret_cast<float*>(ctx.rdi + 0x40) = static_cast<float>(iCurrentResX) - ScreenLeftOnCanvas();
                }
                else if (fAspectRatio < fNativeAspect) {
                    *reinterpret_cast<float*>(ctx.rdi + 0x3C) = ScreenTopOnCanvas();
                    *reinterpret_cast<float*>(ctx.rdi + 0x44) = static_cast<float>(iCurrentResY) - ScreenTopOnCanvas();
                }
            });
    }
    else {
        SPDLOG_ERROR("HUD: Fades: Pattern scan failed.");
    }

    std::uint8_t* IntroLogosScanResult = Memory::PatternScan(exeModule, "66 0F ?? ?? 33 ?? 66 0F ?? ?? 0F ?? ?? 0F ?? ?? 39 ?? ?? 7E ??");
    if (IntroLogosScanResult) {
        SPDLOG_INFO("HUD: Intro Logos: Address is {:s}+{:x}", sExeName, IntroLogosScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid IntroLogosMidHook{};
        IntroLogosMidHook = safetyhook::create_mid(IntroLogosScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    ctx.rdx = static_cast<int>(fHUDWidth);
                else if (fAspectRatio < fNativeAspect)
                    ctx.rdi = static_cast<int>(fHUDHeight);
            });
    }
    else {
        SPDLOG_ERROR("HUD: Intro Logos: Pattern scan failed.");
    }

    std::uint8_t* BattlefieldMapScanResult = Memory::PatternScan(exeModule, "C7 83 C0 00 00 00 ?? ?? ?? ?? C7 83 C4 00 00 00 ?? ?? ?? ?? 81 A3");
    if (BattlefieldMapScanResult) {
        SPDLOG_INFO("HUD: Battlefield Map: Address is {:s}+{:x}", sExeName, BattlefieldMapScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid BattlefieldMapMidHook{};
        BattlefieldMapMidHook = safetyhook::create_mid(BattlefieldMapScanResult + 20,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    *reinterpret_cast<float*>(ctx.rbx + 0xC0) *= 1280.0f / (720.0f * fAspectRatio);
                else if (fAspectRatio < fNativeAspect)
                    *reinterpret_cast<float*>(ctx.rbx + 0xC4) *= 720.0f * fAspectRatio / 1280.0f;
            });
    }
    else {
        SPDLOG_ERROR("HUD: Battlefield Map: Pattern scan failed.");
    }

    std::uint8_t* MoviesNormalScanResult = Memory::PatternScan(exeModule, "48 8B ?? 0F 57 ?? F3 0F ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D ?? ?? ?? 48 8B ?? E8 ?? ?? ?? ?? 83 FE 02 48 8B ?? 0F ?? ??");
    std::uint8_t* MoviesMenuScanResult = Memory::PatternScan(exeModule, "48 8B ?? 0F 57 ?? F3 0F ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D ?? ?? ?? 48 8B ?? E8 ?? ?? ?? ?? 83 FB 02 48 8B ?? 0F ?? ??");
    if (MoviesNormalScanResult && MoviesMenuScanResult) {
        SPDLOG_INFO("HUD: Movies: Normal: Address is {:s}+{:x}", sExeName, MoviesNormalScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid MoviesNormalMidHook{};
        MoviesNormalMidHook = safetyhook::create_mid(MoviesNormalScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    *reinterpret_cast<int*>(ctx.rsp + 0x40) = static_cast<int>(fHUDWidth);
                else if (fAspectRatio < fNativeAspect)
                    *reinterpret_cast<int*>(ctx.rsp + 0x44) = static_cast<int>(fHUDHeight);
            });

        SPDLOG_INFO("HUD: Movies: Menu: Address is {:s}+{:x}", sExeName, MoviesMenuScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        static SafetyHookMid MoviesMenuMidHook{};
        MoviesMenuMidHook = safetyhook::create_mid(MoviesMenuScanResult,
            [](SafetyHookContext& ctx) {
                if (fAspectRatio > fNativeAspect)
                    *reinterpret_cast<int*>(ctx.rsp + 0x40) = static_cast<int>(fHUDWidth);
                else if (fAspectRatio < fNativeAspect)
                    *reinterpret_cast<int*>(ctx.rsp + 0x44) = static_cast<int>(fHUDHeight);
            });
    }
    else {
        SPDLOG_ERROR("HUD: Movies: Pattern scan(s) failed.");
    }  
}


std::uint8_t* Begin2DRecordContext = nullptr;
const std::uint32_t* Begin2DRecordCommand = nullptr;

bool RecordingWorldOverlay(void* context) {
    const std::uint32_t* command = Begin2DRecordCommand;
    if (context != Begin2DRecordContext || !command)
        return false;
    auto* written = *reinterpret_cast<const std::uint32_t**>(Begin2DRecordContext + 0x2B58);
    return written > command + 1 && (command[1] & 0xFFFF) == 0x18;
}

using PrimitiveDraw = std::uint8_t*(__fastcall*)(std::uint8_t* primitive, void* context, void* state);

struct PrimitiveKind {
    const char* name;
    const char* pattern;
    std::ptrdiff_t pointsOffset;
    int pointCount;
    PrimitiveDraw draw = nullptr;
};

PrimitiveKind PrimitiveKinds[] = {
    { "Sprite", "4C 8B DC 55 53 57 41 55 49 8D 6B A1 48 81 EC F8 00 00 00 48 8B 05 ?? ??", 0x38, 2 },
    { "Stretch3", "40 55 53 57 41 57 48 8D 6C 24 F8 48 81 EC 08 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45", 0x38, 2 },
    { "Stretch9", "40 55 53 56 57 48 8D AC 24 18 FF FF FF 48 81 EC E8 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45", 0x38, 2 },
    { "Quad", "4C 8B DC 55 53 57 41 56 49 8D 6B B8 48 81 EC 28 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 E0", 0x60, 4 },
};

enum class HudLayer { Other, Battle, MapTexture };
HudLayer DrawingLayer = HudLayer::Other;
bool bDrawingOffscreen = false;

bool MovingHudToEdges() {
    return bHudToEdges && fAspectRatio < fNativeAspect && DrawingLayer == HudLayer::Battle && !bDrawingOffscreen;
}

struct EdgeClip {
    bool active = false;
    float left, top, right, bottom, offset;

    bool Holds(float l, float t, float r, float b) const {
        float centerX = (l + r) / 2.0f, centerY = (t + b) / 2.0f;
        float clipX = (left + right) / 2.0f, clipY = (top + bottom) / 2.0f;
        return active && ((centerX >= left && centerX <= right && centerY >= top && centerY <= bottom)
            || (l <= clipX && r >= clipX && t <= clipY && b >= clipY));
    }
} Clip, RecentClip;
bool ClipRecorded = false;

bool MoveClipToEdge(SafetyHookContext& ctx) {
    if (!MovingHudToEdges())
        return false;
    float band = static_cast<float>(iCurrentResX) * 9.0f / 16.0f;
    float x = static_cast<float>(static_cast<int>(ctx.rcx)), y = static_cast<float>(static_cast<int>(ctx.rdx));
    float width = static_cast<float>(static_cast<int>(ctx.r8)), height = static_cast<float>(static_cast<int>(ctx.r9));
    ClipRecorded = true;
    if (height >= band * 0.9f) {
        Clip.active = false;
        return false;
    }
    Clip = { true, x, y, x + width, y + height, y + height / 2.0f < band / 2.0f ? -fHUDHeightOffset : fHUDHeightOffset };
    RecentClip = Clip;
    ctx.rdx = static_cast<int>(y + fHUDHeightOffset + Clip.offset);
    return true;
}

float EdgeOffset(const float* points, int count, std::uint32_t flags) {
    constexpr std::uint32_t kScreenPixels = 1u << 30;
    float left = points[0], right = points[0], top = points[1], bottom = points[1];
    for (int i = 1; i < count; i++) {
        left = std::min(left, points[i * 2]);
        right = std::max(right, points[i * 2]);
        top = std::min(top, points[i * 2 + 1]);
        bottom = std::max(bottom, points[i * 2 + 1]);
    }
    float unit = (flags & kScreenPixels) ? static_cast<float>(iCurrentResX) / 1280.0f : 1.0f;
    float toPixels = static_cast<float>(iCurrentResX) / 1280.0f / unit;
    const EdgeClip& clip = ClipRecorded ? Clip : RecentClip;
    if (clip.Holds(left * toPixels, top * toPixels, right * toPixels, bottom * toPixels))
        return clip.offset / toPixels;
    if (bottom - top >= 648.0f * unit)
        return 0.0f;
    float gap = -ScreenTopOnCanvas() * unit;
    return (top + bottom) / 2.0f < 360.0f * unit ? -gap : gap;
}

template<int Kind>
std::uint8_t* __fastcall CenteredPrimitiveDraw(std::uint8_t* primitive, void* context, void* state) {
    constexpr std::uint32_t kScreenPixels = 1u << 30;
    constexpr std::uint32_t kPixelRect = 1u << 29;
    const PrimitiveKind& kind = PrimitiveKinds[Kind];
    std::uint32_t flags = *reinterpret_cast<std::uint32_t*>(primitive + 8);
    float* points = reinterpret_cast<float*>(primitive + kind.pointsOffset);
    float resX = static_cast<float>(iCurrentResX), resY = static_cast<float>(iCurrentResY);
    bool screenRect = (flags & (kScreenPixels | kPixelRect)) == kPixelRect && kind.pointCount == 2
        && points[0] == 0.0f && points[1] == 0.0f && points[2] == resX && points[3] == resY;
    constexpr std::uint32_t kTextureCopy = 3u << 17;
    float drawn[8];
    std::memcpy(drawn, points, kind.pointCount * 2 * sizeof(float));
    if (DrawingLayer == HudLayer::MapTexture) {
        if ((flags & kTextureCopy) != kTextureCopy)
            std::memset(drawn, 0, sizeof(drawn));
    }
    else if (RecordingWorldOverlay(context)) {
        if (!(flags & kScreenPixels) && !screenRect) {
            for (int i = 0; i < kind.pointCount; i++) {
                drawn[i * 2] -= ScreenLeftOnCanvas();
                drawn[i * 2 + 1] -= ScreenTopOnCanvas();
            }
        }
    }
    else if (screenRect) {
        float pixelsPerUnit = fAspectRatio > fNativeAspect ? resY / 720.0f : resX / 1280.0f;
        drawn[0] = ScreenLeftOnCanvas() * pixelsPerUnit;
        drawn[1] = ScreenTopOnCanvas() * pixelsPerUnit;
        drawn[2] = (1280.0f - ScreenLeftOnCanvas()) * pixelsPerUnit;
        drawn[3] = (720.0f - ScreenTopOnCanvas()) * pixelsPerUnit;
    }
    else if (MovingHudToEdges()) {
        float offsetY = EdgeOffset(points, kind.pointCount, flags);
        for (int i = 0; i < kind.pointCount; i++)
            drawn[i * 2 + 1] += offsetY;
    }
    if (std::memcmp(drawn, points, kind.pointCount * 2 * sizeof(float)) == 0)
        return kind.draw(primitive, context, state);

    float original[8];
    std::memcpy(original, points, kind.pointCount * 2 * sizeof(float));
    std::memcpy(points, drawn, kind.pointCount * 2 * sizeof(float));
    std::uint8_t* next = kind.draw(primitive, context, state);
    std::memcpy(points, original, kind.pointCount * 2 * sizeof(float));
    return next;
}

PrimitiveDraw FontDraw = nullptr;

std::uint8_t* __fastcall CenteredFontDraw(std::uint8_t* font, void* context, void* state) {
    constexpr std::uint32_t kScreenPixels = 1u << 30;
    constexpr std::ptrdiff_t kGlyphs = 0x18, kGlyphCount = 0x28, kGlyphSize = 0x38, kGlyphRect = 0x0;
    auto* glyphs = *reinterpret_cast<std::uint8_t**>(font + kGlyphs);
    std::uint32_t count = *reinterpret_cast<std::uint32_t*>(font + kGlyphCount);
    std::uint32_t flags = *reinterpret_cast<std::uint32_t*>(font + 8);
    if (!glyphs || count == 0)
        return FontDraw(font, context, state);
    auto rect = [&](std::uint32_t i) { return reinterpret_cast<float*>(glyphs + i * kGlyphSize + kGlyphRect); };
    float offsetX = 0.0f, offsetY = 0.0f;
    if (RecordingWorldOverlay(context)) {
        if (!(flags & kScreenPixels)) {
            offsetX = -ScreenLeftOnCanvas();
            offsetY = -ScreenTopOnCanvas();
        }
    }
    else if (MovingHudToEdges()) {
        float bounds[4] = { rect(0)[0], rect(0)[1], rect(0)[2], rect(0)[3] };
        for (std::uint32_t i = 1; i < count; i++) {
            bounds[0] = std::min(bounds[0], rect(i)[0]);
            bounds[1] = std::min(bounds[1], rect(i)[1]);
            bounds[2] = std::max(bounds[2], rect(i)[2]);
            bounds[3] = std::max(bounds[3], rect(i)[3]);
        }
        offsetY = EdgeOffset(bounds, 2, flags);
    }
    if (offsetX == 0.0f && offsetY == 0.0f)
        return FontDraw(font, context, state);
    auto shift = [&](float x, float y) {
        for (std::uint32_t i = 0; i < count; i++) {
            rect(i)[0] += x;
            rect(i)[1] += y;
            rect(i)[2] += x;
            rect(i)[3] += y;
        }
    };
    shift(offsetX, offsetY);
    std::uint8_t* next = FontDraw(font, context, state);
    shift(-offsetX, -offsetY);
    return next;
}

PrimitiveDraw ReplaceDraw(const char* name, const char* pattern, void* replacement) {
    std::uint8_t* draw = Memory::PatternScan(exeModule, pattern);
    if (!draw) {
        SPDLOG_ERROR("HUD: World Overlay: {}: Pattern scan failed.", name);
        return nullptr;
    }
    auto* base = reinterpret_cast<std::uint8_t*>(exeModule);
    auto size = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.SizeOfImage;
    auto** slots = reinterpret_cast<std::uint8_t**>(base);
    std::uint8_t** slot = nullptr;
    int users = 0;
    for (std::size_t i = 0; i < size / sizeof(void*); i++) {
        if (slots[i] == draw) {
            slot = slots + i;
            users++;
        }
    }
    if (users != 1) {
        SPDLOG_ERROR("HUD: World Overlay: {}: Draw used by {} vtables (expected 1).", name, users);
        return nullptr;
    }
    Memory::Write(reinterpret_cast<std::uint8_t*>(slot), reinterpret_cast<std::uint8_t*>(replacement));
    SPDLOG_INFO("HUD: World Overlay: {}: Address is {:s}+{:x}", name, sExeName, draw - base);
    return reinterpret_cast<PrimitiveDraw>(draw);
}

template<int Kind>
void CenterPrimitives() {
    PrimitiveKind& kind = PrimitiveKinds[Kind];
    kind.draw = ReplaceDraw(kind.name, kind.pattern, reinterpret_cast<void*>(&CenteredPrimitiveDraw<Kind>));
}

SafetyHookInline BattleHudHook{};
SafetyHookInline MapTextureHook{};
SafetyHookInline PauseMapTextureHook{};
SafetyHookInline BeginTargetsHook{};
SafetyHookInline EndTargetsHook{};

std::uintptr_t __fastcall BeginTargets(std::uintptr_t device, std::uint8_t** targets, std::uintptr_t count, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) {
    constexpr std::ptrdiff_t kTargetSize = 0x50;
    std::uint8_t* target = targets && static_cast<int>(count) > 0 ? targets[0] : nullptr;
    bDrawingOffscreen = target && (*reinterpret_cast<int*>(target + kTargetSize) != iCurrentResX || *reinterpret_cast<int*>(target + kTargetSize + 4) != iCurrentResY);
    return BeginTargetsHook.call<std::uintptr_t>(device, targets, count, a, b, c);
}

std::uintptr_t __fastcall EndTargets(std::uintptr_t device, std::uintptr_t resolve) {
    bDrawingOffscreen = false;
    return EndTargetsHook.call<std::uintptr_t>(device, resolve);
}

void HookFunction(const char* name, const char* pattern, SafetyHookInline& hook, void* detour) {
    std::uint8_t* function = Memory::PatternScan(exeModule, pattern);
    if (!function) {
        SPDLOG_ERROR("HUD: {}: Pattern scan failed.", name);
        return;
    }
    hook = safetyhook::create_inline(function, detour, safetyhook::InlineHook::StartDisabled);
    if (!hook.enable())
        SPDLOG_ERROR("HUD: {}: Hook failed.", name);
    SPDLOG_INFO("HUD: {}: Address is {:s}+{:x}", name, sExeName, function - reinterpret_cast<std::uint8_t*>(exeModule));
}

template<HudLayer Layer, SafetyHookInline* Hook>
std::uintptr_t __fastcall DrawHudLayer(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    HudLayer outer = std::exchange(DrawingLayer, Layer);
    if constexpr (Layer == HudLayer::Battle) {
        Clip.active = false;
        ClipRecorded = false;
    }
    std::uintptr_t result = Hook->call<std::uintptr_t>(a, b, c, d);
    DrawingLayer = outer;
    return result;
}

void HookHudLayer(const char* name, const char* pattern, std::ptrdiff_t callOffset, SafetyHookInline& hook, void* detour) {
    std::uint8_t* call = Memory::PatternScan(exeModule, pattern);
    if (!call) {
        SPDLOG_ERROR("HUD: {}: Pattern scan failed.", name);
        return;
    }
    std::uint8_t* draw = Memory::GetRelativeAddr(call + callOffset + 1);
    hook = safetyhook::create_inline(draw, detour, safetyhook::InlineHook::StartDisabled);
    if (!hook.enable())
        SPDLOG_ERROR("HUD: {}: Hook failed.", name);
    SPDLOG_INFO("HUD: {}: Address is {:s}+{:x}", name, sExeName, draw - reinterpret_cast<std::uint8_t*>(exeModule));
}

void WorldOverlayCanvas()
{
    std::uint8_t* Begin2DRecordScanResult = Memory::PatternScan(exeModule, "48 8B 82 58 2B 00 00 48 89 8A ?? ?? 00 00 C7 00 44 00 00 00 B0 01");
    if (!Begin2DRecordScanResult) {
        SPDLOG_ERROR("HUD: World Overlay: Begin 2D Record: Pattern scan failed.");
        return;
    }
    SPDLOG_INFO("HUD: World Overlay: Begin 2D Record: Address is {:s}+{:x}", sExeName, Begin2DRecordScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
    static SafetyHookMid Begin2DRecordMidHook{};
    Begin2DRecordMidHook = safetyhook::create_mid(Begin2DRecordScanResult + 0xE,
        [](SafetyHookContext& ctx) {
            Begin2DRecordContext = reinterpret_cast<std::uint8_t*>(ctx.rdx);
            Begin2DRecordCommand = reinterpret_cast<const std::uint32_t*>(ctx.rax);
        });
    CenterPrimitives<0>();
    CenterPrimitives<1>();
    CenterPrimitives<2>();
    CenterPrimitives<3>();
    FontDraw = ReplaceDraw("Font", "40 55 56 41 54 41 55 48 8D 6C 24 B8 48 81 EC 48 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4", reinterpret_cast<void*>(&CenteredFontDraw));
    if (bDefog) {
        HookHudLayer("Map Texture", "40 88 AB BD 01 00 00 48 8B CF E8", 10, MapTextureHook, reinterpret_cast<void*>(&DrawHudLayer<HudLayer::MapTexture, &MapTextureHook>));
        HookFunction("Pause Map Texture", "40 57 48 83 EC 40 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 38 48 83 B9 10 48 01 00 00 48 8B F9 0F 84", PauseMapTextureHook, reinterpret_cast<void*>(&DrawHudLayer<HudLayer::MapTexture, &PauseMapTextureHook>));
    }
    if (bHudToEdges) {
        HookFunction("Begin Render Targets", "48 89 5C 24 10 57 48 81 EC A0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 84 24 90 00 00 00 48 63 81 8C 00 00 00 41 0F B6 F9", BeginTargetsHook, reinterpret_cast<void*>(&BeginTargets));
        HookFunction("End Render Targets", "48 89 5C 24 20 55 48 83 EC 20 8B EA 48 8B D9 E8 ?? ?? ?? ?? 48 63 83 8C 00 00 00 85 C0", EndTargetsHook, reinterpret_cast<void*>(&EndTargets));
        HookHudLayer("Battle HUD", "40 38 74 24 51 75 05 E8", 7, BattleHudHook, reinterpret_cast<void*>(&DrawHudLayer<HudLayer::Battle, &BattleHudHook>));
    }
}

struct GameCamera {
    std::uint8_t before[0x148];
    float fov;
    float aspect;
    std::uint8_t between[8];
    std::uint32_t flags;
};
static_assert(offsetof(GameCamera, aspect) == 0x14C && offsetof(GameCamera, flags) == 0x158);

SafetyHookInline CameraUpdateHook{};

bool __fastcall CameraUpdate(GameCamera* camera, bool force, bool keepProjection) {
    constexpr std::uint32_t kOrthographic = 1;
    constexpr float kWidestFov = 2.96f;
    float gameFov = camera->fov;
    float gameAspect = camera->aspect;
    bool showsScreen = std::abs(camera->aspect - fNativeAspect) < 0.01f || std::abs(camera->aspect - fAspectRatio) < 0.01f;
    if (!(camera->flags & kOrthographic) && showsScreen) {
        float keepWidth = std::max(1.0f, fNativeAspect / fAspectRatio);
        camera->fov = std::min(2.0f * std::atan(std::tan(gameFov / 2.0f) * keepWidth) * fFOVPercent / 100.0f, kWidestFov);
        camera->aspect = fAspectRatio;
    }
    bool result = CameraUpdateHook.call<bool>(camera, force, keepProjection);
    camera->fov = gameFov;
    camera->aspect = gameAspect;
    return result;
}

void Camera()
{
    std::uint8_t* CameraUpdateScanResult = Memory::PatternScan(exeModule, "48 89 5C 24 10 57 48 81 EC A0 00 00 00 32 C0 0F 29 B4 24 90 00 00 00 41");
    if (CameraUpdateScanResult) {
        SPDLOG_INFO("Camera: Update: Address is {:s}+{:x}", sExeName, CameraUpdateScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
        CameraUpdateHook = safetyhook::create_inline(CameraUpdateScanResult, &CameraUpdate, safetyhook::InlineHook::StartDisabled);
        if (!CameraUpdateHook.enable())
            SPDLOG_ERROR("Camera: Update: Hook failed.");
    }
    else {
        SPDLOG_ERROR("Camera: Update: Pattern scan failed.");
    }
}

constexpr int kGameTicksPerSecond = 60;
constexpr int kMostTicksPerFrame = 2;
constexpr std::uint64_t kPresentTest = 1;
std::int64_t llClockRate = 1;
HANDLE hFrameTimer = nullptr;
float fDisplayRefresh = 60.0f;
int iRequestedStep = 1;
int iTicksThisFrame = 1;
double dTickDebt = 0.0;
std::int64_t llLastFrameStart = 0;
std::int64_t llNextPresent = 0;
std::uint8_t** GameDevice = nullptr;
constexpr std::ptrdiff_t kTickRateOffset = 0x30C8;


std::int64_t Now() {
    LARGE_INTEGER time;
    QueryPerformanceCounter(&time);
    return time.QuadPart;
}

void SleepUntil(std::int64_t deadline) {
    std::int64_t sleepTime = deadline - Now() - llClockRate / 1000;
    if (sleepTime > 0) {
        LARGE_INTEGER due;
        due.QuadPart = -(sleepTime * 10'000'000 / llClockRate);
        if (SetWaitableTimer(hFrameTimer, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(hFrameTimer, INFINITE);
    }
    while (Now() < deadline)
        YieldProcessor();
}

int TargetFPS() {
    return bUnlock30FPS ? iFPSCap : std::min(iFPSCap, kGameTicksPerSecond / iRequestedStep);
}

UINT VSyncInterval(int fps) {
    float refreshesPerFrame = fDisplayRefresh / static_cast<float>(fps);
    float whole = std::round(refreshesPerFrame);
    return whole >= 1.0f && std::abs(refreshesPerFrame - whole) < 0.02f ? static_cast<UINT>(whole) : 0;
}

int MeasureTicks() {
    std::int64_t now = Now();
    dTickDebt = llLastFrameStart ? dTickDebt + static_cast<double>(now - llLastFrameStart) * kGameTicksPerSecond / llClockRate : 1.0;
    llLastFrameStart = now;
    int ticks = std::clamp(static_cast<int>(dTickDebt), 1, kMostTicksPerFrame);
    dTickDebt = std::clamp(dTickDebt - ticks, -1.0, 1.0);
    return ticks;
}

void KeepTickRate() {
    if (!GameDevice || !*GameDevice)
        return;
    float& tickRate = *reinterpret_cast<float*>(*GameDevice + kTickRateOffset);
    if (tickRate > 0.0f && tickRate != static_cast<float>(kGameTicksPerSecond)) {
        fDisplayRefresh = tickRate;
        tickRate = static_cast<float>(kGameTicksPerSecond);
        SPDLOG_INFO("Frame Rate: Display refresh is {:.2f} Hz; effects use the game's 60 ticks per second.", fDisplayRefresh);
    }
}

void PaceFrame(SafetyHookContext& ctx) {
    if (ctx.r8 & kPresentTest)
        return;
    int fps = TargetFPS();
    std::int64_t period = llClockRate / fps;
    std::int64_t now = Now();
    if (llNextPresent && now < llNextPresent) {
        SleepUntil(llNextPresent);
        llNextPresent += period;
    }
    else {
        llNextPresent = llNextPresent && now - llNextPresent < period ? llNextPresent + period : now + period;
    }
    ctx.rdx = VSyncInterval(fps);
}

void FrameRate()
{
    std::uint8_t* StepApplyScanResult = Memory::PatternScan(exeModule, "44 8B 05 ?? ?? ?? ?? 44 39 05 ?? ?? ?? ?? 74 ?? 33 D2 44 89 05");
    std::uint8_t* StepReapplyScanResult = nullptr;
    if (StepApplyScanResult) {
        for (std::uint8_t* load : Memory::PatternScanAll(exeModule, "44 8B 05 ?? ?? ?? ?? 33 D2")) {
            if (Memory::GetRelativeAddr(load + 3) == Memory::GetRelativeAddr(StepApplyScanResult + 3))
                StepReapplyScanResult = load;
        }
    }
    std::vector<std::uint8_t*> RefreshStoreScanResults = Memory::PatternScanAll(exeModule, "F3 0F 5E C8 F3 0F 11 ?? C8 30 00 00");
    std::uint8_t* PresentScanResult = Memory::PatternScan(exeModule, "8B 97 8C 30 00 00 45 33 C0 48 8B 01 FF 50 40");
    std::uint8_t* FrameWaitScanResult = Memory::PatternScan(exeModule, "8B 3D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 3B C3");
    if (FrameWaitScanResult && StepApplyScanResult && Memory::GetRelativeAddr(FrameWaitScanResult + 2) != Memory::GetRelativeAddr(StepApplyScanResult + 0xA))
        FrameWaitScanResult = nullptr;
    if (!StepApplyScanResult || !StepReapplyScanResult || RefreshStoreScanResults.size() != 2 || !PresentScanResult || !FrameWaitScanResult) {
        SPDLOG_ERROR("Frame Rate: Pattern scan(s) failed; the game keeps its own frame timing.");
        return;
    }

    LARGE_INTEGER clockRate;
    QueryPerformanceFrequency(&clockRate);
    llClockRate = clockRate.QuadPart;
    hFrameTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!hFrameTimer) {
        timeBeginPeriod(1);
        hFrameTimer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }



    std::uint8_t* DeviceLoad = StepApplyScanResult + 0x31;
    if (DeviceLoad[0] == 0x48 && DeviceLoad[1] == 0x8B && DeviceLoad[2] == 0x0D)
        GameDevice = reinterpret_cast<std::uint8_t**>(Memory::GetRelativeAddr(DeviceLoad + 3));

    SPDLOG_INFO("Frame Rate: Step: Address is {:s}+{:x}", sExeName, StepApplyScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
    static SafetyHookMid StepApplyMidHook{};
    StepApplyMidHook = safetyhook::create_mid(StepApplyScanResult + 7,
        [](SafetyHookContext& ctx) {
            int step = std::clamp(static_cast<int>(ctx.r8 & 0xFFFFFFFF), 1, kMostTicksPerFrame);
            if (step != iRequestedStep)
                SPDLOG_INFO("Frame Rate: The game asks for {} fps.", kGameTicksPerSecond / step);
            iRequestedStep = step;
            KeepTickRate();
            iTicksThisFrame = MeasureTicks();
            ctx.r8 = iTicksThisFrame;
        });
    static SafetyHookMid StepReapplyMidHook{};
    StepReapplyMidHook = safetyhook::create_mid(StepReapplyScanResult + 7,
        [](SafetyHookContext& ctx) {
            ctx.r8 = iTicksThisFrame;
        });

    static SafetyHookMid RefreshStoreMidHooks[2]{};
    for (int i = 0; i < 2; i++) {
        RefreshStoreMidHooks[i] = safetyhook::create_mid(RefreshStoreScanResults[i] + 4,
            [](SafetyHookContext& ctx) {
                fDisplayRefresh = ctx.xmm1.f32[0];
                ctx.xmm1.f32[0] = static_cast<float>(kGameTicksPerSecond);
                SPDLOG_INFO("Frame Rate: Display refresh is {:.2f} Hz; effects use the game's 60 ticks per second.", fDisplayRefresh);
            });
    }

    SPDLOG_INFO("Frame Rate: Frame Wait: Address is {:s}+{:x}", sExeName, FrameWaitScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
    static SafetyHookMid FrameWaitMidHook{};
    FrameWaitMidHook = safetyhook::create_mid(FrameWaitScanResult + 6,
        [](SafetyHookContext& ctx) {
            ctx.rdi = 0;
        });

    SPDLOG_INFO("Frame Rate: Present: Address is {:s}+{:x}", sExeName, PresentScanResult - reinterpret_cast<std::uint8_t*>(exeModule));
    static SafetyHookMid PresentMidHook{};
    PresentMidHook = safetyhook::create_mid(PresentScanResult + 9, PaceFrame);
    SPDLOG_INFO("Frame Rate: Up to {} fps; game speed follows real time.", iFPSCap);
}

DWORD __stdcall Main(void*) {
    Logging();
    Configuration();
    Resolution();
    HUD();
    if (bFixHUD)
        WorldOverlayCanvas();
    Camera();
    if (bFrameRate)
        FrameRate();
    return 1;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        thisModule = hModule;
        SetProcessDPIAware();
        if (HANDLE mainHandle = CreateThread(NULL, 0, Main, 0, NULL, 0)) {
            SetThreadPriority(mainHandle, THREAD_PRIORITY_HIGHEST);
            CloseHandle(mainHandle);
        }
    }
    return TRUE;
}