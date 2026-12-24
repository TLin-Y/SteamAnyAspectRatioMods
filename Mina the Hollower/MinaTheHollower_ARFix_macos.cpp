#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach/mach.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

extern "C" kern_return_t mach_vm_protect(vm_map_t task, mach_vm_address_t address, mach_vm_size_t size, boolean_t setMaximum, vm_prot_t protection);

struct HookContext
{
    uint64_t x[31];
    uint64_t sp;
    struct { uint64_t low, high; } q[32];
    uint64_t flags;
    uint64_t resume;
};

extern "C" void AarDispatch(HookContext* context, uint64_t index);
extern "C" void AarThunk0();
extern "C" void AarThunk1();
extern "C" void AarThunk2();
extern "C" void AarThunk3();
extern "C" void AarThunk4();
extern "C" void AarThunk5();
extern "C" void AarThunk6();
extern "C" void AarThunk7();
extern "C" void AarThunk8();
extern "C" void AarThunk9();
extern "C" void AarThunk10();
extern "C" void AarThunk11();
extern "C" void AarThunk12();
extern "C" void AarThunk13();
extern "C" void AarThunk14();
extern "C" void AarThunk15();
extern "C" uint32_t AarPool[];

asm(R"(
.text
.p2align 2
_AarCommonStub:
    sub sp, sp, #784
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    str x30, [sp, #240]
    add x0, sp, #784
    str x0, [sp, #248]
    stp q0, q1, [sp, #256]
    stp q2, q3, [sp, #288]
    stp q4, q5, [sp, #320]
    stp q6, q7, [sp, #352]
    stp q8, q9, [sp, #384]
    stp q10, q11, [sp, #416]
    stp q12, q13, [sp, #448]
    stp q14, q15, [sp, #480]
    stp q16, q17, [sp, #512]
    stp q18, q19, [sp, #544]
    stp q20, q21, [sp, #576]
    stp q22, q23, [sp, #608]
    stp q24, q25, [sp, #640]
    stp q26, q27, [sp, #672]
    stp q28, q29, [sp, #704]
    stp q30, q31, [sp, #736]
    mrs x0, nzcv
    str x0, [sp, #768]
    mov x0, sp
    mov x1, x17
    bl _AarDispatch
    ldr x0, [sp, #768]
    msr nzcv, x0
    ldp q0, q1, [sp, #256]
    ldp q2, q3, [sp, #288]
    ldp q4, q5, [sp, #320]
    ldp q6, q7, [sp, #352]
    ldp q8, q9, [sp, #384]
    ldp q10, q11, [sp, #416]
    ldp q12, q13, [sp, #448]
    ldp q14, q15, [sp, #480]
    ldp q16, q17, [sp, #512]
    ldp q18, q19, [sp, #544]
    ldp q20, q21, [sp, #576]
    ldp q22, q23, [sp, #608]
    ldp q24, q25, [sp, #640]
    ldp q26, q27, [sp, #672]
    ldp q28, q29, [sp, #704]
    ldp q30, q31, [sp, #736]
    ldp x0, x1, [sp, #0]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x18, x19, [sp, #144]
    ldp x20, x21, [sp, #160]
    ldp x22, x23, [sp, #176]
    ldp x24, x25, [sp, #192]
    ldp x26, x27, [sp, #208]
    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
    ldr x16, [sp, #776]
    add sp, sp, #784
    br x16
.globl _AarThunk0
_AarThunk0:
    mov x17, #0
    b _AarCommonStub
.globl _AarThunk1
_AarThunk1:
    mov x17, #1
    b _AarCommonStub
.globl _AarThunk2
_AarThunk2:
    mov x17, #2
    b _AarCommonStub
.globl _AarThunk3
_AarThunk3:
    mov x17, #3
    b _AarCommonStub
.globl _AarThunk4
_AarThunk4:
    mov x17, #4
    b _AarCommonStub
.globl _AarThunk5
_AarThunk5:
    mov x17, #5
    b _AarCommonStub
.globl _AarThunk6
_AarThunk6:
    mov x17, #6
    b _AarCommonStub
.globl _AarThunk7
_AarThunk7:
    mov x17, #7
    b _AarCommonStub
.globl _AarThunk8
_AarThunk8:
    mov x17, #8
    b _AarCommonStub
.globl _AarThunk9
_AarThunk9:
    mov x17, #9
    b _AarCommonStub
.globl _AarThunk10
_AarThunk10:
    mov x17, #10
    b _AarCommonStub
.globl _AarThunk11
_AarThunk11:
    mov x17, #11
    b _AarCommonStub
.globl _AarThunk12
_AarThunk12:
    mov x17, #12
    b _AarCommonStub
.globl _AarThunk13
_AarThunk13:
    mov x17, #13
    b _AarCommonStub
.globl _AarThunk14
_AarThunk14:
    mov x17, #14
    b _AarCommonStub
.globl _AarThunk15
_AarThunk15:
    mov x17, #15
    b _AarCommonStub
.p2align 14
.globl _AarPool
_AarPool:
    .fill 4096, 4, 0xD4200000
)");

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

namespace Config
{
    bool enabled = true;
    float fov = 1.0f;
    bool hudAtScreenEdge = true;
    bool hideHudBar = true;
    bool showOutsideRoom = true;

    std::string Trim(const std::string& text)
    {
        const size_t start = text.find_first_not_of(" \t\r\n");
        const size_t end = text.find_last_not_of(" \t\r\n");
        return start == std::string::npos ? "" : text.substr(start, end - start + 1);
    }

    bool Flag(const std::string& value)
    {
        return value == "true" || value == "1";
    }

    float ClampFov(float value)
    {
        return (value >= 1.0f && value <= 4.0f) ? value : 1.0f;
    }

    bool Read(const std::string& path, bool fovOnly)
    {
        FILE* file = std::fopen(path.c_str(), "r");
        if (!file)
            return false;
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
            std::string value = Trim(line.substr(equals + 1));
            const size_t comment = value.find_first_of(";#");
            if (comment != std::string::npos)
                value = Trim(value.substr(0, comment));
            if (section == "View" && key == "FOV")
                fov = static_cast<float>(std::strtod(value.c_str(), nullptr));
            if (fovOnly)
                continue;
            if (section == "AspectRatio" && key == "Enabled")
                enabled = Flag(value);
            if (section == "View" && key == "ShowOutsideRoom")
                showOutsideRoom = Flag(value);
            if (section == "HUD" && key == "ScreenEdge")
                hudAtScreenEdge = Flag(value);
            if (section == "HUD" && key == "HideBar")
                hideHudBar = Flag(value);
        }
        std::fclose(file);
        return true;
    }
}

namespace LiveConfig
{
    constexpr int framesBetweenChecks = 60;
    std::string path;
    struct timespec lastWrite{};
    int framesUntilCheck = framesBetweenChecks;

    bool Changed()
    {
        struct stat info{};
        if (stat(path.c_str(), &info) != 0)
            return false;
        if (info.st_mtimespec.tv_sec == lastWrite.tv_sec && info.st_mtimespec.tv_nsec == lastWrite.tv_nsec)
            return false;
        lastWrite = info.st_mtimespec;
        return true;
    }

    void Poll()
    {
        if (--framesUntilCheck > 0)
            return;
        framesUntilCheck = framesBetweenChecks;
        if (!Changed())
            return;
        const float previous = Config::fov;
        Config::Read(path, true);
        Config::fov = Config::ClampFov(Config::fov);
        if (Config::fov != previous)
            Log("info", "FOV changed to %g.", Config::fov);
    }
}

namespace Image
{
    intptr_t slide = 0;
    const nlist_64* symbols = nullptr;
    const char* names = nullptr;
    uint32_t symbolCount = 0;
    uintptr_t textEnd = 0;

    bool Load()
    {
        const mach_header_64* header = nullptr;
        for (uint32_t i = 0; i < _dyld_image_count(); ++i)
        {
            const auto* candidate = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(i));
            if (candidate && candidate->magic == MH_MAGIC_64 && candidate->filetype == MH_EXECUTE)
            {
                header = candidate;
                slide = _dyld_get_image_vmaddr_slide(i);
                break;
            }
        }
        if (!header)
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
                    textEnd = segment->vmaddr + segment->vmsize + slide;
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

    template<typename T = uint8_t>
    T* Find(const char* name)
    {
        for (uint32_t i = 0; i < symbolCount; ++i)
        {
            const nlist_64& symbol = symbols[i];
            if ((symbol.n_type & N_STAB) || symbol.n_value == 0 || (symbol.n_type & N_TYPE) != N_SECT)
                continue;
            if (std::strcmp(names + symbol.n_un.n_strx, name) == 0)
                return reinterpret_cast<T*>(symbol.n_value + slide);
        }
        Log("error", "Symbol %s not found.", name);
        return nullptr;
    }

    uint32_t* End(const uint32_t* function)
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
        return reinterpret_cast<uint32_t*>(next);
    }
}

namespace Arm
{
    constexpr uint32_t literalBranch[2] = { 0x58000050, 0xD61F0200 };

    struct Function
    {
        uint32_t* begin = nullptr;
        uint32_t* end = nullptr;

        explicit operator bool() const { return begin != nullptr; }
    };

    Function Named(const char* name)
    {
        auto* begin = Image::Find<uint32_t>(name);
        return begin ? Function{ begin, Image::End(begin) } : Function{};
    }

    bool Write(uint32_t* target, const uint32_t* words, size_t count)
    {
        const size_t length = count * sizeof(uint32_t);
        const uintptr_t page = reinterpret_cast<uintptr_t>(target) & ~static_cast<uintptr_t>(vm_page_size - 1);
        const size_t span = reinterpret_cast<uintptr_t>(target) + length - page;
        if (mach_vm_protect(mach_task_self(), page, span, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS)
            return false;
        std::memcpy(target, words, length);
        const bool restored = mach_vm_protect(mach_task_self(), page, span, FALSE, VM_PROT_READ | VM_PROT_EXECUTE) == KERN_SUCCESS;
        sys_icache_invalidate(target, length);
        return restored;
    }

    bool IsAdrp(uint32_t word)
    {
        return (word & 0x9F000000) == 0x90000000;
    }

    uint32_t Rd(uint32_t word)
    {
        return word & 31;
    }

    uint32_t Rn(uint32_t word)
    {
        return (word >> 5) & 31;
    }

    uint64_t AdrpTarget(const uint32_t* at)
    {
        const uint32_t word = *at;
        int64_t immediate = ((word >> 29) & 3) | (((word >> 5) & 0x7FFFF) << 2);
        if (immediate & (1 << 20))
            immediate -= 1 << 21;
        return (reinterpret_cast<uint64_t>(at) & ~0xFFFull) + (immediate << 12);
    }

    bool EncodeAdrp(const uint32_t* at, uint32_t rd, const void* target, uint32_t& word)
    {
        const int64_t pages = static_cast<int64_t>((reinterpret_cast<uint64_t>(target) >> 12)) - static_cast<int64_t>(reinterpret_cast<uint64_t>(at) >> 12);
        if (pages < -(1 << 20) || pages >= (1 << 20))
            return false;
        const uint32_t immediate = static_cast<uint32_t>(pages) & 0x1FFFFF;
        word = 0x90000000 | ((immediate & 3) << 29) | ((immediate >> 2) << 5) | rd;
        return true;
    }

    uint64_t UnsignedOffset(uint32_t word, uint32_t scale)
    {
        return static_cast<uint64_t>((word >> 10) & 0xFFF) << scale;
    }

    int LoadScale(uint32_t word)
    {
        if ((word & 0xFFC00000) == 0xBD400000 || (word & 0xFFC00000) == 0xB9400000)
            return 2;
        if ((word & 0xFFC00000) == 0xFD400000)
            return 3;
        return -1;
    }

    const void* LoadTarget(const uint32_t* adrp)
    {
        const int scale = LoadScale(adrp[1]);
        if (!IsAdrp(adrp[0]) || scale < 0 || Rn(adrp[1]) != Rd(adrp[0]))
            return nullptr;
        return reinterpret_cast<const void*>(AdrpTarget(adrp) + UnsignedOffset(adrp[1], scale));
    }

    uint32_t* FindLoadOf(const Function& function, const void* target)
    {
        uint32_t* found = nullptr;
        for (auto* p = function.begin; p + 1 < function.end; ++p)
            if (LoadTarget(p) == target)
            {
                if (found)
                    return nullptr;
                found = p;
            }
        return found;
    }

    bool RetargetLoad(uint32_t* adrp, const void* target)
    {
        const int scale = LoadScale(adrp[1]);
        if (scale < 0 || (reinterpret_cast<uint64_t>(target) & ((1u << scale) - 1)) != 0)
            return false;
        uint32_t words[2];
        if (!EncodeAdrp(adrp, Rd(adrp[0]), target, words[0]))
            return false;
        words[1] = (adrp[1] & ~(0xFFFu << 10)) | (static_cast<uint32_t>((reinterpret_cast<uint64_t>(target) & 0xFFF) >> scale) << 10);
        return Write(adrp, words, 2);
    }

    bool LoadConstantFrom(uint32_t* move, const float* cell)
    {
        const uint32_t scratch = Rd(move[0]);
        const uint32_t destination = Rd(move[1]);
        if ((move[1] & 0xFFFFFFE0) != (0x1E270000 | (scratch << 5)) || (reinterpret_cast<uint64_t>(cell) & 3) != 0)
            return false;
        uint32_t words[2];
        if (!EncodeAdrp(move, scratch, cell, words[0]))
            return false;
        words[1] = 0xBD400000 | (static_cast<uint32_t>((reinterpret_cast<uint64_t>(cell) & 0xFFF) >> 2) << 10) | (scratch << 5) | destination;
        return Write(move, words, 2);
    }

    uint32_t MoveFloatHigh(float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, sizeof bits);
        return bits >> 16;
    }

    bool IsMoveHigh(uint32_t word, float value)
    {
        return (word & 0xFFFFFFE0) == (0x52A00000 | (MoveFloatHigh(value) << 5));
    }

    uint32_t* BranchTarget(uint32_t* at)
    {
        int32_t offset = (*at >> 5) & 0x7FFFF;
        if (offset & (1 << 18))
            offset -= 1 << 19;
        return at + offset;
    }

    bool IsBranchIf(uint32_t word, uint32_t condition)
    {
        return (word & 0xFF00001F) == (0x54000000 | condition);
    }

    uint32_t* FindSequence(const Function& function, const uint32_t* words, const uint32_t* masks, size_t count)
    {
        uint32_t* found = nullptr;
        for (auto* p = function.begin; p + count <= function.end; ++p)
        {
            size_t i = 0;
            while (i < count && (p[i] & masks[i]) == words[i])
                ++i;
            if (i == count)
            {
                if (found)
                    return nullptr;
                found = p;
            }
        }
        return found;
    }

    using Callback = void (*)(HookContext&);
    constexpr size_t maxHooks = 16;
    constexpr size_t patchWords = 4;
    constexpr size_t trampolineWords = 8;
    Callback callbacks[maxHooks]{};
    uint32_t* trampolines[maxHooks]{};
    void (*const thunks[maxHooks])() = { AarThunk0, AarThunk1, AarThunk2, AarThunk3, AarThunk4, AarThunk5, AarThunk6, AarThunk7,
        AarThunk8, AarThunk9, AarThunk10, AarThunk11, AarThunk12, AarThunk13, AarThunk14, AarThunk15 };
    size_t hookCount = 0;

    bool IsPcRelative(uint32_t word)
    {
        return (word & 0x1F000000) == 0x10000000 || (word & 0x7C000000) == 0x14000000 || (word & 0xFF000010) == 0x54000000
            || (word & 0x7E000000) == 0x34000000 || (word & 0x7E000000) == 0x36000000 || (word & 0x3B000000) == 0x18000000;
    }

    bool Hook(uint32_t* site, Callback callback, size_t emulated = patchWords)
    {
        if (hookCount == maxHooks)
            return false;
        for (size_t i = emulated; i < patchWords; ++i)
            if (IsPcRelative(site[i]))
                return false;
        uint32_t* trampoline = AarPool + hookCount * trampolineWords;
        uint32_t code[trampolineWords]{};
        size_t length = 0;
        for (size_t i = emulated; i < patchWords; ++i)
            code[length++] = site[i];
        code[length++] = literalBranch[0];
        code[length++] = literalBranch[1];
        const auto back = reinterpret_cast<uint64_t>(site + patchWords);
        std::memcpy(&code[length], &back, sizeof back);
        if (!Write(trampoline, code, length + 2))
            return false;

        uint32_t words[patchWords] = { literalBranch[0], literalBranch[1] };
        const auto thunk = reinterpret_cast<uint64_t>(thunks[hookCount]);
        std::memcpy(&words[2], &thunk, sizeof thunk);
        callbacks[hookCount] = callback;
        trampolines[hookCount] = trampoline;
        if (!Write(site, words, patchWords))
        {
            callbacks[hookCount] = nullptr;
            return false;
        }
        ++hookCount;
        return true;
    }

    float& Single(HookContext& context, int index)
    {
        return *reinterpret_cast<float*>(&context.q[index].low);
    }
}

namespace Canvas
{
    constexpr int designWidth = 256;
    constexpr int designHeight = 144;

    struct Layout
    {
        int scale;
        int viewWidth;
        int viewHeight;
        int targetWidth;
        int targetHeight;
    };

    struct Cells
    {
        int roomWidth = designWidth;
        int roomHeight = designHeight;
        float viewWidth = designWidth;
        float viewHeight = designHeight;
    };

    Cells cells;
    int* viewWidth = nullptr;
    int* viewHeight = nullptr;
    int* bufferWidth = nullptr;
    int* bufferHeight = nullptr;
    int* pixelScaleLimit = nullptr;
    uint8_t** window = nullptr;
    uint32_t createFields = 0;
    uint32_t checkFields = 0;
    uint32_t* createResume = nullptr;
    uint64_t createPage = 0;
    uint32_t createPageRegister = 0;
    uint32_t* checkRebuild = nullptr;
    uint32_t* checkKeep = nullptr;

    Layout Compute(int width, int height)
    {
        width = std::max(width, 1);
        height = std::max(height, 1);
        const double aspect = static_cast<double>(width) / height;
        const double designAspect = static_cast<double>(designWidth) / designHeight;
        const double baseW = aspect >= designAspect ? designHeight * aspect : designWidth;
        const double baseH = aspect >= designAspect ? designHeight : designWidth / aspect;
        const int viewW = std::max(designWidth, static_cast<int>(std::lround(baseW * Config::fov)));
        const int viewH = std::max(designHeight, static_cast<int>(std::lround(baseH * Config::fov)));
        int scale = std::max(1, std::min(width / viewW, height / viewH));
        if (*pixelScaleLimit > 0 && *pixelScaleLimit < scale)
            scale = *pixelScaleLimit;
        return { scale, viewW, viewH, viewW * scale, viewH * scale };
    }

    Layout WindowLayout(uint32_t fields)
    {
        const auto* size = reinterpret_cast<const int*>(*window + fields);
        return Compute(size[0], size[1]);
    }

    void OnCreate(HookContext& context)
    {
        const Layout layout = WindowLayout(createFields);
        *viewWidth = layout.viewWidth;
        *viewHeight = layout.viewHeight;
        cells.viewWidth = static_cast<float>(layout.viewWidth);
        cells.viewHeight = static_cast<float>(layout.viewHeight);
        context.x[19] = static_cast<uint32_t>(layout.targetWidth);
        context.x[20] = static_cast<uint32_t>(layout.targetHeight);
        context.x[createPageRegister] = createPage;
        context.resume = reinterpret_cast<uint64_t>(createResume);

        static int loggedWidth = 0, loggedHeight = 0;
        if (layout.targetWidth != loggedWidth || layout.targetHeight != loggedHeight)
        {
            loggedWidth = layout.targetWidth;
            loggedHeight = layout.targetHeight;
            Log("info", "Canvas %dx%d at %dx scale.", layout.viewWidth, layout.viewHeight, layout.scale);
        }
    }

    void OnCheck(HookContext& context)
    {
        LiveConfig::Poll();
        const Layout layout = WindowLayout(checkFields);
        const bool same = *bufferWidth == layout.targetWidth && *bufferHeight == layout.targetHeight;
        context.resume = reinterpret_cast<uint64_t>(same ? checkKeep : checkRebuild);
    }

    uint32_t WindowFieldsBefore(uint32_t* site, const Arm::Function& function)
    {
        for (auto* p = site - 1; p >= function.begin && p > site - 24; --p)
            if ((*p & 0xFFC07FFF) == 0x29402508)
                return ((*p >> 15) & 0x7F) * 4;
        return 0;
    }

    bool Install()
    {
        viewWidth = Image::Find<int>("__ZN10ycRenderer13s_screenWidthE");
        viewHeight = Image::Find<int>("__ZN10ycRenderer14s_screenHeightE");
        bufferWidth = Image::Find<int>("__ZN12_GLOBAL__N_113s_bufferWidthE");
        bufferHeight = Image::Find<int>("__ZN12_GLOBAL__N_114s_bufferHeightE");
        pixelScaleLimit = Image::Find<int>("__ZN12_GLOBAL__N_116s_bufferIntScaleE");
        window = Image::Find<uint8_t*>("__ZN10ycRenderer12s_mainWindowE");
        const auto create = Arm::Named("__ZN4Game9PreUpdateEf");
        const auto check = Arm::Named("__ZN4Game6RenderEv");
        if (!viewWidth || !viewHeight || !bufferWidth || !bufferHeight || !pixelScaleLimit || !window || !create || !check)
            return false;

        constexpr uint32_t sizeWords[4] = { 0x53185D13, 0x0B080D08, 0x531C6D14, 0x90000000 };
        constexpr uint32_t sizeMasks[4] = { 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0x9F000000 };
        uint32_t* createSite = Arm::FindSequence(create, sizeWords, sizeMasks, 4);
        uint32_t* checkSite = nullptr;
        if (uint32_t* load = Arm::FindLoadOf(check, bufferWidth); load && load[2] == 0x6B08213F && Arm::IsBranchIf(load[3], 1))
            checkSite = load;
        if (!createSite || !checkSite)
        {
            Log("error", "Canvas: game code not found (create %d, check %d).", createSite != nullptr, checkSite != nullptr);
            return false;
        }
        for (auto* p = checkSite + 4; p < checkSite + 12 && !checkKeep; ++p)
            if (Arm::IsBranchIf(*p, 0))
                checkKeep = Arm::BranchTarget(p);
        checkRebuild = Arm::BranchTarget(checkSite + 3);
        createFields = WindowFieldsBefore(createSite, create);
        checkFields = WindowFieldsBefore(checkSite, check);
        if (!checkKeep || !createFields || !checkFields)
        {
            Log("error", "Canvas: unexpected code layout.");
            return false;
        }
        createPageRegister = Arm::Rd(createSite[3]);
        createPage = Arm::AdrpTarget(createSite + 3);
        createResume = createSite + 4;

        for (auto* p = createSite; p + 1 < create.end; ++p)
            if (Arm::IsMoveHigh(p[0], 256.0f) && Arm::LoadConstantFrom(p, &cells.viewWidth))
            {
                Log("info", "Canvas: pixel rounding follows the canvas width.");
                break;
            }

        if (!Arm::Hook(createSite, OnCreate) || !Arm::Hook(checkSite, OnCheck))
        {
            Log("error", "Canvas: hook failed.");
            return false;
        }
        Log("info", "Canvas: on (window object +%X/+%X).", createFields, checkFields);
        return true;
    }
}

namespace LogicView
{
    uint64_t widthField = 0;
    uint64_t heightField = 0;
    uint64_t savedOffset = 0;
    uint32_t* site = nullptr;

    void OnStore(HookContext& context)
    {
        auto* camera = reinterpret_cast<uint8_t*>(context.x[19]);
        *reinterpret_cast<float*>(camera + widthField) = Arm::Single(context, 8) * Canvas::designWidth / *Canvas::viewWidth;
        *reinterpret_cast<float*>(camera + heightField) = Arm::Single(context, 9) * Canvas::designHeight / *Canvas::viewHeight;
        context.x[8] = *reinterpret_cast<uint64_t*>(context.sp + savedOffset);
        *reinterpret_cast<uint64_t*>(context.x[20]) = context.x[8];
        context.resume = reinterpret_cast<uint64_t>(site + 4);
    }

    bool Install()
    {
        const auto function = Arm::Named("__ZN10GameCamera12UpdateMatrixEf");
        if (!function)
            return false;
        constexpr uint32_t words[4] = { 0xBD000268, 0xBD000269, 0xF94003E8, 0xF9000288 };
        constexpr uint32_t masks[4] = { 0xFFC003FF, 0xFFC003FF, 0xFFC003FF, 0xFFFFFFFF };
        site = Arm::FindSequence(function, words, masks, 4);
        if (!site)
        {
            Log("warn", "Logic view: code not found, game logic uses the full view.");
            return false;
        }
        widthField = Arm::UnsignedOffset(site[0], 2);
        heightField = Arm::UnsignedOffset(site[1], 2);
        savedOffset = Arm::UnsignedOffset(site[2], 3);
        if (!Arm::Hook(site, OnStore))
        {
            Log("warn", "Logic view: hook failed, game logic uses the full view.");
            return false;
        }
        Log("info", "Logic view: game logic sees the 16:9 camera (fields +%llX/+%llX).", widthField, heightField);
        return true;
    }
}

namespace DrawArea
{
    bool Install()
    {
        const auto function = Arm::Named("__ZN14FlybyCinematicC2EP8ycEntity");
        const auto* scale = Image::Find<float>("__ZN10ycRenderer9s_scale2DE");
        if (!function || !scale)
            return false;
        uint32_t* site = nullptr;
        for (auto* p = function.begin + 2; p + 1 < function.end; ++p)
            if (Arm::IsMoveHigh(*p, static_cast<float>(Canvas::designHeight)) && Arm::LoadTarget(p - 2) == scale)
                site = site ? reinterpret_cast<uint32_t*>(1) : p;
        if (!site || site == reinterpret_cast<uint32_t*>(1) || !Arm::LoadConstantFrom(site, &Canvas::cells.viewHeight))
        {
            Log("warn", "Draw area: code not found, the world may be drawn only in a 16:9 band.");
            return false;
        }
        Log("info", "Draw area: full screen height.");
        return true;
    }
}

namespace RoomClamp
{
    bool Install()
    {
        const auto function = Arm::Named("__ZN10GameCamera11ApplyBoundsER6ycVec3Rf");
        if (!function)
            return false;
        uint32_t* width = Arm::FindLoadOf(function, Canvas::viewWidth);
        uint32_t* height = Arm::FindLoadOf(function, Canvas::viewHeight);
        if (!width || !height)
        {
            Log("warn", "Room clamp: code not found, small rooms may show black outside the room.");
            return false;
        }
        const uint32_t original[2] = { width[0], width[1] };
        if (!Arm::RetargetLoad(width, &Canvas::cells.roomWidth))
        {
            Log("warn", "Room clamp: unexpected code, small rooms may show black outside the room.");
            return false;
        }
        if (!Arm::RetargetLoad(height, &Canvas::cells.roomHeight))
        {
            Arm::Write(width, original, 2);
            Log("warn", "Room clamp: unexpected code, small rooms may show black outside the room.");
            return false;
        }
        Log("info", "Room clamp: rooms are framed as in 16:9.");
        return true;
    }
}

namespace RoomEdge
{
    constexpr uint32_t nop = 0xD503201F;

    uint32_t* SmallRoomBranch(const Arm::Function& function, uint32_t bit)
    {
        constexpr uint32_t flagLoad = 0x39400008;
        for (auto* p = function.begin; p + 1 < function.end; ++p)
            if ((p[0] & 0xFFC0001F) == flagLoad && (p[1] & 0xFFF8001F) == (0x37000008 | (bit << 19)))
                return p + 1;
        return nullptr;
    }

    uint32_t* TestTarget(uint32_t* at)
    {
        int32_t offset = (*at >> 5) & 0x3FFF;
        if (offset & (1 << 13))
            offset -= 1 << 14;
        return at + offset;
    }

    bool CentreAxis(uint32_t* branch, uint32_t centreRegister, uint32_t fsub, uint32_t fadd)
    {
        uint32_t* small = TestTarget(branch);
        if ((small[0] & 0xFFC00000) != 0xBD400000 || Arm::Rn(small[0]) != 31 || small[1] != fsub || small[2] != fadd)
            return false;
        const uint32_t jump = 0x14000000 | (static_cast<uint32_t>(small - branch) & 0x3FFFFFF);
        const uint32_t centre[3] = { (small[0] & ~31u) | centreRegister, nop, nop };
        return Arm::Write(small, centre, 3) && Arm::Write(branch, &jump, 1);
    }

    bool Install()
    {
        const auto function = Arm::Named("__ZN10GameCamera11ApplyBoundsER6ycVec3Rf");
        uint32_t* x = function ? SmallRoomBranch(function, 0) : nullptr;
        uint32_t* y = function ? SmallRoomBranch(function, 1) : nullptr;
        if (!x || !y || !CentreAxis(x, 5, 0x1E2138C1, 0x1E2128A5) || !CentreAxis(y, 0, 0x1E203840, 0x1E202820))
        {
            Log("warn", "Room edge: camera clamp not found, the camera may jump in rooms smaller than the screen.");
            return false;
        }
        Log("info", "Room edge: rooms smaller than the screen are centred.");
        return true;
    }

    bool InstallMargin()
    {
        const auto function = Arm::Named("__ZN5WorldC2EP13GamestateDescb");
        constexpr uint32_t words[2] = { 0x72B7F980, 0xB9016800 };
        constexpr uint32_t masks[2] = { 0xFFFFFFE0, 0xFFFFFC00 };
        uint32_t* site = function ? Arm::FindSequence(function, words, masks, 2) : nullptr;
        const uint32_t zeroStore = site && Arm::Rd(site[0]) == Arm::Rd(site[1]) ? (site[1] | 31) : 0;
        if (!zeroStore || !Arm::Write(site + 1, &zeroStore, 1))
        {
            Log("warn", "Room edge: camera margin not found, the room bottom may show a black band.");
            return false;
        }
        Log("info", "Room edge: the camera stops at the room bottom.");
        return true;
    }
}

namespace Hud
{
    constexpr float designMenuSlide = -128.0f;

    struct alignas(8) Cells
    {
        float equipmentX = -static_cast<float>(Canvas::designWidth);
        float negativeHeight = -static_cast<float>(Canvas::designHeight);
        float rightX = 0.5f;
        float rightNegativeHeight = -static_cast<float>(Canvas::designHeight);
        float height = Canvas::designHeight;
        float menuSlide = designMenuSlide;
    };

    enum class Anchoring { Design, ScreenBottom, ScreenTop };

    Cells cells;
    Arm::Function player;
    Arm::Function pauseMenu;
    const float* scale = nullptr;

    void UseHeight(Anchoring anchoring)
    {
        const int extra = *Canvas::viewHeight - Canvas::designHeight;
        const int height = anchoring == Anchoring::ScreenBottom ? Canvas::designHeight + extra
            : anchoring == Anchoring::ScreenTop ? Canvas::designHeight - extra : Canvas::designHeight;
        cells.height = static_cast<float>(height);
        cells.negativeHeight = -static_cast<float>(height);
        cells.rightNegativeHeight = cells.negativeHeight;
    }

    bool Inside(const Arm::Function& function, uint64_t address)
    {
        return function && address >= reinterpret_cast<uint64_t>(function.begin) && address < reinterpret_cast<uint64_t>(function.end);
    }

    void OnPlayerHudEntry(HookContext&)
    {
        UseHeight(Anchoring::ScreenBottom);
        cells.menuSlide = designMenuSlide - static_cast<float>(*Canvas::viewHeight - Canvas::designHeight);
    }

    void OnBottomEntry(HookContext&)
    {
        UseHeight(Anchoring::ScreenBottom);
    }

    void OnCounterEntry(HookContext& context)
    {
        const uint64_t caller = context.x[30];
        UseHeight(Inside(player, caller) ? Anchoring::ScreenBottom : Inside(pauseMenu, caller) ? Anchoring::ScreenTop : Anchoring::Design);
    }

    void OnSlideStart(HookContext& context)
    {
        context.q[1] = {};
        Arm::Single(context, 1) = cells.menuSlide;
        context.q[0] = {};
        Arm::Single(context, 0) = *scale * cells.menuSlide * Arm::Single(context, 8);
    }

    void OnSlideEnd(HookContext& context)
    {
        context.q[0] = {};
        Arm::Single(context, 0) = *scale * cells.menuSlide;
        const float offset = Arm::Single(context, 9) - Arm::Single(context, 0);
        context.q[1] = {};
        Arm::Single(context, 1) = offset;
    }

    uint32_t* FindPair(const Arm::Function& function, float x, float y)
    {
        const float wanted[2] = { x, y };
        for (auto* p = function.begin; function && p + 1 < function.end; ++p)
            if (const auto* target = static_cast<const float*>(Arm::LoadTarget(p)); target && Arm::LoadScale(p[1]) == 3
                && std::memcmp(target, wanted, sizeof wanted) == 0)
                return p;
        return nullptr;
    }

    bool LoadsScaleBefore(const uint32_t* at)
    {
        const uint32_t offset = static_cast<uint32_t>(reinterpret_cast<uint64_t>(scale) & 0xFFF);
        for (const uint32_t* p = at - 1; p > at - 12; --p)
            if ((*p & 0xFFC00000) == 0xBD400000 && Arm::UnsignedOffset(*p, 2) == offset)
                return true;
        return false;
    }

    int RedirectHeights(const Arm::Function& function, bool needScale)
    {
        int moved = 0;
        for (auto* p = function.begin; p + 1 < function.end; ++p)
        {
            const bool positive = Arm::IsMoveHigh(*p, static_cast<float>(Canvas::designHeight));
            if (!positive && !Arm::IsMoveHigh(*p, -static_cast<float>(Canvas::designHeight)))
                continue;
            if (needScale && !LoadsScaleBefore(p))
                continue;
            if (Arm::LoadConstantFrom(p, positive ? &cells.height : &cells.negativeHeight))
                ++moved;
        }
        return moved;
    }

    struct Element
    {
        const char* name;
        const char* symbol;
        bool needScale;
        Arm::Callback entry;
    };

    bool InstallSlide()
    {
        const auto function = Arm::Named("__ZN9PauseMenu20UpdateSlideTransformEf");
        if (!function)
            return false;
        constexpr uint32_t slide = 0x0F066461;
        uint32_t* sites[2]{};
        int found = 0;
        for (auto* p = function.begin + 1; p + 3 < function.end && found < 2; ++p)
            if (p[0] == slide && (p[-1] & 0xFFC0001F) == 0xBD400000 && Arm::UnsignedOffset(p[-1], 2) == (reinterpret_cast<uint64_t>(scale) & 0xFFF)
                && p[1] == 0x1E210800)
                sites[found++] = p - 1;
        if (found != 2 || sites[0][3] != 0x1E280800 || sites[1][3] != 0x1E203921)
            return false;
        return Arm::Hook(sites[0], OnSlideStart) && Arm::Hook(sites[1], OnSlideEnd);
    }

    bool Install()
    {
        scale = Image::Find<float>("__ZN10ycRenderer9s_scale2DE");
        player = Arm::Named("__ZN6PlayerC2EP8ycEntityP17GameComponentDescP11PlayerSetup");
        pauseMenu = Arm::Named("__ZN10StatusMenu5SetupEv");
        if (!scale || !player)
        {
            Log("warn", "HUD edge: player HUD code not found, HUD stays in the 16:9 area.");
            return false;
        }
        if (!pauseMenu)
            Log("warn", "HUD edge: pause menu not found, its counters keep the 16:9 layout.");

        const Element elements[] = {
            { "health bar and weapons", "__ZN9PlayerHUD6UpdateEP20ycUpdateQueueContext", true, OnPlayerHudEntry },
            { "health bar frame", "__ZN6PlayerC2EP8ycEntityP17GameComponentDescP11PlayerSetup", false, OnBottomEntry },
            { "money", "__ZN14PlayerHUDMoneyC1EP8ycEntityP12ycRenderPassi", false, OnCounterEntry },
            { "experience", "__ZN16PlayerHUDLevelUpC1EP8ycEntity", false, OnCounterEntry },
            { "experience position", "__ZN16PlayerHUDLevelUp14OffsetPositionE6ycVec3", false, OnCounterEntry },
        };
        int moved = 0;
        for (const Element& element : elements)
        {
            const auto function = Arm::Named(element.symbol);
            if (!function || !Arm::Hook(function.begin, element.entry, 0))
            {
                Log("warn", "HUD edge: %s not found, stays in the 16:9 area.", element.name);
                continue;
            }
            if (RedirectHeights(function, element.needScale) > 0)
                ++moved;
            else
                Log("warn", "HUD edge: %s layout not recognised, stays in the 16:9 area.", element.name);
        }

        uint32_t* right = FindPair(player, 0.5f, -static_cast<float>(Canvas::designHeight));
        if (!right || !Arm::RetargetLoad(right, &cells.rightX))
            Log("warn", "HUD edge: right HUD frame not found, stays in the 16:9 area.");

        const auto equipment = Arm::Named("__ZN9PlayerHUD18UpdateEquipmentPosEv");
        uint32_t* pair = FindPair(equipment, -static_cast<float>(Canvas::designWidth), -static_cast<float>(Canvas::designHeight));
        if (pair && Arm::Hook(equipment.begin, OnBottomEntry, 0) && Arm::RetargetLoad(pair, &cells.equipmentX))
            ++moved;
        else
            Log("warn", "HUD edge: equipment not found, stays in the 16:9 area.");

        if (moved > 0 && !InstallSlide())
            Log("warn", "HUD edge: pause menu slide not found, the pause menu may slide in from inside the screen.");
        Log("info", "HUD edge: %d/6 elements follow the screen edge (menus keep 16:9).", moved);
        return moved > 0;
    }
}

namespace HudBar
{
    constexpr float offscreenY = -10000.0f;

    void OnPlace(HookContext& context)
    {
        auto* position = reinterpret_cast<float*>(context.x[9]);
        const uint64_t placed = context.x[10];
        std::memcpy(position, &placed, sizeof(float));
        position[1] = offscreenY;
    }

    bool Install()
    {
        const auto function = Arm::Named("__ZN6PlayerC2EP8ycEntityP17GameComponentDescP11PlayerSetup");
        constexpr uint32_t words[4] = { 0x91067009, 0xF940000A, 0xB901A408, 0xF900012A };
        constexpr uint32_t masks[4] = { 0xFFFFFC1F, 0xFFC0001F, 0xFFFFFC1F, 0xFFFFFFFF };
        uint32_t* site = function ? Arm::FindSequence(function, words, masks, 4) : nullptr;
        if (!site || !Arm::Hook(site + 3, OnPlace, 1))
        {
            Log("warn", "HUD bar: code not found, bar stays visible.");
            return false;
        }
        Log("info", "HUD bar: hidden.");
        return true;
    }
}

std::string ModuleFolder()
{
    Dl_info info{};
    if (!dladdr(reinterpret_cast<const void*>(&ModuleFolder), &info) || !info.dli_fname)
        return ".";
    const std::string path = info.dli_fname;
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? "." : path.substr(0, slash);
}

__attribute__((constructor)) void Initialize()
{
    const std::string folder = ModuleFolder();
    logFile = std::fopen((folder + "/MinaTheHollower_ARFix.log").c_str(), "w");
    Log("info", "Mina the Hollower Any Aspect Ratio fix 1.1.0 (macOS) loaded.");
    LiveConfig::path = folder + "/MinaTheHollower_ARFix.ini";
    if (!Config::Read(LiveConfig::path, false))
        Log("info", "No INI found: using defaults.");
    LiveConfig::Changed();
    if (Config::ClampFov(Config::fov) != Config::fov)
    {
        Log("error", "Invalid [View] FOV %g (allowed 1.0 to 4.0), using 1.0.", Config::fov);
        Config::fov = 1.0f;
    }
    Log("info", "Enabled=%d, FOV=%g, ShowOutsideRoom=%d, HUD ScreenEdge=%d, HideBar=%d", Config::enabled, Config::fov,
        Config::showOutsideRoom, Config::hudAtScreenEdge, Config::hideHudBar);
    if (!Config::enabled)
        return;
    if (!Image::Load())
    {
        Log("error", "Game image not found.");
        return;
    }
    if (!Canvas::Install())
        return;
    LogicView::Install();
    DrawArea::Install();
    if (Config::showOutsideRoom)
        RoomClamp::Install();
    else
    {
        RoomEdge::Install();
        RoomEdge::InstallMargin();
    }
    if (Config::hudAtScreenEdge)
        Hud::Install();
    if (Config::hideHudBar)
        HudBar::Install();
}

}

extern "C" void AarDispatch(HookContext* context, uint64_t index)
{
    if (index >= Arm::maxHooks || !Arm::callbacks[index])
        return;
    context->resume = reinterpret_cast<uint64_t>(Arm::trampolines[index]);
    Arm::callbacks[index](*context);
}
