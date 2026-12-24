#include <dlfcn.h>
#include <link.h>
#include <sys/auxv.h>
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
.globl AarCommonStub
.hidden AarCommonStub
AarCommonStub:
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
    call AarDispatch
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
.globl AarReturn
.hidden AarReturn
AarReturn:
    ret
.globl AarScriptReturn
.hidden AarScriptReturn
AarScriptReturn:
    sub rsp, 48
    mov [rsp], rax
    mov [rsp + 8], rdx
    movsd [rsp + 16], xmm0
    movsd [rsp + 24], xmm1
    call AarEndScript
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
        if (info.st_mtim.tv_sec == lastWrite.tv_sec && info.st_mtim.tv_nsec == lastWrite.tv_nsec)
            return false;
        const bool first = lastWrite.tv_sec == 0 && lastWrite.tv_nsec == 0;
        lastWrite = info.st_mtim;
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

    int FindMain(dl_phdr_info* info, size_t, void* found)
    {
        if (*static_cast<bool*>(found))
            return 0;
        *static_cast<bool*>(found) = true;
        for (int i = 0; i < info->dlpi_phnum; ++i)
        {
            const auto& header = info->dlpi_phdr[i];
            if (header.p_type != PT_LOAD)
                continue;
            const uintptr_t begin = info->dlpi_addr + header.p_vaddr;
            const uintptr_t end = begin + header.p_memsz;
            imageBegin = std::min(imageBegin, begin);
            imageEnd = std::max(imageEnd, end);
            if (header.p_flags & PF_X)
            {
                textBegin = reinterpret_cast<uint8_t*>(begin);
                textEnd = reinterpret_cast<uint8_t*>(end);
            }
        }
        return 0;
    }

    bool Load()
    {
        bool found = false;
        dl_iterate_phdr(FindMain, &found);
        return found && textBegin;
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
        if (mprotect(reinterpret_cast<void*>(start), span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
            return false;
        std::memcpy(target, bytes, length);
        __builtin___clear_cache(static_cast<char*>(target), static_cast<char*>(target) + length);
        mprotect(reinterpret_cast<void*>(start), span, PROT_READ | PROT_EXEC);
        return true;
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
                void* block = mmap(reinterpret_cast<void*>(hint), nearSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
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
        enum Kind { None, RdiRange, RsiPointsTo } kind = None;
        uint32_t low = 0;
        uint32_t high = 0;
    };

    void Jump(uint8_t*& at, uint8_t condition, const uint8_t* target)
    {
        *at++ = 0x0F;
        *at++ = condition;
        const int32_t relative = static_cast<int32_t>(target - (at + 4));
        std::memcpy(at, &relative, 4);
        at += 4;
    }

    void Compare(uint8_t*& at, const uint8_t (&opcode)[3], uint32_t value)
    {
        std::memcpy(at, opcode, 3);
        std::memcpy(at + 3, &value, 4);
        at += 7;
    }

    uint8_t* Hook(uint8_t* site, size_t patchLength, Callback callback, size_t copiedLength, Filter filter = {})
    {
        if (!site || hookCount == maxHooks || patchLength < 5 || copiedLength > patchLength)
            return nullptr;
        auto* entry = static_cast<uint8_t*>(Near(64));
        auto* resume = static_cast<uint8_t*>(Near(copiedLength + 5));
        if (!entry || !resume)
            return nullptr;
        std::memcpy(resume, site + (patchLength - copiedLength), copiedLength);
        resume[copiedLength] = 0xE9;
        const int32_t back = static_cast<int32_t>((site + patchLength) - (resume + copiedLength + 5));
        std::memcpy(resume + copiedLength + 1, &back, sizeof back);

        uint8_t* at = entry;
        constexpr uint8_t compareRdi[3] = { 0x48, 0x81, 0xFF };
        constexpr uint8_t compareAtRsi[3] = { 0x48, 0x81, 0x3E };
        if (filter.kind == Filter::RdiRange)
        {
            Compare(at, compareRdi, filter.low);
            Jump(at, 0x82, resume);
            Compare(at, compareRdi, filter.high);
            Jump(at, 0x83, resume);
        }
        else if (filter.kind == Filter::RsiPointsTo)
        {
            Compare(at, compareAtRsi, filter.low);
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

namespace Unwind
{
    const uint8_t* header = nullptr;

    int FindHeader(dl_phdr_info* info, size_t, void* found)
    {
        if (*static_cast<bool*>(found))
            return 0;
        *static_cast<bool*>(found) = true;
        for (int i = 0; i < info->dlpi_phnum; ++i)
            if (info->dlpi_phdr[i].p_type == PT_GNU_EH_FRAME)
                header = reinterpret_cast<const uint8_t*>(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
        return 0;
    }

    uint64_t Uleb(const uint8_t*& p)
    {
        uint64_t value = 0;
        int shift = 0;
        uint8_t byte;
        do
        {
            byte = *p++;
            value |= uint64_t(byte & 0x7F) << shift;
            shift += 7;
        } while (byte & 0x80);
        return value;
    }

    int64_t Sleb(const uint8_t*& p)
    {
        int64_t value = 0;
        int shift = 0;
        uint8_t byte;
        do
        {
            byte = *p++;
            value |= int64_t(byte & 0x7F) << shift;
            shift += 7;
        } while (byte & 0x80);
        if (shift < 64 && (byte & 0x40))
            value |= -(int64_t(1) << shift);
        return value;
    }

    uint64_t Encoded(const uint8_t*& p, uint8_t encoding)
    {
        const uint8_t* base = p;
        int64_t value = 0;
        switch (encoding & 0x0F)
        {
        case 0x03: value = Code::Read<uint32_t>(p); p += 4; break;
        case 0x0B: value = Code::Read<int32_t>(p); p += 4; break;
        case 0x04: case 0x0C: value = Code::Read<int64_t>(p); p += 8; break;
        case 0x01: value = Uleb(p); break;
        case 0x09: value = Sleb(p); break;
        default: value = Code::Read<int64_t>(p); p += 8; break;
        }
        if ((encoding & 0x70) == 0x10)
            value += reinterpret_cast<int64_t>(base);
        return static_cast<uint64_t>(value);
    }

    const uint8_t* FindFde(uint64_t pc, uint64_t* functionStart = nullptr)
    {
        if (!header || header[0] != 1 || header[3] != 0x3B)
            return nullptr;
        const uint8_t* p = header + 4;
        Encoded(p, header[1]);
        const uint64_t count = Encoded(p, header[2]);
        const auto* table = reinterpret_cast<const int32_t*>(p);
        int64_t low = 0, high = static_cast<int64_t>(count) - 1;
        const uint8_t* best = nullptr;
        while (low <= high)
        {
            const int64_t middle = (low + high) / 2;
            const uint64_t start = reinterpret_cast<uint64_t>(header) + table[middle * 2];
            if (start <= pc)
            {
                best = header + table[middle * 2 + 1];
                if (functionStart)
                    *functionStart = start;
                low = middle + 1;
            }
            else
                high = middle - 1;
        }
        return best;
    }

    struct Frame
    {
        uint64_t cfa;
        uint64_t returnAddress;
        uint64_t rbp;
    };

    bool Step(uint64_t pc, uint64_t rsp, uint64_t rbp, Frame& frame)
    {
        const uint8_t* fde = FindFde(pc);
        if (!fde)
            return false;
        const uint32_t fdeLength = Code::Read<uint32_t>(fde);
        const uint8_t* cie = fde + 4 - Code::Read<int32_t>(fde + 4);
        const uint8_t* cieEnd = cie + 4 + Code::Read<uint32_t>(cie);
        const uint8_t* p = cie + 9;
        const char* augmentation = reinterpret_cast<const char*>(p);
        p += std::strlen(augmentation) + 1;
        const uint64_t codeAlign = Uleb(p);
        const int64_t dataAlign = Sleb(p);
        Uleb(p);
        uint8_t fdeEncoding = 0;
        if (augmentation[0] == 'z')
        {
            const uint64_t length = Uleb(p);
            const uint8_t* data = p;
            for (const char* a = augmentation + 1; *a; ++a)
            {
                if (*a == 'R') fdeEncoding = *data++;
                else if (*a == 'P') { const uint8_t e = *data++; Encoded(data, e); }
                else if (*a == 'L') data++;
            }
            p += length;
        }
        const uint8_t* cieProgram = p;
        p = fde + 8;
        const uint64_t start = Encoded(p, fdeEncoding);
        const uint64_t range = Encoded(p, fdeEncoding & 0x0F);
        if (pc < start || pc >= start + range)
            return false;
        if (augmentation[0] == 'z')
            p += Uleb(p);
        const uint8_t* fdeProgram = p;
        const uint8_t* fdeEnd = fde + 4 + fdeLength;

        struct State { int cfaRegister = 7; int64_t cfaOffset = 8; int64_t rbpOffset = 0; bool rbpSaved = false; };
        State state, stack[8];
        int depth = 0;
        const uint64_t target = pc - 1;
        auto run = [&](const uint8_t* q, const uint8_t* end, uint64_t location, bool limited) {
            while (q < end)
            {
                const uint8_t op = *q++;
                const uint8_t high = op & 0xC0, low = op & 0x3F;
                if (high == 0x40) { location += low * codeAlign; if (limited && location > target) return; continue; }
                if (high == 0x80) { const int64_t off = int64_t(Uleb(q)) * dataAlign; if (low == 6) { state.rbpOffset = off; state.rbpSaved = true; } continue; }
                if (high == 0xC0) { if (low == 6) state.rbpSaved = false; continue; }
                switch (op)
                {
                case 0x00: break;
                case 0x02: location += *q++ * codeAlign; break;
                case 0x03: location += Code::Read<uint16_t>(q) * codeAlign; q += 2; break;
                case 0x04: location += Code::Read<uint32_t>(q) * codeAlign; q += 4; break;
                case 0x05: { const uint64_t r = Uleb(q); const int64_t off = int64_t(Uleb(q)) * dataAlign; if (r == 6) { state.rbpOffset = off; state.rbpSaved = true; } break; }
                case 0x06: case 0x07: case 0x08: if (Uleb(q) == 6) state.rbpSaved = false; break;
                case 0x09: Uleb(q); Uleb(q); break;
                case 0x0A: if (depth < 8) stack[depth++] = state; break;
                case 0x0B: if (depth > 0) state = stack[--depth]; break;
                case 0x0C: state.cfaRegister = int(Uleb(q)); state.cfaOffset = int64_t(Uleb(q)); break;
                case 0x0D: state.cfaRegister = int(Uleb(q)); break;
                case 0x0E: state.cfaOffset = int64_t(Uleb(q)); break;
                case 0x11: { const uint64_t r = Uleb(q); const int64_t off = Sleb(q) * dataAlign; if (r == 6) { state.rbpOffset = off; state.rbpSaved = true; } break; }
                case 0x12: state.cfaRegister = int(Uleb(q)); state.cfaOffset = Sleb(q) * dataAlign; break;
                case 0x13: state.cfaOffset = Sleb(q) * dataAlign; break;
                case 0x2E: Uleb(q); break;
                default: state.cfaRegister = -1; return;
                }
                if (limited && location > target) return;
            }
        };
        run(cieProgram, cieEnd, start, false);
        run(fdeProgram, fdeEnd, start, true);
        if (state.cfaRegister == 7) frame.cfa = rsp + state.cfaOffset;
        else if (state.cfaRegister == 6) frame.cfa = rbp + state.cfaOffset;
        else return false;
        frame.returnAddress = Code::Read<uint64_t>(reinterpret_cast<const uint8_t*>(frame.cfa - 8));
        frame.rbp = state.rbpSaved ? Code::Read<uint64_t>(reinterpret_cast<const uint8_t*>(frame.cfa + state.rbpOffset)) : rbp;
        return true;
    }

    bool Load()
    {
        bool found = false;
        dl_iterate_phdr(FindHeader, &found);
        return header != nullptr;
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
        const auto loads = DoubleLoads(BackdropHeight, BackdropWidth);
        std::vector<uint8_t*> pairs;
        std::set<uint8_t*> creates;
        for (size_t k = 0; k < loads.size(); ++k)
        {
            if (loads[k].value != BackdropHeight || loads[k].opcode != 0x10)
                continue;
            for (size_t n = k + 1; n < loads.size() && n < k + 4; ++n)
                if (loads[n].value == BackdropWidth && loads[n].opcode == 0x10 && loads[n].at - loads[k].at < PairSpan)
                {
                    pairs.push_back(loads[k].at);
                    creates.insert(loads[n].at);
                    break;
                }
        }
        int patched = 0;
        for (const auto& load : loads)
        {
            if (load.value != BackdropWidth || creates.count(load.at))
                continue;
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
        uint8_t* block = Code::FindOnce("Surface reservation", "B9 84 03 00 00 BA 08 05 00 00 BE 01 00 00 00 48 89 DF E8");
        uint8_t* create = Code::FindOnce("Surface create", "41 57 41 56 41 55 45 89 C5 41 54 55 31 ED 53 48 89 FB 48 83 EC ??");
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
    constexpr int StackSkipEntries = 40;
    constexpr uint32_t RoomStride = 0x1C0;
    constexpr uint32_t ViewOffset = 0x1C;
    constexpr uint32_t ViewStride = 0x1C;
    constexpr uint32_t ViewCount = 8;
    constexpr int32_t SkipListStack = 0x18;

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
        skip[0] = static_cast<int>(context.r12);
        skip[1] = static_cast<int>(context.r13);
        std::memcpy(skip + 2, reinterpret_cast<const void*>(context.Rsp() + SkipListStack), StackSkipEntries * sizeof(int));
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
        uint8_t* loop = Code::FindOnce("Room view loop",
            "0F BF 70 1A 66 85 F6 7E ?? 66 83 78 1C 00 7E ?? F3 0F 2A C6 F3 0F 5E C1 F3 0F 2C F0 66 89 70 1C");
        if (!loop)
            return false;
        uint8_t* begin = loop - 0x200;
        uint8_t* start = Code::FindOnce("Room loader start", begin, loop, "8D 46 FF 48 8D 9C 24 B8 00 00 00 48 89 FD F3 0F 10 0D");
        uint8_t* exit = Code::FindOnce("Room loader exit", begin, loop, "48 81 C4 C8 00 00 00 5B 5D 41 5C 41 5D 41 5E 41 5F C3");
        uint8_t* manager = Code::FindOnce("Game manager", loop, loop + 0x100, "E8 ?? ?? ?? ?? 44 8B 78 ?? E8 ?? ?? ?? ?? 8B 40 ??");
        uint8_t* skip = Code::FindOnce("Room skip list", begin, loop, "48 83 C0 04 39 D1 75 ED");
        if (!start || !exit || !manager || !skip)
            return false;
        uint8_t* getter = Code::CallTarget(manager);
        if (getter[0] != 0x48 || getter[1] != 0x8B || getter[2] != 0x05 || getter[7] != 0xC3)
        {
            Log("Game manager getter has an unknown shape");
            return false;
        }
        Game::manager = reinterpret_cast<uint8_t**>(Code::RipTarget(getter + 3));
        Game::widthField = manager[8];
        Game::heightField = manager[16];
        stockFactor = reinterpret_cast<const float*>(Code::RipTarget(start + 18));
        if (!Image::Contains(stockFactor, 4) || std::fabs(*stockFactor - 16.0f / 9.0f) > 1e-4f || !Image::Contains(Game::manager, 8))
        {
            Log("Room view layout not recognised");
            return false;
        }
        Log("Rooms: factor %g, game size fields +0x%X/+0x%X", *stockFactor, Game::widthField, Game::heightField);
        return Code::Hook(start, 11, OnStart, 11) && Code::Hook(exit, 7, OnExit, 7);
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
    using Ortho = void (*)(Value*, Value*, Value*, Value*, Value*);
    using Original = void (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, float, float, float, float, float, float, float, float);

    Element element = nullptr;
    Ortho ortho = nullptr;
    Original projection = nullptr;
    Original setViewport = nullptr;
    Original rectangle = nullptr, colourRectangle = nullptr, line = nullptr, triangle = nullptr, circle = nullptr, surface = nullptr;
    constexpr const char* OrthoPrologue = "41 54 55 53 48 83 EC 30 41 83 78 08 03";
    Code::Pattern orthoPrologue(OrthoPrologue);
    uint64_t orthoVtable = 0;
    uint64_t projectionTarget = 0;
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
    Value restoreArgs[5]{};

    enum Axis { AxisHeight, AxisWidth, AxisX, AxisY };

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

    bool HudScript(uint64_t pc, uint64_t rsp, uint64_t rbp, uint64_t*& slot)
    {
        Unwind::Frame frame{};
        uint64_t start = 0;
        if (Unwind::FindFde(pc, &start) && orthoPrologue.At(reinterpret_cast<const uint8_t*>(start)))
        {
            if (!Unwind::Step(pc, rsp, rbp, frame))
                return false;
            pc = frame.returnAddress;
            rsp = frame.cfa;
            rbp = frame.rbp;
        }
        if (!InText(pc) || !Unwind::Step(pc, rsp, rbp, frame) || !InText(frame.returnAddress))
            return false;
        slot = reinterpret_cast<uint64_t*>(frame.cfa - 8);
        return true;
    }

    void OnPush(HookContext& context)
    {
        auto* command = reinterpret_cast<uint8_t*>(context.rsi);
        if (ending || Code::Read<uint64_t>(command + 8) != projectionTarget)
            return;
        auto* f = reinterpret_cast<float*>(command + OrthoFloats);
        Canvas canvas;
        const bool fullView = f[0] == 0 && f[1] == 0 && f[4] == 0 && Current(canvas)
            && (Near(f[2], canvas.realWidth) || Near(f[2], canvas.shownWidth))
            && (Near(f[3], canvas.realHeight) || Near(f[3], canvas.shownHeight));
        if (!fullView)
            return;
        if (!active)
        {
            const uint64_t rsp = context.Rsp();
            uint64_t* slot = nullptr;
            if (!HudScript(Code::Read<uint64_t>(reinterpret_cast<const uint8_t*>(rsp)), rsp + 8, context.rbp, slot))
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
        const Value* model = Seen(AxisWidth, 0);
        if (model && Current(canvas) && ortho)
        {
            const double values[5] = { 0, 0, canvas.realWidth, canvas.realHeight, 0 };
            for (int i = 0; i < 5; ++i)
                Replace(restoreArgs[i], model, values[i]);
            ending = true;
            ortho(&restoreArgs[0], &restoreArgs[1], &restoreArgs[2], &restoreArgs[3], &restoreArgs[4]);
            ending = false;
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
        std::vector<std::pair<uint32_t, int>> counts;
        for (uint8_t* at : Code::Scan(Image::textBegin, Image::textEnd, "31 F6 BF ?? ?? ?? ?? E8"))
        {
            if (Code::CallTarget(at + 7) != accessor)
                continue;
            const uint32_t array = Code::Read<uint32_t>(at + 3);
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
        uint8_t* accessor = Code::FindOnce("View element", "41 56 B8 00 00 00 00 41 55 41 54 49 89 FC 55 89");
        uint8_t* projectionAt = Code::FindOnce("Engine projection", "41 56 41 55 41 54 55 53 48 81 EC B0 01 00 00 F3");
        uint8_t* viewportAt = Code::FindOnce("Viewport", "53 48 89 FB 48 83 EC 30 48 8B 7F 60 F3 0F 11 5C");
        uint8_t* pushAt = Code::FindOnce("Command push", "41 55 49 89 F5 41 54 4C 8D 67 30 55 53 48 89 FB");
        if (!accessor || !projectionAt || !viewportAt || !pushAt || !Unwind::Load() || !FindArrays(accessor))
        {
            Log("HUD: engine functions not found");
            return false;
        }
        projectionTarget = reinterpret_cast<uint64_t>(projectionAt);
        uint8_t projectionImm[4];
        std::memcpy(projectionImm, &projectionTarget, 4);
        int wrappers = 0;
        for (uint8_t* at : Code::Scan(Image::textBegin, Image::textEnd, OrthoPrologue))
            for (uint8_t* p = at + 16; p < at + 0x100; ++p)
                if (p[0] == 0x48 && p[1] == 0xC7 && p[2] == 0x43 && p[3] == 0x08 && std::memcmp(p + 4, projectionImm, 4) == 0)
                {
                    const uint8_t* store = Code::FindOnce("Ortho command", p - 0x20, p, "48 C7 03 ?? ?? ?? ??");
                    if (!store)
                        break;
                    ++wrappers;
                    if (!ortho)
                    {
                        ortho = reinterpret_cast<Ortho>(at);
                        orthoVtable = Code::Read<uint32_t>(store + 3);
                    }
                    break;
                }
        if (!ortho)
        {
            Log("HUD: ortho wrapper not found");
            return false;
        }

        element = reinterpret_cast<Element>(Code::HookEntry(accessor, OnElement, { Code::Filter::RdiRange, uint32_t(arrays), uint32_t(arrays + 4 * ArrayStride) }));
        projection = reinterpret_cast<Original>(Code::HookEntry(projectionAt, OnProjection));
        setViewport = reinterpret_cast<Original>(Code::HookEntry(viewportAt, [](HookContext& context) { OnViewport(context); }));
        const bool push = Code::HookEntry(pushAt, OnPush, { Code::Filter::RsiPointsTo, uint32_t(orthoVtable), 0 }) != nullptr;
        rectangle = HookShape("Rectangle", "53 89 FB 48 83 EC 10 F3 0F 11 44 24 0C F3 0F 11 4C 24 08 F3 0F 11 54 24", OnRectangle);
        colourRectangle = HookShape("Colour rectangle", "41 57 45 89 C7 41 56 49 89 FE 41 55 49 89 F5 41", OnColourRectangle);
        line = HookShape("Line", "41 55 41 54 55 48 89 FD 53 48 89 F3 48 83 EC 58 F3 0F 11 4C 24 28 F3 0F 11 54 24 24 F3 0F 11 5C 24 20 F3 0F 11 64 24 1C", OnLine);
        triangle = HookShape("Triangle", "41 56 41 55 41 54 49 89 FC 55 48 89 F5 53 48 89", OnTriangle);
        circle = HookShape("Circle", "41 55 41 54 55 48 89 FD 53 48 89 F3 48 83 EC 48 F3 0F 11 4C 24 18 F3 0F", OnCircle);
        surface = HookShape("Surface", "41 54 55 89 FD 53 48 89 F3 48 83 EC 40 F3 0F 11 44 24 0C F3 0F 11 4C 24", OnSurface);
        Log("HUD: %d ortho wrappers, view arrays 0x%lX, ortho 0x%lX, element %d, projection %d, viewport %d, push %d, shapes %d%d%d%d%d%d",
            wrappers, static_cast<unsigned long>(arrays), static_cast<unsigned long>(reinterpret_cast<uintptr_t>(ortho)), element != nullptr,
            projection != nullptr, setViewport != nullptr, push, rectangle != nullptr, colourRectangle != nullptr, line != nullptr,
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
    const char* program = reinterpret_cast<const char*>(getauxval(AT_EXECFN));
    if (!program || !std::strstr(program, "HotlineMiami2"))
        return;
    if (!Image::Load())
        return;
    const std::string folder = ModuleFolder();
    logFile = std::fopen((folder + "/HotlineMiami2_ARFix.log").c_str(), "w");
    Log("HotlineMiami2_ARFix 1.1.0 (Linux)");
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
