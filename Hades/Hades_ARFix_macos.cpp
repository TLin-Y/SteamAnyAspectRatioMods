#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach/mach.h>
#include <sys/mman.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

extern "C" kern_return_t mach_vm_protect(vm_map_t task, mach_vm_address_t address, mach_vm_size_t size, boolean_t setMaximum, vm_prot_t protection);
extern "C" kern_return_t mach_vm_allocate(vm_map_t task, mach_vm_address_t* address, mach_vm_size_t size, int flags);
extern "C" void* objc_getClass(const char* name);
extern "C" void* sel_registerName(const char* name);
extern "C" void* class_getInstanceMethod(void* cls, void* selector);
extern "C" void (*method_setImplementation(void* method, void (*implementation)()))();
extern "C" void objc_msgSend();
extern "C" void objc_msgSend_stret();

namespace
{

FILE* logFile = nullptr;

void Log(const char* level, const char* format, ...)
{
    if (!logFile)
        return;
    const std::time_t now = std::time(nullptr);
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", std::localtime(&now));
    std::fprintf(logFile, "[%s] [%s] ", stamp, level);
    va_list args;
    va_start(args, format);
    std::vfprintf(logFile, format, args);
    va_end(args);
    std::fputc('\n', logFile);
    std::fflush(logFile);
}

struct Size
{
    int width;
    int height;
};

constexpr Size base{ 1920, 1080 };

namespace Config
{
    double hudAspect = 0;
    double zoom = 1;
    bool coverNotch = true;

    std::string Trim(const std::string& text)
    {
        const size_t start = text.find_first_not_of(" \t\r\n");
        const size_t end = text.find_last_not_of(" \t\r\n");
        return start == std::string::npos ? "" : text.substr(start, end - start + 1);
    }

    void Load(const std::string& path)
    {
        int width = 0;
        int height = 0;
        if (FILE* file = std::fopen(path.c_str(), "r"))
        {
            char buffer[256];
            std::string section;
            while (std::fgets(buffer, sizeof buffer, file))
            {
                const std::string line = Trim(buffer);
                if (line.empty() || line[0] == ';' || line[0] == '#')
                    continue;
                if (line.front() == '[' && line.back() == ']')
                {
                    section = line.substr(1, line.size() - 2);
                    continue;
                }
                const size_t equals = line.find('=');
                if (equals == std::string::npos)
                    continue;
                const std::string key = Trim(line.substr(0, equals));
                const std::string value = Trim(line.substr(equals + 1));
                if (section == "Display" && key == "CoverNotch")
                    coverNotch = value == "true" || value == "1";
                char* end = nullptr;
                const double number = std::strtod(value.c_str(), &end);
                if (end == value.c_str() || !std::isfinite(number))
                    continue;
                if (section == "HUD" && key == "Width")
                    width = static_cast<int>(number);
                if (section == "HUD" && key == "Height")
                    height = static_cast<int>(number);
                if (section == "Camera" && key == "Zoom")
                    zoom = std::clamp(number, 0.5, 3.0);
            }
            std::fclose(file);
        }
        hudAspect = width > 0 && height > 0 ? static_cast<double>(width) / height : 0;
        if (hudAspect > 0)
            Log("info", "HUD aspect ratio %d:%d.", width, height);
        else
            Log("info", "HUD aspect ratio automatic.");
        Log("info", "Camera zoom %g. Cover notch: %s.", zoom, coverNotch ? "true" : "false");
    }
}

namespace Image
{
    const mach_header_64* header = nullptr;
    intptr_t slide = 0;
    const nlist_64* symbols = nullptr;
    const char* names = nullptr;
    uint32_t symbolCount = 0;
    uintptr_t textStart = 0;
    uintptr_t textEnd = 0;
    uintptr_t imageEnd = 0;

    bool Load()
    {
        header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(0));
        slide = _dyld_get_image_vmaddr_slide(0);
        if (!header || header->magic != MH_MAGIC_64)
            return false;
        const auto* command = reinterpret_cast<const load_command*>(header + 1);
        const segment_command_64* linkedit = nullptr;
        const symtab_command* symtab = nullptr;
        for (uint32_t i = 0; i < header->ncmds; ++i)
        {
            if (command->cmd == LC_SEGMENT_64)
            {
                const auto* segment = reinterpret_cast<const segment_command_64*>(command);
                if (std::strcmp(segment->segname, SEG_LINKEDIT) == 0)
                    linkedit = segment;
                if (std::strcmp(segment->segname, SEG_TEXT) == 0)
                {
                    textStart = segment->vmaddr + slide;
                    textEnd = textStart + segment->vmsize;
                }
                if (segment->vmaddr + segment->vmsize + slide > imageEnd)
                    imageEnd = segment->vmaddr + segment->vmsize + slide;
            }
            if (command->cmd == LC_SYMTAB)
                symtab = reinterpret_cast<const symtab_command*>(command);
            command = reinterpret_cast<const load_command*>(reinterpret_cast<const uint8_t*>(command) + command->cmdsize);
        }
        if (!linkedit || !symtab)
            return false;
        const uintptr_t linkeditBase = linkedit->vmaddr + slide - linkedit->fileoff;
        symbols = reinterpret_cast<const nlist_64*>(linkeditBase + symtab->symoff);
        names = reinterpret_cast<const char*>(linkeditBase + symtab->stroff);
        symbolCount = symtab->nsyms;
        return true;
    }

    uint8_t* Find(const char* name)
    {
        for (uint32_t i = 0; i < symbolCount; ++i)
        {
            const nlist_64& symbol = symbols[i];
            if ((symbol.n_type & N_STAB) || symbol.n_value == 0 || (symbol.n_type & N_TYPE) != N_SECT)
                continue;
            if (std::strcmp(names + symbol.n_un.n_strx, name) == 0)
                return reinterpret_cast<uint8_t*>(symbol.n_value + slide);
        }
        Log("error", "Symbol %s not found.", name);
        return nullptr;
    }

    uint8_t* End(const uint8_t* function)
    {
        uintptr_t next = textEnd;
        const uintptr_t start = reinterpret_cast<uintptr_t>(function);
        for (uint32_t i = 0; i < symbolCount; ++i)
        {
            const nlist_64& symbol = symbols[i];
            if ((symbol.n_type & N_STAB) || (symbol.n_type & N_TYPE) != N_SECT)
                continue;
            const uintptr_t address = symbol.n_value + slide;
            if (address > start && address < next)
                next = address;
        }
        return reinterpret_cast<uint8_t*>(next);
    }
}

namespace Code
{
    bool Write(void* target, const void* bytes, size_t length)
    {
        const uintptr_t page = reinterpret_cast<uintptr_t>(target) & ~static_cast<uintptr_t>(vm_page_size - 1);
        const size_t span = reinterpret_cast<uintptr_t>(target) + length - page;
        if (mach_vm_protect(mach_task_self(), page, span, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS)
            return false;
        std::memcpy(target, bytes, length);
        return mach_vm_protect(mach_task_self(), page, span, FALSE, VM_PROT_READ | VM_PROT_EXECUTE) == KERN_SUCCESS;
    }

    uint8_t* RipTarget(const uint8_t* instruction, size_t displacementOffset, size_t length)
    {
        int32_t displacement;
        std::memcpy(&displacement, instruction + displacementOffset, sizeof displacement);
        return const_cast<uint8_t*>(instruction + length + displacement);
    }

    void* Near(size_t size)
    {
        constexpr mach_vm_size_t step = 0x100000;
        for (mach_vm_address_t address = (Image::imageEnd + step) & ~(step - 1); address < Image::textStart + 0x70000000; address += step)
        {
            mach_vm_address_t wanted = address;
            if (mach_vm_allocate(mach_task_self(), &wanted, size, VM_FLAGS_FIXED) == KERN_SUCCESS)
                return reinterpret_cast<void*>(wanted);
        }
        return nullptr;
    }

    size_t InstructionLength(const uint8_t* p)
    {
        if ((p[0] >= 0x50 && p[0] <= 0x57))
            return 1;
        if (p[0] == 0x41 && p[1] >= 0x50 && p[1] <= 0x57)
            return 2;
        const bool rex = (p[0] & 0xF0) == 0x40;
        const uint8_t* op = p + (rex ? 1 : 0);
        const size_t prefix = rex ? 1 : 0;
        if (op[0] == 0x89 && (op[1] & 0xC0) == 0xC0)
            return prefix + 2;
        if (rex && op[0] == 0x83 && op[1] == 0xEC)
            return prefix + 3;
        if (rex && op[0] == 0x81 && op[1] == 0xEC)
            return prefix + 6;
        if (rex && op[0] == 0x8D && (op[1] & 0xC7) == 0x45)
            return prefix + 3;
        if (rex && op[0] == 0x89 && (op[1] & 0xC0) == 0x00 && (op[1] & 0x07) != 0x04 && (op[1] & 0x07) != 0x05)
            return prefix + 2;
        if (rex && op[0] == 0x89 && (op[1] & 0xC0) == 0x40 && (op[1] & 0x07) != 0x04)
            return prefix + 3;
        return 0;
    }

    void AbsoluteJump(uint8_t* at, const void* target)
    {
        const uint8_t jump[6] = { 0xFF, 0x25, 0, 0, 0, 0 };
        std::memcpy(at, jump, sizeof jump);
        const uint64_t address = reinterpret_cast<uint64_t>(target);
        std::memcpy(at + sizeof jump, &address, sizeof address);
    }

    constexpr size_t jumpLength = 14;

    void* Hook(uint8_t* target, const void* detour, const char* what)
    {
        if (!target)
            return nullptr;
        size_t length = 0;
        while (length < jumpLength)
        {
            const size_t next = InstructionLength(target + length);
            if (next == 0)
            {
                Log("error", "%s: unexpected instruction at +%zu.", what, length);
                return nullptr;
            }
            length += next;
        }
        auto* trampoline = static_cast<uint8_t*>(mmap(nullptr, vm_page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
        if (trampoline == MAP_FAILED)
            return nullptr;
        std::memcpy(trampoline, target, length);
        AbsoluteJump(trampoline + length, target + length);
        if (mprotect(trampoline, vm_page_size, PROT_READ | PROT_EXEC) != 0)
            return nullptr;
        uint8_t patch[jumpLength + 16];
        AbsoluteJump(patch, detour);
        std::memset(patch + jumpLength, 0x90, length - jumpLength);
        if (!Write(target, patch, length))
        {
            Log("error", "%s: code not writable.", what);
            return nullptr;
        }
        Log("info", "%s hooked.", what);
        return trampoline;
    }
}

namespace VirtualScreen
{
    float* size = nullptr;
    int width = base.width;
    int height = base.height;
    uint8_t* cameraCode = nullptr;
    uint8_t* cameraHeightCode = nullptr;
    int32_t* camera = nullptr;
    uint8_t* cameraGuard = nullptr;
    void (*resize)(int, int, bool) = nullptr;
    constexpr size_t cursorCentre = 4;
    constexpr size_t cursorScale = 8;

    Size For(int screenWidth, int screenHeight)
    {
        if (screenWidth <= 0 || screenHeight <= 0)
            return base;
        const double aspect = static_cast<double>(screenWidth) / screenHeight;
        if (aspect >= static_cast<double>(base.width) / base.height)
            return { static_cast<int>(std::lround(base.height * aspect)), base.height };
        return { base.width, static_cast<int>(std::lround(base.width / aspect)) };
    }

    void ResizeCamera(Size virtualSize)
    {
        if (!cameraCode)
            return;
        const uint64_t corner = static_cast<uint64_t>(static_cast<uint32_t>(virtualSize.width)) << 32;
        Code::Write(cameraCode + 2, &corner, sizeof corner);
        Code::Write(cameraHeightCode + 6, &virtualSize.height, sizeof virtualSize.height);
        if (*cameraGuard)
        {
            camera[1] = virtualSize.width;
            camera[2] = virtualSize.height;
        }
    }

    void Resize(int screenWidth, int screenHeight, bool apply)
    {
        const Size virtualSize = For(screenWidth, screenHeight);
        width = virtualSize.width;
        height = virtualSize.height;
        size[0] = static_cast<float>(width);
        size[1] = static_cast<float>(height);
        size[cursorCentre] = width / 2.0f;
        size[cursorCentre + 1] = height / 2.0f;
        size[cursorScale] = 2.0f / width;
        size[cursorScale + 1] = 2.0f / height;
        ResizeCamera(virtualSize);
        Log("info", "Screen %dx%d: virtual screen %dx%d.", screenWidth, screenHeight, width, height);
        resize(screenWidth, screenHeight, apply);
    }

    int RedirectLoads(uint8_t* function, uint8_t* flag, const float* literal, float* replacement)
    {
        int redirected = 0;
        const uint8_t* end = Image::End(function);
        for (uint8_t* at = function; at + 16 < end; ++at)
        {
            const bool checksFlag = at[0] == 0x80 && at[1] == 0x3D && at[6] == 0x00 && Code::RipTarget(at, 2, 7) == flag;
            if (!checksFlag)
                continue;
            for (uint8_t* load = at + 7; load < at + 7 + 24 && load + 8 <= end; ++load)
            {
                const bool movss = load[0] == 0xF3 && load[1] == 0x0F && load[2] == 0x10 && (load[3] & 0xC7) == 0x05;
                if (!movss || reinterpret_cast<const float*>(Code::RipTarget(load, 4, 8)) != literal)
                    continue;
                const int64_t displacement = reinterpret_cast<uint8_t*>(replacement) - (load + 8);
                if (displacement != static_cast<int32_t>(displacement))
                    return -1;
                const int32_t value = static_cast<int32_t>(displacement);
                if (!Code::Write(load + 4, &value, sizeof value))
                    return -1;
                ++redirected;
                break;
            }
        }
        return redirected;
    }

    const float* LiteralAfter(uint8_t* function, uint8_t* flag, float wanted)
    {
        const uint8_t* end = Image::End(function);
        for (uint8_t* at = function; at + 32 < end; ++at)
        {
            if (!(at[0] == 0x80 && at[1] == 0x3D && at[6] == 0x00 && Code::RipTarget(at, 2, 7) == flag))
                continue;
            for (uint8_t* load = at + 7; load < at + 31; ++load)
                if (load[0] == 0xF3 && load[1] == 0x0F && load[2] == 0x10 && (load[3] & 0xC7) == 0x05)
                {
                    const auto* literal = reinterpret_cast<const float*>(Code::RipTarget(load, 4, 8));
                    if (*literal == wanted)
                        return literal;
                }
        }
        return nullptr;
    }

    void FindCamera()
    {
        uint8_t* instance = Image::Find("__ZN3sgg6Camera8InstanceEv");
        camera = reinterpret_cast<int32_t*>(Image::Find("__ZZN3sgg6Camera8InstanceEvE3cam"));
        cameraGuard = Image::Find("__ZGVZN3sgg6Camera8InstanceEvE3cam");
        if (!instance || !camera || !cameraGuard)
            return;
        const uint8_t* end = Image::End(instance);
        for (uint8_t* at = instance; at + 30 < end; ++at)
        {
            uint64_t corner;
            std::memcpy(&corner, at + 2, sizeof corner);
            if (!(at[0] == 0x48 && at[1] == 0xB8 && corner == (static_cast<uint64_t>(base.width) << 32)))
                continue;
            const bool storesCorner = at[10] == 0x48 && at[11] == 0x89 && at[12] == 0x05 &&
                                      Code::RipTarget(at + 10, 3, 7) == reinterpret_cast<uint8_t*>(camera);
            if (!storesCorner)
                continue;
            for (uint8_t* store = at + 17; store < at + 48 && store + 10 <= end; ++store)
            {
                int32_t height;
                std::memcpy(&height, store + 6, sizeof height);
                if (store[0] == 0xC7 && store[1] == 0x05 && height == base.height &&
                    Code::RipTarget(store, 2, 10) == reinterpret_cast<uint8_t*>(camera + 2))
                {
                    cameraCode = at;
                    cameraHeightCode = store;
                    Log("info", "Camera rectangle found.");
                    return;
                }
            }
        }
        Log("warning", "Camera rectangle not found. Screen edges may be culled.");
    }

    bool Redirect(uint8_t* field, const void* target)
    {
        const int64_t displacement = static_cast<const uint8_t*>(target) - (field + sizeof(int32_t));
        if (displacement != static_cast<int32_t>(displacement))
            return false;
        const int32_t value = static_cast<int32_t>(displacement);
        return Code::Write(field, &value, sizeof value);
    }

    int RedirectCursor()
    {
        uint8_t* update = Image::Find("__ZN3sgg6Camera6UpdateEf");
        if (!update)
            return 0;
        int redirected = 0;
        const uint8_t* end = Image::End(update);
        for (uint8_t* at = update; at + 18 <= end; ++at)
        {
            const bool loadCentre = at[0] == 0xF2 && at[1] == 0x0F && at[2] == 0x10 && at[3] == 0x0D;
            const bool subtract = at[8] == 0x0F && at[9] == 0x5C && at[10] == 0xC1;
            const bool scale = at[11] == 0x0F && at[12] == 0x59 && at[13] == 0x05;
            if (!(loadCentre && subtract && scale))
                continue;
            const auto* reciprocal = reinterpret_cast<const float*>(Code::RipTarget(at + 11, 3, 7));
            const auto* centre = reinterpret_cast<const float*>(Code::RipTarget(at, 4, 8));
            if (std::fabs(reciprocal[0] - 2.0f / base.width) > 1e-7f || std::fabs(reciprocal[1] - 2.0f / base.height) > 1e-7f)
                continue;
            if (reinterpret_cast<uintptr_t>(centre) < Image::textEnd)
                continue;
            if (Redirect(at + 4, size + cursorCentre) && Redirect(at + 14, size + cursorScale))
                ++redirected;
        }
        return redirected;
    }

    bool Install()
    {
        uint8_t* function = Image::Find("__ZN3sgg10Resolution6ResizeEiib");
        uint8_t* widthFlag = Image::Find("__ZN3sgg10Resolution13VIRTUAL_WIDTHE");
        uint8_t* heightFlag = Image::Find("__ZN3sgg10Resolution14VIRTUAL_HEIGHTE");
        if (!function || !widthFlag || !heightFlag)
            return false;
        const float* widthLiteral = LiteralAfter(function, widthFlag, static_cast<float>(base.width));
        const float* heightLiteral = LiteralAfter(function, heightFlag, static_cast<float>(base.height));
        size = static_cast<float*>(Code::Near(vm_page_size));
        if (!widthLiteral || !heightLiteral || !size)
        {
            Log("error", "Virtual size loads not found in Resolution::Resize.");
            return false;
        }
        size[0] = static_cast<float>(base.width);
        size[1] = static_cast<float>(base.height);
        size[cursorCentre] = base.width / 2.0f;
        size[cursorCentre + 1] = base.height / 2.0f;
        size[cursorScale] = 2.0f / base.width;
        size[cursorScale + 1] = 2.0f / base.height;
        const int widths = RedirectLoads(function, widthFlag, widthLiteral, size);
        const int heights = RedirectLoads(function, heightFlag, heightLiteral, size + 1);
        Log("info", "Virtual size loads redirected: %d width, %d height.", widths, heights);
        if (widths != 2 || heights != 2)
            return false;
        FindCamera();
        const int cursors = RedirectCursor();
        Log(cursors == 2 ? "info" : "warning", "Virtual cursor offsets redirected: %d of 2.", cursors);
        resize = reinterpret_cast<void (*)(int, int, bool)>(Code::Hook(function, reinterpret_cast<const void*>(Resize), "Resolution resize"));
        return resize != nullptr;
    }
}

namespace FullScreen
{
    struct Rect
    {
        double x;
        double y;
        double width;
        double height;
    };

    struct Saved
    {
        void* window;
        unsigned long style;
        Rect frame;
    };

    constexpr unsigned long hideDock = 1 << 1;
    constexpr unsigned long hideMenuBar = 1 << 3;
    constexpr unsigned long borderless = 0;

    void (*toggle)(void*, void*, void*) = nullptr;
    std::vector<Saved> covered;

    template <typename Result, typename... Arguments>
    Result Send(void* object, const char* selector, Arguments... arguments)
    {
        return reinterpret_cast<Result (*)(void*, void*, Arguments...)>(objc_msgSend)(object, sel_registerName(selector), arguments...);
    }

    Rect Frame(void* object)
    {
        Rect rect{};
        reinterpret_cast<void (*)(Rect*, void*, void*)>(objc_msgSend_stret)(&rect, object, sel_registerName("frame"));
        return rect;
    }

    void Post(const char* name, void* window)
    {
        void* const* notification = static_cast<void* const*>(dlsym(RTLD_DEFAULT, name));
        void* center = Send<void*>(objc_getClass("NSNotificationCenter"), "defaultCenter");
        if (notification && center)
            Send<void>(center, "postNotificationName:object:", *notification, window);
    }

    void Toggle(void* window, void* selector, void* sender)
    {
        void* application = Send<void*>(objc_getClass("NSApplication"), "sharedApplication");
        for (auto entry = covered.begin(); entry != covered.end(); ++entry)
        {
            if (entry->window != window)
                continue;
            const Saved saved = *entry;
            covered.erase(entry);
            Post("NSWindowWillExitFullScreenNotification", window);
            Send<void>(application, "setPresentationOptions:", 0UL);
            Send<void>(window, "setStyleMask:", saved.style);
            Send<void>(window, "setFrame:display:", saved.frame, true);
            Post("NSWindowDidExitFullScreenNotification", window);
            Log("info", "Left full screen.");
            return;
        }
        void* screen = Send<void*>(window, "screen");
        if (!screen)
        {
            toggle(window, selector, sender);
            return;
        }
        covered.push_back({ window, Send<unsigned long>(window, "styleMask"), Frame(window) });
        const Rect full = Frame(screen);
        Post("NSWindowWillEnterFullScreenNotification", window);
        Send<void>(application, "setPresentationOptions:", hideDock | hideMenuBar);
        Send<void>(window, "setStyleMask:", borderless);
        Send<void>(window, "setFrame:display:", full, true);
        Post("NSWindowDidEnterFullScreenNotification", window);
        Send<void>(window, "makeKeyAndOrderFront:", static_cast<void*>(nullptr));
        const Rect after = Frame(window);
        Log("info", "Full screen over the whole display, camera notch area included: %.0fx%.0f at %.0f,%.0f.", after.width, after.height, after.x, after.y);
    }

    void Install()
    {
        void* windowClass = objc_getClass("NSWindow");
        void* method = windowClass ? class_getInstanceMethod(windowClass, sel_registerName("toggleFullScreen:")) : nullptr;
        if (!method)
        {
            Log("warning", "NSWindow not available; full screen stays below the camera notch.");
            return;
        }
        toggle = reinterpret_cast<void (*)(void*, void*, void*)>(method_setImplementation(method, reinterpret_cast<void (*)()>(Toggle)));
        Log("info", "Full screen will use the whole display.");
    }
}

namespace HudScript
{
    struct Box
    {
        Size size;
        int marginX;
        int marginY;
    };

    int (*load)(void*, const char*, size_t, const char*, const char*) = nullptr;

    double AutomaticAspect(double screenAspect)
    {
        constexpr double fullScreenUpTo = 12.0 / 5.0;
        constexpr double singleMonitorUpTo = 4.0;
        constexpr double wide = 64.0 / 27.0;
        constexpr double standard = 16.0 / 9.0;
        if (screenAspect < standard)
            return standard;
        if (screenAspect <= fullScreenUpTo)
            return screenAspect;
        return screenAspect <= singleMonitorUpTo ? wide : standard;
    }

    Box HudBox(Size screen)
    {
        const double screenAspect = static_cast<double>(screen.width) / screen.height;
        const double aspect = Config::hudAspect > 0 ? Config::hudAspect : AutomaticAspect(screenAspect);
        const int boxWidth = aspect < screenAspect ? static_cast<int>(std::lround(screen.height * aspect)) : screen.width;
        const int boxHeight = aspect > screenAspect ? static_cast<int>(std::lround(screen.width / aspect)) : screen.height;
        return { { boxWidth, boxHeight }, (screen.width - boxWidth) / 2, (screen.height - boxHeight) / 2 };
    }

    bool StartsWithAssignment(const std::string& line, const char* name)
    {
        const size_t length = std::strlen(name);
        if (line.compare(0, length, name) != 0)
            return false;
        const size_t assignment = line.find_first_not_of(" \t", length);
        return assignment != std::string::npos && line[assignment] == '=';
    }

    std::string WithScreenSize(const char* buffer, size_t size, Size box)
    {
        const struct { const char* name; int value; } values[] = {
            { "ScreenWidth", box.width },
            { "ScreenHeight", box.height },
            { "ScreenCenterX", box.width / 2 },
            { "ScreenCenterY", box.height / 2 },
        };
        const std::string source(buffer, size);
        std::string result;
        size_t lineStart = 0;
        while (lineStart < source.size())
        {
            const size_t lineEnd = std::min(source.find('\n', lineStart), source.size());
            std::string line = source.substr(lineStart, lineEnd - lineStart);
            for (const auto& value : values)
                if (StartsWithAssignment(line, value.name))
                {
                    const bool carriageReturn = !line.empty() && line.back() == '\r';
                    line = std::string(value.name) + " = " + std::to_string(value.value) + (carriageReturn ? "\r" : "");
                    break;
                }
            result += line;
            if (lineEnd < source.size())
                result += '\n';
            lineStart = lineEnd + 1;
        }
        return result;
    }

    std::string Number(double value)
    {
        char text[64];
        std::snprintf(text, sizeof text, "%.17g", value);
        return text;
    }

    std::string ScreenPlacement(const Box& box, Size screen)
    {
        constexpr Size dimSize{ 4800, 2700 };
        const double dimGrowth = std::max({ 1.0, static_cast<double>(screen.width) / dimSize.width,
                                            static_cast<double>(screen.height) / dimSize.height });
        return "\ndo\n"
               "  local marginX, marginY = " + std::to_string(box.marginX) + ", " + std::to_string(box.marginY) + "\n"
               "  local vignetteScaleX, vignetteScaleY, dimGrowth = " +
               Number(static_cast<double>(screen.width) / base.width) + ", " + Number(static_cast<double>(screen.height) / base.height) + ", " + Number(dimGrowth) + "\n"
               "  local zoom = " + Number(Config::zoom) + "\n" + R"(  local screenIds, dimIds = {}, {}
  local function zoomed(cameraCall)
    return function(args)
      if args ~= nil and args.Fraction ~= nil then args.Fraction = args.Fraction * zoom end
      return cameraCall(args)
    end
  end
  AdjustZoom = zoomed(AdjustZoom)
  FocusCamera = zoomed(FocusCamera)
  if SaveIgnores ~= nil then
    SaveIgnores.ScreenWidth, SaveIgnores.ScreenHeight = true, true
    SaveIgnores.ScreenCenterX, SaveIgnores.ScreenCenterY = true, true
  end
  local function shift(args)
    args.OffsetX = (args.OffsetX or 0) + marginX
    args.OffsetY = (args.OffsetY or 0) + marginY
  end
  local function isScreenTarget(args)
    return args ~= nil and args.DestinationId == nil and args.Id ~= nil and screenIds[args.Id]
  end
  local spawnObstacle = SpawnObstacle
  SpawnObstacle = function(args)
    if args == nil or args.DestinationId ~= nil or args.LocationX ~= nil or args.LocationY ~= nil
       or (args.OffsetX == nil and args.OffsetY == nil) then
      return spawnObstacle(args)
    end
    shift(args)
    local id = spawnObstacle(args)
    if id ~= nil then
      screenIds[id] = true
      dimIds[id] = args.Name == "rectangle01" or nil
    end
    return id
  end
  local teleport = Teleport
  Teleport = function(args)
    if isScreenTarget(args) then shift(args) end
    return teleport(args)
  end
  local move = Move
  Move = function(args)
    if isScreenTarget(args) and args.OffsetX ~= nil and args.OffsetY ~= nil then shift(args) end
    return move(args)
  end
  local createAnimation = CreateAnimation
  CreateAnimation = function(args)
    if args ~= nil and args.UseScreenLocation then shift(args) end
    return createAnimation(args)
  end
  local setAnimation = SetAnimation
  SetAnimation = function(args)
    local result = setAnimation(args)
    if args ~= nil and args.Name == "VignetteOverlay" and args.DestinationId ~= nil then
      SetScaleX({ Id = args.DestinationId, Fraction = vignetteScaleX })
      SetScaleY({ Id = args.DestinationId, Fraction = vignetteScaleY })
    end
    return result
  end
  local setScale = SetScale
  SetScale = function(args)
    if args ~= nil and args.Id ~= nil and dimIds[args.Id] and (args.Fraction or 0) >= 10 then
      args.Fraction = args.Fraction * dimGrowth
    end
    return setScale(args)
  end
end
)";
    }

    int Load(void* state, const char* buffer, size_t size, const char* name, const char* mode)
    {
        if (!name || std::strcmp(name, "UIData") != 0)
            return load(state, buffer, size, name, mode);
        const Size screen{ VirtualScreen::width, VirtualScreen::height };
        const Box box = HudBox(screen);
        const std::string source = WithScreenSize(buffer, size, box.size) + ScreenPlacement(box, screen);
        Log("info", "HUD area %dx%d at %d,%d.", box.size.width, box.size.height, box.marginX, box.marginY);
        return load(state, source.data(), source.size(), name, mode);
    }

    bool Install()
    {
        load = reinterpret_cast<int (*)(void*, const char*, size_t, const char*, const char*)>(
            Code::Hook(Image::Find("_luaL_loadbufferx"), reinterpret_cast<const void*>(Load), "Lua buffer loader"));
        return load != nullptr;
    }
}

namespace MenuLayout
{
    struct Location
    {
        float x;
        float y;
    };

    constexpr size_t ownerOffset = 0x9C8;
    constexpr size_t locationOffset = 0x10;
    constexpr size_t worldSpaceOffset = 0x25;
    constexpr size_t setLocationSlot = 0x178;

    void (*setup)(uint8_t*, void*) = nullptr;

    struct Centred
    {
        const uint8_t* component;
        Location location;
    };

    std::vector<Centred> centred;

    void Centre(uint8_t* component)
    {
        if (*reinterpret_cast<void**>(component + ownerOffset) || component[worldSpaceOffset])
            return;
        const Location current = *reinterpret_cast<const Location*>(component + locationOffset);
        for (const Centred& entry : centred)
            if (entry.component == component && entry.location.x == current.x && entry.location.y == current.y)
                return;
        const Location moved{ current.x + (VirtualScreen::width - base.width) / 2.0f,
                              current.y + (VirtualScreen::height - base.height) / 2.0f };
        const auto* vtable = *reinterpret_cast<uint8_t* const*>(component);
        const auto setLocation = *reinterpret_cast<void (* const*)(uint8_t*, const Location*)>(vtable + setLocationSlot);
        setLocation(component, &moved);
        for (Centred& entry : centred)
            if (entry.component == component)
            {
                entry.location = moved;
                return;
            }
        centred.push_back({ component, moved });
    }

    void Setup(uint8_t* component, void* data)
    {
        setup(component, data);
        Centre(component);
    }

    bool LayoutMatches()
    {
        const uint8_t* vtable = Image::Find("__ZTVN3sgg12GUIComponentE");
        const uint8_t* setLocation = Image::Find("__ZN3sgg12GUIComponent11SetLocationERKN10Vectormath7Vector2E");
        const uint8_t* screenArea = Image::Find("__ZN3sgg12GUIComponent13GetScreenAreaEv");
        const uint8_t* clear = Image::Find("__ZN3sgg12GUIComponent5ClearEv");
        if (!vtable || !setLocation || !screenArea || !clear)
            return false;
        const uint8_t storesLocation[] = { 0x48, 0x8B, 0x06, 0x48, 0x89, 0x47, static_cast<uint8_t>(locationOffset) };
        const uint8_t checksWorldSpace[] = { 0x80, 0x7B, static_cast<uint8_t>(worldSpaceOffset), 0x00 };
        const uint8_t owner[] = { 0xC8, 0x09, 0x00, 0x00 };
        const bool slot = *reinterpret_cast<const uint8_t* const*>(vtable + 2 * sizeof(void*) + setLocationSlot) == setLocation;
        const bool location = std::memcmp(setLocation + 4, storesLocation, sizeof storesLocation) == 0;
        const bool worldSpace = std::search(screenArea, screenArea + 0x40, std::begin(checksWorldSpace), std::end(checksWorldSpace)) != screenArea + 0x40;
        const uint8_t* clearEnd = Image::End(clear);
        const bool ownerField = std::search(clear, clearEnd, std::begin(owner), std::end(owner)) != clearEnd;
        if (!(slot && location && worldSpace && ownerField))
            Log("error", "GUI layout differs (slot %d, location %d, world %d, owner %d).", slot, location, worldSpace, ownerField);
        return slot && location && worldSpace && ownerField;
    }

    bool Install()
    {
        if (!LayoutMatches())
            return false;
        setup = reinterpret_cast<void (*)(uint8_t*, void*)>(Code::Hook(
            Image::Find("__ZN3sgg13ComponentData14SetupComponentEPNS_12GUIComponentERS0_"), reinterpret_cast<const void*>(Setup), "GUI component setup"));
        return setup != nullptr;
    }
}

std::string ModuleFolder()
{
    Dl_info info{};
    if (!dladdr(reinterpret_cast<const void*>(&ModuleFolder), &info) || !info.dli_fname)
        return ".";
    std::string path = info.dli_fname;
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? "." : path.substr(0, slash);
}

__attribute__((constructor)) void Start()
{
    const std::string folder = ModuleFolder();
    logFile = std::fopen((folder + "/Hades_ARFix.log").c_str(), "w");
    Log("info", "Hades Any Aspect Ratio fix 1.3.0 (macOS) loaded.");
    if (!Image::Load())
    {
        Log("error", "Game image not readable.");
        return;
    }
    Config::Load(folder + "/Hades_ARFix.ini");
    if (Config::coverNotch)
        FullScreen::Install();
    if (!VirtualScreen::Install())
    {
        Log("error", "Unsupported game version; nothing changed.");
        return;
    }
    if (!HudScript::Install())
        Log("warning", "HUD stays in the 16:9 layout.");
    if (!MenuLayout::Install())
        Log("warning", "Engine menus stay in the top-left 16:9 area.");
}

}
