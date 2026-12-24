#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/mach.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <set>
#include <string>
#include <utility>
#include <vector>

extern "C" kern_return_t mach_vm_protect(vm_map_t task, mach_vm_address_t address, mach_vm_size_t size, boolean_t setMaximum, vm_prot_t protection);

struct HookContext
{
    struct { uint64_t low, high; } xmm[16];
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rdi, rsi, rbp, rbx, rdx, rcx, rax;
    uint64_t flags;
    uint64_t slot;

    uint64_t Rsp() const { return reinterpret_cast<uint64_t>(&slot) + 8 + 128; }
};

extern "C" __attribute__((visibility("hidden"))) void AarDispatch(HookContext* context);
extern "C" void AarCommonStub();

asm(R"(
.intel_syntax noprefix
.text
.globl _AarCommonStub
.private_extern _AarCommonStub
_AarCommonStub:
    pushfq
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    sub rsp, 256
    movdqu [rsp + 0], xmm0
    movdqu [rsp + 16], xmm1
    movdqu [rsp + 32], xmm2
    movdqu [rsp + 48], xmm3
    movdqu [rsp + 64], xmm4
    movdqu [rsp + 80], xmm5
    movdqu [rsp + 96], xmm6
    movdqu [rsp + 112], xmm7
    movdqu [rsp + 128], xmm8
    movdqu [rsp + 144], xmm9
    movdqu [rsp + 160], xmm10
    movdqu [rsp + 176], xmm11
    movdqu [rsp + 192], xmm12
    movdqu [rsp + 208], xmm13
    movdqu [rsp + 224], xmm14
    movdqu [rsp + 240], xmm15
    mov rdi, rsp
    mov rbx, rsp
    and rsp, -16
    call _AarDispatch
    mov rsp, rbx
    movdqu xmm0, [rsp + 0]
    movdqu xmm1, [rsp + 16]
    movdqu xmm2, [rsp + 32]
    movdqu xmm3, [rsp + 48]
    movdqu xmm4, [rsp + 64]
    movdqu xmm5, [rsp + 80]
    movdqu xmm6, [rsp + 96]
    movdqu xmm7, [rsp + 112]
    movdqu xmm8, [rsp + 128]
    movdqu xmm9, [rsp + 144]
    movdqu xmm10, [rsp + 160]
    movdqu xmm11, [rsp + 176]
    movdqu xmm12, [rsp + 192]
    movdqu xmm13, [rsp + 208]
    movdqu xmm14, [rsp + 224]
    movdqu xmm15, [rsp + 240]
    add rsp, 256
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    popfq
    ret 128
.globl _AarReturn
.private_extern _AarReturn
_AarReturn:
    ret
.globl _AarScriptReturn
.private_extern _AarScriptReturn
_AarScriptReturn:
    sub rsp, 48
    mov [rsp], rax
    mov [rsp + 8], rdx
    movsd [rsp + 16], xmm0
    movsd [rsp + 24], xmm1
    call _AarEndScript
    mov [rsp + 40], rax
    mov rax, [rsp]
    mov rdx, [rsp + 8]
    movsd xmm0, [rsp + 16]
    movsd xmm1, [rsp + 24]
    add rsp, 40
    ret
.att_syntax prefix
)");

extern "C" void AarReturn();
extern "C" void AarScriptReturn();
extern "C" __attribute__((visibility("hidden"))) uint64_t AarEndScript();

namespace
{

constexpr double StockAspect = 16.0 / 9.0;

FILE* logFile = nullptr;

void Log(const char* format, ...)
{
    if (!logFile)
        return;
    const time_t now = time(nullptr);
    char stamp[16];
    strftime(stamp, sizeof stamp, "%H:%M:%S", localtime(&now));
    std::fprintf(logFile, "[%s] ", stamp);
    va_list args;
    va_start(args, format);
    std::vfprintf(logFile, format, args);
    va_end(args);
    std::fputc('\n', logFile);
    std::fflush(logFile);
}

struct Settings
{
    bool enabled = true;
    double fov = 1.0;
    int hudLayout = 2;
} settings;

std::string iniPath;

std::string Trim(const std::string& text)
{
    const size_t start = text.find_first_not_of(" \t\r\n");
    const size_t end = text.find_last_not_of(" \t\r\n");
    return start == std::string::npos ? "" : text.substr(start, end - start + 1);
}

void ReadConfig(bool liveOnly)
{
    FILE* file = std::fopen(iniPath.c_str(), "r");
    if (!file)
    {
        if (!liveOnly)
            Log("INI not found, using defaults");
        return;
    }
    Settings read = settings;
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
            read.fov = std::strtod(value.c_str(), nullptr);
        else if (section == "HUD" && key == "Layout")
            read.hudLayout = std::atoi(value.c_str());
        else if (section == "AspectRatio" && key == "Enabled")
            read.enabled = value == "true" || value == "1";
    }
    std::fclose(file);
    read.fov = std::isfinite(read.fov) ? std::clamp(read.fov, 1.0, 3.0) : 1.0;
    read.hudLayout = std::clamp(read.hudLayout, 0, 2);
    if (read.fov != settings.fov) Log("FOV %g", read.fov);
    if (read.hudLayout != settings.hudLayout) Log("HUD layout %d", read.hudLayout);
    settings.fov = read.fov;
    settings.hudLayout = read.hudLayout;
    if (liveOnly)
        return;
    settings.enabled = read.enabled;
    Log("Enabled %d, FOV %g, HUD layout %d", settings.enabled, settings.fov, settings.hudLayout);
}

namespace LiveConfig
{
    double nextCheck = 0;
    timespec lastWrite{};

    bool Changed()
    {
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        const double seconds = now.tv_sec + now.tv_nsec / 1e9;
        if (seconds < nextCheck)
            return false;
        nextCheck = seconds + 1.0;
        struct stat info{};
        if (stat(iniPath.c_str(), &info) != 0)
            return false;
        if (info.st_mtimespec.tv_sec == lastWrite.tv_sec && info.st_mtimespec.tv_nsec == lastWrite.tv_nsec)
            return false;
        const bool first = lastWrite.tv_sec == 0 && lastWrite.tv_nsec == 0;
        lastWrite = info.st_mtimespec;
        if (first)
            return false;
        ReadConfig(true);
        return true;
    }
}

namespace Image
{
    uint8_t* textBegin = nullptr;
    uint8_t* textEnd = nullptr;
    uintptr_t imageBegin = UINTPTR_MAX;
    uintptr_t imageEnd = 0;

    bool Load()
    {
        for (uint32_t i = 0; i < _dyld_image_count(); ++i)
        {
            const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(i));
            if (!header || header->magic != MH_MAGIC_64 || header->filetype != MH_EXECUTE)
                continue;
            const intptr_t slide = _dyld_get_image_vmaddr_slide(i);
            const auto* command = reinterpret_cast<const load_command*>(header + 1);
            for (uint32_t c = 0; c < header->ncmds; ++c)
            {
                if (command->cmd == LC_SEGMENT_64)
                {
                    const auto* segment = reinterpret_cast<const segment_command_64*>(command);
                    if (segment->vmsize && std::strcmp(segment->segname, SEG_PAGEZERO) != 0)
                    {
                        imageBegin = std::min<uintptr_t>(imageBegin, segment->vmaddr + slide);
                        imageEnd = std::max<uintptr_t>(imageEnd, segment->vmaddr + slide + segment->vmsize);
                    }
                    const auto* section = reinterpret_cast<const section_64*>(segment + 1);
                    for (uint32_t k = 0; k < segment->nsects; ++k)
                        if (std::strcmp(section[k].segname, SEG_TEXT) == 0 && std::strcmp(section[k].sectname, SECT_TEXT) == 0)
                        {
                            textBegin = reinterpret_cast<uint8_t*>(section[k].addr + slide);
                            textEnd = textBegin + section[k].size;
                        }
                }
                command = reinterpret_cast<const load_command*>(reinterpret_cast<const uint8_t*>(command) + command->cmdsize);
            }
            return textBegin != nullptr;
        }
        return false;
    }

    bool Contains(const void* address, size_t size = 1)
    {
        const auto at = reinterpret_cast<uintptr_t>(address);
        return at >= imageBegin && at + size <= imageEnd;
    }
}

namespace Code
{
    constexpr size_t nearSize = 0x10000;
    uint8_t* nearBlock = nullptr;
    size_t nearUsed = 0;

    bool Write(void* target, const void* bytes, size_t length)
    {
        const long page = sysconf(_SC_PAGESIZE);
        const uintptr_t start = reinterpret_cast<uintptr_t>(target) & ~static_cast<uintptr_t>(page - 1);
        const size_t span = reinterpret_cast<uintptr_t>(target) + length - start;
        if (mach_vm_protect(mach_task_self(), start, span, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS)
            return false;
        std::memcpy(target, bytes, length);
        const bool restored = mach_vm_protect(mach_task_self(), start, span, FALSE, VM_PROT_READ | VM_PROT_EXECUTE) == KERN_SUCCESS;
        sys_icache_invalidate(target, length);
        return restored;
    }

    bool Reachable(const void* from, const void* to)
    {
        const int64_t distance = reinterpret_cast<int64_t>(to) - reinterpret_cast<int64_t>(from);
        return distance > INT32_MIN / 2 && distance < INT32_MAX / 2;
    }

    void* Near(size_t size)
    {
        if (!nearBlock)
        {
            for (uintptr_t hint = (Image::imageEnd + 0xFFFF) & ~uintptr_t(0xFFFF); hint < Image::imageEnd + 0x40000000 && !nearBlock; hint += 0x100000)
            {
                void* block = mmap(reinterpret_cast<void*>(hint), nearSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON, -1, 0);
                if (block == MAP_FAILED)
                    continue;
                if (Reachable(Image::textBegin, block) && Reachable(Image::textEnd, block))
                    nearBlock = static_cast<uint8_t*>(block);
                else
                    munmap(block, nearSize);
            }
            if (!nearBlock)
                return nullptr;
        }
        const size_t aligned = (nearUsed + 15) & ~size_t(15);
        if (aligned + size > nearSize)
            return nullptr;
        nearUsed = aligned + size;
        return nearBlock + aligned;
    }

    struct Pattern
    {
        uint8_t bytes[64];
        bool known[64];
        size_t length = 0;

        explicit Pattern(const char* text)
        {
            while (*text && length < sizeof bytes)
            {
                while (*text == ' ')
                    ++text;
                if (!*text)
                    break;
                known[length] = text[0] != '?';
                bytes[length] = known[length] ? static_cast<uint8_t>(std::strtoul(std::string(text, 2).c_str(), nullptr, 16)) : 0;
                ++length;
                text += 2;
            }
        }

        bool At(const uint8_t* p) const
        {
            for (size_t i = 0; i < length; ++i)
                if (known[i] && p[i] != bytes[i])
                    return false;
            return true;
        }
    };

    std::vector<uint8_t*> Scan(uint8_t* begin, uint8_t* end, const char* text)
    {
        const Pattern pattern(text);
        std::vector<uint8_t*> hits;
        const uint8_t first = pattern.known[0] ? pattern.bytes[0] : 0;
        for (uint8_t* p = begin; p + pattern.length <= end; ++p)
        {
            if (pattern.known[0])
            {
                p = static_cast<uint8_t*>(std::memchr(p, first, (end - pattern.length) - p + 1));
                if (!p)
                    break;
            }
            if (pattern.At(p))
                hits.push_back(p);
        }
        return hits;
    }

    uint8_t* FindOnce(const char* name, uint8_t* begin, uint8_t* end, const char* text)
    {
        const auto hits = Scan(begin, end, text);
        if (hits.size() == 1)
            return hits[0];
        Log("%s: %u matches", name, static_cast<unsigned>(hits.size()));
        return nullptr;
    }

    uint8_t* FindOnce(const char* name, const char* text) { return FindOnce(name, Image::textBegin, Image::textEnd, text); }

    template<typename T> T Read(const uint8_t* at) { T value; std::memcpy(&value, at, sizeof(T)); return value; }

    uint8_t* RipTarget(const uint8_t* displacement, size_t bytesAfter = 0)
    {
        return const_cast<uint8_t*>(displacement) + 4 + bytesAfter + Read<int32_t>(displacement);
    }

    uint8_t* CallTarget(uint8_t* call) { return call + 5 + Read<int32_t>(call + 1); }

    size_t PrologueLength(const uint8_t* p)
    {
        if (p[0] >= 0x50 && p[0] <= 0x57)
            return 1;
        if (p[0] == 0x41 && p[1] >= 0x50 && p[1] <= 0x57)
            return 2;
        if ((p[0] & 0xF0) == 0x40 && (p[1] == 0x89 || p[1] == 0x8B) && p[2] >= 0xC0)
            return 3;
        if (p[0] == 0x48 && p[1] == 0x83 && p[2] == 0xEC)
            return 4;
        if (p[0] == 0x48 && p[1] == 0x81 && p[2] == 0xEC)
            return 7;
        if ((p[0] == 0x31 || p[0] == 0x89) && p[1] >= 0xC0)
            return 2;
        if (p[0] >= 0xB8 && p[0] <= 0xBF)
            return 5;
        return 0;
    }

    using Callback = void (*)(HookContext&);
    constexpr size_t maxHooks = 24;
    Callback callbacks[maxHooks]{};
    uint8_t* resumes[maxHooks]{};
    size_t hookCount = 0;

    struct Filter
    {
        enum Kind { None, RdiRange, RsiFunction } kind = None;
        uint64_t low = 0;
        uint64_t high = 0;
    };

    void Jump(uint8_t*& at, uint8_t condition, const uint8_t* target)
    {
        *at++ = 0x0F;
        *at++ = condition;
        const int32_t relative = static_cast<int32_t>(target - (at + 4));
        std::memcpy(at, &relative, 4);
        at += 4;
    }

    void Compare(uint8_t*& at, const uint8_t* compare, size_t length, uint64_t value)
    {
        *at++ = 0x49;
        *at++ = 0xBB;
        std::memcpy(at, &value, 8);
        at += 8;
        std::memcpy(at, compare, length);
        at += length;
    }

    uint8_t* Hook(uint8_t* site, size_t patchLength, Callback callback, size_t copiedLength, Filter filter = {})
    {
        if (!site || hookCount == maxHooks || patchLength < 5 || copiedLength > patchLength)
            return nullptr;
        auto* entry = static_cast<uint8_t*>(Near(96));
        auto* resume = static_cast<uint8_t*>(Near(copiedLength + 5));
        if (!entry || !resume)
            return nullptr;
        std::memcpy(resume, site + (patchLength - copiedLength), copiedLength);
        resume[copiedLength] = 0xE9;
        const int32_t back = static_cast<int32_t>((site + patchLength) - (resume + copiedLength + 5));
        std::memcpy(resume + copiedLength + 1, &back, sizeof back);

        uint8_t* at = entry;
        constexpr uint8_t compareRdi[] = { 0x4C, 0x39, 0xDF };
        constexpr uint8_t compareRsiFunction[] = { 0x4C, 0x39, 0x5E, 0x08 };
        if (filter.kind == Filter::RdiRange)
        {
            Compare(at, compareRdi, sizeof compareRdi, filter.low);
            Jump(at, 0x82, resume);
            Compare(at, compareRdi, sizeof compareRdi, filter.high);
            Jump(at, 0x83, resume);
        }
        else if (filter.kind == Filter::RsiFunction)
        {
            Compare(at, compareRsiFunction, sizeof compareRsiFunction, filter.low);
            Jump(at, 0x85, resume);
        }
        const uint8_t entryCode[] = { 0x48, 0x8D, 0x64, 0x24, 0x80, 0x68, 0, 0, 0, 0, 0xFF, 0x25, 0, 0, 0, 0 };
        std::memcpy(at, entryCode, sizeof entryCode);
        const uint32_t index = static_cast<uint32_t>(hookCount);
        std::memcpy(at + 6, &index, sizeof index);
        const auto stub = reinterpret_cast<uint64_t>(&AarCommonStub);
        std::memcpy(at + sizeof entryCode, &stub, sizeof stub);

        uint8_t patch[32];
        std::memset(patch, 0x90, sizeof patch);
        patch[0] = 0xE9;
        const int32_t to = static_cast<int32_t>(entry - (site + 5));
        std::memcpy(patch + 1, &to, sizeof to);
        callbacks[hookCount] = callback;
        resumes[hookCount] = resume;
        if (!Write(site, patch, patchLength))
        {
            callbacks[hookCount] = nullptr;
            return nullptr;
        }
        ++hookCount;
        return resume;
    }

    uint8_t* HookEntry(uint8_t* function, Callback callback, Filter filter = {})
    {
        size_t length = 0;
        while (function && length < 5)
        {
            const size_t next = PrologueLength(function + length);
            if (!next)
                return nullptr;
            length += next;
        }
        return Hook(function, length, callback, length, filter);
    }

    void Return(HookContext& context, uint64_t value)
    {
        context.rax = value;
        context.slot = reinterpret_cast<uint64_t>(&AarReturn);
    }

    float& Single(HookContext& context, int index)
    {
        return *reinterpret_cast<float*>(&context.xmm[index].low);
    }
}

namespace Game
{
    uint8_t** manager = nullptr;
    int32_t widthField = 0x40;
    int32_t heightField = 0x44;

    double Aspect()
    {
        auto* m = manager ? *manager : nullptr;
        if (m)
        {
            const int w = Code::Read<int>(m + widthField), h = Code::Read<int>(m + heightField);
            if (w > 0 && h > 0)
                return double(w) / h;
        }
        return StockAspect;
    }
}

namespace Surfaces
{
    constexpr int MaxSize = 8192;
    constexpr int BackdropWidth = 192;
    constexpr int BackdropHeight = 128;
    double fovLimit = 1.0;

    double Wide() { return std::max(1.0, Game::Aspect() / StockAspect) * fovLimit; }
    double Tall() { return std::max(1.0, StockAspect / Game::Aspect()) * fovLimit; }

    void Grow(int& w, int& h)
    {
        w = std::min(MaxSize, int(std::ceil(w * Wide())));
        h = std::min(MaxSize, int(std::ceil(h * Tall())));
    }

    void OnReserve(HookContext& context)
    {
        int w = static_cast<int>(context.rdx), h = static_cast<int>(context.rcx);
        if (w == h || w >= 2048)
            return;
        const int oldW = w, oldH = h;
        Grow(w, h);
        context.rdx = static_cast<uint32_t>(w);
        context.rcx = static_cast<uint32_t>(h);
        Log("Surface type %d %dx%d -> %dx%d", static_cast<int>(context.rsi), oldW, oldH, w, h);
    }

    double* backdropFill = nullptr;

    void OnCreate(HookContext& context)
    {
        int w = static_cast<int>(context.rdx), h = static_cast<int>(context.rcx);
        if (w != BackdropWidth || h != BackdropHeight)
            return;
        Grow(w, h);
        context.rdx = static_cast<uint32_t>(w);
        context.rcx = static_cast<uint32_t>(h);
        if (backdropFill)
            *backdropFill = w;
        Log("Backdrop surface %dx%d", w, h);
    }

    struct DoubleLoad
    {
        uint8_t* at;
        uint8_t opcode;
        double value;
        uint8_t* displacement;
    };

    std::vector<uint8_t*> Immediates(double value)
    {
        uint8_t bytes[8];
        std::memcpy(bytes, &value, 8);
        std::vector<uint8_t*> found;
        for (uint8_t* p = Image::textBegin; p + 10 < Image::textEnd; ++p)
            if ((p[0] == 0x48 || p[0] == 0x49) && p[1] >= 0xB8 && p[1] <= 0xBF && std::memcmp(p + 2, bytes, 8) == 0)
                found.push_back(p);
        return found;
    }

    std::vector<DoubleLoad> DoubleLoads(double first, double second)
    {
        std::vector<DoubleLoad> loads;
        for (uint8_t* p = Image::textBegin; p + 9 < Image::textEnd; ++p)
        {
            if (p[0] != 0xF2)
                continue;
            size_t i = 1;
            if ((p[i] & 0xF0) == 0x40)
                ++i;
            if (p[i] != 0x0F || (p[i + 1] != 0x10 && p[i + 1] != 0x59) || (p[i + 2] & 0xC7) != 0x05)
                continue;
            uint8_t* displacement = p + i + 3;
            const uint8_t* target = Code::RipTarget(displacement);
            if (!Image::Contains(target, sizeof(double)))
                continue;
            const double value = Code::Read<double>(target);
            if (value == first || value == second)
                loads.push_back({ p, p[i + 1], value, displacement });
        }
        return loads;
    }

    bool InstallBackdropFill()
    {
        constexpr ptrdiff_t PairSpan = 0x40;
        constexpr ptrdiff_t ScriptSpan = 0x2000;
        backdropFill = static_cast<double*>(Code::Near(sizeof(double)));
        if (!backdropFill)
            return false;
        *backdropFill = BackdropWidth;
        const auto loads = DoubleLoads(BackdropWidth, BackdropWidth);
        const auto widths = Immediates(BackdropWidth);
        const auto heights = Immediates(BackdropHeight);
        std::vector<uint8_t*> pairs;
        for (uint8_t* width : widths)
            if (std::any_of(heights.begin(), heights.end(), [&](uint8_t* h) { return h > width && h - width < PairSpan; }))
                pairs.push_back(width);
        int patched = 0;
        for (const auto& load : loads)
        {
            if (std::none_of(pairs.begin(), pairs.end(), [&](uint8_t* pair) { return std::abs(load.at - pair) < ScriptSpan; }))
                continue;
            const int32_t relative = static_cast<int32_t>(reinterpret_cast<uint8_t*>(backdropFill) - (load.displacement + 4));
            if (Code::Write(load.displacement, &relative, sizeof relative))
                ++patched;
        }
        Log("Backdrop fill: %u surface creates, %d fill widths", static_cast<unsigned>(pairs.size()), patched);
        return patched > 0;
    }

    bool Install()
    {
        uint8_t* block = Code::FindOnce("Surface reservation", "BE 01 00 00 00 BA 08 05 00 00 B9 84 03 00 00 48 89 DF E8");
        uint8_t* create = Code::FindOnce("Surface create", "55 48 89 E5 41 57 41 56 41 55 41 54 53 48 83 EC 38 44 89 C3 89 5D B4 89 4D AC 89 55 B0");
        if (!block || !create)
            return false;
        uint8_t* reserve = Code::CallTarget(block + 18);
        if (!Image::Contains(reserve) || !Code::HookEntry(reserve, OnReserve) || !Code::HookEntry(create, OnCreate))
        {
            Log("Surfaces: hook failed");
            return false;
        }
        return InstallBackdropFill();
    }
}

namespace Rooms
{
    constexpr int SkipListLength = 42;
    constexpr int32_t SkipListFrame = 0xE0;
    constexpr uint32_t RoomStride = 0x1C0;
    constexpr uint32_t ViewOffset = 0x1C;
    constexpr uint32_t ViewStride = 0x1C;
    constexpr uint32_t ViewCount = 8;

    enum ViewField { X = -3, Y = -2, Width = -1, Height = 0, PortWidth = 3, PortHeight = 4 };
    struct View { short* fields; short x, y, w, h; };

    const float* stockFactor = nullptr;
    uint8_t* rooms = nullptr;
    int roomCount = 0;
    std::vector<View> views;
    std::set<std::pair<int, int>> sizes;
    double fov = 1.0;

    bool Gameplay(double w, double h) { return sizes.count({ int(std::lround(w)), int(std::lround(h)) }) > 0; }

    bool Nearest(double& w, double& h)
    {
        for (auto [sw, sh] : sizes)
            if (std::abs(sw - w) <= 1.5 && std::abs(sh - h) <= 1.5)
            {
                w = sw;
                h = sh;
                return true;
            }
        return false;
    }

    void ApplyFov(double wanted)
    {
        fov = std::min(wanted, Surfaces::fovLimit);
        sizes.clear();
        for (auto& v : views)
        {
            const short w = short(std::lround(v.w * fov)), h = short(std::lround(v.h * fov));
            v.fields[X] = short(v.x - (w - v.w) / 2);
            v.fields[Y] = short(v.y - (h - v.h) / 2);
            v.fields[Width] = w;
            v.fields[Height] = h;
            sizes.insert({ w, h });
        }
        Log("FOV %.2f on %u room views", fov, static_cast<unsigned>(views.size()));
    }

    void OnStart(HookContext& context)
    {
        rooms = reinterpret_cast<uint8_t*>(context.rdi);
        roomCount = static_cast<int>(context.rsi);
    }

    void OnExit(HookContext& context)
    {
        if (!rooms || roomCount <= 0)
            return;
        int skip[SkipListLength];
        std::memcpy(skip, reinterpret_cast<const void*>(context.rbp - SkipListFrame), sizeof skip);
        views.clear();
        const double aspect = Game::Aspect();
        const float factor = *stockFactor;
        int changed = 0;
        for (int r = 0; r < roomCount; ++r)
        {
            uint8_t* room = rooms + r * RoomStride;
            const short id = Code::Read<short>(room);
            if (std::find(skip, skip + SkipListLength, int(id)) != skip + SkipListLength)
                continue;
            for (uint32_t v = 0; v < ViewCount; ++v)
            {
                auto* view = reinterpret_cast<short*>(room + ViewOffset + v * ViewStride);
                if (view[Width] <= 0 || view[Height] <= 0)
                    continue;
                if (view[Height] != short(int(float(view[Width]) / factor)))
                    continue;
                if (aspect < StockAspect)
                {
                    view[Height] = short(std::lround(view[Width] / aspect));
                    view[PortHeight] = short(std::lround(view[PortWidth] / aspect));
                }
                else if (aspect > StockAspect)
                {
                    const short width = short(std::lround(view[Height] * aspect));
                    view[X] = short(view[X] - (width - view[Width]) / 2);
                    view[Width] = width;
                    view[PortWidth] = short(std::lround(view[PortHeight] * aspect));
                }
                views.push_back({ view, view[X], view[Y], view[Width], view[Height] });
                ++changed;
            }
        }
        rooms = nullptr;
        Log("Room views: %d rooms, %d views set to aspect %.4f", roomCount, changed, aspect);
        ApplyFov(settings.fov);
    }

    bool Install()
    {
        uint8_t* start = Code::FindOnce("Room loader", "55 48 89 E5 41 57 41 56 41 55 41 54 53 48 81 EC C8 00 00 00 48 89 BD 18 FF FF FF");
        uint8_t* loop = Code::FindOnce("Room view loop", "66 8B 42 F6 66 85 C0 7E ?? 66 83 7A F8 00 7E ?? 98 F3 0F 2A C0 F3 0F 5E C1");
        if (!start || !loop || loop < start || loop > start + 0x1000)
            return false;
        uint8_t* factor = nullptr;
        for (uint8_t* p = loop - 0x40; p < loop && !factor; ++p)
            if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x10 && p[3] == 0x0D)
                factor = p;
        uint8_t* exit = Code::FindOnce("Room loader exit", loop, loop + 0x200, "48 81 C4 C8 00 00 00 5B 41 5C 41 5D 41 5E 41 5F 5D C3");
        uint8_t* manager = Code::FindOnce("Game manager", loop, loop + 0x100, "E8 ?? ?? ?? ?? 66 44 8B 60 ?? E8");
        uint8_t* height = manager ? Code::FindOnce("Game height", manager + 10, manager + 0x40, "66 8B 40 ??") : nullptr;
        if (!factor || !exit || !manager || !height)
            return false;
        uint8_t* getter = Code::CallTarget(manager);
        if (!Code::Pattern("55 48 89 E5 48 8B 05 ?? ?? ?? ?? 5D C3").At(getter))
        {
            Log("Game manager getter has an unknown shape");
            return false;
        }
        Game::manager = reinterpret_cast<uint8_t**>(Code::RipTarget(getter + 7));
        Game::widthField = manager[9];
        Game::heightField = height[3];
        stockFactor = reinterpret_cast<const float*>(Code::RipTarget(factor + 4));
        if (!Image::Contains(stockFactor, 4) || std::fabs(*stockFactor - 16.0f / 9.0f) > 1e-4f || !Image::Contains(Game::manager, 8))
        {
            Log("Room view layout not recognised");
            return false;
        }
        Log("Rooms: factor %g, game size fields +0x%X/+0x%X", *stockFactor, Game::widthField, Game::heightField);
        return Code::HookEntry(start, OnStart) && Code::Hook(exit, 7, OnExit, 7);
    }
}

namespace Hud
{
    struct Value { double number; int32_t type; int32_t extra; };
    struct Canvas { double realWidth, realHeight, scale, width, height, shownWidth, shownHeight; };
    struct Rect { float x, y, w, h; };
    struct Clip { Rect stock, band; float left, top, width, height, shownWidth, shownHeight; };
    constexpr int32_t ReferenceType = 3;
    constexpr int CachedViews = 8;
    constexpr uint32_t ArrayStride = 0x10;
    constexpr size_t OrthoFloats = 0x18;

    using Element = Value* (*)(Value*, int);
    using Allocate = uint8_t* (*)(void*, uint64_t);
    using Push = void (*)(void*, uint8_t*);
    using Original = void (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, float, float, float, float, float, float, float, float);

    Element element = nullptr;
    Allocate allocate = nullptr;
    Push push = nullptr;
    Original projection = nullptr;
    Original setViewport = nullptr;
    Original rectangle = nullptr, colourRectangle = nullptr, line = nullptr, triangle = nullptr, circle = nullptr, surface = nullptr;
    constexpr size_t CommandSize = 0x30;
    constexpr size_t CommandHeader = 0x18;
    constexpr size_t CommandAllocator = 0x10;
    uint64_t projectionTarget = 0;
    void* queue = nullptr;
    uint8_t commandHeader[CommandHeader]{};
    uintptr_t arrays = 0;

    void* renderer = nullptr;
    Rect viewport{};
    Clip clip{};
    bool clipped = false;
    bool own = false;
    bool ending = false;
    bool active = false;
    uint64_t originalReturn = 0;
    std::vector<Rect> queued;
    bool used[CachedViews]{};
    Value shownX{}, shownY{}, shownWidth{}, shownHeight{};

    enum Axis { AxisX, AxisY, AxisWidth, AxisHeight };

    bool InText(uint64_t address)
    {
        return address >= reinterpret_cast<uint64_t>(Image::textBegin) && address < reinterpret_cast<uint64_t>(Image::textEnd);
    }

    const Value* Resolve(const Value* value)
    {
        if (value->type != ReferenceType)
            return value;
        auto at = reinterpret_cast<uintptr_t>(value);
        for (int i = 0; i < 4; ++i)
            at = *reinterpret_cast<uintptr_t*>(at);
        return reinterpret_cast<const Value*>(at);
    }

    double Number(const Value* value) { return Resolve(value)->number; }

    Value* Replace(Value& replacement, const Value* original, double number)
    {
        replacement = *Resolve(original);
        replacement.number = number;
        return &replacement;
    }

    Value* Seen(int axis, int index)
    {
        if (!used[index])
            return nullptr;
        return const_cast<Value*>(Resolve(element(reinterpret_cast<Value*>(arrays + axis * ArrayStride), index)));
    }

    bool Current(Canvas& canvas)
    {
        auto* width = Seen(AxisWidth, 0);
        auto* height = Seen(AxisHeight, 0);
        if (!width || !height)
            return false;
        canvas.realWidth = width->number;
        canvas.realHeight = height->number;
        if (canvas.realWidth <= 0 || canvas.realHeight <= 0)
            return false;
        canvas.scale = Rooms::Gameplay(canvas.realWidth, canvas.realHeight) ? Rooms::fov : 1.0;
        canvas.width = canvas.realWidth / canvas.scale;
        canvas.height = canvas.realHeight / canvas.scale;
        canvas.shownWidth = canvas.width;
        canvas.shownHeight = canvas.height;
        const double aspect = canvas.width / canvas.height, screen = Game::Aspect();
        if (std::abs(aspect - screen) > screen * 0.02)
            return canvas.scale != 1;
        if (aspect > StockAspect * 1.01 && settings.hudLayout >= 1)
            canvas.shownWidth = canvas.height * StockAspect;
        else if (aspect < StockAspect / 1.01 && settings.hudLayout == 1)
            canvas.shownHeight = canvas.width / StockAspect;
        return canvas.scale != 1 || canvas.shownWidth != canvas.width || canvas.shownHeight != canvas.height;
    }

    bool Near(double a, double b) { return std::abs(a - b) < 0.5; }

    void OnElement(HookContext& context)
    {
        auto* array = reinterpret_cast<Value*>(context.rdi);
        const int index = static_cast<int>(context.rsi);
        Value* value = element(array, index);
        const int axis = static_cast<int>((reinterpret_cast<uintptr_t>(array) - arrays) / ArrayStride);
        const int slot = std::max(index, 0);
        if (slot < CachedViews && axis == AxisWidth)
            used[slot] = true;
        Canvas canvas;
        if (active && slot == 0 && Current(canvas))
        {
            if (axis == AxisX) value = Replace(shownX, value, Number(value) + (canvas.realWidth - canvas.shownWidth * canvas.scale) / 2);
            else if (axis == AxisY) value = Replace(shownY, value, Number(value) + (canvas.realHeight - canvas.shownHeight * canvas.scale) / 2);
            else if (axis == AxisWidth) value = Replace(shownWidth, value, canvas.shownWidth);
            else value = Replace(shownHeight, value, canvas.shownHeight);
        }
        Code::Return(context, reinterpret_cast<uint64_t>(value));
    }

    void Call(Original function, const HookContext& c, const float* f)
    {
        function(c.rdi, c.rsi, c.rdx, c.rcx, c.r8, c.r9, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7]);
    }

    void Floats(const HookContext& context, float* f)
    {
        for (int i = 0; i < 8; ++i)
            f[i] = *reinterpret_cast<const float*>(&context.xmm[i].low);
    }

    void Switch(const Rect& rect, float x, float y, float w, float h)
    {
        own = true;
        if (w > 0)
            projection(0, 0, 0, 0, 0, 0, x, y, w, h, 0, 0, 0, 0);
        setViewport(reinterpret_cast<uint64_t>(renderer), 0, 0, 0, 0, 0, rect.x, rect.y, rect.w, rect.h, 0, 0, 0, 0);
        own = false;
    }

    bool OnScreen()
    {
        auto* m = Game::manager ? *Game::manager : nullptr;
        if (!m)
            return true;
        const int w = Code::Read<int>(m + Game::widthField), h = Code::Read<int>(m + Game::heightField);
        return viewport.x == 0 && viewport.y == 0 && int(viewport.w) == w && int(viewport.h) == h;
    }

    void Reload()
    {
        const double old = Rooms::fov;
        Rooms::ApplyFov(settings.fov);
        if (settings.fov > Surfaces::fovLimit)
            Log("FOV above %.2f applies after a game restart", Surfaces::fovLimit);
        const double ratio = Rooms::fov / old;
        if (ratio == 1)
            return;
        for (int i = 0; i < CachedViews; ++i)
        {
            auto *w = Seen(AxisWidth, i), *h = Seen(AxisHeight, i), *x = Seen(AxisX, i), *y = Seen(AxisY, i);
            if (!w || !h || !x || !y || w->number <= 0 || h->number <= 0)
                continue;
            double nw = w->number * ratio, nh = h->number * ratio;
            if (!Rooms::Nearest(nw, nh))
                continue;
            x->number -= (nw - w->number) / 2;
            y->number -= (nh - h->number) / 2;
            w->number = nw;
            h->number = nh;
        }
    }

    void OnProjection(HookContext& context)
    {
        float f[8];
        Floats(context, f);
        if (own)
        {
            Call(projection, context, f);
            Code::Return(context, 0);
            return;
        }
        if (LiveConfig::Changed())
            Reload();
        const bool hud = !queued.empty() && queued.front().x == f[0] && queued.front().y == f[1] && queued.front().w == f[2] && queued.front().h == f[3];
        if (hud)
            queued.erase(queued.begin());
        if (!hud || !renderer || !OnScreen())
        {
            Call(projection, context, f);
            if (!hud && clipped)
            {
                clipped = false;
                Switch(clip.stock, 0, 0, 0, 0);
            }
            Code::Return(context, 0);
            return;
        }
        if (!clipped)
        {
            const Rect stock = viewport;
            const float x = f[0], y = f[1], w = f[2], h = f[3];
            clip = { stock, { stock.x + stock.w * -x / w, stock.y + stock.h * -y / h, stock.w * (w + 2 * x) / w, stock.h * (h + 2 * y) / h },
                -x, -y, w, h, w + 2 * x, h + 2 * y };
        }
        const float band[8] = { 0, 0, clip.shownWidth, clip.shownHeight, f[4], 0, 0, 0 };
        Call(projection, context, band);
        if (!clipped)
        {
            Switch(clip.band, 0, 0, 0, 0);
            clipped = true;
        }
        Code::Return(context, 0);
    }

    void OnViewport(HookContext& context)
    {
        if (own)
            return;
        renderer = reinterpret_cast<void*>(context.rdi);
        viewport = { Code::Single(context, 0), Code::Single(context, 1), Code::Single(context, 2), Code::Single(context, 3) };
        clipped = false;
    }

    bool Stretch(float* x, float* y, int count)
    {
        const auto [minX, maxX] = std::minmax_element(x, x + count);
        const auto [minY, maxY] = std::minmax_element(y, y + count);
        if (*maxX <= 0 || *minX >= clip.shownWidth || *maxY <= 0 || *minY >= clip.shownHeight)
            return false;
        if (*maxX - *minX < clip.shownWidth / 2 && *maxY - *minY < clip.shownHeight / 2)
            return false;
        bool stretched = false;
        for (int i = 0; i < count; ++i)
        {
            if (x[i] <= 0) { x[i] = -clip.left; stretched = true; }
            else if (x[i] >= clip.shownWidth) { x[i] = clip.shownWidth + clip.left; stretched = true; }
            if (y[i] <= 0) { y[i] = -clip.top; stretched = true; }
            else if (y[i] >= clip.shownHeight) { y[i] = clip.shownHeight + clip.top; stretched = true; }
        }
        return stretched;
    }

    void Unclipped(Original function, const HookContext& context, const float* f)
    {
        Switch(clip.stock, -clip.left, -clip.top, clip.width, clip.height);
        Call(function, context, f);
        Switch(clip.band, 0, 0, clip.shownWidth, clip.shownHeight);
    }

    template<int Points>
    void Shape(HookContext& context, Original function)
    {
        float f[8];
        Floats(context, f);
        float x[Points], y[Points];
        for (int i = 0; i < Points; ++i)
        {
            x[i] = f[i * 2];
            y[i] = f[i * 2 + 1];
        }
        if (clipped && Stretch(x, y, Points))
        {
            for (int i = 0; i < Points; ++i)
            {
                f[i * 2] = x[i];
                f[i * 2 + 1] = y[i];
            }
            Unclipped(function, context, f);
        }
        else
            Call(function, context, f);
        Code::Return(context, 0);
    }

    void OnRectangle(HookContext& context) { Shape<2>(context, rectangle); }
    void OnColourRectangle(HookContext& context) { Shape<2>(context, colourRectangle); }
    void OnLine(HookContext& context) { Shape<2>(context, line); }
    void OnTriangle(HookContext& context) { Shape<3>(context, triangle); }

    void OnCircle(HookContext& context)
    {
        float f[8];
        Floats(context, f);
        if (clipped)
            Unclipped(circle, context, f);
        else
            Call(circle, context, f);
        Code::Return(context, 0);
    }

    void OnSurface(HookContext& context)
    {
        float f[8];
        Floats(context, f);
        const bool fullView = clipped && std::abs(f[0]) <= 2 && std::abs(f[1]) <= 2 && f[2] == 1 && f[3] == 1 && f[4] == 0;
        if (fullView)
        {
            f[0] -= clip.left;
            f[1] -= clip.top;
            Unclipped(surface, context, f);
        }
        else
            Call(surface, context, f);
        Code::Return(context, 0);
    }

    bool HudScript(uint64_t rbp, uint64_t rsp, uint64_t*& slot)
    {
        if (rbp <= rsp || rbp - rsp > 0x100000 || (rbp & 7))
            return false;
        slot = reinterpret_cast<uint64_t*>(rbp + 8);
        return InText(*slot);
    }

    void OnPush(HookContext& context)
    {
        auto* command = reinterpret_cast<uint8_t*>(context.rsi);
        if (ending || Code::Read<uint64_t>(command + 8) != projectionTarget)
            return;
        queue = reinterpret_cast<void*>(context.rdi);
        std::memcpy(commandHeader, command, CommandHeader);
        auto* f = reinterpret_cast<float*>(command + OrthoFloats);
        Canvas canvas;
        const bool fullView = f[0] == 0 && f[1] == 0 && f[4] == 0 && Current(canvas)
            && (Near(f[2], canvas.realWidth) || Near(f[2], canvas.shownWidth))
            && (Near(f[3], canvas.realHeight) || Near(f[3], canvas.shownHeight));
        if (!fullView)
            return;
        if (!active)
        {
            uint64_t* slot = nullptr;
            if (!HudScript(context.rbp, context.Rsp(), slot))
                return;
            originalReturn = *slot;
            *slot = reinterpret_cast<uint64_t>(&AarScriptReturn);
            active = true;
        }
        static std::set<std::pair<int, int>> logged;
        if (logged.insert({ int(canvas.realWidth), int(canvas.realHeight) }).second)
            Log("HUD band %.0fx%.0f in %.0fx%.0f", canvas.shownWidth, canvas.shownHeight, canvas.width, canvas.height);
        f[0] = float(-(canvas.width - canvas.shownWidth) / 2);
        f[1] = float(-(canvas.height - canvas.shownHeight) / 2);
        f[2] = float(canvas.width);
        f[3] = float(canvas.height);
        if (queued.size() > 16)
            queued.clear();
        queued.push_back({ f[0], f[1], f[2], f[3] });
    }

    uint64_t EndScript()
    {
        active = false;
        Canvas canvas;
        void* allocator = nullptr;
        std::memcpy(&allocator, commandHeader + CommandAllocator, sizeof allocator);
        if (queue && allocator && Current(canvas))
        {
            uint8_t* command = allocate(allocator, CommandSize);
            if (command)
            {
                std::memcpy(command, commandHeader, CommandHeader);
                const float values[5] = { 0, 0, float(canvas.realWidth), float(canvas.realHeight), 0 };
                std::memcpy(command + OrthoFloats, values, sizeof values);
                ending = true;
                push(queue, command);
                ending = false;
            }
        }
        return originalReturn;
    }

    Original HookShape(const char* name, const char* pattern, Code::Callback callback)
    {
        uint8_t* at = Code::FindOnce(name, pattern);
        return reinterpret_cast<Original>(at ? Code::HookEntry(at, callback) : nullptr);
    }

    bool FindArrays(uint8_t* accessor)
    {
        std::vector<std::pair<uintptr_t, int>> counts;
        for (uint8_t* at : Code::Scan(Image::textBegin, Image::textEnd, "48 8D 3D ?? ?? ?? ?? 31 F6 E8"))
        {
            if (Code::CallTarget(at + 9) != accessor)
                continue;
            const auto array = reinterpret_cast<uintptr_t>(Code::RipTarget(at + 3));
            auto it = std::find_if(counts.begin(), counts.end(), [&](auto& c) { return c.first == array; });
            if (it == counts.end()) counts.push_back({ array, 1 });
            else ++it->second;
        }
        int best = 0;
        for (auto& [array, n] : counts)
        {
            int total = 0;
            for (int k = 0; k < 4; ++k)
            {
                auto it = std::find_if(counts.begin(), counts.end(), [&](auto& c) { return c.first == array + k * ArrayStride; });
                if (it == counts.end()) { total = 0; break; }
                total += it->second;
            }
            if (total > best) { best = total; arrays = array; }
        }
        return best >= 100;
    }

    bool Install()
    {
        uint8_t* accessor = Code::FindOnce("View element", "55 48 89 E5 41 57 41 56 41 55 41 54 53 48 83 EC 48 49 89 FC 45 31 F6 83 FE FF 44 0F 45 F6");
        uint8_t* projectionAt = Code::FindOnce("Engine projection", "55 48 89 E5 41 57 41 56 41 55 41 54 53 48 81 EC B8 01 00 00 F3 0F 11 A5");
        uint8_t* viewportAt = Code::FindOnce("Viewport", "55 48 89 E5 53 48 83 EC 48 0F 29 5D B0 0F 29 55 D0 0F 29 4D C0 0F 29 45 E0 48 89 FB BE 1F 00 00 00");
        uint8_t* pushAt = Code::FindOnce("Command push", "55 48 89 E5 41 57 41 56 41 55 41 54 53 50 49 89 F6 49 89 FF 4D 8D 67 30 4D 63 6F 30");
        uint8_t* allocateAt = Code::FindOnce("Command allocator", "55 48 89 E5 41 56 53 49 89 F6 48 89 FB 48 8B 43 10 4A 8D 0C 30 48 3B 4B 18");
        if (!accessor || !projectionAt || !viewportAt || !pushAt || !allocateAt || !FindArrays(accessor))
        {
            Log("HUD: engine functions not found");
            return false;
        }
        projectionTarget = reinterpret_cast<uint64_t>(projectionAt);
        allocate = reinterpret_cast<Allocate>(allocateAt);

        element = reinterpret_cast<Element>(Code::HookEntry(accessor, OnElement, { Code::Filter::RdiRange, arrays, arrays + 4 * ArrayStride }));
        projection = reinterpret_cast<Original>(Code::HookEntry(projectionAt, OnProjection));
        setViewport = reinterpret_cast<Original>(Code::HookEntry(viewportAt, [](HookContext& context) { OnViewport(context); }));
        push = reinterpret_cast<Push>(Code::HookEntry(pushAt, OnPush, { Code::Filter::RsiFunction, projectionTarget, 0 }));
        rectangle = HookShape("Rectangle", "55 48 89 E5 53 48 83 EC 18 89 FB F3 0F 11 5D F0 F3 0F 11 55 EC F3 0F 11 4D F4 F3 0F 11 45 E8 E8", OnRectangle);
        colourRectangle = HookShape("Colour rectangle", "55 48 89 E5 41 57 41 56 41 55 41 54 53 48 83 EC 68 44 89 45 8C 49 89 CC 49 89 D5 49 89 F6", OnColourRectangle);
        line = HookShape("Line", "55 48 89 E5 41 57 41 56 41 54 53 48 83 EC 40 49 89 F4 48 89 FB F3 0F 11 65 BC F3 0F 11 5D B8", OnLine);
        triangle = HookShape("Triangle", "55 48 89 E5 41 57 41 56 41 55 41 54 53 48 83 EC 58 49 89 D7 49 89 F5 48 89 FB F3 0F 11 6D A4", OnTriangle);
        circle = HookShape("Circle", "55 48 89 E5 41 57 41 56 41 54 53 48 83 EC 40 49 89 F4 48 89 FB F3 0F 11 55 BC F3 0F 11 4D B8", OnCircle);
        surface = HookShape("Surface", "55 48 89 E5 41 57 41 56 53 48 83 EC 38 F3 0F 11 6D C4 48 89 F3 F3 0F 11 5D D4 F3 0F 11 55 D0", OnSurface);
        Log("HUD: view arrays 0x%lX, element %d, projection %d, viewport %d, push %d, shapes %d%d%d%d%d%d",
            static_cast<unsigned long>(arrays - Image::imageBegin), element != nullptr,
            projection != nullptr, setViewport != nullptr, push != nullptr, rectangle != nullptr, colourRectangle != nullptr, line != nullptr,
            triangle != nullptr, circle != nullptr, surface != nullptr);
        return element && projection && setViewport && push && rectangle && colourRectangle && line && triangle && circle && surface;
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
    const char* program = getprogname();
    if (!program || std::strcmp(program, "HotlineMiami2") != 0)
        return;
    if (!Image::Load())
        return;
    const std::string folder = ModuleFolder();
    logFile = std::fopen((folder + "/HotlineMiami2_ARFix.log").c_str(), "w");
    Log("HotlineMiami2_ARFix 1.1.0 (macOS)");
    iniPath = folder + "/HotlineMiami2_ARFix.ini";
    ReadConfig(false);
    LiveConfig::Changed();
    if (!settings.enabled)
        return;
    Surfaces::fovLimit = std::max(settings.fov, 2.0);
    if (!Rooms::Install())
    {
        Log("Aspect ratio fix disabled");
        return;
    }
    const bool surfaces = Surfaces::Install();
    const bool hud = Hud::Install();
    Log("Aspect ratio on, Surfaces %d, HUD %d", surfaces, hud);
}

}

extern "C" uint64_t AarEndScript()
{
    return Hud::EndScript();
}

extern "C" void AarDispatch(HookContext* context)
{
    const uint64_t index = context->slot;
    if (index >= Code::maxHooks || !Code::callbacks[index])
        return;
    context->slot = reinterpret_cast<uint64_t>(Code::resumes[index]);
    Code::callbacks[index](*context);
}
