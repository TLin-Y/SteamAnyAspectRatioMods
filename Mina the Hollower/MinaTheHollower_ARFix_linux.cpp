#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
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
#include <string>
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
.att_syntax prefix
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
        if (info.st_mtim.tv_sec == lastWrite.tv_sec && info.st_mtim.tv_nsec == lastWrite.tv_nsec)
            return false;
        lastWrite = info.st_mtim;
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
    struct Symbol
    {
        uint64_t value;
        uint64_t size;
        std::string name;
    };

    uintptr_t bias = 0;
    uintptr_t begin = UINTPTR_MAX;
    uintptr_t end = 0;
    std::vector<Symbol> symbols;

    int FindMain(dl_phdr_info* info, size_t, void* found)
    {
        if (*static_cast<bool*>(found))
            return 0;
        *static_cast<bool*>(found) = true;
        bias = info->dlpi_addr;
        for (int i = 0; i < info->dlpi_phnum; ++i)
            if (info->dlpi_phdr[i].p_type == PT_LOAD)
            {
                begin = std::min<uintptr_t>(begin, bias + info->dlpi_phdr[i].p_vaddr);
                end = std::max<uintptr_t>(end, bias + info->dlpi_phdr[i].p_vaddr + info->dlpi_phdr[i].p_memsz);
            }
        return 0;
    }

    bool ReadAt(int file, uint64_t offset, void* buffer, size_t size)
    {
        return pread(file, buffer, size, static_cast<off_t>(offset)) == static_cast<ssize_t>(size);
    }

    bool LoadSymbols(const char* path)
    {
        const int file = open(path, O_RDONLY);
        if (file < 0)
            return false;
        Elf64_Ehdr header{};
        std::vector<Elf64_Shdr> sections;
        bool ok = ReadAt(file, 0, &header, sizeof header) && std::memcmp(header.e_ident, ELFMAG, SELFMAG) == 0
            && header.e_ident[EI_CLASS] == ELFCLASS64;
        if (ok)
        {
            sections.resize(header.e_shnum);
            ok = ReadAt(file, header.e_shoff, sections.data(), sections.size() * sizeof(Elf64_Shdr));
        }
        for (size_t i = 0; ok && i < sections.size(); ++i)
        {
            if (sections[i].sh_type != SHT_SYMTAB || sections[i].sh_link >= sections.size())
                continue;
            const Elf64_Shdr& strings = sections[sections[i].sh_link];
            std::vector<Elf64_Sym> table(sections[i].sh_size / sizeof(Elf64_Sym));
            std::vector<char> names(strings.sh_size + 1);
            if (!ReadAt(file, sections[i].sh_offset, table.data(), table.size() * sizeof(Elf64_Sym))
                || !ReadAt(file, strings.sh_offset, names.data(), strings.sh_size))
                break;
            for (const Elf64_Sym& symbol : table)
                if (symbol.st_value && symbol.st_shndx != SHN_UNDEF && symbol.st_name < strings.sh_size)
                    symbols.push_back({ symbol.st_value, symbol.st_size, names.data() + symbol.st_name });
        }
        close(file);
        return !symbols.empty();
    }

    bool Load()
    {
        bool found = false;
        dl_iterate_phdr(FindMain, &found);
        if (!found || begin >= end)
            return false;
        const char* candidates[] = { reinterpret_cast<const char*>(getauxval(AT_EXECFN)), "/proc/self/exe" };
        for (const char* path : candidates)
        {
            symbols.clear();
            if (path && LoadSymbols(path))
                for (const Symbol& symbol : symbols)
                    if (symbol.name == "_ZN4Game6RenderEv")
                        return true;
        }
        return false;
    }

    template<typename T = uint8_t>
    T* Find(const char* name)
    {
        for (const Symbol& symbol : symbols)
            if (symbol.name == name)
                return reinterpret_cast<T*>(bias + symbol.value);
        Log("error", "Symbol %s not found.", name);
        return nullptr;
    }

    struct Function
    {
        uint8_t* begin = nullptr;
        uint8_t* end = nullptr;

        explicit operator bool() const { return begin != nullptr; }
    };

    Function Named(const char* name)
    {
        for (const Symbol& symbol : symbols)
            if (symbol.name == name && symbol.size)
                return { reinterpret_cast<uint8_t*>(bias + symbol.value), reinterpret_cast<uint8_t*>(bias + symbol.value + symbol.size) };
        Log("error", "Function %s not found.", name);
        return {};
    }

    bool Inside(const Function& function, uint64_t address)
    {
        return function && address >= reinterpret_cast<uint64_t>(function.begin) && address < reinterpret_cast<uint64_t>(function.end);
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
            for (uintptr_t hint = (Image::end + 0xFFFF) & ~uintptr_t(0xFFFF); hint < Image::end + 0x40000000 && !nearBlock; hint += 0x100000)
            {
                void* block = mmap(reinterpret_cast<void*>(hint), nearSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (block == MAP_FAILED)
                    continue;
                if (Reachable(reinterpret_cast<void*>(Image::begin), block) && Reachable(reinterpret_cast<void*>(Image::end), block))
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

    template<typename T>
    T* NearCell(const T& value)
    {
        void* memory = Near(sizeof(T));
        return memory ? new (memory) T(value) : nullptr;
    }

    struct Pattern
    {
        uint8_t bytes[48];
        bool known[48];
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

    uint8_t* FindUnique(const Image::Function& function, const char* text)
    {
        const Pattern pattern(text);
        uint8_t* found = nullptr;
        for (uint8_t* p = function.begin; function && p + pattern.length <= function.end; ++p)
            if (pattern.At(p))
            {
                if (found)
                    return nullptr;
                found = p;
            }
        return found;
    }

    uint8_t* RipTarget(uint8_t* displacement, size_t bytesAfter = 0)
    {
        int32_t value;
        std::memcpy(&value, displacement, sizeof value);
        return displacement + 4 + bytesAfter + value;
    }

    bool Redirect(uint8_t* displacement, const void* target, size_t bytesAfter = 0)
    {
        const int64_t relative = reinterpret_cast<const uint8_t*>(target) - (displacement + 4 + bytesAfter);
        if (relative < INT32_MIN || relative > INT32_MAX)
            return false;
        const int32_t value = static_cast<int32_t>(relative);
        return Write(displacement, &value, sizeof value);
    }

    struct RipOperand
    {
        uint8_t* displacement;
        uint8_t* end;
    };

    bool RipFloatOperand(uint8_t* p, RipOperand& operand)
    {
        size_t i = 0;
        if (p[i] == 0xF3 || p[i] == 0x66)
            ++i;
        if ((p[i] & 0xF0) == 0x40)
            ++i;
        if (p[i] != 0x0F || (p[i + 1] != 0x10 && p[i + 1] != 0x59) || (p[i + 2] & 0xC7) != 0x05)
            return false;
        operand = { p + i + 3, p + i + 7 };
        return true;
    }

    size_t PrologueLength(const uint8_t* p)
    {
        if (p[0] >= 0x50 && p[0] <= 0x57)
            return 1;
        if (p[0] == 0x41 && p[1] >= 0x50 && p[1] <= 0x57)
            return 2;
        if (p[0] == 0x48 && p[1] == 0x81 && p[2] == 0xEC)
            return 7;
        if (p[0] == 0x48 && p[1] == 0x83 && p[2] == 0xEC)
            return 4;
        if ((p[0] & 0xF0) == 0x40 && (p[1] == 0x89 || p[1] == 0x8B) && p[2] >= 0xC0)
            return 3;
        return 0;
    }

    using Callback = void (*)(HookContext&);
    constexpr size_t maxHooks = 16;
    Callback callbacks[maxHooks]{};
    uint8_t* resumes[maxHooks]{};
    size_t hookCount = 0;

    bool Hook(uint8_t* site, size_t patchLength, Callback callback, size_t copiedLength = 0)
    {
        if (hookCount == maxHooks || patchLength < 5 || copiedLength > patchLength)
            return false;
        auto* entry = static_cast<uint8_t*>(Near(32));
        auto* resume = static_cast<uint8_t*>(Near(copiedLength + 5));
        if (!entry || !resume)
            return false;
        const uint8_t entryCode[] = { 0x48, 0x8D, 0x64, 0x24, 0x80, 0x68, 0, 0, 0, 0, 0xFF, 0x25, 0, 0, 0, 0 };
        std::memcpy(entry, entryCode, sizeof entryCode);
        const uint32_t index = static_cast<uint32_t>(hookCount);
        std::memcpy(entry + 6, &index, sizeof index);
        const auto stub = reinterpret_cast<uint64_t>(&AarCommonStub);
        std::memcpy(entry + sizeof entryCode, &stub, sizeof stub);

        std::memcpy(resume, site + (patchLength - copiedLength), copiedLength);
        resume[copiedLength] = 0xE9;
        const int32_t back = static_cast<int32_t>((site + patchLength) - (resume + copiedLength + 5));
        std::memcpy(resume + copiedLength + 1, &back, sizeof back);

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
            return false;
        }
        ++hookCount;
        return true;
    }

    bool HookEntry(uint8_t* function, Callback callback)
    {
        size_t length = 0;
        while (length < 5)
        {
            const size_t next = PrologueLength(function + length);
            if (!next)
                return false;
            length += next;
        }
        return Hook(function, length, callback, length);
    }

    float& Single(HookContext& context, int index)
    {
        return *reinterpret_cast<float*>(&context.xmm[index].low);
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

    Cells* cells = nullptr;
    int* viewWidth = nullptr;
    int* viewHeight = nullptr;
    int* bufferWidth = nullptr;
    int* bufferHeight = nullptr;
    int* pixelScaleLimit = nullptr;
    uint8_t** window = nullptr;
    int32_t createFields = 0;
    int32_t checkFields = 0;
    uint8_t* createResume = nullptr;
    uint8_t* checkRebuild = nullptr;
    uint8_t* checkKeep = nullptr;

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

    Layout WindowLayout(int32_t fields)
    {
        const auto* size = reinterpret_cast<const int*>(*window + fields);
        return Compute(size[0], size[1]);
    }

    void OnCreate(HookContext& context)
    {
        const Layout layout = WindowLayout(createFields);
        *viewWidth = layout.viewWidth;
        *viewHeight = layout.viewHeight;
        cells->viewWidth = static_cast<float>(layout.viewWidth);
        cells->viewHeight = static_cast<float>(layout.viewHeight);
        context.r12 = static_cast<uint32_t>(layout.targetWidth);
        context.r15 = static_cast<uint32_t>(layout.targetHeight);
        context.rax = static_cast<uint32_t>(layout.scale << 4);
        context.slot = reinterpret_cast<uint64_t>(createResume);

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
        context.slot = reinterpret_cast<uint64_t>(same ? checkKeep : checkRebuild);
    }

    bool Install()
    {
        viewWidth = Image::Find<int>("_ZN10ycRenderer13s_screenWidthE");
        viewHeight = Image::Find<int>("_ZN10ycRenderer14s_screenHeightE");
        bufferWidth = Image::Find<int>("_ZN12_GLOBAL__N_113s_bufferWidthE");
        bufferHeight = Image::Find<int>("_ZN12_GLOBAL__N_114s_bufferHeightE");
        pixelScaleLimit = Image::Find<int>("_ZN12_GLOBAL__N_116s_bufferIntScaleE");
        window = Image::Find<uint8_t*>("_ZN10ycRenderer12s_mainWindowE");
        const auto* scale = Image::Find<float>("_ZN10ycRenderer9s_scale2DE");
        const auto create = Image::Named("_ZN4Game9PreUpdateEf");
        const auto check = Image::Named("_ZN4Game6RenderEv");
        cells = Code::NearCell(Cells{});
        if (!viewWidth || !viewHeight || !bufferWidth || !bufferHeight || !pixelScaleLimit || !window || !scale || !create || !check || !cells)
            return false;

        uint8_t* createSite = Code::FindUnique(create, "41 89 C4 41 C1 E4 08 C1 E0 04 44 8D 3C C0");
        uint8_t* createFit = Code::FindUnique(create, "8B 88 ?? ?? ?? ?? 8B 80 ?? ?? ?? ?? C1 E9 08");
        uint8_t* checkSite = Code::FindUnique(check, "89 C1 C1 E1 08 39 0D ?? ?? ?? ?? 75 ?? C1 E0 04 8D 04 C0 39 05 ?? ?? ?? ?? 0F 84");
        uint8_t* checkFit = Code::FindUnique(check, "8B 48 ?? 8B 40 ?? C1 E9 08 48 69 C0 39 8E E3 38");
        if (!createSite || !createFit || !checkSite || !checkFit || Code::RipTarget(checkSite + 7) != reinterpret_cast<uint8_t*>(bufferWidth))
        {
            Log("error", "Canvas: game code not found (create %d/%d, check %d/%d).", createSite != nullptr, createFit != nullptr,
                checkSite != nullptr, checkFit != nullptr);
            return false;
        }
        std::memcpy(&createFields, createFit + 2, sizeof createFields);
        checkFields = static_cast<int8_t>(checkFit[2]);
        createResume = createSite + 14;
        checkRebuild = checkSite + 13 + static_cast<int8_t>(checkSite[12]);
        checkKeep = Code::RipTarget(checkSite + 27);

        for (uint8_t* p = createSite; p + 16 < create.end; ++p)
        {
            Code::RipOperand load, multiply;
            if (Code::RipFloatOperand(p, load) && p[1] == 0x0F && p[2] == 0x10 && Code::RipTarget(load.displacement) == reinterpret_cast<const uint8_t*>(scale)
                && Code::RipFloatOperand(load.end, multiply) && *reinterpret_cast<float*>(Code::RipTarget(multiply.displacement)) == 256.0f
                && Code::Redirect(multiply.displacement, &cells->viewWidth))
            {
                Log("info", "Canvas: pixel rounding follows the canvas width.");
                break;
            }
        }

        if (!Code::Hook(createSite, 14, OnCreate) || !Code::Hook(checkSite, 13, OnCheck))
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
    int32_t widthField = 0;
    int32_t heightField = 0;
    int8_t cameraBase = 0;
    int8_t savedOffset = 0;
    uint8_t* resume = nullptr;

    void OnStore(HookContext& context)
    {
        auto* camera = reinterpret_cast<uint8_t*>(context.rbx) + cameraBase;
        *reinterpret_cast<float*>(camera + widthField) *= static_cast<float>(Canvas::designWidth) / *Canvas::viewWidth;
        *reinterpret_cast<float*>(camera + heightField) *= static_cast<float>(Canvas::designHeight) / *Canvas::viewHeight;
        const uint32_t saved = *reinterpret_cast<uint32_t*>(context.Rsp() + savedOffset);
        context.rax = saved;
        *reinterpret_cast<uint32_t*>(context.r15 + 8) = saved;
        context.slot = reinterpret_cast<uint64_t>(resume);
    }

    bool Install()
    {
        const auto function = Image::Named("_ZN10GameCamera12UpdateMatrixEf");
        const auto ortho = Image::Named("_ZN8ycCamera7OrthoLHEffff");
        if (!function || !ortho)
            return false;
        uint8_t* call = Code::FindUnique(function, "48 8D 7B ?? F3 0F 59 CB F3 0F 59 C3 F3 0F 59 C2 F3 0F 59 08 F3 0F 10 93 ?? ?? ?? ?? F3 0F 10 9B ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 44 24 ?? 41 89 47 08");
        if (!call || Code::RipTarget(call + 37) != ortho.begin)
        {
            Log("warn", "Logic view: code not found, game logic uses the full view.");
            return false;
        }
        std::vector<int32_t> fields;
        for (uint8_t* p = ortho.begin; p + 8 < ortho.end; ++p)
            if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x11 && p[3] == 0x83)
            {
                int32_t field;
                std::memcpy(&field, p + 4, sizeof field);
                fields.push_back(field);
            }
        if (fields.size() < 2 || fields[fields.size() - 1] != fields[fields.size() - 2] + 4)
        {
            Log("warn", "Logic view: unexpected camera code, game logic uses the full view.");
            return false;
        }
        widthField = fields[fields.size() - 2];
        heightField = fields[fields.size() - 1];
        cameraBase = static_cast<int8_t>(call[3]);
        savedOffset = static_cast<int8_t>(call[44]);
        resume = call + 49;
        if (!Code::Hook(call + 41, 8, OnStore))
        {
            Log("warn", "Logic view: hook failed, game logic uses the full view.");
            return false;
        }
        Log("info", "Logic view: game logic sees the 16:9 camera (fields +%X/+%X).", cameraBase + widthField, cameraBase + heightField);
        return true;
    }
}

namespace DrawArea
{
    bool Install()
    {
        const auto function = Image::Named("_ZN14FlybyCinematicC2EP8ycEntity");
        const auto* scale = Image::Find<float>("_ZN10ycRenderer9s_scale2DE");
        uint8_t* site = function ? Code::FindUnique(function, "F3 0F 10 05 ?? ?? ?? ?? F3 0F 59 05 ?? ?? ?? ??") : nullptr;
        if (!site || Code::RipTarget(site + 4) != reinterpret_cast<const uint8_t*>(scale)
            || *reinterpret_cast<float*>(Code::RipTarget(site + 12)) != static_cast<float>(Canvas::designHeight)
            || !Code::Redirect(site + 12, &Canvas::cells->viewHeight))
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
        const auto function = Image::Named("_ZN10GameCamera11ApplyBoundsER6ycVec3Rf");
        if (!function)
            return false;
        std::vector<std::pair<uint8_t*, const int*>> reads;
        for (uint8_t* p = function.begin; p + 8 < function.end; ++p)
        {
            uint8_t* displacement = nullptr;
            if (p[0] == 0x8B && (p[1] & 0xC7) == 0x05)
                displacement = p + 2;
            else if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x10 && (p[3] & 0xC7) == 0x05)
                displacement = p + 4;
            if (!displacement)
                continue;
            const uint8_t* target = Code::RipTarget(displacement);
            if (target == reinterpret_cast<uint8_t*>(Canvas::viewWidth))
                reads.push_back({ displacement, &Canvas::cells->roomWidth });
            else if (target == reinterpret_cast<uint8_t*>(Canvas::viewHeight))
                reads.push_back({ displacement, &Canvas::cells->roomHeight });
        }
        if (reads.size() != 4)
        {
            Log("warn", "Room clamp: code not found, small rooms may show black outside the room.");
            return false;
        }
        for (const auto& read : reads)
            Code::Redirect(read.first, read.second);
        Log("info", "Room clamp: rooms are framed as in 16:9.");
        return true;
    }
}

namespace RoomEdge
{
    bool CentreAxis(const Image::Function& function, const char* branch, const char* small, const uint8_t (&centre)[8])
    {
        uint8_t* test = Code::FindUnique(function, branch);
        if (!test)
            return false;
        uint8_t* jump = test + 7;
        uint8_t* target = jump + 2 + static_cast<int8_t>(jump[1]);
        if (!Code::Pattern(small).At(target))
            return false;
        const uint8_t always = 0xEB;
        return Code::Write(target + 6, centre, sizeof centre) && Code::Write(jump, &always, 1);
    }

    bool Install()
    {
        const auto function = Image::Named("_ZN10GameCamera11ApplyBoundsER6ycVec3Rf");
        constexpr uint8_t centreX[8] = { 0x0F, 0x28, 0xEC, 0x0F, 0x1F, 0x44, 0x00, 0x00 };
        constexpr uint8_t centreY[8] = { 0x0F, 0x28, 0xD1, 0x0F, 0x1F, 0x44, 0x00, 0x00 };
        if (!function || !CentreAxis(function, "F6 83 ?? ?? ?? ?? 01 75", "F3 0F 10 64 24 ?? F3 0F 5C E1 F3 0F 58 EC", centreX)
            || !CentreAxis(function, "F6 83 ?? ?? ?? ?? 02 75", "F3 0F 10 4C 24 ?? F3 0F 5C C8 F3 0F 58 D1", centreY))
        {
            Log("warn", "Room edge: camera clamp not found, the camera may jump in rooms smaller than the screen.");
            return false;
        }
        Log("info", "Room edge: rooms smaller than the screen are centred.");
        return true;
    }

    bool InstallMargin()
    {
        const auto function = Image::Named("_ZN5WorldC2EP13GamestateDescb");
        uint8_t* site = function ? Code::FindUnique(function, "48 B8 00 00 00 00 CD CC CC BF 48 89 ?? 64 01 00 00") : nullptr;
        const uint32_t zero = 0;
        if (!site || !Code::Write(site + 6, &zero, sizeof zero))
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

    struct Cells
    {
        float height = Canvas::designHeight;
        float negativeHeight = -static_cast<float>(Canvas::designHeight);
        float menuSlide = designMenuSlide;
    };

    struct alignas(16) Vector
    {
        float lanes[4];
    };

    enum class Anchoring { Design, ScreenBottom, ScreenTop };

    Cells* cells = nullptr;
    std::vector<Vector*> vectors;
    Image::Function hudSetup;
    Image::Function pauseMenu;
    const float* scale = nullptr;

    void UseHeight(Anchoring anchoring)
    {
        const int extra = *Canvas::viewHeight - Canvas::designHeight;
        const int height = anchoring == Anchoring::ScreenBottom ? Canvas::designHeight + extra
            : anchoring == Anchoring::ScreenTop ? Canvas::designHeight - extra : Canvas::designHeight;
        cells->height = static_cast<float>(height);
        cells->negativeHeight = -static_cast<float>(height);
        for (Vector* vector : vectors)
            vector->lanes[1] = cells->negativeHeight;
    }

    void OnPlayerHudEntry(HookContext&)
    {
        UseHeight(Anchoring::ScreenBottom);
        cells->menuSlide = designMenuSlide - static_cast<float>(*Canvas::viewHeight - Canvas::designHeight);
    }

    void OnBottomEntry(HookContext&)
    {
        UseHeight(Anchoring::ScreenBottom);
    }

    void OnCounterEntry(HookContext& context)
    {
        const uint64_t caller = *reinterpret_cast<uint64_t*>(context.Rsp());
        UseHeight(Image::Inside(hudSetup, caller) ? Anchoring::ScreenBottom
            : Image::Inside(pauseMenu, caller) ? Anchoring::ScreenTop : Anchoring::Design);
    }

    bool LoadsScaleBefore(uint8_t* at)
    {
        for (uint8_t* p = at - 48; p < at; ++p)
        {
            Code::RipOperand operand;
            if (Code::RipFloatOperand(p, operand) && Code::RipTarget(operand.displacement) == reinterpret_cast<const uint8_t*>(scale))
                return true;
        }
        return false;
    }

    int RedirectHeights(const Image::Function& function, bool needScale)
    {
        int moved = 0;
        for (uint8_t* p = function.begin; p + 8 < function.end; ++p)
        {
            Code::RipOperand operand;
            if (!Code::RipFloatOperand(p, operand) || p[0] != 0xF3)
                continue;
            const float value = *reinterpret_cast<float*>(Code::RipTarget(operand.displacement));
            const bool positive = value == static_cast<float>(Canvas::designHeight);
            if (!positive && value != -static_cast<float>(Canvas::designHeight))
                continue;
            if (needScale && !LoadsScaleBefore(p))
                continue;
            if (Code::Redirect(operand.displacement, positive ? &cells->height : &cells->negativeHeight))
                ++moved;
        }
        return moved;
    }

    int RedirectVectors(const Image::Function& function, float x)
    {
        int moved = 0;
        for (uint8_t* p = function.begin; p + 7 < function.end; ++p)
        {
            if (p[0] != 0x0F || p[1] != 0x59 || (p[2] & 0xC7) != 0x05)
                continue;
            const auto* lanes = reinterpret_cast<const float*>(Code::RipTarget(p + 3));
            if (lanes[0] != x || lanes[1] != -static_cast<float>(Canvas::designHeight))
                continue;
            Vector copy;
            std::memcpy(copy.lanes, lanes, sizeof copy.lanes);
            Vector* cell = Code::NearCell(copy);
            if (cell && Code::Redirect(p + 3, cell))
            {
                vectors.push_back(cell);
                ++moved;
            }
        }
        return moved;
    }

    struct Element
    {
        const char* name;
        const char* symbol;
        bool needScale;
        float vectorX;
        Code::Callback entry;
    };

    bool InstallSlide()
    {
        const auto function = Image::Named("_ZN9PauseMenu20UpdateSlideTransformEf");
        int found = 0;
        for (uint8_t* p = function.begin; function && p + 8 < function.end; ++p)
        {
            Code::RipOperand operand;
            if (Code::RipFloatOperand(p, operand) && p[0] == 0xF3 && *reinterpret_cast<float*>(Code::RipTarget(operand.displacement)) == designMenuSlide
                && LoadsScaleBefore(p) && Code::Redirect(operand.displacement, &cells->menuSlide))
                ++found;
        }
        return found > 0;
    }

    bool Install()
    {
        scale = Image::Find<float>("_ZN10ycRenderer9s_scale2DE");
        hudSetup = Image::Named("_ZN9PlayerHUDC2EP8ycEntity");
        pauseMenu = Image::Named("_ZN10StatusMenu5SetupEv");
        cells = Code::NearCell(Cells{});
        if (!scale || !hudSetup || !cells)
        {
            Log("warn", "HUD edge: player HUD code not found, HUD stays in the 16:9 area.");
            return false;
        }
        if (!pauseMenu)
            Log("warn", "HUD edge: pause menu not found, its counters keep the 16:9 layout.");

        constexpr float noVector = 0.0f;
        const Element elements[] = {
            { "health bar and weapons", "_ZN9PlayerHUD6UpdateEP20ycUpdateQueueContext", true, noVector, OnPlayerHudEntry },
            { "health bar frame", "_ZN9PlayerHUDC2EP8ycEntity", false, 0.5f, OnBottomEntry },
            { "money", "_ZN14PlayerHUDMoneyC2EP8ycEntityP12ycRenderPassi", false, noVector, OnCounterEntry },
            { "experience", "_ZN16PlayerHUDLevelUpC2EP8ycEntity", false, noVector, OnCounterEntry },
            { "experience position", "_ZN16PlayerHUDLevelUp14OffsetPositionE6ycVec3", false, 0.5f, OnCounterEntry },
            { "equipment", "_ZN9PlayerHUD18UpdateEquipmentPosEv", false, -static_cast<float>(Canvas::designWidth), OnBottomEntry },
        };
        int moved = 0;
        for (const Element& element : elements)
        {
            const auto function = Image::Named(element.symbol);
            if (!function || !Code::HookEntry(function.begin, element.entry))
            {
                Log("warn", "HUD edge: %s not found, stays in the 16:9 area.", element.name);
                continue;
            }
            int sites = RedirectHeights(function, element.needScale);
            if (element.vectorX != noVector)
                sites += RedirectVectors(function, element.vectorX);
            if (sites > 0)
                ++moved;
            else
                Log("warn", "HUD edge: %s layout not recognised, stays in the 16:9 area.", element.name);
        }
        if (moved > 0 && !InstallSlide())
            Log("warn", "HUD edge: pause menu slide not found, the pause menu may slide in from inside the screen.");
        Log("info", "HUD edge: %d/%zu elements follow the screen edge (menus keep 16:9).", moved, std::size(elements));
        return moved > 0;
    }
}

namespace HudBar
{
    constexpr float offscreenY = -10000.0f;
    uint8_t* resume = nullptr;

    void OnPlace(HookContext& context)
    {
        auto* position = reinterpret_cast<float*>(context.rbp + 0x19C);
        const uint64_t placed = context.rax;
        std::memcpy(position, &placed, sizeof(float));
        position[1] = offscreenY;
        context.slot = reinterpret_cast<uint64_t>(resume);
    }

    bool Install()
    {
        const auto function = Image::Named("_ZN9PlayerHUDC2EP8ycEntity");
        uint8_t* site = function ? Code::FindUnique(function, "49 8B 45 ?? 48 89 85 9C 01 00 00 C7 85 A4 01 00 00 00 00 80 3F") : nullptr;
        if (site)
            resume = site + 11;
        if (!site || !Code::Hook(site + 4, 7, OnPlace))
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
    const bool game = Image::Load();
    if (!game && !std::strstr(reinterpret_cast<const char*>(getauxval(AT_EXECFN)) ?: "", "MinaTheHollower"))
        return;
    const std::string folder = ModuleFolder();
    logFile = std::fopen((folder + "/MinaTheHollower_ARFix.log").c_str(), "w");
    Log("info", "Mina the Hollower Any Aspect Ratio fix 1.1.0 (Linux) loaded.");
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
    if (!game)
    {
        Log("error", "Game image or its symbols not found.");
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

extern "C" void AarDispatch(HookContext* context)
{
    const uint64_t index = context->slot;
    if (index >= Code::maxHooks || !Code::callbacks[index])
        return;
    context->slot = reinterpret_cast<uint64_t>(Code::resumes[index]);
    Code::callbacks[index](*context);
}
