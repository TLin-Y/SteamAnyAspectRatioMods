#include "stdafx.h"
#include "version.h"
#include "embedded.inc"

#include <cstring>
#include <inipp/inipp.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>

namespace
{
    HMODULE thisModule = nullptr;

    namespace Config
    {
        bool enabled = true;
    }

    namespace Mono
    {
        using Domain = void;
        using Assembly = void;
        using Image = void;
        using Class = void;
        using Method = void;
        using Object = void;
        using String = void;
        using Thread = void;

        struct Api
        {
            Domain* (*get_root_domain)();
            Thread* (*thread_attach)(Domain*);
            void (*thread_detach)(Thread*);
            void (*assembly_foreach)(void (*)(Assembly*, void*), void*);
            Image* (*assembly_get_image)(Assembly*);
            const char* (*image_get_name)(Image*);
            Image* (*image_open_from_data_with_name)(char*, std::uint32_t, int, int*, int, const char*);
            Assembly* (*assembly_load_from_full)(Image*, const char*, int*, int);
            Class* (*class_from_name)(Image*, const char*, const char*);
            Method* (*class_get_method_from_name)(Class*, const char*, int);
            Object* (*runtime_invoke)(Method*, void*, void**, Object**);
            String* (*string_new)(Domain*, const char*);
            String* (*object_to_string)(Object*, Object**);
            char* (*string_to_utf8)(String*);
            void (*free)(void*);
        } api{};

        bool Load(HMODULE module)
        {
            bool ok = true;
            auto bind = [&](auto& slot, const char* name) {
                slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(GetProcAddress(module, name));
                if (!slot)
                {
                    SPDLOG_ERROR("Mono export missing: {}", name);
                    ok = false;
                }
            };
            bind(api.get_root_domain, "mono_get_root_domain");
            bind(api.thread_attach, "mono_thread_attach");
            bind(api.thread_detach, "mono_thread_detach");
            bind(api.assembly_foreach, "mono_assembly_foreach");
            bind(api.assembly_get_image, "mono_assembly_get_image");
            bind(api.image_get_name, "mono_image_get_name");
            bind(api.image_open_from_data_with_name, "mono_image_open_from_data_with_name");
            bind(api.assembly_load_from_full, "mono_assembly_load_from_full");
            bind(api.class_from_name, "mono_class_from_name");
            bind(api.class_get_method_from_name, "mono_class_get_method_from_name");
            bind(api.runtime_invoke, "mono_runtime_invoke");
            bind(api.string_new, "mono_string_new");
            bind(api.object_to_string, "mono_object_to_string");
            bind(api.string_to_utf8, "mono_string_to_utf8");
            bind(api.free, "mono_free");
            return ok;
        }

        bool HasImage(const char* name)
        {
            struct Search
            {
                const char* name;
                bool found;
            } search{ name, false };
            api.assembly_foreach([](Assembly* assembly, void* data) {
                auto* s = static_cast<Search*>(data);
                Image* image = api.assembly_get_image(assembly);
                const char* imageName = image ? api.image_get_name(image) : nullptr;
                if (imageName && std::strcmp(imageName, s->name) == 0)
                    s->found = true;
            }, &search);
            return search.found;
        }

        std::string Describe(Object* exception)
        {
            Object* inner = nullptr;
            String* text = api.object_to_string(exception, &inner);
            if (!text || inner)
                return "unknown exception";
            char* utf8 = api.string_to_utf8(text);
            std::string result = utf8 ? utf8 : "";
            api.free(utf8);
            return result;
        }
    }

    namespace Managed
    {
        constexpr const char* assemblyName = "RainWorldARFix.Managed";

        bool Start(Mono::Domain* domain, const std::filesystem::path& folder)
        {
            int status = 0;
            Mono::Image* image = Mono::api.image_open_from_data_with_name(
                reinterpret_cast<char*>(const_cast<unsigned char*>(managedAssembly)), managedAssemblySize, 1, &status, 0, assemblyName);
            Mono::Assembly* assembly = image ? Mono::api.assembly_load_from_full(image, assemblyName, &status, 0) : nullptr;
            Mono::Class* entry = assembly ? Mono::api.class_from_name(Mono::api.assembly_get_image(assembly), "RainWorldARFix", "Entry") : nullptr;
            Mono::Method* init = entry ? Mono::api.class_get_method_from_name(entry, "Init", 3) : nullptr;
            if (!init)
            {
                SPDLOG_ERROR("Managed part not loaded (status {}).", status);
                return false;
            }
            std::intptr_t bundle = reinterpret_cast<std::intptr_t>(shaderBundle);
            int bundleSize = static_cast<int>(shaderBundleSize);
            void* args[] = { Mono::api.string_new(domain, folder.string().c_str()), &bundle, &bundleSize };
            Mono::Object* exception = nullptr;
            Mono::api.runtime_invoke(init, nullptr, args, &exception);
            if (exception)
            {
                SPDLOG_ERROR("Managed Init failed: {}", Mono::Describe(exception));
                return false;
            }
            SPDLOG_INFO("Managed part started.");
            return true;
        }
    }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        return _wcsicmp(std::filesystem::path(path).filename().c_str(), L"RainWorld.exe") == 0;
    }

    bool ReadConfig(const std::filesystem::path& path)
    {
        std::ifstream file(path);
        if (!file)
        {
            SPDLOG_INFO("No INI found: using defaults.");
            return true;
        }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", Config::enabled);
        SPDLOG_INFO("Enabled={}", Config::enabled);
        return true;
    }

    bool Initialize()
    {
        wchar_t modulePath[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(thisModule, modulePath, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return false;
        const auto directory = std::filesystem::path(modulePath).parent_path();
        try
        {
            auto logger = spdlog::rotating_logger_mt(sFixName, (directory / (sFixName + ".log")).string(), 1024 * 1024, 1);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
        }
        catch (const spdlog::spdlog_ex& error)
        {
            OutputDebugStringA(error.what());
            return false;
        }
        SPDLOG_INFO("{} v{}", sFixName, sFixVersion);
        if (!ReadConfig(directory / (sFixName + ".ini")) || !Config::enabled)
            return true;

        HMODULE mono = nullptr;
        Mono::Domain* domain = nullptr;
        const DWORD start = GetTickCount();
        for (int attempt = 0; attempt < 6000 && !domain; ++attempt)
        {
            if (!mono && (mono = GetModuleHandleW(L"mono-2.0-bdwgc.dll")) && !Mono::Load(mono))
                return false;
            if (mono && Mono::api.get_root_domain() && Mono::HasImage("Assembly-CSharp") && Mono::HasImage("MonoMod.RuntimeDetour"))
                domain = Mono::api.get_root_domain();
            else
                Sleep(10);
        }
        if (!domain)
        {
            SPDLOG_ERROR("Game scripts or BepInEx not loaded after 60 seconds.");
            return false;
        }
        SPDLOG_INFO("Game scripts ready after {} ms.", GetTickCount() - start);
        Mono::Thread* thread = Mono::api.thread_attach(domain);
        const bool started = Managed::Start(domain, directory);
        Mono::api.thread_detach(thread);
        return started;
    }

    DWORD WINAPI Main(void*)
    {
        return Initialize() ? 0 : 1;
    }
}

extern "C" __declspec(dllexport) void ARFixLog(const char* line)
{
    SPDLOG_INFO("{}", line ? line : "");
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        if (!IsGameProcess())
            return TRUE;
        thisModule = module;
        if (const HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr))
            CloseHandle(thread);
    }
    return TRUE;
}
