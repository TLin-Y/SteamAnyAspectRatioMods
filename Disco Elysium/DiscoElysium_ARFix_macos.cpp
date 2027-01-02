#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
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
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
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
    const std::string sFixName = "DiscoElysium_ARFix";
    constexpr const char* sFixVersion = "1.1.0";
    constexpr std::string_view gameExecutable = "Disco Elysium";
    constexpr float gameAspect = 16.0f / 9.0f;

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

    template <typename T>
    T& FieldAt(UnityObject object, std::size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
    }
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

    bool WaitUntil(const std::function<bool()>& condition)
    {
        constexpr auto pollInterval = std::chrono::milliseconds(5);
        constexpr int maxPolls = 12000;
        for (int poll = 0; poll < maxPolls; ++poll)
        {
            if (condition())
                return true;
            std::this_thread::sleep_for(pollInterval);
        }
        return false;
    }

    class Hook
    {
    public:
        template <typename Result, typename... Arguments>
        Result unsafe_call(Arguments... arguments)
        {
            return reinterpret_cast<Result (*)(Arguments...)>(original)(arguments...);
        }

        bool Install(void* function, void* detour)
        {
            auto* const target = FollowJumps(static_cast<std::uint32_t*>(function));
            std::uint32_t* const island = FindIsland(target);
            if (!island)
                return InstallFar(target, detour);
            std::uint32_t words[islandWords]{};
            WriteJump(words, detour, x16);
            if (!Move(target, island + jumpWords, words + jumpWords) || !Replace(island, words, islandWords))
                return false;
            original = island + jumpWords;
            return Patch(target, island);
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

        static std::uint32_t* FollowJumps(std::uint32_t* code)
        {
            constexpr int maxJumps = 4;
            for (int jump = 0; jump < maxJumps && (*code & 0xFC000000) == 0x14000000; ++jump)
                code += static_cast<std::int32_t>(*code << 6) >> 6;
            return code;
        }

        static bool IsCompareBranch(std::uint32_t word)
        {
            const bool isCompareWithZero = (word & 0x7E000000) == 0x34000000;
            const bool isConditional = (word & 0xFF000010) == 0x54000000;
            return isCompareWithZero || isConditional;
        }

        static std::uint32_t* TakeBuiltInIslands(std::size_t count)
        {
            constexpr std::size_t capacity = 16384 / (islandWords * sizeof(std::uint32_t));
            static std::size_t used = 0;
            if (used + count > capacity)
                return nullptr;
            used += count;
            return AarIslands + (used - count) * islandWords;
        }

        bool InstallFar(std::uint32_t* target, void* detour)
        {
            constexpr std::uint32_t x17 = 17;
            constexpr std::uint32_t skipLiteral = 0x14000003;
            const std::size_t offsetInPage = reinterpret_cast<std::uintptr_t>(target) & (vm_page_size - 1);
            std::uint32_t* const copy = TakeBuiltInIslands(2);
            if (!copy || offsetInPage + jumpWords * sizeof(*target) > vm_page_size)
                return false;
            std::uint32_t words[2 * islandWords]{};
            std::uint32_t* out = words;
            for (std::size_t i = 0; i < jumpWords; ++i)
            {
                const std::uint32_t word = target[i];
                if ((word & 0x9F000000) == 0x90000000)
                {
                    const std::uint64_t value = PageAddress(target + i);
                    *out++ = 0x58000040 | (word & 31);
                    *out++ = skipLiteral;
                    std::memcpy(out, &value, sizeof(value));
                    out += 2;
                }
                else if (IsCompareBranch(word))
                {
                    constexpr std::uint32_t distanceBits = 0x7FFFF << 5;
                    constexpr std::uint32_t overSkip = 2 << 5;
                    constexpr std::uint32_t skipJump = 0x14000005;
                    const std::int32_t distance = static_cast<std::int32_t>(word << 8) >> 13;
                    *out++ = (word & ~distanceBits) | overSkip;
                    *out++ = skipJump;
                    WriteJump(out, target + i + distance, x17);
                    out += jumpWords;
                }
                else if (IsMovable(word) && (word & 31) != x17)
                    *out++ = word;
                else
                    return false;
                if (out + 2 * jumpWords > std::end(words))
                    return false;
            }
            WriteJump(out, target + jumpWords, x17);
            std::uint32_t patch[jumpWords]{};
            WriteJump(patch, detour, x16);
            original = copy;
            return Replace(copy, words, std::size(words)) && Replace(target, patch, jumpWords);
        }

        static bool IsInReach(const std::uint32_t* from, const std::uint32_t* to)
        {
            constexpr std::ptrdiff_t reach = (1 << 25) - 4096;
            return to - from > -reach && to - from < reach;
        }

        static std::uint32_t* FindIsland(const std::uint32_t* target)
        {
            if (IsInReach(target, AarIslands))
                return TakeBuiltInIslands(1);
            const mach_vm_address_t page = vm_page_size;
            const mach_vm_address_t origin = reinterpret_cast<mach_vm_address_t>(target) & ~(page - 1);
            for (mach_vm_address_t distance = page; IsInReach(target, target + distance / sizeof(*target)); distance += page)
                for (mach_vm_address_t address : { origin - distance, origin + distance })
                    if (mach_vm_allocate(mach_task_self(), &address, page, VM_FLAGS_FIXED) == KERN_SUCCESS)
                        return reinterpret_cast<std::uint32_t*>(address);
            return nullptr;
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

        static std::uint64_t PageAddress(const std::uint32_t* instruction)
        {
            const std::uint32_t word = *instruction;
            const std::uint32_t bits = ((word >> 29) & 3) | (((word >> 5) & 0x7FFFF) << 2);
            const std::int64_t pages = static_cast<std::int32_t>(bits << 11) >> 11;
            return (reinterpret_cast<std::uint64_t>(instruction) & ~0xFFFull) + pages * 4096;
        }

        static bool Move(const std::uint32_t* target, const std::uint32_t* island, std::uint32_t* out)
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
                const std::uint64_t value = PageAddress(target);
                out[0] = 0x58000040 | (word & 31);
                std::memcpy(out + 2, &value, sizeof(value));
                return WriteBranch(out + 1, island + 1, target + 1);
            }
            out[0] = word;
            return IsMovable(word) && WriteBranch(out + 1, island + 1, target + 1);
        }

        static bool Patch(std::uint32_t* target, const std::uint32_t* island)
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
    bool InstallHook(Hook& hook, void* target, Detour detour, const char* name)
    {
        if (!target)
        {
            SPDLOG_ERROR("{} not found.", name);
            return false;
        }
        if (!hook.Install(target, reinterpret_cast<void*>(detour)))
        {
            SPDLOG_ERROR("Cannot hook {}.", name);
            return false;
        }
        SPDLOG_INFO("Hooked {}.", name);
        return true;
    }
}

namespace Il2Cpp
{
    namespace
    {
        using Class = void*;

        void* gameAssembly = nullptr;

        struct Exports
        {
            void* (*getDomain)();
            const void** (*getAssemblies)(const void* domain, std::size_t* count);
            const void* (*getImage)(const void* assembly);
            Class (*getClass)(const void* image, const char* space, const char* name);
            MethodInfo (*getMethod)(Class type, const char* name, int parameterCount);
            void* (*getField)(Class type, const char* name);
            std::size_t (*getFieldOffset)(void* field);
            void (*setStaticField)(void* field, void* value);
            void* (*resolveInternalCall)(const char* name);
            void* runtimeInvoke;
        };
        Exports exports{};

        template <typename Function>
        bool LoadExport(Function& function, const char* name)
        {
            function = reinterpret_cast<Function>(dlsym(gameAssembly, name));
            if (!function)
                SPDLOG_ERROR("{} is not exported.", name);
            return function != nullptr;
        }

        bool LoadExports()
        {
            return LoadExport(exports.getDomain, "il2cpp_domain_get") &&
                   LoadExport(exports.getAssemblies, "il2cpp_domain_get_assemblies") &&
                   LoadExport(exports.getImage, "il2cpp_assembly_get_image") &&
                   LoadExport(exports.getClass, "il2cpp_class_from_name") &&
                   LoadExport(exports.getMethod, "il2cpp_class_get_method_from_name") &&
                   LoadExport(exports.getField, "il2cpp_class_get_field_from_name") &&
                   LoadExport(exports.getFieldOffset, "il2cpp_field_get_offset") &&
                   LoadExport(exports.setStaticField, "il2cpp_field_static_set_value") &&
                   LoadExport(exports.resolveInternalCall, "il2cpp_resolve_icall") &&
                   LoadExport(exports.runtimeInvoke, "il2cpp_runtime_invoke");
        }

        bool WaitForGameAssembly()
        {
            char executable[4096]{};
            std::uint32_t size = sizeof(executable);
            if (_NSGetExecutablePath(executable, &size) != 0)
                return false;
            const auto contents = std::filesystem::path(executable).parent_path().parent_path();
            const std::string library = contents / "Frameworks" / "GameAssembly.dylib";
            return WaitUntil([&] {
                return (gameAssembly = dlopen(library.c_str(), RTLD_LAZY | RTLD_NOLOAD)) != nullptr;
            });
        }

        template <typename Function>
        bool FindInternalCall(Function& function, const char* name)
        {
            function = reinterpret_cast<Function>(exports.resolveInternalCall(name));
            if (!function)
                SPDLOG_ERROR("{} not found.", name);
            return function != nullptr;
        }

        Class FindClass(const char* space, const char* name)
        {
            std::size_t count = 0;
            const void** const assemblies = exports.getAssemblies(exports.getDomain(), &count);
            for (std::size_t i = 0; assemblies && i < count; ++i)
            {
                const void* const image = exports.getImage(assemblies[i]);
                if (const Class found = image ? exports.getClass(image, space, name) : nullptr)
                    return found;
            }
            SPDLOG_ERROR("Class {}.{} not found.", space, name);
            return nullptr;
        }

        void* FindMethodCode(Class type, const char* name, int parameterCount)
        {
            const MethodInfo method = type ? exports.getMethod(type, name, parameterCount) : nullptr;
            return method ? *static_cast<void**>(method) : nullptr;
        }

        template <typename Function>
        bool FindMethod(Function& function, Class type, const char* name, int parameterCount)
        {
            function = reinterpret_cast<Function>(FindMethodCode(type, name, parameterCount));
            if (!function)
                SPDLOG_ERROR("Method {} not found.", name);
            return function != nullptr;
        }

        void* FindField(Class type, const char* name)
        {
            void* const field = type ? exports.getField(type, name) : nullptr;
            if (!field)
                SPDLOG_ERROR("Field {} not found.", name);
            return field;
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

        struct ScreenCalls
        {
            int (*getWidth)();
            int (*getHeight)();
            FullScreenMode (*getFullScreenMode)();
            void (*setResolution)(int width, int height, FullScreenMode mode, int refreshRate);
        };
        ScreenCalls screen{};

        bool ResolveCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(screen.getWidth, "UnityEngine.Screen::get_width") &&
                   FindInternalCall(screen.getHeight, "UnityEngine.Screen::get_height") &&
                   FindInternalCall(screen.getFullScreenMode, "UnityEngine.Screen::get_fullScreenMode") &&
                   FindInternalCall(screen.setResolution, "UnityEngine.Screen::SetResolution");
        }
    }
}

namespace Config
{
    namespace
    {
        enum class HudLayout : int
        {
            Widescreen = 1,
            Ultrawide = 2
        };

        constexpr int maxDimension = 16384;
        constexpr int useGameSize = 1;

        std::atomic<float> zoomMultiplier = 1.0f;
        std::atomic<HudLayout> hudLayout = HudLayout::Ultrawide;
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

        float ReadScale(const std::filesystem::path& ini, std::string_view section, std::string_view key)
        {
            constexpr float minimum = 0.5f;
            constexpr float maximum = 2.0f;
            const std::string text = ReadText(ini, section, key);
            if (text.empty())
                return 1.0f;
            const float value = ParseNumber(text);
            if (value >= minimum && value <= maximum)
                return value;
            SPDLOG_WARN("{} must be {}-{}; using 1.0.", text, minimum, maximum);
            return 1.0f;
        }

        HudLayout ReadHudLayout(const std::filesystem::path& ini)
        {
            const int value = ReadInteger(ini, "HUD", "Layout");
            return value == static_cast<int>(HudLayout::Widescreen) ? HudLayout::Widescreen : HudLayout::Ultrawide;
        }

        std::optional<Size> ReadCustomResolution(const std::filesystem::path& ini)
        {
            const Size size{ ReadInteger(ini, "Resolution", "Width"), ReadInteger(ini, "Resolution", "Height") };
            if (!size.IsValid() || size.width > maxDimension || size.height > maxDimension)
                return std::nullopt;
            return size;
        }

        std::optional<Size> CustomResolution()
        {
            const std::uint64_t packed = packedResolution.load();
            const Size size{ static_cast<int>(packed & 0xFFFFFFFF), static_cast<int>(packed >> 32) };
            return size.IsValid() ? std::optional<Size>(size) : std::nullopt;
        }

        bool UsesGameSize()
        {
            const auto custom = CustomResolution();
            return custom && custom->width == useGameSize;
        }

        float ZoomMultiplier()
        {
            return zoomMultiplier.load();
        }

        HudLayout Hud()
        {
            return hudLayout.load();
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
            zoomMultiplier = ReadScale(ini, "View", "Zoom");
            hudLayout = ReadHudLayout(ini);
            const Size size = ReadCustomResolution(ini).value_or(Size{});
            packedResolution = static_cast<std::uint32_t>(size.width) |
                               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(size.height)) << 32);
            SPDLOG_INFO("Resolution={}x{} (0 = screen size, 1 = in-game), Zoom={:.3f}, HUD Layout={}.", size.width, size.height,
                        ZoomMultiplier(), static_cast<int>(Hud()));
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

        Size Wanted()
        {
            const Size screen = Current();
            const auto custom = Config::CustomResolution();
            return custom && screen.IsValid() ? ShrinkToFit(*custom, screen) : screen;
        }

        Size FitToScreenShape(Size size)
        {
            const Size screen = Current();
            if (!screen.IsValid() || !size.IsValid())
                return size;
            if (screen.Aspect() >= size.Aspect())
                return { static_cast<int>(std::lround(size.height * screen.Aspect() / 2.0f)) * 2, size.height };
            return { size.width, static_cast<int>(std::lround(size.width / screen.Aspect() / 2.0f)) * 2 };
        }
    }
}

namespace Resolution
{
    namespace
    {
        Hook setResolutionHook;

        Size Current()
        {
            return { Unity::screen.getWidth(), Unity::screen.getHeight() };
        }

        void OnSetResolution(int width, int height, Unity::FullScreenMode mode, int refreshRate)
        {
            if (Config::UsesGameSize())
            {
                const bool isWindow = mode == Unity::FullScreenMode::Windowed;
                const Size picked = isWindow ? Size{ width, height } : Display::FitToScreenShape({ width, height });
                setResolutionHook.unsafe_call<void>(picked.width, picked.height, mode, refreshRate);
                return;
            }
            const Size wanted = Display::Wanted();
            const auto wantedMode = Config::CustomResolution() ? Unity::FullScreenMode::Windowed
                                                             : Unity::FullScreenMode::FullScreenWindow;
            if (Current() == wanted && Unity::screen.getFullScreenMode() == wantedMode)
                return;
            SPDLOG_INFO("Resolution request {}x{} (mode {}) -> {}x{} (mode {}).", width, height,
                        static_cast<int>(mode), wanted.width, wanted.height, static_cast<int>(wantedMode));
            setResolutionHook.unsafe_call<void>(wanted.width, wanted.height, wantedMode, 0);
        }

        void Reapply()
        {
            const Size current = Current();
            OnSetResolution(current.width, current.height, Unity::screen.getFullScreenMode(), 0);
        }

        void ReapplyIfChanged()
        {
            using Clock = std::chrono::steady_clock;
            constexpr auto checkInterval = std::chrono::seconds(1);
            constexpr int maxFailedAttempts = 10;
            static Clock::time_point nextCheck;
            static int failedAttempts = 0;

            const Clock::time_point now = Clock::now();
            if (now < nextCheck)
                return;
            nextCheck = now + checkInterval;
            if (Config::ReloadIfEdited())
                failedAttempts = 0;
            if (failedAttempts >= maxFailedAttempts || Config::UsesGameSize())
                return;

            const Size wanted = Display::Wanted();
            if (!wanted.IsValid() || Current() == wanted)
            {
                failedAttempts = 0;
                return;
            }
            ++failedAttempts;
            Reapply();
        }

        bool Install()
        {
            return InstallHook(setResolutionHook, reinterpret_cast<void*>(Unity::screen.setResolution),
                               OnSetResolution, "Screen.SetResolution");
        }
    }
}

namespace AspectFit
{
    namespace
    {
        struct Vector2
        {
            float x;
            float y;
        };

        struct Rect
        {
            float x;
            float y;
            float width;
            float height;

            bool operator==(const Rect&) const = default;
        };

        enum class Bars : int
        {
            Horizontal = 0,
            Vertical = 1
        };

        constexpr float canvasWidth = 1920.0f;
        constexpr float canvasHeight = 1080.0f;
        constexpr float widestInterfaceAspect = 2580.0f / 1080.0f;

        struct Methods
        {
            void (*setFitter)(float ratio, Bars bars, MethodInfo);
            void (*setScaler)(Vector2 referenceResolution, float matchWidthOrHeight, MethodInfo);
            UnityObject (*interfaceCamera)(MethodInfo);
            UnityObject (*finalInterfaceCamera)(MethodInfo);
            Rect (*getRect)(UnityObject camera, MethodInfo);
            void (*setRect)(UnityObject camera, Rect rect, MethodInfo);
            void (*setAllowHdr)(UnityObject camera, bool allowed, MethodInfo);
        };
        Methods methods{};

        Hook setCameraHook;
        Hook updateAspectHook;
        void* wantedAspectField = nullptr;
        std::size_t cameraOffset = 0;
        std::atomic<bool> gameHasFitted = false;

        float ScreenAspect()
        {
            const Size screen = Resolution::Current();
            return screen.IsValid() ? screen.Aspect() : gameAspect;
        }

        float InterfaceAspect()
        {
            const float screen = ScreenAspect();
            const float widest = Config::Hud() == Config::HudLayout::Widescreen ? gameAspect : widestInterfaceAspect;
            return (std::min)(screen, widest);
        }

        Vector2 InterfaceCanvas()
        {
            const float aspect = InterfaceAspect();
            return aspect >= gameAspect ? Vector2{ canvasHeight * aspect, canvasHeight }
                                        : Vector2{ canvasWidth, canvasWidth / aspect };
        }

        void FitInterface()
        {
            const float aspect = InterfaceAspect();
            const bool wide = aspect >= gameAspect;
            methods.setFitter(aspect, wide ? Bars::Vertical : Bars::Horizontal, nullptr);
            methods.setScaler(InterfaceCanvas(), wide ? 1.0f : 0.0f, nullptr);
        }

        void MatchFinalInterfaceCamera(UnityObject interfaceCamera)
        {
            const UnityObject finalCamera = methods.finalInterfaceCamera(nullptr);
            if (!finalCamera || finalCamera == interfaceCamera)
                return;
            const Rect rect = methods.getRect(interfaceCamera, nullptr);
            if (!(methods.getRect(finalCamera, nullptr) == rect))
                methods.setRect(finalCamera, rect, nullptr);
        }

        void OnSetCamera(UnityObject utility, MethodInfo method)
        {
            const UnityObject camera = FieldAt<UnityObject>(utility, cameraOffset);
            const bool isInterface = camera && camera == methods.interfaceCamera(nullptr);
            float aspect = isInterface ? InterfaceAspect() : ScreenAspect();
            Il2Cpp::exports.setStaticField(wantedAspectField, &aspect);
            setCameraHook.unsafe_call<void>(utility, method);
            if (!isInterface)
                return;
            MatchFinalInterfaceCamera(camera);
            const bool coversScreen = InterfaceAspect() == ScreenAspect();
            methods.setAllowHdr(camera, coversScreen, nullptr);
        }

        enum class Preset : int
        {
            Wide = 0,
            Ultrawide = 1,
            Wide1610 = 2
        };

        Preset NearestPreset(float aspect)
        {
            constexpr float wide1610 = 16.0f / 10.0f;
            const float toWide = std::fabs(aspect - gameAspect);
            const float toWide1610 = std::fabs(aspect - wide1610);
            const float toUltrawide = std::fabs(aspect - widestInterfaceAspect);
            if (toWide1610 < toWide)
                return Preset::Wide1610;
            return toUltrawide < toWide ? Preset::Ultrawide : Preset::Wide;
        }

        Hook refreshFitterHook;
        void* fitterSingletonField = nullptr;
        std::size_t fitterRectOffset = 0;
        void (*getStaticField)(void* field, void* value) = nullptr;
        void (*setSizeDelta)(UnityObject transform, Vector2 size, MethodInfo) = nullptr;

        void OnRefreshFitter(int, MethodInfo method)
        {
            refreshFitterHook.unsafe_call<void>(static_cast<int>(NearestPreset(InterfaceAspect())), method);
            UnityObject fitter = nullptr;
            getStaticField(fitterSingletonField, &fitter);
            const UnityObject rect = fitter ? FieldAt<UnityObject>(fitter, fitterRectOffset) : nullptr;
            if (!rect)
                return;
            setSizeDelta(rect, InterfaceCanvas(), nullptr);
        }

        bool InstallFitterFrame()
        {
            const auto fitter = Il2Cpp::FindClass("", "GlobalUIFitter");
            fitterSingletonField = Il2Cpp::FindField(fitter, "Singleton");
            void* const rectField = Il2Cpp::FindField(fitter, "rectTransform");
            getStaticField = reinterpret_cast<void (*)(void*, void*)>(
                dlsym(Il2Cpp::gameAssembly, "il2cpp_field_static_get_value"));
            if (!fitterSingletonField || !rectField || !getStaticField)
                return false;
            fitterRectOffset = Il2Cpp::exports.getFieldOffset(rectField);
            return Il2Cpp::FindMethod(setSizeDelta, Il2Cpp::FindClass("UnityEngine", "RectTransform"), "set_sizeDelta", 1) &&
                   InstallHook(refreshFitterHook, Il2Cpp::FindMethodCode(fitter, "RefreshAspect", 1), OnRefreshFitter,
                               "GlobalUIFitter.RefreshAspect");
        }

        void OnUpdateAspect(int, Bars, MethodInfo method)
        {
            const float aspect = InterfaceAspect();
            const Bars bars = ScreenAspect() >= aspect ? Bars::Vertical : Bars::Horizontal;
            updateAspectHook.unsafe_call<void>(static_cast<int>(NearestPreset(aspect)), bars, method);
            gameHasFitted = true;
            FitInterface();
        }

        void Refresh()
        {
            if (!gameHasFitted)
                return;
            OnUpdateAspect(0, Bars::Horizontal, nullptr);
            OnRefreshFitter(0, nullptr);
            SPDLOG_INFO("Screen aspect {:.4f}, interface aspect {:.4f}.", ScreenAspect(), InterfaceAspect());
        }

        bool Install()
        {
            using Il2Cpp::FindClass;
            using Il2Cpp::FindMethod;
            const auto utility = FindClass("", "AspectUtility");
            const auto fitter = FindClass("", "AspectRatioFitterUtility");
            const auto camera = FindClass("UnityEngine", "Camera");
            const auto cameraField = Il2Cpp::FindField(utility, "cam");
            wantedAspectField = Il2Cpp::FindField(utility, "wantedAspectRatio");
            if (!cameraField || !wantedAspectField)
                return false;
            cameraOffset = Il2Cpp::exports.getFieldOffset(cameraField);
            return FindMethod(methods.setFitter, fitter, "SetFitter", 2) &&
                   FindMethod(methods.setScaler, fitter, "SetScaler", 2) &&
                   FindMethod(methods.interfaceCamera, FindClass("", "FeldCameraBehaviour"), "get_FeldCam", 0) &&
                   FindMethod(methods.finalInterfaceCamera, FindClass("", "FinalRenderingCameraController"),
                              "get_FinalRenderingCam", 0) &&
                   FindMethod(methods.getRect, camera, "get_rect", 0) &&
                   FindMethod(methods.setRect, camera, "set_rect", 1) &&
                   FindMethod(methods.setAllowHdr, camera, "set_allowHDR", 1) &&
                   InstallHook(setCameraHook, Il2Cpp::FindMethodCode(utility, "SetCamera", 0), OnSetCamera,
                               "AspectUtility.SetCamera") &&
                   InstallFitterFrame() &&
                   InstallHook(updateAspectHook, Il2Cpp::FindMethodCode(utility, "UpdateAspectRatio", 2),
                               OnUpdateAspect, "AspectUtility.UpdateAspectRatio");
        }
    }
}

namespace WorldView
{
    namespace
    {
        struct Array
        {
            void* klass;
            void* monitor;
            void* bounds;
            std::uintptr_t length;
            UnityObject items[1];
        };

        struct ScaledCamera
        {
            UnityObject camera = nullptr;
            float gameSize = 0.0f;
        };

        constexpr std::size_t maxCameras = 16;

        Hook getSizeHook;
        Hook setSizeHook;
        Hook pickingSizeHook;
        Hook streamingHook;
        Hook sunHook;
        Hook pixelSnapHook;
        std::size_t pickingCameraOffset = 0;
        int renderScopeDepth = 0;
        UnityObject (*mainCamera)(MethodInfo) = nullptr;
        UnityObject (*getTransform)(UnityObject component, MethodInfo) = nullptr;
        bool (*isChildOf)(UnityObject transform, UnityObject parent, MethodInfo) = nullptr;
        Array* (*findObjects)(UnityObject type, MethodInfo) = nullptr;
        UnityObject cameraType = nullptr;
        std::array<ScaledCamera, maxCameras> cameras{};
        std::size_t cameraCount = 0;
        float scale = 1.0f;

        ScaledCamera* Find(UnityObject camera)
        {
            for (std::size_t i = 0; i < cameraCount; ++i)
                if (cameras[i].camera == camera)
                    return &cameras[i];
            return nullptr;
        }

        float OnGetSize(UnityObject camera)
        {
            const ScaledCamera* const scaled = Find(camera);
            if (scaled && renderScopeDepth == 0)
                return scaled->gameSize;
            return getSizeHook.unsafe_call<float>(camera);
        }

        float OnPickingSize(UnityObject picker, MethodInfo method)
        {
            const float size = pickingSizeHook.unsafe_call<float>(picker, method);
            return Find(FieldAt<UnityObject>(picker, pickingCameraOffset)) ? size * scale : size;
        }

        void OnSetSize(UnityObject camera, float size)
        {
            ScaledCamera* const scaled = Find(camera);
            if (!scaled)
            {
                setSizeHook.unsafe_call<void>(camera, size);
                return;
            }
            if (renderScopeDepth > 0)
            {
                scaled->gameSize = size / scale;
                setSizeHook.unsafe_call<void>(camera, size);
                return;
            }
            scaled->gameSize = size;
            setSizeHook.unsafe_call<void>(camera, size * scale);
        }

        template <Hook& hook>
        void InRenderScope(UnityObject self, MethodInfo method)
        {
            ++renderScopeDepth;
            hook.unsafe_call<void>(self, method);
            --renderScopeDepth;
        }

        void InstallRenderScopes()
        {
            using Il2Cpp::FindClass;
            using Il2Cpp::FindMethodCode;
            if (!InstallHook(streamingHook, FindMethodCode(FindClass("AmplifyTexture", "PrePass"), "UpdateCamera", 0),
                             InRenderScope<streamingHook>, "AmplifyTexture.PrePass.UpdateCamera"))
                SPDLOG_WARN("Texture streaming keeps the 16:9 view size for this game version.");
            if (!InstallHook(sunHook, FindMethodCode(FindClass("", "SunBehaviour"), "CameraParametersToShader", 0),
                             InRenderScope<sunHook>, "SunBehaviour.CameraParametersToShader"))
                SPDLOG_WARN("Sun shading keeps the 16:9 view size for this game version.");
            if (!InstallHook(pixelSnapHook, FindMethodCode(FindClass("", "CameraPositionQuantizer"), "LateUpdate", 0),
                             InRenderScope<pixelSnapHook>, "CameraPositionQuantizer.LateUpdate"))
                SPDLOG_WARN("Camera pixel snapping keeps the 16:9 view size for this game version.");
        }

        float WantedScale()
        {
            const Size screen = Resolution::Current();
            const float keepWidth = screen.IsValid() ? (std::max)(1.0f, gameAspect / screen.Aspect()) : 1.0f;
            return keepWidth * Config::ZoomMultiplier();
        }

        bool BelongsToMain(UnityObject camera, UnityObject mainTransform)
        {
            const UnityObject transform = getTransform(camera, nullptr);
            return transform && isChildOf(transform, mainTransform, nullptr);
        }

        void Track(UnityObject main)
        {
            Array* const all = findObjects(cameraType, nullptr);
            const UnityObject mainTransform = getTransform(main, nullptr);
            std::array<ScaledCamera, maxCameras> next{};
            std::size_t nextCount = 0;
            for (std::uintptr_t i = 0; all && mainTransform && i < all->length && nextCount < maxCameras; ++i)
            {
                const UnityObject camera = all->items[i];
                if (camera != main && !BelongsToMain(camera, mainTransform))
                    continue;
                const ScaledCamera* const known = Find(camera);
                if (known)
                {
                    next[nextCount++] = *known;
                    continue;
                }
                const float gameSize = getSizeHook.unsafe_call<float>(camera);
                next[nextCount++] = { camera, gameSize };
                setSizeHook.unsafe_call<void>(camera, gameSize * scale);
            }
            for (std::size_t i = 0; i < cameraCount; ++i)
                if (!std::any_of(next.begin(), next.begin() + nextCount,
                                 [&](const ScaledCamera& kept) { return kept.camera == cameras[i].camera; }))
                    setSizeHook.unsafe_call<void>(cameras[i].camera, cameras[i].gameSize);
            cameras = next;
            cameraCount = nextCount;
        }

        void Update()
        {
            using Clock = std::chrono::steady_clock;
            constexpr auto trackInterval = std::chrono::seconds(1);
            static Clock::time_point nextTrack;
            static UnityObject trackedMain = nullptr;
            const UnityObject main = mainCamera(nullptr);
            const Clock::time_point now = Clock::now();
            if (main != trackedMain || now >= nextTrack)
            {
                nextTrack = now + trackInterval;
                trackedMain = main;
                if (main)
                    Track(main);
                else
                    cameraCount = 0;
            }
            const float wanted = WantedScale();
            if (wanted == scale)
                return;
            scale = wanted;
            for (std::size_t i = 0; i < cameraCount; ++i)
                setSizeHook.unsafe_call<void>(cameras[i].camera, cameras[i].gameSize * scale);
            SPDLOG_INFO("World view scale {:.3f} on {} cameras.", scale, cameraCount);
        }

        bool Install()
        {
            using Il2Cpp::FindClass;
            using Il2Cpp::FindMethod;
            const auto camera = FindClass("UnityEngine", "Camera");
            const auto classType = reinterpret_cast<const void* (*)(void*)>(
                dlsym(Il2Cpp::gameAssembly, "il2cpp_class_get_type"));
            const auto typeObject = reinterpret_cast<UnityObject (*)(const void*)>(
                dlsym(Il2Cpp::gameAssembly, "il2cpp_type_get_object"));
            if (!camera || !classType || !typeObject)
                return false;
            cameraType = typeObject(classType(camera));
            const auto picker = FindClass("", "ScreenPointToRay");
            void* const pickerCamera = Il2Cpp::FindField(picker, "cam");
            if (!pickerCamera)
                return false;
            pickingCameraOffset = Il2Cpp::exports.getFieldOffset(pickerCamera);
            const bool installed =
                   FindMethod(mainCamera, FindClass("FortressOccident", "CameraController"), "get_Camera", 0) &&
                   FindMethod(getTransform, FindClass("UnityEngine", "Component"), "get_transform", 0) &&
                   FindMethod(isChildOf, FindClass("UnityEngine", "Transform"), "IsChildOf", 1) &&
                   FindMethod(findObjects, FindClass("UnityEngine", "Object"), "FindObjectsOfType", 1) &&
                   InstallHook(getSizeHook, Il2Cpp::exports.resolveInternalCall("UnityEngine.Camera::get_orthographicSize"),
                               OnGetSize, "Camera.get_orthographicSize") &&
                   InstallHook(setSizeHook, Il2Cpp::exports.resolveInternalCall("UnityEngine.Camera::set_orthographicSize"),
                               OnSetSize, "Camera.set_orthographicSize") &&
                   InstallHook(pickingSizeHook, Il2Cpp::FindMethodCode(picker, "get_OrthographicSize", 0), OnPickingSize,
                               "ScreenPointToRay.get_OrthographicSize");
            if (installed)
                InstallRenderScopes();
            return installed;
        }
    }
}

namespace Frame
{
    namespace
    {
        Hook beforeCanvasesHook;

        void OnBeforeCanvases(MethodInfo method)
        {
            static Size fittedSize{};
            static Config::HudLayout fittedLayout = Config::Hud();
            Resolution::ReapplyIfChanged();
            const Size size = Resolution::Current();
            if (size != fittedSize || Config::Hud() != fittedLayout)
            {
                fittedSize = size;
                fittedLayout = Config::Hud();
                AspectFit::Refresh();
            }
            WorldView::Update();
            beforeCanvasesHook.unsafe_call<void>(method);
        }

        bool Install()
        {
            return InstallHook(beforeCanvasesHook,
                               Il2Cpp::FindMethodCode(Il2Cpp::FindClass("UnityEngine", "Canvas"),
                                                      "SendPreWillRenderCanvases", 0),
                               OnBeforeCanvases, "Canvas.SendPreWillRenderCanvases");
        }
    }
}

namespace Startup
{
    namespace
    {
        Hook runtimeInvokeHook;
        std::once_flag firstInvoke;

        bool InstallRequiredHooks()
        {
            return Unity::ResolveCalls() && Resolution::Install() && AspectFit::Install() && WorldView::Install() &&
                   Frame::Install();
        }

        UnityObject OnRuntimeInvoke(MethodInfo method, UnityObject object, void** arguments, UnityObject* exception)
        {
            std::call_once(firstInvoke, [] {
                if (!InstallRequiredHooks())
                    ReportFailure("DiscoElysium_ARFix: unsupported game version. See DiscoElysium_ARFix.log.");
            });
            return runtimeInvokeHook.unsafe_call<UnityObject>(method, object, arguments, exception);
        }

        bool Install()
        {
            return InstallHook(runtimeInvokeHook, Il2Cpp::exports.runtimeInvoke, OnRuntimeInvoke, "il2cpp_runtime_invoke");
        }
    }
}

namespace
{
    void Setup()
    {
        if (!Il2Cpp::WaitForGameAssembly() || !Il2Cpp::LoadExports() || !Startup::Install())
            ReportFailure("DiscoElysium_ARFix: GameAssembly.dylib is not usable. The fix is not active.");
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

    bool Start()
    {
        const auto folder = IsGameProcess() ? ModFolder() : std::nullopt;
        if (!folder || !OpenLog(*folder / (sFixName + ".log")))
            return false;
        SPDLOG_INFO("{} v{}.", sFixName, sFixVersion);
        Config::Load(*folder / (sFixName + ".ini"));
        std::thread(Setup).detach();
        return true;
    }

    [[maybe_unused]] const bool isStarted = Start();
}
