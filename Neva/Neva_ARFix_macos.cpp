#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <vector>
#include <inipp/inipp.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>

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
    const std::string sFixName = "Neva_ARFix";
    constexpr const char* sFixVersion = "1.1.0";
    std::filesystem::path iniPath;

    struct Vector2
    {
        float x, y;
    };

    struct Vector3
    {
        float x, y, z;
    };

    struct Rect
    {
        float x, y, width, height;
        bool operator==(const Rect&) const = default;
    };

    constexpr float nativeAspect = 16.0f / 9.0f;

    enum class Code
    {
        Native,
        Compiled,
        Replaced
    };

    class InlineHook
    {
    public:
        template <typename Result, typename... Arguments>
        Result unsafe_call(Arguments... arguments)
        {
            return reinterpret_cast<Result (*)(Arguments...)>(original)(arguments...);
        }

        bool Create(void* function, void* detour, Code kind)
        {
            static std::size_t created = 0;
            code = kind;
            target = static_cast<std::uint32_t*>(function);
            island = AarIslands + created++ * islandWords;
            std::uint32_t words[islandWords]{};
            WriteJump(words, detour, x16);
            const bool isMoved = code == Code::Replaced
                || (code == Code::Compiled ? MoveCompiled(target, words + jumpWords)
                                           : MoveNative(target, island + jumpWords, words + jumpWords));
            original = island + jumpWords;
            return isMoved && Replace(island, words, islandWords);
        }

        bool Enable() const
        {
            return code == Code::Native ? PatchNative(target, island) : PatchCompiled(target, island);
        }

    private:
        static constexpr std::size_t jumpWords = 4;
        static constexpr std::size_t islandWords = 16;
        static constexpr std::uint32_t x16 = 16;

        Code code = Code::Compiled;
        std::uint32_t* target = nullptr;
        std::uint32_t* island = nullptr;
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

    namespace Config
    {
        int width = 0;
        int height = 0;
        float fov = 1.0f;
        float maxRatio = 0.0f;
        bool skipIntro = true;
        std::filesystem::file_time_type lastWrite{};

        void SkipByteOrderMark(std::ifstream& file)
        {
            char start[3]{};
            file.read(start, sizeof(start));
            if (file && !std::memcmp(start, "\xEF\xBB\xBF", sizeof(start)))
                return;
            file.clear();
            file.seekg(0);
        }

        float ParseRatio(const std::string& text)
        {
            float width = 0.0f;
            float height = 1.0f;
            const int parts = std::sscanf(text.c_str(), " %f : %f", &width, &height);
            const float ratio = parts >= 1 && height > 0.0f ? width / height : 0.0f;
            return std::isfinite(ratio) && ratio > 0.0f ? std::max(ratio, nativeAspect) : 0.0f;
        }

        void Read()
        {
            std::error_code error;
            lastWrite = std::filesystem::last_write_time(iniPath, error);
            std::ifstream file(iniPath);
            if (!file)
            {
                SPDLOG_ERROR("{} not found.", iniPath.filename().string());
                return;
            }
            SkipByteOrderMark(file);
            inipp::Ini<char> ini;
            ini.parse(file);
            ini.strip_trailing_comments();
            inipp::get_value(ini.sections["Resolution"], "Width", width);
            inipp::get_value(ini.sections["Resolution"], "Height", height);
            inipp::get_value(ini.sections["View"], "FOV", fov);
            std::string ratio = "0";
            inipp::get_value(ini.sections["View"], "MaxRatio", ratio);
            maxRatio = ParseRatio(ratio);
            inipp::get_value(ini.sections["Intro"], "Skip", skipIntro);
            fov = std::isfinite(fov) ? std::clamp(fov, 0.5f, 2.0f) : 1.0f;
            SPDLOG_INFO("Resolution={}x{}, FOV={}, MaxRatio={}, Skip={}", width, height, fov, maxRatio, skipIntro);
        }

        bool Changed()
        {
            std::error_code error;
            const auto time = std::filesystem::last_write_time(iniPath, error);
            return !error && time != lastWrite;
        }
    }

    namespace Display
    {
        struct Size
        {
            int width = 0;
            int height = 0;
            bool IsValid() const { return width > 0 && height > 0; }
            bool operator==(const Size&) const = default;
        };

        constexpr int useGameSize = 1;
        constexpr int maxDimension = 16384;

        Size screen;
        Size target;
        bool fillsScreen = false;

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

        Size MeasureScreen()
        {
            const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(CGMainDisplayID());
            const Size pixels{ static_cast<int>(CGDisplayModeGetPixelWidth(mode)),
                               static_cast<int>(CGDisplayModeGetPixelHeight(mode)) };
            CGDisplayModeRelease(mode);
            return { pixels.width, pixels.height - NotchHeight() };
        }

        void Choose()
        {
            const Size ini{ Config::width, Config::height };
            target = {};
            fillsScreen = false;
            if (ini.width == useGameSize)
                return;
            if (ini.IsValid() && ini.width <= maxDimension && ini.height <= maxDimension)
            {
                target = ini;
                return;
            }
            target = screen;
            fillsScreen = true;
        }

        Size FitToScreenShape(Size size)
        {
            if (!screen.IsValid() || !size.IsValid())
                return size;
            const double shape = double(screen.width) / screen.height;
            const auto even = [](double value) { return int(std::lround(value / 2.0)) * 2; };
            if (shape >= double(size.width) / size.height)
                return { even(size.height * shape), size.height };
            return { size.width, even(size.width / shape) };
        }
    }

    namespace Mono
    {
        using Object = void;
        using Image = void;
        using Class = void;
        using Method = void;

        struct
        {
            void* (*get_root_domain)();
            void (*assembly_foreach)(void (*)(void*, void*), void*);
            Image* (*assembly_get_image)(void*);
            const char* (*image_get_name)(Image*);
            Class* (*class_from_name)(Image*, const char*, const char*);
            Method* (*class_get_method_from_name)(Class*, const char*, int);
            void* (*class_get_field_from_name)(Class*, const char*);
            std::uint32_t (*field_get_offset)(void*);
            void* (*compile_method)(Method*);
            void* (*lookup_internal_call)(Method*);
            Object* (*string_new)(void*, const char*);
            std::uint32_t (*gchandle_new)(Object*, int);
            void* (*method_desc_new)(const char*, int);
            Method* (*method_desc_search_in_class)(void*, Class*);
            void (*method_desc_free)(void*);
        } api{};

        bool Load(void* module)
        {
            bool complete = true;
            const auto bind = [&](auto& slot, const char* name) {
                slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(dlsym(module, name));
                if (!slot)
                {
                    SPDLOG_ERROR("Mono export missing: {}", name);
                    complete = false;
                }
            };
            bind(api.get_root_domain, "mono_get_root_domain");
            bind(api.assembly_foreach, "mono_assembly_foreach");
            bind(api.assembly_get_image, "mono_assembly_get_image");
            bind(api.image_get_name, "mono_image_get_name");
            bind(api.class_from_name, "mono_class_from_name");
            bind(api.class_get_method_from_name, "mono_class_get_method_from_name");
            bind(api.class_get_field_from_name, "mono_class_get_field_from_name");
            bind(api.field_get_offset, "mono_field_get_offset");
            bind(api.compile_method, "mono_compile_method");
            bind(api.lookup_internal_call, "mono_lookup_internal_call");
            bind(api.string_new, "mono_string_new");
            bind(api.gchandle_new, "mono_gchandle_new");
            bind(api.method_desc_new, "mono_method_desc_new");
            bind(api.method_desc_search_in_class, "mono_method_desc_search_in_class");
            bind(api.method_desc_free, "mono_method_desc_free");
            return complete;
        }

        Image* FindImage(const char* name)
        {
            struct Search
            {
                const char* name;
                Image* found;
            } search{ name, nullptr };
            api.assembly_foreach([](void* assembly, void* data) {
                auto& request = *static_cast<Search*>(data);
                Image* image = api.assembly_get_image(assembly);
                const char* imageName = image ? api.image_get_name(image) : nullptr;
                if (!request.found && imageName && std::strcmp(imageName, request.name) == 0)
                    request.found = image;
            }, &search);
            return search.found;
        }

        Method* FindMethod(Class* type, const char* name, int parameters)
        {
            Method* method = type ? api.class_get_method_from_name(type, name, parameters) : nullptr;
            if (!method)
                SPDLOG_ERROR("Method not found: {}", name);
            return method;
        }

        Method* FindMethod(Class* type, const char* signature)
        {
            void* description = type ? api.method_desc_new(signature, false) : nullptr;
            Method* method = description ? api.method_desc_search_in_class(description, type) : nullptr;
            if (description)
                api.method_desc_free(description);
            if (!method)
                SPDLOG_ERROR("Method not found: {}", signature);
            return method;
        }

        template <typename Function>
        bool BindInternalCall(Function& slot, Class* type, const char* name, int parameters)
        {
            Method* method = FindMethod(type, name, parameters);
            slot = method ? reinterpret_cast<Function>(api.lookup_internal_call(method)) : nullptr;
            if (!slot)
                SPDLOG_ERROR("Engine function not found: {}", name);
            return slot != nullptr;
        }

        bool FindField(std::uint32_t& offset, Class* type, const char* name)
        {
            void* field = type ? api.class_get_field_from_name(type, name) : nullptr;
            if (field)
                offset = api.field_get_offset(field);
            else
                SPDLOG_ERROR("Field not found: {}", name);
            return field != nullptr;
        }

        void* Compile(Method* method)
        {
            struct Header
            {
                std::uint16_t flags;
                std::uint16_t implementationFlags;
            };
            constexpr std::uint16_t noInlining = 0x0008;
            static_cast<Header*>(method)->implementationFlags |= noInlining;
            return api.compile_method(method);
        }

        Object* PinnedString(const char* text)
        {
            Object* string = api.string_new(api.get_root_domain(), text);
            api.gchandle_new(string, 1);
            return string;
        }

        template <typename T>
        T& At(Object* object, std::uint32_t offset)
        {
            return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
        }
    }

    namespace Engine
    {
        constexpr int fullScreenWindow = 1;
        constexpr int windowed = 3;

        int (*screenWidth)();
        int (*screenHeight)();
        int (*screenMode)();
        void (*setResolution)(int, int, int, void*);
        void (*setScreenMode)(int);
        float (*getFieldOfView)(Mono::Object*);
        void (*setFieldOfView)(Mono::Object*, float);
        void (*setAspect)(Mono::Object*, float);
        void (*resetAspect)(Mono::Object*);
        void (*getRect)(Mono::Object*, Rect*);
        void (*setRect)(Mono::Object*, const Rect*);
        void (*findScene)(Mono::Object*, int*);
        Mono::Object* titleSceneName = nullptr;
        std::uint32_t nativePointer = 0;

        bool IsTitleScene()
        {
            int scene = 0;
            findScene(titleSceneName, &scene);
            return scene != 0;
        }

        bool IsAlive(Mono::Object* object)
        {
            return object && Mono::At<void*>(object, nativePointer);
        }

        bool Resolve()
        {
            Mono::Image* core = Mono::FindImage("UnityEngine.CoreModule");
            if (!core)
                return false;
            Mono::Class* screen = Mono::api.class_from_name(core, "UnityEngine", "Screen");
            Mono::Class* camera = Mono::api.class_from_name(core, "UnityEngine", "Camera");
            Mono::Class* object = Mono::api.class_from_name(core, "UnityEngine", "Object");
            Mono::Class* scenes = Mono::api.class_from_name(core, "UnityEngine.SceneManagement", "SceneManager");
            titleSceneName = Mono::PinnedString("MainMenu");
            return Mono::BindInternalCall(findScene, scenes, "GetSceneByName_Injected", 2)
                && Mono::BindInternalCall(screenWidth, screen, "get_width", 0)
                && Mono::BindInternalCall(screenHeight, screen, "get_height", 0)
                && Mono::BindInternalCall(screenMode, screen, "get_fullScreenMode", 0)
                && Mono::BindInternalCall(setResolution, screen, "SetResolution_Injected", 4)
                && Mono::BindInternalCall(setScreenMode, screen, "set_fullScreenMode", 1)
                && Mono::BindInternalCall(getFieldOfView, camera, "get_fieldOfView", 0)
                && Mono::BindInternalCall(setFieldOfView, camera, "set_fieldOfView", 1)
                && Mono::BindInternalCall(setAspect, camera, "set_aspect", 1)
                && Mono::BindInternalCall(resetAspect, camera, "ResetAspect", 0)
                && Mono::BindInternalCall(getRect, camera, "get_rect_Injected", 1)
                && Mono::BindInternalCall(setRect, camera, "set_rect_Injected", 1)
                && Mono::FindField(nativePointer, object, "m_CachedPtr");
        }
    }

    namespace View
    {
        constexpr float stockFieldOfView = 60.0f;
        constexpr float degrees = 57.29577951f;
        constexpr float titleMaxRatio = 2.4f;
        constexpr float titleArtRatio = 2.28f;

        Rect area{ 0.0f, 0.0f, 1.0f, 1.0f };
        float fieldOfView = stockFieldOfView;
        float widthGain = 1.0f;
        float heightGain = 1.0f;

        void Measure()
        {
            const int width = Engine::screenWidth();
            const int height = Engine::screenHeight();
            if (width <= 0 || height <= 0)
                return;
            const bool title = Engine::IsTitleScene();
            const float screen = static_cast<float>(width) / height;
            float limit = Config::maxRatio > 0.0f ? Config::maxRatio : screen;
            if (title)
                limit = std::min(limit, titleMaxRatio);
            const float picture = std::min(screen, limit);
            const float shape = picture / nativeAspect;
            area = { 0.5f * (1.0f - picture / screen), 0.0f, picture / screen, 1.0f };
            heightGain = title ? std::min(1.0f, titleArtRatio / picture) : std::max(1.0f, 1.0f / shape) * Config::fov;
            widthGain = heightGain * shape;
            fieldOfView = 2.0f * degrees * std::atan(std::tan(0.5f * stockFieldOfView / degrees) * heightGain);
        }

        bool IsStock()
        {
            return std::fabs(widthGain - 1.0f) < 0.001f && std::fabs(heightGain - 1.0f) < 0.001f;
        }

        void Apply(Mono::Object* camera)
        {
            if (Engine::getFieldOfView(camera) != fieldOfView)
                Engine::setFieldOfView(camera, fieldOfView);
        }

        void ApplyArea(Mono::Object* camera)
        {
            Rect current{};
            Engine::getRect(camera, &current);
            if (current != area)
                Engine::setRect(camera, &area);
        }

        class StockScope
        {
        public:
            explicit StockScope(Mono::Object* camera) : camera(!IsStock() && Engine::IsAlive(camera) ? camera : nullptr)
            {
                if (!this->camera)
                    return;
                Engine::setFieldOfView(this->camera, stockFieldOfView);
                Engine::setAspect(this->camera, nativeAspect);
            }
            ~StockScope()
            {
                if (!camera)
                    return;
                Engine::resetAspect(camera);
                Apply(camera);
            }
            StockScope(const StockScope&) = delete;
            StockScope& operator=(const StockScope&) = delete;

        private:
            Mono::Object* camera;
        };
    }

    namespace Interface
    {
        constexpr float halfCanvasHeight = 1080.0f;
        constexpr Vector2 beyondAnyScreen{ 20000.0f, 20000.0f };

        Mono::Object* (*getTransform)(Mono::Object*);
        Mono::Object* (*findChild)(Mono::Object*, Mono::Object*, bool);
        void (*setSize)(Mono::Object*, const Vector2*);
        void (*getPosition)(Mono::Object*, Vector2*);
        void (*setPosition)(Mono::Object*, const Vector2*);
        void (*setAnchorMin)(Mono::Object*, const Vector2*);
        void (*setAnchorMax)(Mono::Object*, const Vector2*);
        void (*getAnchorMin)(Mono::Object*, Vector2*);
        int (*childCount)(Mono::Object*);
        Mono::Object* (*getChild)(Mono::Object*, int);
        Mono::Object* menuBackdrop = nullptr;
        Mono::Object* previewBars = nullptr;
        Mono::Object* tutorialPanel = nullptr;
        std::vector<Mono::Object*> bottomPanels;

        Mono::Object* FindPanel(Mono::Object* component, Mono::Object* path)
        {
            Mono::Object* parent = Engine::IsAlive(component) ? getTransform(component) : nullptr;
            Mono::Object* panel = parent ? findChild(parent, path, false) : nullptr;
            return Engine::IsAlive(panel) ? panel : nullptr;
        }

        void StretchPreviewBars(Mono::Object* bars)
        {
            constexpr float reach = 5.0f;
            const int count = childCount(bars);
            for (int i = 0; i < count; ++i)
            {
                Mono::Object* bar = getChild(bars, i);
                Vector2 anchor{};
                getAnchorMin(bar, &anchor);
                const bool top = anchor.y == 1.0f;
                const Vector2 low{ -reach, top ? 1.0f : -reach };
                const Vector2 high{ 1.0f + reach, top ? 1.0f + reach : 0.0f };
                setAnchorMin(bar, &low);
                setAnchorMax(bar, &high);
            }
        }

        void CoverScreen(Mono::Object* menu)
        {
            if (Mono::Object* backdrop = FindPanel(menu, menuBackdrop))
                setSize(backdrop, &beyondAnyScreen);
            if (Mono::Object* bars = FindPanel(menu, previewBars))
                StretchPreviewBars(bars);
        }

        void KeepAtEdge(Mono::Object* hud, Mono::Object* path, float edge)
        {
            Mono::Object* panel = FindPanel(hud, path);
            if (!panel)
                return;
            const Vector2 anchor{ 0.5f, edge };
            Vector2 position{};
            getPosition(panel, &position);
            position.y += (1.0f - 2.0f * edge) * halfCanvasHeight;
            setAnchorMin(panel, &anchor);
            setAnchorMax(panel, &anchor);
            setPosition(panel, &position);
        }

        void ArrangeHud(Mono::Object* hud)
        {
            constexpr float bottom = 0.0f;
            constexpr float top = 1.0f;
            for (Mono::Object* path : bottomPanels)
                KeepAtEdge(hud, path, bottom);
            KeepAtEdge(hud, tutorialPanel, top);
        }

        bool Resolve()
        {
            Mono::Image* core = Mono::FindImage("UnityEngine.CoreModule");
            Mono::Class* component = Mono::api.class_from_name(core, "UnityEngine", "Component");
            Mono::Class* transform = Mono::api.class_from_name(core, "UnityEngine", "Transform");
            Mono::Class* rect = Mono::api.class_from_name(core, "UnityEngine", "RectTransform");
            menuBackdrop = Mono::PinnedString("UIGraphic_Background");
            tutorialPanel = Mono::PinnedString("Canvas/Tutorial Handler");
            previewBars = Mono::PinnedString("BackgroundParent");
            for (const char* path : { "HealthBar/Canvas Group", "Canvas/Ride_Icon", "Canvas/Processing Icon", "Canvas/SkipVideo" })
                bottomPanels.push_back(Mono::PinnedString(path));
            return Mono::BindInternalCall(getTransform, component, "get_transform", 0)
                && Mono::BindInternalCall(findChild, transform, "FindRelativeTransformWithPath", 3)
                && Mono::BindInternalCall(childCount, transform, "get_childCount", 0)
                && Mono::BindInternalCall(getChild, transform, "GetChild", 1)
                && Mono::BindInternalCall(getAnchorMin, rect, "get_anchorMin_Injected", 1)
                && Mono::BindInternalCall(setSize, rect, "set_sizeDelta_Injected", 1)
                && Mono::BindInternalCall(getPosition, rect, "get_anchoredPosition_Injected", 1)
                && Mono::BindInternalCall(setPosition, rect, "set_anchoredPosition_Injected", 1)
                && Mono::BindInternalCall(setAnchorMin, rect, "set_anchorMin_Injected", 1)
                && Mono::BindInternalCall(setAnchorMax, rect, "set_anchorMax_Injected", 1);
        }
    }

    namespace Game
    {
        std::uint32_t mainCamera = 0;
        std::uint32_t controllerCamera = 0;
        std::uint32_t mirrorCamera = 0;
        std::uint32_t hudCamera = 0;
        struct Resolution
        {
            int width;
            int height;
            std::uint32_t refreshRate[2];
        };

        bool interfaceReady = false;
        bool skippingLogo = false;
        Display::Size pickedInGame;

        InlineHook setResolutionHook;
        InlineHook setScreenModeHook;
        InlineHook menuEnableHook;
        InlineHook cameraRectHook;
        InlineHook managerUpdateHook;
        InlineHook cameraUpdateHook;
        InlineHook activateSettingsHook;
        InlineHook pointOnCameraHook;
        InlineHook mirrorUpdateHook;
        InlineHook logoUpdateHook;
        InlineHook buttonPressedHook;
        InlineHook currentResolutionHook;

        void SetResolution(int width, int height, int mode, void* refreshRate)
        {
            Display::Size size{ width, height };
            if (Display::target.IsValid())
            {
                size = Display::target;
                mode = Display::fillsScreen ? Engine::fullScreenWindow : Engine::windowed;
            }
            else
            {
                pickedInGame = size;
                if (mode != Engine::windowed)
                    size = Display::FitToScreenShape(size);
            }
            SPDLOG_INFO("Resolution {}x{} (mode {}), game asked for {}x{}.", size.width, size.height, mode, width, height);
            setResolutionHook.unsafe_call<void>(size.width, size.height, mode, refreshRate);
        }

        void SetScreenMode(int mode)
        {
            if (Display::target.IsValid())
                return;
            setScreenModeHook.unsafe_call<void>(mode);
            std::uint32_t refreshRate[2]{ 0, 1 };
            SetResolution(pickedInGame.width, pickedInGame.height, mode, refreshRate);
        }

        void RequestSize()
        {
            std::uint32_t refreshRate[2]{ 0, 1 };
            SetResolution(Engine::screenWidth(), Engine::screenHeight(), Engine::screenMode(), refreshRate);
        }

        Rect ComputeCameraRect()
        {
            return View::area;
        }

        void RefreshSettings()
        {
            using Clock = std::chrono::steady_clock;
            constexpr auto interval = std::chrono::milliseconds(250);
            static Clock::time_point next;
            const Clock::time_point now = Clock::now();
            if (now < next)
                return;
            const bool first = next == Clock::time_point{};
            next = now + interval;
            if (!first && Config::Changed())
            {
                const Display::Size previous{ Config::width, Config::height };
                Config::Read();
                if (previous != Display::Size{ Config::width, Config::height })
                {
                    Display::Choose();
                    RequestSize();
                }
            }
            else if (first)
                RequestSize();
        }

        void ArrangeHud(Mono::Object* hud)
        {
            static void* arranged = nullptr;
            if (!interfaceReady || !Engine::IsAlive(hud) || Mono::At<void*>(hud, Engine::nativePointer) == arranged)
                return;
            arranged = Mono::At<void*>(hud, Engine::nativePointer);
            Interface::ArrangeHud(hud);
        }

        void MenuEnable(Mono::Object* menu)
        {
            menuEnableHook.unsafe_call<void>(menu);
            Interface::CoverScreen(menu);
        }

        void ManagerUpdate(Mono::Object* manager)
        {
            RefreshSettings();
            managerUpdateHook.unsafe_call<void>(manager);
            View::Measure();
            ArrangeHud(Mono::At<Mono::Object*>(manager, hudCamera));
            Mono::Object* controller = Mono::At<Mono::Object*>(manager, mainCamera);
            Mono::Object* camera = Engine::IsAlive(controller) ? Mono::At<Mono::Object*>(controller, controllerCamera) : nullptr;
            if (!Engine::IsAlive(camera))
                return;
            View::ApplyArea(camera);
            View::Apply(camera);
        }

        void CameraUpdate(Mono::Object* controller)
        {
            const View::StockScope stock(Mono::At<Mono::Object*>(controller, controllerCamera));
            cameraUpdateHook.unsafe_call<void>(controller);
        }

        void ActivateSettings(Mono::Object* controller, Mono::Object* previous, Mono::Object* next, std::uint64_t skipInterpolation,
            std::uint64_t forceInterpolation, float interpolationTime, std::uint64_t recomputePositions)
        {
            const View::StockScope stock(Mono::At<Mono::Object*>(controller, controllerCamera));
            activateSettingsHook.unsafe_call<void>(controller, previous, next, skipInterpolation, forceInterpolation,
                interpolationTime, recomputePositions);
        }

        std::uint64_t IsPointOnCamera(Mono::Object* controller, Vector3 point, float marginX, float marginY)
        {
            const auto stockMargin = [](float margin, float gain) { return 0.5f - (0.5f - margin) / gain; };
            return pointOnCameraHook.unsafe_call<std::uint64_t>(controller, point, stockMargin(marginX, View::widthGain),
                stockMargin(marginY, View::heightGain));
        }

        void MirrorUpdate(Mono::Object* mirror)
        {
            mirrorUpdateHook.unsafe_call<void>(mirror);
            Mono::Object* camera = Mono::At<Mono::Object*>(mirror, mirrorCamera);
            if (Engine::IsAlive(camera))
                View::Apply(camera);
        }

        void LogoUpdate(Mono::Object* action)
        {
            skippingLogo = Config::skipIntro;
            logoUpdateHook.unsafe_call<void>(action);
            skippingLogo = false;
        }

        std::uint64_t IsButtonJustPressed(Mono::Object* input, int action)
        {
            return skippingLogo ? 1 : buttonPressedHook.unsafe_call<std::uint64_t>(input, action);
        }

        std::uint64_t IsCurrentResolution(Mono::Object*, Resolution resolution)
        {
            const Display::Size listed{ resolution.width, resolution.height };
            const Display::Size current{ Engine::screenWidth(), Engine::screenHeight() };
            return listed == current
                || (Engine::screenMode() != Engine::windowed && Display::FitToScreenShape(listed) == current);
        }

        template <typename Detour>
        bool HookCode(InlineHook& hook, void* code, const char* name, Detour detour, Code kind = Code::Native)
        {
            if (hook.Create(code, reinterpret_cast<void*>(detour), kind))
                return true;
            SPDLOG_ERROR("Cannot hook {}.", name);
            return false;
        }

        template <typename Detour>
        bool Hook(InlineHook& hook, Mono::Method* method, const char* name, Detour detour, Code kind = Code::Compiled)
        {
            void* code = method ? Mono::Compile(method) : nullptr;
            return code && HookCode(hook, code, name, detour, kind);
        }

        template <typename Detour>
        bool Hook(InlineHook& hook, Mono::Class* type, const char* name, int parameters, Detour detour)
        {
            return Hook(hook, Mono::FindMethod(type, name, parameters), name, detour);
        }

        bool Enable(std::initializer_list<InlineHook*> hooks)
        {
            return std::ranges::all_of(hooks, [](InlineHook* hook) { return hook->Enable(); });
        }

        bool Install()
        {
            Mono::Image* scripts = Mono::FindImage("Assembly-CSharp");
            const auto find = [&](const char* name) { return Mono::api.class_from_name(scripts, "Home", name); };
            Mono::Class* manager = find("MainManager");
            Mono::Class* controller = find("CameraController");
            Mono::Class* mirror = find("MirrorArea");
            Mono::Class* menu = find("ResolutionMenuController");
            if (!Engine::Resolve()
                || !Mono::FindField(mainCamera, manager, "m_MainCamera")
                || !Mono::FindField(controllerCamera, controller, "<Camera>k__BackingField")
                || !HookCode(setResolutionHook, reinterpret_cast<void*>(Engine::setResolution), "SetResolution", SetResolution)
                || !Hook(cameraRectHook, Mono::FindMethod(find("GameUtils"), "ComputeCameraRect", 0), "ComputeCameraRect", ComputeCameraRect,
                    Code::Replaced)
                || !Hook(managerUpdateHook, manager, "Update", 0, ManagerUpdate)
                || !Hook(cameraUpdateHook, controller, "LateUpdate", 0, CameraUpdate)
                || !Hook(activateSettingsHook, controller, "OnActivateSettings", 6, ActivateSettings)
                || !Hook(pointOnCameraHook, controller, "IsPointOnCamera", 3, IsPointOnCamera)
                || !Enable({ &setResolutionHook, &cameraRectHook, &cameraUpdateHook, &activateSettingsHook, &pointOnCameraHook,
                    &managerUpdateHook }))
                return false;
            if (!HookCode(setScreenModeHook, reinterpret_cast<void*>(Engine::setScreenMode), "set_fullScreenMode", SetScreenMode)
                || !Enable({ &setScreenModeHook }))
                SPDLOG_ERROR("The full screen switch in the game is not handled.");
            interfaceReady = Interface::Resolve() && Mono::FindField(hudCamera, manager, "m_GUICamera");
            if (!interfaceReady || !Hook(menuEnableHook, find("BaseMenuController"), "OnEnable", 0, MenuEnable)
                || !Enable({ &menuEnableHook }))
                SPDLOG_ERROR("Menus and HUD keep the 16:9 layout.");
            if (!Mono::FindField(mirrorCamera, mirror, "MirrorCamera")
                || !Hook(mirrorUpdateHook, mirror, "Update", 0, MirrorUpdate) || !Enable({ &mirrorUpdateHook }))
                SPDLOG_ERROR("Water reflections keep the 16:9 view.");
            if (!Hook(buttonPressedHook, Mono::FindMethod(find("CustomInputManager"), ":IsButtonJustPressed(int)"),
                    "IsButtonJustPressed", IsButtonJustPressed)
                || !Hook(logoUpdateHook, find("SkipLogoAction"), "OnUpdate", 0, LogoUpdate)
                || !Enable({ &buttonPressedHook, &logoUpdateHook }))
                SPDLOG_ERROR("The startup logos are not skipped.");
            if (!Hook(currentResolutionHook, menu, "IsCurrentResolution", 1, IsCurrentResolution)
                || !Enable({ &currentResolutionHook }))
                SPDLOG_ERROR("The resolution menu does not know the current size.");
            return true;
        }
    }

    bool IsGameProcess()
    {
        return std::strcmp(getprogname(), "Neva") == 0;
    }

    std::filesystem::path ModFolder()
    {
        Dl_info info{};
        dladdr(reinterpret_cast<void*>(&ModFolder), &info);
        return std::filesystem::absolute(info.dli_fname).parent_path();
    }

    bool OpenLog(const std::filesystem::path& folder)
    {
        try
        {
            spdlog::set_default_logger(spdlog::rotating_logger_mt(sFixName, (folder / (sFixName + ".log")).string(), 1024 * 1024, 1));
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            return true;
        }
        catch (const spdlog::spdlog_ex&)
        {
            return false;
        }
    }

    InlineHook invokeHook;

    void* OnInvoke(void* method, void* object, void** arguments, void** exception)
    {
        static bool tried = false;
        if (!tried && Mono::FindImage("Assembly-CSharp") && Mono::FindImage("UnityEngine.CoreModule"))
        {
            tried = true;
            Display::screen = Display::MeasureScreen();
            Display::Choose();
            SPDLOG_INFO("Screen {}x{}", Display::screen.width, Display::screen.height);
            const bool installed = Game::Install();
            SPDLOG_INFO("{}", installed ? "Hooks installed." : "Unsupported game version, nothing is changed.");
        }
        return invokeHook.unsafe_call<void*>(method, object, arguments, exception);
    }

    void* OpenMono()
    {
        char executable[4096]{};
        std::uint32_t size = sizeof(executable);
        if (_NSGetExecutablePath(executable, &size) != 0)
            return nullptr;
        const auto contents = std::filesystem::path(executable).parent_path().parent_path();
        return dlopen((contents / "Frameworks" / "libmonobdwgc-2.0.dylib").c_str(), RTLD_LAZY);
    }

    bool Start()
    {
        if (!IsGameProcess())
            return false;
        const auto folder = ModFolder();
        if (!OpenLog(folder))
            return false;
        iniPath = folder / (sFixName + ".ini");
        SPDLOG_INFO("{} v{}", sFixName, sFixVersion);
        Config::Read();
        void* mono = OpenMono();
        if (mono && Mono::Load(mono)
            && invokeHook.Create(dlsym(mono, "mono_runtime_invoke"), reinterpret_cast<void*>(OnInvoke), Code::Native)
            && invokeHook.Enable())
            return true;
        SPDLOG_ERROR("The game's Mono runtime is not usable, nothing is changed.");
        return false;
    }

    [[maybe_unused]] const bool isStarted = Start();
}
