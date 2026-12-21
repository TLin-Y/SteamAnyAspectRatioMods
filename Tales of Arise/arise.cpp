#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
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

    namespace settings
    {
        float aspectRatio = 16.0f / 10.0f;
        bool skipIntro = true;

        float ReadFloat(const std::wstring& file, const wchar_t* section, const wchar_t* key, float fallback)
        {
            wchar_t text[32]{};
            GetPrivateProfileStringW(section, key, L"", text, static_cast<DWORD>(std::size(text)), file.c_str());
            const float value = std::wcstof(text, nullptr);
            return value > 0.0f ? value : fallback;
        }

        bool ReadBool(const std::wstring& file, const wchar_t* section, const wchar_t* key, bool fallback)
        {
            wchar_t text[16]{};
            GetPrivateProfileStringW(section, key, fallback ? L"true" : L"false", text, static_cast<DWORD>(std::size(text)), file.c_str());
            return _wcsnicmp(text, L"true", 4) == 0 || text[0] == L'1';
        }

        void Read(const std::wstring& file)
        {
            const float width = ReadFloat(file, L"AspectRatio", L"TargetWidth", 16.0f);
            const float height = ReadFloat(file, L"AspectRatio", L"TargetHeight", 10.0f);
            aspectRatio = width / height;
            skipIntro = ReadBool(file, L"Intro", L"Skip", true);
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

    namespace camera
    {
        SafetyHookMid aspectHook;

        bool Install()
        {
            constexpr std::array pattern{ 0xF3, 0x0F, 0x11, 0x47, 0x18, 0x8B, 0x83, 0x60, 0x02, 0x00, 0x00, 0x89, 0x47, 0x2C,
                0x8B, 0x83, 0x64, 0x02, 0x00, 0x00 };
            constexpr std::size_t storeAspect = 11;
            auto* code = game::Find(game::Section(".text"), pattern);
            if (!code)
                return false;
            aspectHook = safetyhook::create_mid(code + storeAspect, [](SafetyHookContext& ctx) {
                std::memcpy(&ctx.rax, &settings::aspectRatio, sizeof(settings::aspectRatio));
            });
            return static_cast<bool>(aspectHook);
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
        settings::Read((folder / "ToA_ARFix.ini").wstring());
        SPDLOG_INFO("{} v{}: aspect ratio {:.4f}, skip intro {}.", sFixName, sFixVersion, settings::aspectRatio, settings::skipIntro);
        if (settings::skipIntro)
            Report("Intro skip", game::Retry(intro::Skip));
        Report("Aspect ratio", game::Retry(camera::Install));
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
