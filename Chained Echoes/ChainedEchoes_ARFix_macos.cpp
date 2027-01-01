#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for macOS arm64.");

extern "C" void objc_msgSend();
extern "C" void* objc_getClass(const char* name);
extern "C" void* sel_registerName(const char* name);
using CGDisplayModeRef = struct CGDisplayMode*;
extern "C" std::uint32_t CGMainDisplayID();
extern "C" CGDisplayModeRef CGDisplayCopyDisplayMode(std::uint32_t display);
extern "C" std::size_t CGDisplayModeGetPixelWidth(CGDisplayModeRef mode);
extern "C" std::size_t CGDisplayModeGetPixelHeight(CGDisplayModeRef mode);
extern "C" void CGDisplayModeRelease(CGDisplayModeRef mode);
extern "C" kern_return_t mach_vm_allocate(vm_map_t task, mach_vm_address_t* address, mach_vm_size_t size, int flags);
extern "C" kern_return_t mach_vm_protect(vm_map_t task, mach_vm_address_t address, mach_vm_size_t size, boolean_t setMaximum,
                                         vm_prot_t protection);
extern "C" kern_return_t mach_vm_remap(vm_map_t task, mach_vm_address_t* address, mach_vm_size_t size,
                                       mach_vm_offset_t mask, int flags, vm_map_t sourceTask, mach_vm_address_t source,
                                       boolean_t copy, vm_prot_t* current, vm_prot_t* maximum, vm_inherit_t inheritance);

asm(R"(
.section __TEXT,__text
.p2align 14
_AarIslands:
.fill 16384, 1, 0
)");
extern "C" __attribute__((visibility("hidden"))) std::uint32_t AarIslands[];

namespace
{
    using namespace std::string_view_literals;

    const std::string sFixName = "ChainedEchoes_ARFix";
    constexpr const char* sFixVersion = "1.0.0";
    constexpr std::string_view gameExecutable = "Chained Echoes";

    using UnityObject = void*;
    using MethodInfo = void*;

    struct Size
    {
        int width = 0;
        int height = 0;

        bool operator==(const Size&) const = default;

        bool IsValid() const
        {
            return width > 0 && height > 0;
        }

        float Aspect() const
        {
            return static_cast<float>(width) / static_cast<float>(height);
        }
    };

    void ReportFailure(const char* message)
    {
        SPDLOG_ERROR("{}", message);
        std::fprintf(stderr, "%s\n", message);
    }

    std::optional<std::filesystem::path> ModFolder()
    {
        Dl_info info{};
        if (!dladdr(reinterpret_cast<void*>(&ModFolder), &info) || !info.dli_fname)
            return std::nullopt;
        std::error_code error;
        const auto path = std::filesystem::absolute(info.dli_fname, error);
        return error ? std::nullopt : std::optional(path.parent_path());
    }

    enum class Code
    {
        Native,
        Compiled
    };

    class Hook
    {
    public:
        template <typename Result, typename... Arguments>
        Result unsafe_call(Arguments... arguments)
        {
            return reinterpret_cast<Result (*)(Arguments...)>(original)(arguments...);
        }

        bool Install(void* function, void* detour, Code code)
        {
            static std::size_t installed = 0;
            auto* const target = static_cast<std::uint32_t*>(function);
            std::uint32_t* const island = AarIslands + installed++ * islandWords;
            std::uint32_t words[islandWords]{};
            WriteJump(words, detour, x16);
            const bool isMoved = code == Code::Compiled ? MoveCompiled(target, words + jumpWords)
                                                        : MoveNative(target, island + jumpWords, words + jumpWords);
            if (!isMoved || !Replace(island, words, islandWords))
                return false;
            original = island + jumpWords;
            return code == Code::Compiled ? PatchCompiled(target, island) : PatchNative(target, island);
        }

    private:
        static constexpr std::size_t jumpWords = 4;
        static constexpr std::size_t islandWords = 16;
        static constexpr std::uint32_t x16 = 16;

        void* original = nullptr;

        static void WriteJump(std::uint32_t* at, const void* target, std::uint32_t scratch)
        {
            constexpr std::uint32_t loadLiteral = 0x58000040;
            constexpr std::uint32_t branchToRegister = 0xD61F0000;
            at[0] = loadLiteral | scratch;
            at[1] = branchToRegister | (scratch << 5);
            std::memcpy(at + 2, &target, sizeof(target));
        }

        static bool WriteBranch(std::uint32_t* at, const std::uint32_t* from, const std::uint32_t* to)
        {
            constexpr std::int64_t reach = 1 << 25;
            const std::int64_t words = to - from;
            *at = 0x14000000 | (static_cast<std::uint32_t>(words) & 0x03FFFFFF);
            return words >= -reach && words < reach;
        }

        static bool IsMovable(std::uint32_t word)
        {
            const bool isAddress = (word & 0x1F000000) == 0x10000000;
            const bool isLiteralLoad = (word & 0x3B000000) == 0x18000000;
            const bool isBranch = (word & 0x1C000000) == 0x14000000;
            return !isAddress && !isLiteralLoad && !isBranch;
        }

        static std::uint32_t UnusedRegister(const std::uint32_t* words)
        {
            constexpr std::uint32_t firstScratch = 9;
            constexpr std::uint32_t lastScratch = 14;
            for (std::uint32_t number = firstScratch; number <= lastScratch; ++number)
            {
                const bool isUsed = std::any_of(words, words + jumpWords, [&](std::uint32_t word) {
                    return (word & 31) == number || ((word >> 5) & 31) == number || ((word >> 10) & 31) == number ||
                           ((word >> 16) & 31) == number;
                });
                if (!isUsed)
                    return number;
            }
            return 0;
        }

        static bool MoveCompiled(const std::uint32_t* target, std::uint32_t* out)
        {
            const std::uint32_t scratch = UnusedRegister(target);
            std::copy_n(target, jumpWords, out);
            WriteJump(out + jumpWords, target + jumpWords, scratch);
            return scratch != 0 && std::all_of(target, target + jumpWords, IsMovable);
        }

        static bool MoveNative(const std::uint32_t* target, const std::uint32_t* island, std::uint32_t* out)
        {
            const std::uint32_t word = *target;
            const bool isBranch = (word & 0xFC000000) == 0x14000000;
            const bool isPageAddress = (word & 0x9F000000) == 0x90000000;
            if (isBranch)
            {
                WriteJump(out, target + (static_cast<std::int32_t>(word << 6) >> 6), x16);
                return true;
            }
            if (isPageAddress)
            {
                const std::uint32_t bits = ((word >> 29) & 3) | (((word >> 5) & 0x7FFFF) << 2);
                const std::int64_t pages = static_cast<std::int32_t>(bits << 11) >> 11;
                const std::uint64_t value = (reinterpret_cast<std::uint64_t>(target) & ~0xFFFull) + pages * 4096;
                out[0] = 0x58000040 | (word & 31);
                std::memcpy(out + 2, &value, sizeof(value));
                return WriteBranch(out + 1, island + 1, target + 1);
            }
            out[0] = word;
            return IsMovable(word) && WriteBranch(out + 1, island + 1, target + 1);
        }

        static bool PatchCompiled(std::uint32_t* target, const std::uint32_t* island)
        {
            pthread_jit_write_protect_np(0);
            WriteJump(target, island, x16);
            pthread_jit_write_protect_np(1);
            sys_icache_invalidate(target, jumpWords * sizeof(*target));
            return true;
        }

        static bool PatchNative(std::uint32_t* target, const std::uint32_t* island)
        {
            std::uint32_t branch = 0;
            return WriteBranch(&branch, target, island) && Replace(target, &branch, 1);
        }

        static bool Replace(std::uint32_t* target, const std::uint32_t* words, std::size_t count)
        {
            const mach_port_t task = mach_task_self();
            const auto address = reinterpret_cast<mach_vm_address_t>(target);
            mach_vm_address_t page = address & ~static_cast<mach_vm_address_t>(vm_page_size - 1);
            mach_vm_address_t copy = 0;
            if (mach_vm_allocate(task, &copy, vm_page_size, VM_FLAGS_ANYWHERE) != KERN_SUCCESS)
                return false;
            std::memcpy(reinterpret_cast<void*>(copy), reinterpret_cast<void*>(page), vm_page_size);
            std::memcpy(reinterpret_cast<void*>(copy + (address - page)), words, count * sizeof(*words));
            vm_prot_t current = 0;
            vm_prot_t maximum = 0;
            if (mach_vm_protect(task, copy, vm_page_size, FALSE, VM_PROT_READ | VM_PROT_EXECUTE) != KERN_SUCCESS ||
                mach_vm_remap(task, &page, vm_page_size, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, task, copy, FALSE,
                              &current, &maximum, VM_INHERIT_COPY) != KERN_SUCCESS)
                return false;
            sys_icache_invalidate(target, count * sizeof(*words));
            return true;
        }
    };

    template <typename Detour>
    bool InstallHook(Hook& hook, void* target, Detour detour, const char* name, Code code = Code::Compiled)
    {
        if (!target)
        {
            SPDLOG_ERROR("{} not found.", name);
            return false;
        }
        if (!hook.Install(target, reinterpret_cast<void*>(detour), code))
        {
            SPDLOG_ERROR("Cannot hook {}.", name);
            return false;
        }
        SPDLOG_INFO("Hooked {}.", name);
        return true;
    }

    struct ManagedArray
    {
        void* header[3];
        std::size_t count;
        UnityObject items[1];
    };

    template <typename T>
    T& FieldAt(UnityObject object, std::size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
    }

    int FloorToEven(float value)
    {
        constexpr float tolerance = 0.01f;
        return (std::max)(2, static_cast<int>(std::floor(value / 2.0f + tolerance)) * 2);
    }
}

namespace Mono
{
    namespace
    {
        using Class = void*;

        void* runtime = nullptr;
        void* domain = nullptr;
        Hook invokeHook;

        struct Exports
        {
            void* (*getDomain)();
            void (*forEachAssembly)(void (*visit)(void* assembly, void* data), void* data);
            void* (*getImage)(void* assembly);
            Class (*getClass)(void* image, const char* space, const char* name);
            void* (*getField)(Class type, const char* name);
            std::uint32_t (*getFieldOffset)(void* field);
            void* (*lookupInternalCall)(MethodInfo method);
            void* (*compile)(MethodInfo method);
            MethodInfo (*nextMethod)(Class type, void** iterator);
            const char* (*getMethodName)(MethodInfo method);
            std::uint32_t (*getMethodFlags)(MethodInfo method, std::uint32_t* implementationFlags);
            void* (*getSignature)(MethodInfo method);
            std::uint32_t (*getParameterCount)(void* signature);
            void* (*nextParameter)(void* signature, void** iterator);
            Class (*getTypeClass)(void* type);
            const char* (*getClassName)(Class type);
            void* (*getClassType)(Class type);
            void* (*getTypeObject)(void* domain, void* type);
            int (*getStringLength)(const void* string);
            const char16_t* (*getStringCharacters)(const void* string);
            const void* (*newStringOfLength)(void* domain, const char16_t* text, std::int32_t length);

            const void* newString(std::u16string_view text) const
            {
                return newStringOfLength(domain, text.data(), static_cast<std::int32_t>(text.size()));
            }
        };
        Exports exports{};

        template <typename Function>
        bool LoadExport(Function& function, const char* name)
        {
            function = reinterpret_cast<Function>(dlsym(runtime, name));
            if (!function)
                SPDLOG_ERROR("{} is not exported.", name);
            return function != nullptr;
        }

        bool LoadExports()
        {
            return LoadExport(exports.getDomain, "mono_get_root_domain") &&
                   LoadExport(exports.forEachAssembly, "mono_assembly_foreach") &&
                   LoadExport(exports.getImage, "mono_assembly_get_image") &&
                   LoadExport(exports.getClass, "mono_class_from_name") &&
                   LoadExport(exports.getField, "mono_class_get_field_from_name") &&
                   LoadExport(exports.getFieldOffset, "mono_field_get_offset") &&
                   LoadExport(exports.lookupInternalCall, "mono_lookup_internal_call") &&
                   LoadExport(exports.compile, "mono_compile_method") &&
                   LoadExport(exports.nextMethod, "mono_class_get_methods") &&
                   LoadExport(exports.getMethodName, "mono_method_get_name") &&
                   LoadExport(exports.getMethodFlags, "mono_method_get_flags") &&
                   LoadExport(exports.getSignature, "mono_method_signature") &&
                   LoadExport(exports.getParameterCount, "mono_signature_get_param_count") &&
                   LoadExport(exports.nextParameter, "mono_signature_get_params") &&
                   LoadExport(exports.getTypeClass, "mono_class_from_mono_type") &&
                   LoadExport(exports.getClassName, "mono_class_get_name") &&
                   LoadExport(exports.getClassType, "mono_class_get_type") &&
                   LoadExport(exports.getTypeObject, "mono_type_get_object") &&
                   LoadExport(exports.getStringLength, "mono_string_length") &&
                   LoadExport(exports.getStringCharacters, "mono_string_chars") &&
                   LoadExport(exports.newStringOfLength, "mono_string_new_utf16");
        }

        bool LoadRuntime()
        {
            char executable[4096]{};
            std::uint32_t size = sizeof(executable);
            if (_NSGetExecutablePath(executable, &size) != 0)
                return false;
            const auto contents = std::filesystem::path(executable).parent_path().parent_path();
            const std::string library = contents / "Frameworks" / "libmonobdwgc-2.0.dylib";
            runtime = dlopen(library.c_str(), RTLD_LAZY);
            return runtime && LoadExports();
        }

        Class FindClass(const char* space, const char* name)
        {
            struct Search
            {
                const char* space;
                const char* name;
                Class found;
            } search{ space, name, nullptr };
            exports.forEachAssembly([](void* assembly, void* data) {
                auto& wanted = *static_cast<Search*>(data);
                void* const image = wanted.found ? nullptr : exports.getImage(assembly);
                if (image)
                    wanted.found = exports.getClass(image, wanted.space, wanted.name);
            }, &search);
            return search.found;
        }

        bool IsInternalCall(MethodInfo method)
        {
            constexpr std::uint32_t internalCall = 0x1000;
            std::uint32_t flags = 0;
            exports.getMethodFlags(method, &flags);
            return (flags & internalCall) != 0;
        }

        template <typename Condition>
        MethodInfo FindMethodWhere(Class type, const char* name, Condition condition)
        {
            void* iterator = nullptr;
            while (const MethodInfo method = type ? exports.nextMethod(type, &iterator) : nullptr)
                if (std::strcmp(exports.getMethodName(method), name) == 0 && condition(method))
                    return method;
            return nullptr;
        }

        template <typename Function>
        bool FindInternalCall(Function& function, std::string_view fullName)
        {
            const std::size_t separator = fullName.find("::");
            const std::size_t dot = fullName.rfind('.', separator);
            const std::string space(fullName.substr(0, dot));
            const std::string type(fullName.substr(dot + 1, separator - dot - 1));
            const std::string name(fullName.substr(separator + 2));
            const MethodInfo method = FindMethodWhere(FindClass(space.c_str(), type.c_str()), name.c_str(), IsInternalCall);
            function = method ? reinterpret_cast<Function>(exports.lookupInternalCall(method)) : nullptr;
            if (!function)
                SPDLOG_ERROR("{} not found.", fullName);
            return function != nullptr;
        }

        void* Compile(MethodInfo method)
        {
            struct MethodHeader
            {
                std::uint16_t flags;
                std::uint16_t implementationFlags;
            };
            constexpr std::uint16_t noInlining = 0x0008;
            if (!method)
                return nullptr;
            if (IsInternalCall(method))
                return exports.lookupInternalCall(method);
            static_cast<MethodHeader*>(method)->implementationFlags |= noInlining;
            return exports.compile(method);
        }

        void* FindMethodCode(Class type, const char* name, std::uint32_t parameterCount)
        {
            return Compile(FindMethodWhere(type, name, [&](MethodInfo method) {
                return exports.getParameterCount(exports.getSignature(method)) == parameterCount;
            }));
        }

        bool HasParameters(MethodInfo method, std::initializer_list<std::string_view> types)
        {
            void* const signature = exports.getSignature(method);
            if (exports.getParameterCount(signature) != types.size())
                return false;
            void* iterator = nullptr;
            return std::ranges::all_of(types, [&](std::string_view type) {
                return type == exports.getClassName(exports.getTypeClass(exports.nextParameter(signature, &iterator)));
            });
        }

        template <typename Function>
        bool FindMethod(Function& function, Class type, const char* name, std::initializer_list<std::string_view> types)
        {
            function = reinterpret_cast<Function>(
                Compile(FindMethodWhere(type, name, [&](MethodInfo method) { return HasParameters(method, types); })));
            if (!function)
                SPDLOG_ERROR("Method {} not found.", name);
            return function != nullptr;
        }

        void* TypeObject(Class type)
        {
            return type ? exports.getTypeObject(domain, exports.getClassType(type)) : nullptr;
        }

        std::u16string_view Text(const void* string)
        {
            return string ? std::u16string_view(exports.getStringCharacters(string),
                                              static_cast<std::size_t>(exports.getStringLength(string)))
                          : std::u16string_view();
        }

        std::optional<std::size_t> FindFieldOffset(Class type, const char* name)
        {
            void* const field = type ? exports.getField(type, name) : nullptr;
            if (!field)
                return std::nullopt;
            return exports.getFieldOffset(field);
        }
    }
}

namespace Unity
{
    namespace
    {
        enum class FullScreenMode : int
        {
            FullScreenWindow = 1,
            Windowed = 3
        };

        struct Rect
        {
            float x;
            float y;
            float width;
            float height;
        };

        struct Matrix
        {
            float column[4][4];
        };

        struct CameraCalls
        {
            float (*getAspect)(UnityObject camera);
            float (*getOrthographicSize)(UnityObject camera);
            void (*setOrthographicSize)(UnityObject camera, float value);
            void (*setPixelRect)(UnityObject camera, const Rect* rect);
            void (*resetViewMatrix)(UnityObject camera);
            void (*getViewMatrix)(UnityObject camera, Matrix* matrix);
            void (*setViewMatrix)(UnityObject camera, const Matrix* matrix);
        };
        CameraCalls camera{};

        struct Vector2
        {
            float x;
            float y;

            bool operator==(const Vector2&) const = default;
        };

        struct Vector3
        {
            float x;
            float y;
            float z;
        };

        struct Bounds
        {
            Vector3 center;
            Vector3 extents;
        };

        struct TransformCalls
        {
            UnityObject (*ofComponent)(UnityObject component);
            int (*getChildCount)(UnityObject transform);
            UnityObject (*getChild)(UnityObject transform, int index);
            void (*getAnchorMin)(UnityObject transform, Vector2* anchor);
            void (*setAnchorMin)(UnityObject transform, const Vector2* anchor);
            void (*getAnchorMax)(UnityObject transform, Vector2* anchor);
            void (*setAnchorMax)(UnityObject transform, const Vector2* anchor);
            void (*getPivot)(UnityObject transform, Vector2* pivot);
            void (*getSizeDelta)(UnityObject transform, Vector2* size);
            void (*setSizeDelta)(UnityObject transform, const Vector2* size);
            void (*getLocalScale)(UnityObject transform, Vector3* scale);
        };
        TransformCalls transform{};

        bool (*isEnabled)(UnityObject behaviour) = nullptr;
        void (*setEnabled)(UnityObject behaviour, bool enabled) = nullptr;
        UnityObject (*gameObjectOf)(UnityObject component) = nullptr;
        UnityObject (*addComponent)(UnityObject gameObject, void* type) = nullptr;
        const void* (*getName)(UnityObject object) = nullptr;
        void (*getRendererBounds)(UnityObject renderer, Bounds* bounds) = nullptr;
        void (*getActiveScene)(int* handle) = nullptr;

        int ActiveScene()
        {
            int handle = 0;
            getActiveScene(&handle);
            return handle;
        }

        UnityObject (*getComponent)(UnityObject gameObject, void* type, MethodInfo method) = nullptr;

        constexpr std::size_t nativePointerOffset = 0x10;
        std::size_t instanceIdOffset = 0;

        bool IsAlive(UnityObject object)
        {
            return object && FieldAt<void*>(object, nativePointerOffset);
        }

        int InstanceId(UnityObject object)
        {
            return FieldAt<int>(FieldAt<void*>(object, nativePointerOffset), instanceIdOffset);
        }

        struct ScreenCalls
        {
            int (*getWidth)();
            int (*getHeight)();
            void (*setResolution)(int width, int height, FullScreenMode mode, int refreshRate);
            void (*setFullScreen)(bool fullScreen);
        };
        ScreenCalls screen{};

        bool ResolveUiCalls()
        {
            using Mono::FindInternalCall;
            return FindInternalCall(transform.ofComponent, "UnityEngine.Component::get_transform") &&
                   FindInternalCall(transform.getChildCount, "UnityEngine.Transform::get_childCount") &&
                   FindInternalCall(transform.getChild, "UnityEngine.Transform::GetChild") &&
                   FindInternalCall(transform.getAnchorMin, "UnityEngine.RectTransform::get_anchorMin_Injected") &&
                   FindInternalCall(transform.setAnchorMin, "UnityEngine.RectTransform::set_anchorMin_Injected") &&
                   FindInternalCall(transform.getAnchorMax, "UnityEngine.RectTransform::get_anchorMax_Injected") &&
                   FindInternalCall(transform.setAnchorMax, "UnityEngine.RectTransform::set_anchorMax_Injected") &&
                   FindInternalCall(transform.getPivot, "UnityEngine.RectTransform::get_pivot_Injected") &&
                   FindInternalCall(transform.getSizeDelta, "UnityEngine.RectTransform::get_sizeDelta_Injected") &&
                   FindInternalCall(transform.setSizeDelta, "UnityEngine.RectTransform::set_sizeDelta_Injected") &&
                   FindInternalCall(transform.getLocalScale, "UnityEngine.Transform::get_localScale_Injected") &&
                   FindInternalCall(getRendererBounds, "UnityEngine.Renderer::get_bounds_Injected") &&
                   FindInternalCall(getActiveScene,
                                    "UnityEngine.SceneManagement.SceneManager::GetActiveScene_Injected") &&
                   FindInternalCall(setEnabled, "UnityEngine.Behaviour::set_enabled") &&
                   FindInternalCall(gameObjectOf, "UnityEngine.Component::get_gameObject") &&
                   FindInternalCall(addComponent, "UnityEngine.GameObject::Internal_AddComponentWithType") &&
                   FindInternalCall(getName, "UnityEngine.Object::GetName");
        }

        bool FindInstanceIds()
        {
            int (*getOffset)() = nullptr;
            if (!Mono::FindInternalCall(getOffset, "UnityEngine.Object::GetOffsetOfInstanceIDInCPlusPlusObject"))
                return false;
            instanceIdOffset = static_cast<std::size_t>(getOffset());
            return true;
        }

        bool ResolveCalls()
        {
            using Mono::FindInternalCall;
            return ResolveUiCalls() && FindInternalCall(isEnabled, "UnityEngine.Behaviour::get_enabled") &&
                   FindInternalCall(camera.getAspect, "UnityEngine.Camera::get_aspect") &&
                   FindInternalCall(camera.setPixelRect, "UnityEngine.Camera::set_pixelRect_Injected") &&
                   FindInternalCall(camera.resetViewMatrix, "UnityEngine.Camera::ResetWorldToCameraMatrix") &&
                   FindInternalCall(camera.getViewMatrix, "UnityEngine.Camera::get_worldToCameraMatrix_Injected") &&
                   FindInternalCall(camera.setViewMatrix, "UnityEngine.Camera::set_worldToCameraMatrix_Injected") &&
                   FindInternalCall(camera.getOrthographicSize, "UnityEngine.Camera::get_orthographicSize") &&
                   FindInternalCall(camera.setOrthographicSize, "UnityEngine.Camera::set_orthographicSize") &&
                   FindInternalCall(screen.getWidth, "UnityEngine.Screen::get_width") &&
                   FindInternalCall(screen.getHeight, "UnityEngine.Screen::get_height") &&
                   FindInternalCall(screen.setResolution, "UnityEngine.Screen::SetResolution") &&
                   FindInternalCall(screen.setFullScreen, "UnityEngine.Screen::set_fullScreen");
        }
    }
}

namespace Config
{
    namespace
    {
        constexpr int maxDimension = 16384;
        constexpr int useGameSize = 1;

        constexpr float gameAspect = 16.0f / 9.0f;
        constexpr float unlimitedAspect = 100.0f;

        std::atomic<float> maxHudAspect = gameAspect;
        std::atomic<std::uint64_t> packedResolution = 0;
        std::filesystem::path iniPath;
        std::optional<std::filesystem::file_time_type> loadedWriteTime;

        std::string Trim(const std::string& text)
        {
            constexpr const char* blanks = " \t\r\n";
            const std::size_t start = text.find_first_not_of(blanks);
            return start == std::string::npos ? "" : text.substr(start, text.find_last_not_of(blanks) - start + 1);
        }

        std::string ReadText(const std::filesystem::path& ini, std::string_view section, std::string_view key)
        {
            std::ifstream file(ini);
            std::string currentSection;
            for (std::string line; std::getline(file, line);)
            {
                line = Trim(line);
                if (line.empty() || line[0] == ';' || line[0] == '#')
                    continue;
                if (line.front() == '[' && line.back() == ']')
                {
                    currentSection = line.substr(1, line.size() - 2);
                    continue;
                }
                const std::size_t equals = line.find('=');
                if (equals != std::string::npos && currentSection == section && Trim(line.substr(0, equals)) == key)
                    return Trim(line.substr(equals + 1));
            }
            return "";
        }

        float ParseNumber(const std::string& text)
        {
            return std::strtof(text.c_str(), nullptr);
        }

        int ReadInteger(const std::filesystem::path& ini, std::string_view section, std::string_view key)
        {
            return static_cast<int>(std::strtol(ReadText(ini, section, key).c_str(), nullptr, 10));
        }

        float ReadMaxHudAspect(const std::filesystem::path& ini)
        {
            const std::string text = ReadText(ini, "HUD", "MaxRatio");
            if (text == "0")
                return unlimitedAspect;
            const std::size_t separator = text.find(':');
            if (separator == std::string::npos)
                return gameAspect;
            const float width = ParseNumber(text.substr(0, separator));
            const float height = ParseNumber(text.substr(separator + 1));
            return width > 0.0f && height > 0.0f ? (std::max)(gameAspect, width / height) : gameAspect;
        }

        Size ReadResolution(const std::filesystem::path& ini)
        {
            const Size size{ ReadInteger(ini, "Resolution", "Width"), ReadInteger(ini, "Resolution", "Height") };
            if (!size.IsValid() || size.width > maxDimension || size.height > maxDimension)
                return {};
            return size;
        }

        Size Resolution()
        {
            const std::uint64_t packed = packedResolution.load();
            return { static_cast<int>(packed & 0xFFFFFFFF), static_cast<int>(packed >> 32) };
        }

        bool FillsScreen()
        {
            return !Resolution().IsValid();
        }

        std::optional<Size> CustomResolution()
        {
            const Size size = Resolution();
            return size.IsValid() && size.width != useGameSize ? std::optional(size) : std::nullopt;
        }

        float MaxHudAspect()
        {
            return maxHudAspect.load();
        }

        std::optional<std::filesystem::file_time_type> WriteTime()
        {
            std::error_code error;
            const auto time = std::filesystem::last_write_time(iniPath, error);
            return error ? std::nullopt : std::optional(time);
        }

        void Load(const std::filesystem::path& ini)
        {
            iniPath = ini;
            loadedWriteTime = WriteTime();
            maxHudAspect = ReadMaxHudAspect(ini);
            const Size size = ReadResolution(ini);
            packedResolution = static_cast<std::uint32_t>(size.width) |
                               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(size.height)) << 32);
            SPDLOG_INFO("Resolution={}x{} (0 = screen size, 1 = in-game), HUD MaxRatio={:.3f}.", size.width, size.height, MaxHudAspect());
        }

        bool ReloadIfEdited()
        {
            const auto time = WriteTime();
            if (!time || time == loadedWriteTime)
                return false;
            SPDLOG_INFO("{}.ini changed.", sFixName);
            Load(iniPath);
            return true;
        }
    }
}

namespace Display
{
    namespace
    {
        struct EdgeInsets
        {
            double top;
            double left;
            double bottom;
            double right;
        };

        template <typename Result>
        Result Send(void* object, const char* message)
        {
            return reinterpret_cast<Result (*)(void*, void*)>(&objc_msgSend)(object, sel_registerName(message));
        }

        int NotchHeight()
        {
            constexpr double menuBarLine = 1.0;
            void* screens = Send<void*>(objc_getClass("NSScreen"), "screens");
            void* mainScreen = Send<void*>(screens, "firstObject");
            if (!mainScreen)
                return 0;
            const double notch = Send<EdgeInsets>(mainScreen, "safeAreaInsets").top;
            if (notch <= 0.0)
                return 0;
            return static_cast<int>(std::lround((notch + menuBarLine) * Send<double>(mainScreen, "backingScaleFactor")));
        }

        Size Current()
        {
            const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(CGMainDisplayID());
            const Size size{ static_cast<int>(CGDisplayModeGetPixelWidth(mode)),
                             static_cast<int>(CGDisplayModeGetPixelHeight(mode)) };
            CGDisplayModeRelease(mode);
            return { size.width, size.height - NotchHeight() };
        }

        Size ShrinkToFit(Size size, Size bounds)
        {
            const float scale = (std::min)({ 1.0f, static_cast<float>(bounds.width) / size.width,
                                             static_cast<float>(bounds.height) / size.height });
            return { (std::max)(1, static_cast<int>(std::lround(size.width * scale))),
                     (std::max)(1, static_cast<int>(std::lround(size.height * scale))) };
        }
    }
}

namespace GameHooks
{
    void EnsureInstalled();
}

namespace Resolution
{
    namespace
    {
        Hook setResolutionHook;
        Hook setFullScreenHook;

        Size Current()
        {
            return { Unity::screen.getWidth(), Unity::screen.getHeight() };
        }

        struct Request
        {
            Size size;
            Unity::FullScreenMode mode = Unity::FullScreenMode::Windowed;
        };

        std::optional<Request> gameRequest;

        Request Wanted(const Request& game)
        {
            const Size display = Display::Current();
            if (const auto custom = Config::CustomResolution())
                return { display.IsValid() ? Display::ShrinkToFit(*custom, display) : *custom,
                         Unity::FullScreenMode::Windowed };
            const bool staysWindowed = game.mode == Unity::FullScreenMode::Windowed && !Config::FillsScreen();
            if (staysWindowed || !display.IsValid())
                return game;
            return { display, Unity::FullScreenMode::FullScreenWindow };
        }

        void Apply(const Request& game)
        {
            const Request wanted = Wanted(game);
            constexpr int defaultRefreshRate = 0;
            SPDLOG_INFO("Resolution {}x{} (mode {}) -> {}x{} (mode {}).", game.size.width, game.size.height,
                        static_cast<int>(game.mode), wanted.size.width, wanted.size.height,
                        static_cast<int>(wanted.mode));
            setResolutionHook.unsafe_call<void>(wanted.size.width, wanted.size.height, wanted.mode, defaultRefreshRate);
        }

        void OnSetResolution(int width, int height, Unity::FullScreenMode mode, int)
        {
            GameHooks::EnsureInstalled();
            gameRequest = Request{ { width, height }, mode };
            Apply(*gameRequest);
        }

        void OnSetFullScreen(bool fullScreen)
        {
            Request request = gameRequest.value_or(Request{ Current() });
            request.mode = fullScreen ? Unity::FullScreenMode::FullScreenWindow : Unity::FullScreenMode::Windowed;
            gameRequest = request;
            Apply(request);
        }

        void ReapplyIfEdited()
        {
            using Clock = std::chrono::steady_clock;
            constexpr auto checkInterval = std::chrono::seconds(1);
            static Clock::time_point nextCheck{};
            const auto now = Clock::now();
            if (now < nextCheck)
                return;
            nextCheck = now + checkInterval;
            const std::uint64_t previous = Config::packedResolution;
            if (Config::ReloadIfEdited() && gameRequest && Config::packedResolution != previous)
                Apply(*gameRequest);
        }

        bool Install()
        {
            return InstallHook(setResolutionHook, reinterpret_cast<void*>(Unity::screen.setResolution),
                               OnSetResolution, "Screen.SetResolution", Code::Native) &&
                   InstallHook(setFullScreenHook, reinterpret_cast<void*>(Unity::screen.setFullScreen),
                               OnSetFullScreen, "Screen.set_fullScreen", Code::Native);
        }
    }
}

namespace TitlePicture
{
    namespace
    {
        constexpr const char16_t* pictureName = u"startMenuBG01";

        Hook startHook;
        UnityObject (*findObject)(const void* name, MethodInfo method) = nullptr;
        void* rendererType = nullptr;

        struct Picture
        {
            int scene = 0;
            Unity::Bounds bounds{};
        };

        std::optional<Picture> picture;

        void OnStart(UnityObject component, MethodInfo method)
        {
            const UnityObject object = findObject(Mono::exports.newString(pictureName), nullptr);
            const UnityObject renderer = object ? Unity::getComponent(object, rendererType, nullptr) : nullptr;
            picture.reset();
            if (renderer)
                Unity::getRendererBounds(renderer, &picture.emplace(Unity::ActiveScene()).bounds);
            startHook.unsafe_call<void>(component, method);
        }

        std::optional<Unity::Bounds> Limits()
        {
            if (picture && picture->scene != Unity::ActiveScene())
                picture.reset();
            return picture ? std::optional(picture->bounds) : std::nullopt;
        }

        bool Install()
        {
            const auto gameObject = Mono::FindClass("UnityEngine", "GameObject");
            rendererType = Mono::TypeObject(Mono::FindClass("UnityEngine", "Renderer"));
            return rendererType && Mono::FindMethod(Unity::getComponent, gameObject, "GetComponent", { "Type" }) &&
                   Mono::FindMethod(findObject, gameObject, "Find", { "String" }) &&
                   InstallHook(startHook, Mono::FindMethodCode(Mono::FindClass("", "StartMenu"), "Start", 0),
                               OnStart, "StartMenu.Start");
        }
    }
}

namespace Credits
{
    namespace
    {
        Hook startHook;
        std::optional<int> scene;

        void OnStart(UnityObject component, MethodInfo method)
        {
            scene = Unity::ActiveScene();
            startHook.unsafe_call<void>(component, method);
        }

        bool AreRolling()
        {
            return scene && *scene == Unity::ActiveScene();
        }

        bool Install()
        {
            return InstallHook(startHook, Mono::FindMethodCode(Mono::FindClass("", "CreditsRoll"), "Start", 0),
                               OnStart, "CreditsRoll.Start");
        }
    }
}

namespace Room
{
    namespace
    {
        struct Range
        {
            float low = 0.0f;
            float high = 0.0f;

            float Length() const
            {
                return high - low;
            }

            bool Contains(const Range& other) const
            {
                constexpr float tolerance = 4.0f;
                return other.low >= low - tolerance && other.high <= high + tolerance;
            }
        };

        struct Fields
        {
            std::size_t enabled;
            std::size_t top;
            std::size_t bottom;
            std::size_t left;
            std::size_t right;
        };

        Fields fields{};
        constexpr Size gameScreen{ 1280, 720 };

        Hook adjustDeltaHook;
        Hook setMapSceneHook;
        Hook screenWidthHook;
        Hook screenHeightHook;
        bool readingRoomLimits = false;
        UnityObject boundaries = nullptr;
        UnityObject (*getController)(UnityObject component, MethodInfo method) = nullptr;
        void (*calculateScreenSize)(UnityObject controller, MethodInfo method) = nullptr;
        void (*resetStartSize)(UnityObject controller, Unity::Vector2 size, MethodInfo method) = nullptr;

        int OnScreenWidth()
        {
            return readingRoomLimits ? gameScreen.width : screenWidthHook.unsafe_call<int>();
        }

        int OnScreenHeight()
        {
            return readingRoomLimits ? gameScreen.height : screenHeightHook.unsafe_call<int>();
        }

        void OnSetMapScene(UnityObject manager, MethodInfo method)
        {
            readingRoomLimits = true;
            setMapSceneHook.unsafe_call<void>(manager, method);
            readingRoomLimits = false;
        }

        void MeasureScreenAgain(UnityObject component)
        {
            constexpr Unity::Vector2 gameView{ 640.0f, 360.0f };
            const UnityObject controller = getController(component, nullptr);
            calculateScreenSize(controller, nullptr);
            resetStartSize(controller, gameView, nullptr);
        }

        Unity::Vector3 OnAdjustDelta(UnityObject component, float deltaTime, Unity::Vector3 delta, MethodInfo method)
        {
            if (component != boundaries)
                MeasureScreenAgain(component);
            boundaries = component;
            return adjustDeltaHook.unsafe_call<Unity::Vector3>(component, deltaTime, delta, method);
        }

        bool IsKnown()
        {
            return TitlePicture::Limits() || (Unity::IsAlive(boundaries) && FieldAt<bool>(boundaries, fields.enabled));
        }

        Range Horizontal()
        {
            if (const auto title = TitlePicture::Limits())
                return { title->center.x - title->extents.x, title->center.x + title->extents.x };
            return { FieldAt<float>(boundaries, fields.left), FieldAt<float>(boundaries, fields.right) };
        }

        Range Vertical()
        {
            if (const auto title = TitlePicture::Limits())
                return { title->center.y - title->extents.y, title->center.y + title->extents.y };
            return { FieldAt<float>(boundaries, fields.bottom), FieldAt<float>(boundaries, fields.top) };
        }

        bool Install()
        {
            constexpr const char* space = "Com.LuisPedroFonseca.ProCamera2D";
            const auto type = Mono::FindClass(space, "ProCamera2DNumericBoundaries");
            const auto controller = Mono::FindClass(space, "ProCamera2D");
            if (!Mono::FindMethod(getController, Mono::FindClass(space, "BasePC2D"), "get_ProCamera2D", {}) ||
                !Mono::FindMethod(calculateScreenSize, controller, "CalculateScreenSize", {}) ||
                !Mono::FindMethod(resetStartSize, controller, "ResetStartSize", { "Vector2" }))
                return false;
            const auto enabled = Mono::FindFieldOffset(type, "UseNumericBoundaries");
            const auto top = Mono::FindFieldOffset(type, "TopBoundary");
            const auto bottom = Mono::FindFieldOffset(type, "BottomBoundary");
            const auto left = Mono::FindFieldOffset(type, "LeftBoundary");
            const auto right = Mono::FindFieldOffset(type, "RightBoundary");
            if (!enabled || !top || !bottom || !left || !right)
            {
                SPDLOG_ERROR("Room limit fields not found.");
                return false;
            }
            fields = { *enabled, *top, *bottom, *left, *right };
            return InstallHook(screenWidthHook, reinterpret_cast<void*>(Unity::screen.getWidth), OnScreenWidth,
                               "Screen.get_width", Code::Native) &&
                   InstallHook(screenHeightHook, reinterpret_cast<void*>(Unity::screen.getHeight), OnScreenHeight,
                               "Screen.get_height", Code::Native) &&
                   InstallHook(setMapSceneHook,
                               Mono::FindMethodCode(Mono::FindClass("", "LvlManager"), "SetMapScene", 0),
                               OnSetMapScene, "LvlManager.SetMapScene") &&
                   InstallHook(adjustDeltaHook, Mono::FindMethodCode(type, "AdjustDelta", 2), OnAdjustDelta,
                               "ProCamera2DNumericBoundaries.AdjustDelta");
        }
    }
}

namespace View
{
    namespace
    {
        constexpr Size gameView{ 640, 360 };

        struct Fields
        {
            std::size_t referenceSize;
            std::size_t camera;
        };

        struct Axis
        {
            int length = 0;
            float slide = 0.0f;
        };

        Fields fields{};
        Hook beginFrameHook;
        Hook pixelPerfectFrameHook;
        Hook finalRectHook;
        Hook worldSizeHook;
        Hook getAspectHook;
        Hook getOrthographicSizeHook;
        Hook setOrthographicSizeHook;

        UnityObject pixelPerfect = nullptr;
        UnityObject camera = nullptr;
        Size frame = gameView;
        float gameOrthographicSize = gameView.height / 2.0f;
        bool rendering = false;

        Size WantedFrame(Size screen)
        {
            if (screen.Aspect() >= gameView.Aspect())
                return { FloorToEven(gameView.height * screen.Aspect()), gameView.height };
            return { gameView.width, FloorToEven(gameView.width / screen.Aspect()) };
        }

        float VerticalScale()
        {
            return static_cast<float>(frame.height) / gameView.height;
        }

        float Zoom()
        {
            return gameOrthographicSize * 2.0f / gameView.height;
        }

        Axis FitAxis(float center, int gameLength, int wantedLength, const Room::Range& room, float zoom)
        {
            const float gameHalf = gameLength * zoom / 2.0f;
            if (wantedLength == gameLength || !room.Contains({ center - gameHalf, center + gameHalf }))
                return { gameLength, 0.0f };
            const int length = (std::min)(wantedLength, FloorToEven(room.Length() / zoom));
            const float half = length * zoom / 2.0f;
            const float fitted = (std::clamp)(center, room.low + half, (std::max)(room.low + half, room.high - half));
            return { length, fitted - center };
        }

        struct Fit
        {
            Axis horizontal;
            Axis vertical;
        };

        Fit FitToRoom(const Unity::Matrix& view)
        {
            const Size wanted = WantedFrame(Resolution::Current());
            if (!Room::IsKnown() || Credits::AreRolling())
                return { { gameView.width, 0.0f }, { gameView.height, 0.0f } };
            return { FitAxis(-view.column[3][0], gameView.width, wanted.width, Room::Horizontal(), Zoom()),
                     FitAxis(-view.column[3][1], gameView.height, wanted.height, Room::Vertical(), Zoom()) };
        }

        Unity::Matrix ViewMatrix()
        {
            Unity::Matrix view{};
            Unity::camera.getViewMatrix(camera, &view);
            return view;
        }

        void Slide(const Fit& fit)
        {
            if (fit.horizontal.slide == 0.0f && fit.vertical.slide == 0.0f)
                return;
            Unity::Matrix view = ViewMatrix();
            view.column[3][0] -= fit.horizontal.slide;
            view.column[3][1] -= fit.vertical.slide;
            Unity::camera.setViewMatrix(camera, &view);
        }

        void SetFrame(Size size)
        {
            if (size == frame)
                return;
            frame = size;
            const Size screen = Resolution::Current();
            SPDLOG_INFO("Screen {}x{}: view {}x{}.", screen.width, screen.height, frame.width, frame.height);
        }

        Unity::Rect FillScreen(Unity::Rect rect, Size screen)
        {
            constexpr float tolerance = 0.01f;
            if (std::abs(rect.width - screen.width) < screen.width * tolerance)
            {
                rect.x = 0.0f;
                rect.width = static_cast<float>(screen.width);
            }
            if (std::abs(rect.height - screen.height) < screen.height * tolerance)
            {
                rect.y = 0.0f;
                rect.height = static_cast<float>(screen.height);
            }
            return rect;
        }

        Unity::Rect FrameOnScreen()
        {
            const Size screen = Resolution::Current();
            const float scale = (std::min)(static_cast<float>(screen.width) / frame.width,
                                           static_cast<float>(screen.height) / frame.height);
            const float width = std::round(frame.width * scale);
            const float height = std::round(frame.height * scale);
            return FillScreen({ std::floor((screen.width - width) / 2.0f), std::floor((screen.height - height) / 2.0f),
                                width, height }, screen);
        }

        Unity::Rect OnFinalRect(void* internal, int screenWidth, int screenHeight, MethodInfo method)
        {
            const auto rect = finalRectHook.unsafe_call<Unity::Rect>(internal, screenWidth, screenHeight, method);
            return FillScreen(rect, { screenWidth, screenHeight });
        }

        void FrameWithoutPixelPerfect()
        {
            Unity::camera.resetViewMatrix(camera);
            const Fit fit = FitToRoom(ViewMatrix());
            SetFrame({ fit.horizontal.length, fit.vertical.length });
            const Unity::Rect rect = FrameOnScreen();
            Unity::camera.setPixelRect(camera, &rect);
            setOrthographicSizeHook.unsafe_call<void>(camera, gameOrthographicSize * VerticalScale());
            Slide(fit);
        }

        void OnPixelPerfectFrame(UnityObject component, void* context, void* cameras, MethodInfo method)
        {
            pixelPerfect = component;
            camera = FieldAt<UnityObject>(component, fields.camera);
            gameOrthographicSize = gameView.height / 2.0f;
            Unity::camera.resetViewMatrix(camera);
            const Fit fit = FitToRoom(ViewMatrix());
            SetFrame({ fit.horizontal.length, fit.vertical.length });
            FieldAt<Size>(component, fields.referenceSize) = frame;
            pixelPerfectFrameHook.unsafe_call<void>(component, context, cameras, method);
            Slide(FitToRoom(ViewMatrix()));
        }

        void OnBeginFrame(void* context, void* cameras, MethodInfo method)
        {
            Resolution::ReapplyIfEdited();
            rendering = true;
            beginFrameHook.unsafe_call<void>(context, cameras, method);
            if (Unity::IsAlive(pixelPerfect) && Unity::IsAlive(camera) && !Unity::isEnabled(pixelPerfect))
                FrameWithoutPixelPerfect();
            rendering = false;
        }

        bool IsGameLogic(UnityObject target)
        {
            const bool isGameCamera = target == camera || !Unity::IsAlive(camera);
            return !rendering && isGameCamera;
        }

        Unity::Vector2 OnGetWorldSize(UnityObject target, float distance, MethodInfo method)
        {
            if (!IsGameLogic(target))
                return worldSizeHook.unsafe_call<Unity::Vector2>(target, distance, method);
            const float height = gameOrthographicSize * 2.0f;
            return { height * gameView.Aspect(), height };
        }

        float OnGetAspect(UnityObject target)
        {
            return IsGameLogic(target) ? gameView.Aspect() : getAspectHook.unsafe_call<float>(target);
        }

        float OnGetOrthographicSize(UnityObject target)
        {
            return IsGameLogic(target) ? gameOrthographicSize : getOrthographicSizeHook.unsafe_call<float>(target);
        }

        void OnSetOrthographicSize(UnityObject target, float size)
        {
            if (IsGameLogic(target))
            {
                gameOrthographicSize = size;
                size *= VerticalScale();
            }
            setOrthographicSizeHook.unsafe_call<void>(target, size);
        }

        bool FindFields(Mono::Class type)
        {
            const auto width = Mono::FindFieldOffset(type, "m_RefResolutionX");
            const auto height = Mono::FindFieldOffset(type, "m_RefResolutionY");
            const auto cameraField = Mono::FindFieldOffset(type, "m_Camera");
            if (!width || !height || !cameraField || *height != *width + sizeof(int))
            {
                SPDLOG_ERROR("PixelPerfectCamera fields not found.");
                return false;
            }
            fields = { *width, *cameraField };
            return true;
        }

        bool Install()
        {
            constexpr const char* space = "UnityEngine.Experimental.Rendering.Universal";
            const auto component = Mono::FindClass(space, "PixelPerfectCamera");
            const auto internal = Mono::FindClass(space, "PixelPerfectCameraInternal");
            const auto cameraTools = Mono::FindClass("Com.LuisPedroFonseca.ProCamera2D", "Utils");
            const auto pipeline = Mono::FindClass("UnityEngine.Rendering", "RenderPipeline");
            return FindFields(component) &&
                   InstallHook(finalRectHook, Mono::FindMethodCode(internal, "CalculateFinalBlitPixelRect", 2),
                               OnFinalRect, "PixelPerfectCameraInternal.CalculateFinalBlitPixelRect") &&
                   InstallHook(worldSizeHook,
                               Mono::FindMethodCode(cameraTools, "GetScreenSizeInWorldCoords", 2), OnGetWorldSize,
                               "Utils.GetScreenSizeInWorldCoords") &&
                   InstallHook(getAspectHook, reinterpret_cast<void*>(Unity::camera.getAspect), OnGetAspect,
                               "Camera.get_aspect", Code::Native) &&
                   InstallHook(getOrthographicSizeHook, reinterpret_cast<void*>(Unity::camera.getOrthographicSize),
                               OnGetOrthographicSize, "Camera.get_orthographicSize", Code::Native) &&
                   InstallHook(setOrthographicSizeHook, reinterpret_cast<void*>(Unity::camera.setOrthographicSize),
                               OnSetOrthographicSize, "Camera.set_orthographicSize", Code::Native) &&
                   InstallHook(beginFrameHook, Mono::FindMethodCode(pipeline, "BeginFrameRendering", 2),
                               OnBeginFrame, "RenderPipeline.BeginFrameRendering") &&
                   InstallHook(pixelPerfectFrameHook, Mono::FindMethodCode(component, "OnBeginFrameRendering", 2),
                               OnPixelPerfectFrame, "PixelPerfectCamera.OnBeginFrameRendering");
        }
    }
}

namespace UiLayout
{
    namespace
    {
        constexpr Unity::Vector2 gameScreen{ 1280.0f, 720.0f };
        constexpr std::u16string_view borderCanvas = u"Border";
        constexpr std::u16string_view shadowCanvas = u"ShadowCanvas";
        constexpr std::u16string_view titlePanel = u"StartMenuContainer";
        constexpr std::u16string_view dialogueScreen = u"JRPG Template Standard Dialogue UI";
        constexpr std::u16string_view lowerDialogue = u"Dialogue Panel";
        constexpr std::u16string_view upperDialogue = u"Dialogue Panel (1)";
        constexpr std::array readingScreens{ u"FullScreenText"sv, u"HalfScreenText"sv, u"FullScreenTextWhiteSpace"sv };
        constexpr std::u16string_view mainPanel = u"Main Panel";
        constexpr std::u16string_view textPanel = u"Text Panel";
        constexpr std::array topPanels{ u"CTBBarOuterBox"sv, u"overDriveBar"sv, u"skillNameBox"sv, u"FleeField"sv,
                                        u"SwitchField"sv, u"LocationBG"sv, u"fastMode1"sv, u"fastMode1 (2)"sv,
                                        u"PopUps"sv };
        constexpr std::array bottomPanels{ u"BattleCommandsOuter"sv, u"PartyField"sv, u"QuestTracker"sv,
                                           u"Fishing (4)"sv };
        constexpr std::array cornerTexts{ u"Text (TMP)"sv, u"Text (TMP) (1)"sv, u"Image (1)"sv };

        constexpr std::array leftPanels{ u"BattleCommandsOuter"sv, u"overDriveBar"sv, u"FleeField"sv, u"SwitchField"sv,
                                         u"fastMode1"sv, u"fastMode1 (2)"sv };
        constexpr std::array rightPanels{ u"CTBBarOuterBox"sv, u"skillNameBox"sv, u"PartyField"sv, u"QuestTracker"sv,
                                          u"PopUps"sv };

        struct Anchors
        {
            Unity::Vector2 low;
            Unity::Vector2 high;

            bool operator==(const Anchors&) const = default;
        };

        struct Panel
        {
            Anchors game;
            Anchors applied;
        };

        struct Canvas
        {
            Size screen;
            int childCount = 0;
            float maxHudAspect = 0.0f;

            bool operator==(const Canvas&) const = default;
        };

        struct EdgePanels
        {
            bool atSides = false;
            bool atTopOrBottom = false;
        };

        struct Fields
        {
            std::size_t scaleMode;
            std::size_t referenceSize;
            std::size_t matchMode;
            std::size_t canvas;
        };

        struct MaskFields
        {
            std::size_t targetsChanged;
            std::size_t mustClip;
        };

        Fields fields{};
        MaskFields maskFields{};
        Hook handleHook;
        Hook clipHook;
        Hook cullGraphicHook;
        Hook cullTextHook;
        std::unordered_map<int, Canvas> canvases;
        std::unordered_map<int, Panel> panels;
        std::unordered_map<int, Unity::Vector2> backdrops;
        std::unordered_map<int, int> maskUpdates;
        bool clippingOwnMask = false;
        void* graphicType = nullptr;
        void* rectTransformType = nullptr;
        void* maskType = nullptr;
        void* imageType = nullptr;
        std::size_t spriteField = 0;
        ManagedArray* (*getComponentsInChildren)(UnityObject gameObject, void* type, std::uint64_t inactive,
                                                 MethodInfo method) = nullptr;
        void (*setMaskable)(UnityObject graphic, std::uint64_t maskable, MethodInfo method) = nullptr;
        void (*setMaskPadding)(UnityObject mask, Unity::Rect padding, MethodInfo method) = nullptr;
        int (*getRenderMode)(UnityObject canvas) = nullptr;
        bool (*isRootCanvas)(UnityObject canvas) = nullptr;

        Unity::Vector2 CanvasSize(Size screen)
        {
            if (screen.Aspect() >= gameScreen.x / gameScreen.y)
                return { gameScreen.y * screen.Aspect(), gameScreen.y };
            return { gameScreen.x, gameScreen.x / screen.Aspect() };
        }

        template <std::size_t count>
        bool Contains(const std::array<std::u16string_view, count>& names, std::u16string_view name)
        {
            return std::ranges::find(names, name) != names.end();
        }

        float LowerMargin(std::u16string_view panel, float freeHeight)
        {
            if (Contains(topPanels, panel))
                return freeHeight;
            return Contains(bottomPanels, panel) ? 0.0f : freeHeight / 2.0f;
        }

        float HudWidth(float canvasWidth)
        {
            return (std::min)(canvasWidth, gameScreen.y * Config::MaxHudAspect());
        }

        float LeftHudEdge(float canvasWidth)
        {
            return (canvasWidth - (std::max)(gameScreen.x, HudWidth(canvasWidth))) / 2.0f;
        }

        float LeftMargin(std::u16string_view panel, float canvasWidth)
        {
            const float center = (canvasWidth - gameScreen.x) / 2.0f;
            const float shift = center - LeftHudEdge(canvasWidth);
            if (Contains(leftPanels, panel))
                return center - shift;
            return Contains(rightPanels, panel) ? center + shift : center;
        }

        Anchors ReadAnchors(UnityObject transform)
        {
            Anchors anchors{};
            Unity::transform.getAnchorMin(transform, &anchors.low);
            Unity::transform.getAnchorMax(transform, &anchors.high);
            return anchors;
        }

        void WriteAnchors(UnityObject transform, const Anchors& anchors)
        {
            Unity::transform.setAnchorMin(transform, &anchors.low);
            Unity::transform.setAnchorMax(transform, &anchors.high);
        }

        Panel& UpdatedPanel(UnityObject transform)
        {
            Panel& panel = panels[Unity::InstanceId(transform)];
            const Anchors current = ReadAnchors(transform);
            if (!(current == panel.applied))
                panel.game = current;
            return panel;
        }

        void PlaceInBox(UnityObject transform, Unity::Vector2 boxCorner, Unity::Vector2 boxSize)
        {
            Panel& panel = UpdatedPanel(transform);
            const auto place = [&](Unity::Vector2 anchor) -> Unity::Vector2 {
                return { boxCorner.x + anchor.x * boxSize.x, boxCorner.y + anchor.y * boxSize.y };
            };
            panel.applied = { place(panel.game.low), place(panel.game.high) };
            WriteAnchors(transform, panel.applied);
        }

        bool IsCornerText(UnityObject transform, std::u16string_view name)
        {
            if (!Contains(cornerTexts, name))
                return false;
            const Anchors& anchors = UpdatedPanel(transform).game;
            const bool isTopOrBottom = anchors.low.y == 0.0f || anchors.low.y == 1.0f;
            return anchors.low == anchors.high && anchors.low.x == 0.0f && isTopOrBottom;
        }

        void PlacePanel(UnityObject transform, std::u16string_view name, Unity::Vector2 canvasSize)
        {
            const float freeHeight = canvasSize.y - gameScreen.y;
            const bool isCornerText = IsCornerText(transform, name);
            const float left = isCornerText ? LeftHudEdge(canvasSize.x) : LeftMargin(name, canvasSize.x);
            const float bottom = isCornerText ? UpdatedPanel(transform).game.low.y * freeHeight
                                              : LowerMargin(name, freeHeight);
            PlaceInBox(transform, { left / canvasSize.x, bottom / canvasSize.y },
                       { gameScreen.x / canvasSize.x, gameScreen.y / canvasSize.y });
        }

        bool IsUiElement(UnityObject transform)
        {
            return Unity::getComponent(Unity::gameObjectOf(transform), rectTransformType, nullptr) != nullptr;
        }

        void KeepContentSize(UnityObject backdrop, Unity::Vector2 gameSize, Unity::Vector2 grownSize)
        {
            Unity::Vector2 pivot{};
            Unity::transform.getPivot(backdrop, &pivot);
            const Unity::Vector2 share{ gameSize.x / grownSize.x, gameSize.y / grownSize.y };
            const Unity::Vector2 corner{ pivot.x * (1.0f - share.x), pivot.y * (1.0f - share.y) };
            const int count = Unity::transform.getChildCount(backdrop);
            for (int i = 0; i < count; ++i)
                if (const UnityObject child = Unity::transform.getChild(backdrop, i); IsUiElement(child))
                    PlaceInBox(child, corner, share);
        }

        bool CoversScreen(UnityObject gameObject, const Anchors& anchors)
        {
            const bool fullWidth = anchors.low.x == 0.0f && anchors.high.x == 1.0f;
            const bool fullHeight = anchors.low.y == 0.0f && anchors.high.y == 1.0f;
            const bool isBand = fullWidth && !fullHeight && anchors.high.y - anchors.low.y < 0.1f;
            return isBand || (fullWidth && fullHeight && Unity::getComponent(gameObject, graphicType, nullptr));
        }

        void ExcludeFromMask(UnityObject gameObject)
        {
            const ManagedArray* const graphics = getComponentsInChildren(gameObject, graphicType, 1, nullptr);
            for (std::size_t i = 0; graphics && i < graphics->count; ++i)
                setMaskable(graphics->items[i], 0, nullptr);
        }

        UnityObject FindChild(UnityObject parent, std::u16string_view name)
        {
            const int count = parent ? Unity::transform.getChildCount(parent) : 0;
            for (int i = 0; i < count; ++i)
                if (const UnityObject child = Unity::transform.getChild(parent, i);
                    Mono::Text(Unity::getName(child)) == name)
                    return child;
            return nullptr;
        }

        void Grow(UnityObject transform, UnityObject contentParent, Unity::Vector2 minimumSize)
        {
            Unity::Vector2 size{};
            Unity::transform.getSizeDelta(transform, &size);
            const Unity::Vector2 game = backdrops.try_emplace(Unity::InstanceId(transform), size).first->second;
            const Unity::Vector2 grown{ (std::max)(game.x, minimumSize.x), (std::max)(game.y, minimumSize.y) };
            Unity::transform.setSizeDelta(transform, &grown);
            KeepContentSize(contentParent, game, grown);
        }

        void WidenShade(UnityObject dialogue, float canvasWidth)
        {
            const UnityObject shade = FindChild(dialogue, mainPanel);
            if (!shade)
                return;
            Grow(shade, shade, { canvasWidth, 0.0f });
            ExcludeFromMask(Unity::gameObjectOf(shade));
        }

        void GrowReadingScreen(UnityObject screen, Unity::Vector2 canvasSize)
        {
            const UnityObject shade = FindChild(FindChild(screen, mainPanel), textPanel);
            if (!shade)
                return;
            Grow(screen, shade, canvasSize);
            ExcludeFromMask(Unity::gameObjectOf(screen));
        }

        void PlaceDialogues(UnityObject screen, Unity::Vector2 canvasSize)
        {
            const float toEdge = (canvasSize.y - gameScreen.y) / 2.0f / gameScreen.y;
            const int count = Unity::transform.getChildCount(screen);
            for (int i = 0; i < count; ++i)
            {
                const UnityObject child = Unity::transform.getChild(screen, i);
                const std::u16string_view name = Mono::Text(Unity::getName(child));
                if (name == lowerDialogue || name == upperDialogue)
                    PlaceInBox(child, { 0.0f, name == upperDialogue ? toEdge : -toEdge }, { 1.0f, 1.0f });
                WidenShade(child, canvasSize.x);
            }
        }

        bool IsPlainPicture(UnityObject gameObject)
        {
            const UnityObject image = Unity::getComponent(gameObject, imageType, nullptr);
            if (!image)
                return false;
            const UnityObject sprite = FieldAt<UnityObject>(image, spriteField);
            return !sprite || Mono::Text(Unity::getName(sprite)).ends_with(u"Pixel");
        }

        bool GrowBackdrop(UnityObject gameObject, UnityObject transform, Unity::Vector2 canvasSize)
        {
            const Anchors anchors = ReadAnchors(transform);
            if (!(anchors.low == anchors.high))
                return false;
            Unity::Vector2 size{};
            Unity::Vector3 scale{};
            Unity::transform.getSizeDelta(transform, &size);
            Unity::transform.getLocalScale(transform, &scale);
            const bool isBackdrop = backdrops.contains(Unity::InstanceId(transform)) ||
                (size.x * scale.x >= gameScreen.x && size.y * scale.y >= gameScreen.y && IsPlainPicture(gameObject));
            if (!isBackdrop || scale.x <= 0.0f || scale.y <= 0.0f)
                return false;
            Grow(transform, transform, { canvasSize.x / scale.x, canvasSize.y / scale.y });
            return true;
        }

        void StretchVignette(UnityObject container, Unity::Vector2 canvasSize)
        {
            const int count = Unity::transform.getChildCount(container);
            for (int i = 0; i < count; ++i)
            {
                const UnityObject child = Unity::transform.getChild(container, i);
                if (Mono::Text(Unity::getName(child)) != u"vignette")
                    continue;
                const float side = (canvasSize.x / gameScreen.x - 1.0f) / 2.0f;
                const float top = (canvasSize.y / gameScreen.y - 1.0f) / 2.0f;
                WriteAnchors(child, { { -side, -top }, { 1.0f + side, 1.0f + top } });
                ExcludeFromMask(Unity::gameObjectOf(child));
            }
        }

        void MaskOutside(UnityObject gameObject, Unity::Vector2 canvasSize, EdgePanels edgePanels)
        {
            UnityObject mask = Unity::getComponent(gameObject, maskType, nullptr);
            if (!mask)
                mask = Unity::addComponent(gameObject, maskType);
            if (!mask)
                return;
            const float width = edgePanels.atSides ? (std::max)(gameScreen.x, HudWidth(canvasSize.x)) : gameScreen.x;
            const float side = (canvasSize.x - width) / 2.0f;
            const float top = edgePanels.atTopOrBottom ? 0.0f : (canvasSize.y - gameScreen.y) / 2.0f;
            setMaskPadding(mask, { side, top, side, top }, nullptr);
            constexpr int framesUntilCanvasSettles = 3;
            maskUpdates[Unity::InstanceId(mask)] = framesUntilCanvasSettles;
        }

        void OnPerformClipping(UnityObject mask, MethodInfo method)
        {
            const auto updates = maskUpdates.find(Unity::InstanceId(mask));
            if (updates == maskUpdates.end())
            {
                clipHook.unsafe_call<void>(mask, method);
                return;
            }
            const bool isChanged = FieldAt<bool>(mask, maskFields.targetsChanged) ||
                                   FieldAt<bool>(mask, maskFields.mustClip);
            if (!isChanged && updates->second == 0)
                return;
            updates->second = (std::max)(0, updates->second - 1);
            clippingOwnMask = true;
            clipHook.unsafe_call<void>(mask, method);
            clippingOwnMask = false;
        }

        void Cull(Hook& hook, UnityObject graphic, Unity::Rect clip, std::uint64_t isValid,
                  MethodInfo method)
        {
            constexpr Unity::Rect everywhere{ -1.0e6f, -1.0e6f, 2.0e6f, 2.0e6f };
            const Unity::Rect area = clippingOwnMask ? everywhere : clip;
            hook.unsafe_call<void>(graphic, area, clippingOwnMask ? 1 : isValid, method);
        }

        void OnCullGraphic(UnityObject graphic, Unity::Rect clip, std::uint64_t isValid, MethodInfo method)
        {
            Cull(cullGraphicHook, graphic, clip, isValid, method);
        }

        void OnCullText(UnityObject graphic, Unity::Rect clip, std::uint64_t isValid, MethodInfo method)
        {
            Cull(cullTextHook, graphic, clip, isValid, method);
        }

        EdgePanels ArrangeChildren(UnityObject parent, Unity::Vector2 canvasSize)
        {
            EdgePanels edgePanels;
            const int count = Unity::transform.getChildCount(parent);
            for (int i = 0; i < count; ++i)
            {
                const UnityObject child = Unity::transform.getChild(parent, i);
                const UnityObject childObject = Unity::gameObjectOf(child);
                if (!IsUiElement(child))
                    continue;
                if (!panels.contains(Unity::InstanceId(child)) && CoversScreen(childObject, ReadAnchors(child)))
                {
                    ExcludeFromMask(childObject);
                    continue;
                }
                const std::u16string_view name = Mono::Text(Unity::getName(child));
                if (Contains(topPanels, name) || Contains(bottomPanels, name) || IsCornerText(child, name))
                    edgePanels = { true, true };
                PlacePanel(child, name, canvasSize);
                if (Contains(readingScreens, name))
                    GrowReadingScreen(child, canvasSize);
                else if (GrowBackdrop(childObject, child, canvasSize))
                    ExcludeFromMask(childObject);
                if (name == titlePanel)
                    StretchVignette(child, canvasSize);
                if (name == dialogueScreen)
                {
                    PlaceDialogues(child, canvasSize);
                    edgePanels.atTopOrBottom = true;
                }
            }
            return edgePanels;
        }

        void Arrange(UnityObject component, const Canvas& canvas)
        {
            const UnityObject gameObject = Unity::gameObjectOf(component);
            const UnityObject root = Unity::transform.ofComponent(component);
            const std::u16string_view canvasName = Mono::Text(Unity::getName(gameObject));
            if (canvasName == borderCanvas)
            {
                Unity::setEnabled(FieldAt<UnityObject>(component, fields.canvas), false);
                return;
            }
            if (canvasName == shadowCanvas)
                return;
            const Unity::Vector2 canvasSize = CanvasSize(canvas.screen);
            const EdgePanels edgePanels = ArrangeChildren(root, canvasSize);
            MaskOutside(gameObject, canvasSize, edgePanels);
        }

        bool IsGameScreen(UnityObject component)
        {
            constexpr int scaleWithScreenSize = 1;
            constexpr int worldSpace = 2;
            const UnityObject canvas = FieldAt<UnityObject>(component, fields.canvas);
            return canvas && FieldAt<int>(component, fields.scaleMode) == scaleWithScreenSize &&
                   FieldAt<Unity::Vector2>(component, fields.referenceSize) == gameScreen && isRootCanvas(canvas) &&
                   getRenderMode(canvas) != worldSpace;
        }

        void OnHandle(UnityObject component, MethodInfo method)
        {
            constexpr int expand = 1;
            if (!IsGameScreen(component))
            {
                handleHook.unsafe_call<void>(component, method);
                return;
            }
            FieldAt<int>(component, fields.matchMode) = expand;
            handleHook.unsafe_call<void>(component, method);
            const Size screen = Resolution::Current();
            const Canvas current{ screen, Unity::transform.getChildCount(Unity::transform.ofComponent(component)),
                                  Config::MaxHudAspect() };
            Canvas& arranged = canvases[Unity::InstanceId(component)];
            if (!screen.IsValid() || arranged == current)
                return;
            arranged = current;
            Arrange(component, arranged);
        }

        bool FindFields(Mono::Class type)
        {
            const auto scaleMode = Mono::FindFieldOffset(type, "m_UiScaleMode");
            const auto referenceSize = Mono::FindFieldOffset(type, "m_ReferenceResolution");
            const auto matchMode = Mono::FindFieldOffset(type, "m_ScreenMatchMode");
            const auto canvas = Mono::FindFieldOffset(type, "m_Canvas");
            if (!scaleMode || !referenceSize || !matchMode || !canvas)
                return false;
            fields = { *scaleMode, *referenceSize, *matchMode, *canvas };
            return true;
        }

        bool FindMethods()
        {
            constexpr const char* space = "UnityEngine.UI";
            const auto gameObject = Mono::FindClass("UnityEngine", "GameObject");
            const auto image = Mono::FindClass(space, "Image");
            const auto sprite = Mono::FindFieldOffset(image, "m_Sprite");
            const auto graphic = Mono::FindClass(space, "MaskableGraphic");
            const auto mask = Mono::FindClass(space, "RectMask2D");
            graphicType = Mono::TypeObject(graphic);
            maskType = Mono::TypeObject(mask);
            imageType = Mono::TypeObject(image);
            spriteField = sprite.value_or(0);
            rectTransformType = Mono::TypeObject(Mono::FindClass("UnityEngine", "RectTransform"));
            const auto targetsChanged = Mono::FindFieldOffset(mask, "m_ShouldRecalculateClipRects");
            const auto mustClip = Mono::FindFieldOffset(mask, "m_ForceClip");
            maskFields = { targetsChanged.value_or(0), mustClip.value_or(0) };
            return sprite && targetsChanged && mustClip && graphicType && maskType && rectTransformType && Unity::getComponent &&
                   Mono::FindMethod(getComponentsInChildren, gameObject, "GetComponentsInChildren",
                                      { "Type", "Boolean" }) &&
                   Mono::FindMethod(setMaskable, graphic, "set_maskable", { "Boolean" }) &&
                   Mono::FindMethod(setMaskPadding, mask, "set_padding", { "Vector4" }) &&
                   Mono::FindInternalCall(getRenderMode, "UnityEngine.Canvas::get_renderMode") &&
                   Mono::FindInternalCall(isRootCanvas, "UnityEngine.Canvas::get_isRootCanvas");
        }

        bool Install()
        {
            const auto scaler = Mono::FindClass("UnityEngine.UI", "CanvasScaler");
            if (!FindFields(scaler) || !FindMethods())
            {
                SPDLOG_ERROR("UI functions not found, the HUD and menus stay as they are.");
                return false;
            }
            const auto mask = Mono::FindClass("UnityEngine.UI", "RectMask2D");
            const auto graphic = Mono::FindClass("UnityEngine.UI", "MaskableGraphic");
            const auto text = Mono::FindClass("TMPro", "TextMeshProUGUI");
            return InstallHook(cullGraphicHook, Mono::FindMethodCode(graphic, "Cull", 2), OnCullGraphic,
                               "MaskableGraphic.Cull") &&
                   InstallHook(cullTextHook, Mono::FindMethodCode(text, "Cull", 2), OnCullText,
                               "TextMeshProUGUI.Cull") &&
                   InstallHook(clipHook, Mono::FindMethodCode(mask, "PerformClipping", 0), OnPerformClipping,
                               "RectMask2D.PerformClipping") &&
                   InstallHook(handleHook, Mono::FindMethodCode(scaler, "Handle", 0), OnHandle, "CanvasScaler.Handle");
        }
    }
}

namespace GameHooks
{
    void EnsureInstalled()
    {
        static bool tried = false;
        if (tried)
            return;
        tried = true;
        if (!Unity::FindInstanceIds() || !TitlePicture::Install() || !Room::Install() || !View::Install())
            ReportFailure("ChainedEchoes_ARFix: unsupported game version. See ChainedEchoes_ARFix.log.");
        Credits::Install();
        UiLayout::Install();
    }
}

namespace
{
    void Setup()
    {
        if (!Unity::ResolveCalls())
            ReportFailure("ChainedEchoes_ARFix: Unity functions not found. The fix is not active.");
        else if (!Resolution::Install())
            ReportFailure("ChainedEchoes_ARFix: unsupported game version. See ChainedEchoes_ARFix.log.");
    }

    void* OnInvoke(void* method, void* object, void** arguments, void** exception)
    {
        if (!Mono::domain && Mono::FindClass("", "LvlManager") && Mono::FindClass("UnityEngine", "Screen"))
        {
            Mono::domain = Mono::exports.getDomain();
            Setup();
        }
        return Mono::invokeHook.unsafe_call<void*>(method, object, arguments, exception);
    }

    bool IsGameProcess()
    {
        return getprogname() == gameExecutable;
    }

    bool OpenLog(const std::filesystem::path& file)
    {
        try
        {
            spdlog::set_default_logger(spdlog::basic_logger_mt(sFixName, file.string(), true));
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            return true;
        }
        catch (const std::exception& error)
        {
            std::fprintf(stderr, "%s\n", error.what());
            return false;
        }
    }

    bool Configure()
    {
        const auto folder = ModFolder();
        if (!folder)
            return false;
        if (!OpenLog(*folder / (sFixName + ".log")))
            return false;
        SPDLOG_INFO("{} v{}.", sFixName, sFixVersion);
        Config::Load(*folder / (sFixName + ".ini"));
        return true;
    }
}

namespace
{
    bool Start()
    {
        if (!IsGameProcess() || !Configure())
            return false;
        if (Mono::LoadRuntime() && InstallHook(Mono::invokeHook, dlsym(Mono::runtime, "mono_runtime_invoke"), OnInvoke,
                                               "mono_runtime_invoke", Code::Native))
            return true;
        ReportFailure("ChainedEchoes_ARFix: the game's Mono runtime is not usable. The fix is not active.");
        return false;
    }

    [[maybe_unused]] const bool isStarted = Start();
}
