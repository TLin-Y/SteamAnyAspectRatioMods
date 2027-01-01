#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

struct HookContext
{
    uint32_t edi, esi, ebp, unusedEsp, ebx, edx, ecx, eax;
    uint32_t flags;
    uint32_t slot;

    uint32_t Esp() const { return reinterpret_cast<uint32_t>(&slot) + 4; }
};

extern "C" __attribute__((visibility("hidden"), cdecl)) void AarDispatch(HookContext* context);
extern "C" void AarCommonStub();

asm(R"(
.intel_syntax noprefix
.text
.globl AarCommonStub
.hidden AarCommonStub
AarCommonStub:
    pushfd
    pushad
    mov ebx, esp
    sub esp, 512
    and esp, -16
    fxsave [esp]
    mov esi, esp
    sub esp, 12
    push ebx
    call AarDispatch
    add esp, 16
    fxrstor [esi]
    mov esp, ebx
    popad
    popfd
    ret
.att_syntax prefix
)");

namespace
{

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

std::string fixFolder;

struct Settings
{
    bool enabled = true;
    int width = 0;
    int height = 0;
    double fov = 1.0;
    bool scanlines = true;
    int layout = 2;
} settings;

std::string IniPath() { return fixFolder + "/HotlineMiami_ARFix.ini"; }

double ClampedFov(double value) { return std::isfinite(value) ? std::clamp(value, 1.0, 3.0) : 1.0; }

std::string Trim(const std::string& text)
{
    const size_t start = text.find_first_not_of(" \t\r\n");
    const size_t end = text.find_last_not_of(" \t\r\n");
    return start == std::string::npos ? "" : text.substr(start, end - start + 1);
}

void ReadConfig(bool liveOnly)
{
    FILE* file = std::fopen(IniPath().c_str(), "r");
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
        const bool flag = value == "true" || value == "1";
        if (section == "View" && key == "FOV")
            read.fov = std::strtod(value.c_str(), nullptr);
        else if (section == "View" && key == "Scanlines")
            read.scanlines = flag;
        else if (section == "HUD" && key == "Layout")
            read.layout = std::atoi(value.c_str());
        else if (section == "AspectRatio" && key == "Enabled")
            read.enabled = flag;
        else if (section == "Resolution" && key == "Width")
            read.width = std::atoi(value.c_str());
        else if (section == "Resolution" && key == "Height")
            read.height = std::atoi(value.c_str());
    }
    std::fclose(file);
    read.fov = ClampedFov(read.fov);
    read.layout = std::clamp(read.layout, 0, 2);
    if (read.fov != settings.fov) Log("FOV %g", read.fov);
    if (read.scanlines != settings.scanlines) Log("Scanlines %d", read.scanlines);
    if (read.layout != settings.layout) Log("HUD layout %d", read.layout);
    settings.fov = read.fov;
    settings.scanlines = read.scanlines;
    settings.layout = read.layout;
    if (liveOnly)
        return;
    settings.enabled = read.enabled;
    settings.width = read.width;
    settings.height = read.height;
    Log("Enabled %d, Resolution %dx%d", settings.enabled, settings.width, settings.height);
}

namespace LiveConfig
{
    double nextCheck = 0;
    timespec lastWrite{};

    void Poll()
    {
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        const double seconds = now.tv_sec + now.tv_nsec / 1e9;
        if (seconds < nextCheck)
            return;
        nextCheck = seconds + 1.0;
        struct stat info{};
        if (stat(IniPath().c_str(), &info) != 0)
            return;
        if (info.st_mtim.tv_sec == lastWrite.tv_sec && info.st_mtim.tv_nsec == lastWrite.tv_nsec)
            return;
        const bool first = lastWrite.tv_sec == 0 && lastWrite.tv_nsec == 0;
        lastWrite = info.st_mtim;
        if (!first)
            ReadConfig(true);
    }
}

namespace Image
{
    struct Symbol
    {
        uint32_t value;
        uint32_t size;
        std::string name;
    };

    uintptr_t bias = 0;
    std::vector<Symbol> symbols;

    int FindMain(dl_phdr_info* info, size_t, void* found)
    {
        if (*static_cast<bool*>(found))
            return 0;
        *static_cast<bool*>(found) = true;
        bias = info->dlpi_addr;
        return 0;
    }

    bool ReadAt(int file, uint32_t offset, void* buffer, size_t size)
    {
        return pread(file, buffer, size, static_cast<off_t>(offset)) == static_cast<ssize_t>(size);
    }

    bool LoadSymbols(const char* path)
    {
        const int file = open(path, O_RDONLY);
        if (file < 0)
            return false;
        Elf32_Ehdr header{};
        std::vector<Elf32_Shdr> sections;
        bool ok = ReadAt(file, 0, &header, sizeof header) && std::memcmp(header.e_ident, ELFMAG, SELFMAG) == 0
            && header.e_ident[EI_CLASS] == ELFCLASS32;
        if (ok)
        {
            sections.resize(header.e_shnum);
            ok = ReadAt(file, header.e_shoff, sections.data(), sections.size() * sizeof(Elf32_Shdr));
        }
        for (size_t i = 0; ok && i < sections.size(); ++i)
        {
            if (sections[i].sh_type != SHT_SYMTAB || sections[i].sh_link >= sections.size())
                continue;
            const Elf32_Shdr& strings = sections[sections[i].sh_link];
            std::vector<Elf32_Sym> table(sections[i].sh_size / sizeof(Elf32_Sym));
            std::vector<char> names(strings.sh_size + 1);
            if (!ReadAt(file, sections[i].sh_offset, table.data(), table.size() * sizeof(Elf32_Sym))
                || !ReadAt(file, strings.sh_offset, names.data(), strings.sh_size))
                break;
            for (const Elf32_Sym& symbol : table)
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
        if (!found)
            return false;
        const char* candidates[] = { reinterpret_cast<const char*>(getauxval(AT_EXECFN)), "/proc/self/exe" };
        for (const char* path : candidates)
        {
            symbols.clear();
            if (path && LoadSymbols(path))
                for (const Symbol& symbol : symbols)
                    if (symbol.name == "_ZN11RoomManager12ActivateViewEi")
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
        Log("Symbol %s not found", name);
        return nullptr;
    }

    struct Function
    {
        uint8_t* begin = nullptr;
        uint8_t* end = nullptr;

        explicit operator bool() const { return begin != nullptr; }
        bool Contains(const void* address) const { return address >= begin && address < end; }
    };

    Function Named(const char* name)
    {
        for (const Symbol& symbol : symbols)
            if (symbol.name == name && symbol.size)
                return { reinterpret_cast<uint8_t*>(bias + symbol.value), reinterpret_cast<uint8_t*>(bias + symbol.value + symbol.size) };
        Log("Function %s not found", name);
        return {};
    }
}

namespace Code
{
    constexpr size_t blockSize = 0x4000;
    uint8_t* block = nullptr;
    size_t used = 0;

    bool Write(void* target, const void* bytes, size_t length)
    {
        const long page = sysconf(_SC_PAGESIZE);
        const uintptr_t start = reinterpret_cast<uintptr_t>(target) & ~static_cast<uintptr_t>(page - 1);
        const size_t span = reinterpret_cast<uintptr_t>(target) + length - start;
        if (mprotect(reinterpret_cast<void*>(start), span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
            return false;
        std::memcpy(target, bytes, length);
        mprotect(reinterpret_cast<void*>(start), span, PROT_READ | PROT_EXEC);
        return true;
    }

    uint8_t* Allocate(size_t size)
    {
        if (!block)
        {
            void* memory = mmap(nullptr, blockSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (memory == MAP_FAILED)
                return nullptr;
            block = static_cast<uint8_t*>(memory);
        }
        const size_t aligned = (used + 15) & ~size_t(15);
        if (aligned + size > blockSize)
            return nullptr;
        used = aligned + size;
        return block + aligned;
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

    uint8_t* FindOnce(const char* name, const Image::Function& function, const char* text)
    {
        const Pattern pattern(text);
        std::vector<uint8_t*> hits;
        for (uint8_t* p = function.begin; function && p + pattern.length <= function.end; ++p)
            if (pattern.At(p))
                hits.push_back(p);
        if (hits.size() == 1)
            return hits[0];
        Log("%s: %u matches", name, static_cast<unsigned>(hits.size()));
        return nullptr;
    }

    template<typename T> T Read(const uint8_t* at) { T value; std::memcpy(&value, at, sizeof(T)); return value; }

    uint8_t* CallTarget(uint8_t* call) { return call + 5 + Read<int32_t>(call + 1); }

    size_t PrologueLength(const uint8_t* p)
    {
        if (p[0] >= 0x50 && p[0] <= 0x57)
            return 1;
        if (p[0] == 0x89 && p[1] == 0xE5)
            return 2;
        if (p[0] == 0x83 && p[1] == 0xEC)
            return 3;
        if (p[0] == 0x81 && p[1] == 0xEC)
            return 6;
        if (p[0] == 0x8B && (p[1] & 0xC7) == 0x45)
            return 3;
        return 0;
    }

    using Callback = void (*)(HookContext&);
    constexpr size_t maxHooks = 24;
    Callback callbacks[maxHooks]{};
    uint8_t* resumes[maxHooks]{};
    size_t hookCount = 0;

    bool Hook(uint8_t* site, size_t patchLength, Callback callback, size_t copiedLength)
    {
        if (!site || hookCount == maxHooks || patchLength < 5 || copiedLength > patchLength)
            return false;
        uint8_t* entry = Allocate(10);
        uint8_t* resume = Allocate(copiedLength + 5);
        if (!entry || !resume)
            return false;
        entry[0] = 0x68;
        const uint32_t index = hookCount;
        std::memcpy(entry + 1, &index, 4);
        entry[5] = 0xE9;
        const int32_t toStub = static_cast<int32_t>(reinterpret_cast<uint8_t*>(&AarCommonStub) - (entry + 10));
        std::memcpy(entry + 6, &toStub, 4);

        std::memcpy(resume, site + (patchLength - copiedLength), copiedLength);
        resume[copiedLength] = 0xE9;
        const int32_t back = static_cast<int32_t>((site + patchLength) - (resume + copiedLength + 5));
        std::memcpy(resume + copiedLength + 1, &back, 4);

        uint8_t patch[16];
        std::memset(patch, 0x90, sizeof patch);
        patch[0] = 0xE9;
        const int32_t to = static_cast<int32_t>(entry - (site + 5));
        std::memcpy(patch + 1, &to, 4);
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
        while (function && length < 5)
        {
            const size_t next = PrologueLength(function + length);
            if (!next)
                return false;
            length += next;
        }
        return Hook(function, length, callback, length);
    }

    double* Doubles(const HookContext& context) { return reinterpret_cast<double*>(context.Esp() + 4); }
}

namespace App
{
    uint8_t** instance = nullptr;
    constexpr uint32_t windowWidthField = 0x1C4;
    constexpr uint32_t windowHeightField = 0x1C8;
    constexpr uint32_t renderWidthField = 0x3C0;
    constexpr uint32_t renderHeightField = 0x3C4;
    constexpr uint32_t surfaceManagerField = 0x394;
    constexpr uint32_t surfaceTargetField = 0x5CC;

    uint8_t* Ptr() { return instance ? *instance : nullptr; }
    int& Field(uint32_t offset) { return *reinterpret_cast<int*>(Ptr() + offset); }
    int RenderWidth() { return Field(renderWidthField); }
    int RenderHeight() { return Field(renderHeightField); }

    bool DrawingToScreen()
    {
        auto* app = Ptr();
        if (!app)
            return false;
        auto* manager = *reinterpret_cast<uint8_t**>(app + surfaceManagerField);
        return manager && *reinterpret_cast<uint32_t*>(manager + surfaceTargetField) == 0;
    }

    bool CheckFields()
    {
        const auto width = Image::Named("_ZNK11Application20GetRenderTargetWidthEv");
        const auto height = Image::Named("_ZNK11Application21GetRenderTargetHeightEv");
        const auto reset = Image::Named("_ZN14SurfaceManager17ResetRenderTargetEv");
        const auto gmlReset = Image::Named("_ZN3gml20surface_reset_targetEv");
        instance = Image::Find<uint8_t*>("_ZN11Application10m_instanceE");
        const bool ok = instance && Code::FindOnce("Render width getter", width, "8B 80 C0 03 00 00 5D C3")
            && Code::FindOnce("Render height getter", height, "8B 80 C4 03 00 00 5D C3")
            && Code::FindOnce("Surface reset", reset, "83 BB CC 05 00 00 00")
            && Code::FindOnce("Surface manager", gmlReset, "8B 80 94 03 00 00");
        if (!ok)
            Log("Application fields: layout mismatch");
        return ok;
    }
}

namespace Room
{
    uintptr_t widthGlobal = 0;
    uintptr_t heightGlobal = 0;

    double Number(uintptr_t global)
    {
        auto* variant = *reinterpret_cast<uint8_t**>(global + 4);
        if (!variant)
            return 0;
        const auto type = *reinterpret_cast<uint32_t*>(variant + 4);
        if (type == 1) return *reinterpret_cast<int*>(variant + 8);
        if (type == 0) return *reinterpret_cast<double*>(variant + 8);
        return 0;
    }

    double Width() { return Number(widthGlobal); }
    double Height() { return Number(heightGlobal); }

    bool Find()
    {
        widthGlobal = reinterpret_cast<uintptr_t>(Image::Find("_ZN3gml10room_widthE"));
        heightGlobal = reinterpret_cast<uintptr_t>(Image::Find("_ZN3gml11room_heightE"));
        return widthGlobal && heightGlobal;
    }
}

namespace RenderSize
{
    bool Install()
    {
        const auto function = Image::Named("_Z28GetNearestResolutionInAspectiifRiS_");
        uint8_t* body = Code::FindOnce("Render size fit", function,
            "8B 45 08 8B 55 14 89 02 89 45 FC DB 45 FC D8 75 10 D8 05 ?? ?? ?? ?? D9 5D F8 F3 0F 2C 55 F8 8B 45 18 89 10 C9 C3");
        const uint8_t windowSize[] = { 0x8B, 0x45, 0x08, 0x8B, 0x55, 0x14, 0x89, 0x02, 0x8B, 0x45, 0x0C, 0x8B, 0x55, 0x18, 0x89, 0x02, 0xC9, 0xC3 };
        return body && Code::Write(body, windowSize, sizeof windowSize);
    }
}

namespace View
{
    constexpr double DesignWidth = 1200.0 * 1.1377777777777778;
    constexpr double DesignHeight = DesignWidth * 9.0 / 16.0;

    enum Local : int { ViewX = -0xa4, ViewY = -0xa0, ViewW = -0x9c, ViewH = -0x98, PortX = -0xb8, PortW = -0xb0, PortHeightPixels = -0x80,
        PortBottom = -0x94, Scale = -0x88 };

    struct Rect { double x = 0, y = 0, w = 0, h = 0; };

    bool widened = false;
    Rect stockPort;
    Rect viewport;

    struct Visible
    {
        bool valid = false;
        int stockW = 0, stockH = 0;
        int offsetX = 0, offsetY = 0;
        int width = 0, height = 0;
        Rect viewport;
    };
    Visible visible;
    uint32_t serial = 0;

    double& Real(uint32_t ebp, Local at) { return *reinterpret_cast<double*>(ebp + at); }
    int& Int(uint32_t ebp, Local at) { return *reinterpret_cast<int*>(ebp + at); }

    void Widen(uint32_t ebp, double rtW, double rtH)
    {
        int& vx = Int(ebp, ViewX);
        int& vy = Int(ebp, ViewY);
        int& vw = Int(ebp, ViewW);
        int& vh = Int(ebp, ViewH);
        const double unitPx = stockPort.w / vw / settings.fov;
        const double fullW = rtW / unitPx, fullH = rtH / unitPx;
        const double left = vx + vw / 2.0 - fullW / 2, top = vy + vh / 2.0 - fullH / 2;
        const double cx = vx + vw / 2.0, cy = vy + vh / 2.0;
        const double portW = vw * settings.fov / 2, portH = vh * settings.fov / 2;
        const double minX = std::min(0.0, cx - portW), minY = std::min(0.0, cy - portH);
        const double maxX = std::max(Room::Width(), cx + portW), maxY = std::max(Room::Height(), cy + portH);
        const int nx = int(std::floor(std::max(left, minX))), ny = int(std::floor(std::max(top, minY)));
        const int nw = std::max(vw, int(std::ceil(std::min(left + fullW, maxX))) - nx);
        const int nh = std::max(vh, int(std::ceil(std::min(top + fullH, maxY))) - ny);
        viewport = { (nx - left) * unitPx, (ny - top) * unitPx, nw * unitPx, nh * unitPx };
        visible = { true, vw, vh, nx - vx, ny - vy, nw, nh, viewport };
        vx = nx; vy = ny; vw = nw; vh = nh;
    }

    void FitPort(HookContext& context)
    {
        LiveConfig::Poll();
        ++serial;
        const double rtW = App::RenderWidth(), rtH = App::RenderHeight();
        const double k = Real(context.ebp, Scale);
        if (rtW <= 0 || rtH <= 0 || !(k > 0))
            return;
        double& portX = Real(context.ebp, PortX);
        double& portW = Real(context.ebp, PortW);
        double& portH = Real(context.ebp, PortHeightPixels);
        int& portBottom = Int(context.ebp, PortBottom);
        const double topPx = rtH - portBottom - portH;
        const Rect design{ portX, topPx * k, portW, portH * k };
        const double s = std::min(rtW / DesignWidth, rtH / DesignHeight);
        const double ox = (rtW - DesignWidth * s) / 2, oy = (rtH - DesignHeight * s) / 2;
        stockPort = { design.x * s + ox, design.y * s + oy, design.w * s, design.h * s };
        viewport = stockPort;
        widened = std::fabs(design.x) < 1 && std::fabs(design.y) < 1 && std::fabs(design.w - DesignWidth) < 2
            && std::fabs(design.h - DesignHeight) < 2 && Int(context.ebp, ViewW) > 0 && Int(context.ebp, ViewH) > 0;
        if (widened)
            Widen(context.ebp, rtW, rtH);
        else
            visible.valid = false;
        portX = viewport.x * k;
        portW = viewport.w * k;
        portH = viewport.h;
        portBottom = int(std::lround(rtH - viewport.y - viewport.h));
    }

    bool Install()
    {
        const auto function = Image::Named("_ZN11RoomManager12ActivateViewEi");
        uint8_t* site = Code::FindOnce("View port", function,
            "A1 ?? ?? ?? ?? 8B 80 88 03 00 00 89 04 24 E8 ?? ?? ?? ?? A1 ?? ?? ?? ?? 89 04 24 E8 ?? ?? ?? ?? D9 05 ?? ?? ?? ?? DD 45 80 D8 C1 DD 5D 80");
        uint8_t* scale = Code::FindOnce("View scale", function, "DB 45 88 DC 3D ?? ?? ?? ?? DD 9D 78 FF FF FF");
        uint8_t* bottom = Code::FindOnce("View port bottom", function, "DB 45 88 DC 65 80 DD 85 70 FF FF FF DC B5 78 FF FF FF DE E9 DD 9D 70 FF FF FF F2 0F 2C 85 70 FF FF FF 89 85 6C FF FF FF");
        uint8_t* camera = Code::FindOnce("View camera", function, "DB 85 64 FF FF FF D9 5D 80 DB 85 68 FF FF FF");
        if (!site || !scale || !bottom || !camera || Code::Read<uint8_t**>(site + 1) != App::instance
            || std::fabs(**reinterpret_cast<double**>(scale + 5) - DesignWidth) > 1e-3)
        {
            Log("View: layout mismatch");
            return false;
        }
        return Code::Hook(site, 5, FitPort, 5);
    }
}

namespace Hud
{
    struct Canvas
    {
        bool active = false;
        uint32_t serial = 0;
        double left = 0, top = 0, right = 0, bottom = 0;
        double screenLeft = 0, screenTop = 0, screenRight = 0, screenBottom = 0;
    };

    Canvas canvas;
    Image::Function tiled;

    void Ortho(HookContext& context)
    {
        canvas.active = false;
        double* args = Code::Doubles(context);
        const auto& port = View::stockPort;
        const auto& vp = View::viewport;
        if (!View::widened || !App::DrawingToScreen() || port.w <= 0 || port.h <= 0 || args[2] <= 0 || args[3] <= 0)
            return;
        const double ux = args[2] / port.w, uy = args[3] / port.h;
        Canvas c{ true, View::serial, args[0], args[1], args[0] + args[2], args[1] + args[3] };
        args[0] += (vp.x - port.x) * ux;
        args[1] += (vp.y - port.y) * uy;
        args[2] = vp.w * ux;
        args[3] = vp.h * uy;
        c.screenLeft = args[0];
        c.screenTop = args[1];
        c.screenRight = args[0] + args[2];
        c.screenBottom = args[1] + args[3];
        canvas = c;
    }

    void Stretch(double& value, double low, double high, double screenLow, double screenHigh)
    {
        if (value < low - 0.5) value = std::min(value, screenLow);
        else if (value > high + 0.5) value = std::max(value, screenHigh);
    }

    bool Remapping() { return canvas.active && canvas.serial == View::serial && View::widened && App::DrawingToScreen(); }

    bool EdgesX() { return settings.layout == 0; }
    bool EdgesY() { return settings.layout != 1; }

    double Anchor(double value, double low, double high, double screenLow, double screenHigh)
    {
        const double middle = (low + high) / 2, keep = (high - low) * 0.2;
        if (value < middle - keep) return value + (screenLow - low);
        if (value > middle + keep) return value + (screenHigh - high);
        return value;
    }

    void AnchorX(double& x) { if (EdgesX()) x = Anchor(x, canvas.left, canvas.right, canvas.screenLeft, canvas.screenRight); }
    void AnchorY(double& y) { if (EdgesY()) y = Anchor(y, canvas.top, canvas.bottom, canvas.screenTop, canvas.screenBottom); }

    void StretchOrAnchorX(double& x)
    {
        if (x < canvas.left - 0.5 || x > canvas.right + 0.5) Stretch(x, canvas.left, canvas.right, canvas.screenLeft, canvas.screenRight);
        else AnchorX(x);
    }

    void StretchOrAnchorY(double& y)
    {
        if (y < canvas.top - 0.5 || y > canvas.bottom + 0.5) Stretch(y, canvas.top, canvas.bottom, canvas.screenTop, canvas.screenBottom);
        else AnchorY(y);
    }

    void Rectangle(HookContext& context)
    {
        if (!Remapping()) return;
        double* args = Code::Doubles(context);
        StretchOrAnchorX(args[0]);
        StretchOrAnchorX(args[2]);
        StretchOrAnchorY(args[1]);
        StretchOrAnchorY(args[3]);
    }

    void SpritePosition(HookContext& context)
    {
        if (settings.layout == 1 || !Remapping()) return;
        const auto* caller = *reinterpret_cast<uint8_t**>(context.Esp());
        if (tiled.Contains(caller)) return;
        auto& x = *reinterpret_cast<float*>(context.Esp() + 12);
        auto& y = *reinterpret_cast<float*>(context.Esp() + 16);
        double dx = x, dy = y;
        AnchorX(dx);
        AnchorY(dy);
        x = float(dx);
        y = float(dy);
    }

    void Text(HookContext& context)
    {
        if (settings.layout == 1 || !Remapping()) return;
        double* args = Code::Doubles(context);
        AnchorX(args[0]);
        AnchorY(args[1]);
    }

    void Triangle(HookContext& context)
    {
        if (settings.layout == 1 || !Remapping()) return;
        double* args = Code::Doubles(context);
        for (int i = 0; i < 6; i += 2)
        {
            StretchOrAnchorX(args[i]);
            StretchOrAnchorY(args[i + 1]);
        }
    }

    bool HookNamed(const char* symbol, Code::Callback callback)
    {
        const auto function = Image::Named(symbol);
        const bool ok = function && Code::HookEntry(function.begin, callback);
        if (!ok)
            Log("HUD: %s not hooked", symbol);
        return ok;
    }

    bool Install()
    {
        tiled = Image::Named("_ZN3gml17draw_sprite_tiledEPNS_9GMLSpriteEidd");
        if (!HookNamed("_ZN3gml24d3d_set_projection_orthoEddddd", Ortho))
            return false;
        HookNamed("_ZN3gml14draw_rectangleEddddb", Rectangle);
        HookNamed("_ZN3gml20draw_rectangle_colorEddddRKNS_8GMLColorES2_S2_S2_b", Rectangle);
        HookNamed("_ZN13SpriteManager17SetSpritePositionEP6Spriteff", SpritePosition);
        HookNamed("_ZN3gml9draw_textEddRKSbIwSt11char_traitsIwESaIwEE", Text);
        HookNamed("_ZN3gml21draw_text_transformedEddRKSbIwSt11char_traitsIwESaIwEEddd", Text);
        HookNamed("_ZN3gml19draw_triangle_colorEddddddRKNS_8GMLColorES2_S2_b", Triangle);
        return true;
    }
}

namespace SpriteTable
{
    int Index(const std::string& name)
    {
        std::ifstream wad(fixFolder + "/HotlineMiami_GL.wad", std::ios::binary);
        auto u32 = [&wad]() { uint32_t value = 0; wad.read(reinterpret_cast<char*>(&value), 4); return value; };
        u32();
        const auto entries = u32();
        uint32_t size = 0, offset = 0;
        for (uint32_t i = 0; i < entries && wad; ++i)
        {
            std::string entry(u32(), '\0');
            wad.read(entry.data(), entry.size());
            const auto entrySize = u32(), entryOffset = u32();
            if (entry == "GL/hotline_sprites.bin") { size = entrySize; offset = entryOffset; }
        }
        if (!wad || !size) return -1;
        wad.seekg(wad.tellg() + std::streamoff(offset));
        std::string data(size, '\0');
        if (!wad.read(data.data(), size)) return -1;

        constexpr size_t NameOffset = 56;
        const auto at = data.find(name + '\0');
        if (at == std::string::npos || at < NameOffset) return -1;
        const auto* record = reinterpret_cast<const uint8_t*>(data.data()) + at - NameOffset;
        const int index = Code::Read<int>(record);
        const auto count = Code::Read<uint32_t>(reinterpret_cast<const uint8_t*>(data.data()));
        if (index < 0 || uint32_t(index) >= count || 4 + 4 * size_t(count) > data.size()) return -1;
        if (Code::Read<int>(reinterpret_cast<const uint8_t*>(data.data()) + 4 + 4 * index) < 0) return -1;
        return index;
    }
}

namespace TiledSprite
{
    enum Local : int { TileW = -0x2c, TileH = -0x44, StartX = -0x54, StartY = -0x40, AreaW = -0x48, AreaH = -0x50 };

    int scanlines = -1;
    uint8_t* skip = nullptr;

    float& At(uint32_t ebp, Local at) { return *reinterpret_cast<float*>(ebp + at); }

    void SkipScanlines(HookContext& context)
    {
        if (settings.scanlines || scanlines < 0) return;
        auto* sprite = *reinterpret_cast<uint8_t**>(context.Esp() + 4);
        if (!sprite || Code::Read<int>(sprite + 4) != scanlines) return;
        context.slot = reinterpret_cast<uint32_t>(skip);
    }

    void CoverScreen(HookContext& context)
    {
        if (!Hud::Remapping()) return;
        const auto& c = Hud::canvas;
        const float tileW = At(context.ebp, TileW), tileH = At(context.ebp, TileH);
        if (tileW <= 0 || tileH <= 0) return;
        float& x = At(context.ebp, StartX);
        float& y = At(context.ebp, StartY);
        if (x > c.screenLeft) x -= std::ceil((x - float(c.screenLeft)) / tileW) * tileW;
        if (y > c.screenTop) y -= std::ceil((y - float(c.screenTop)) / tileH) * tileH;
        At(context.ebp, AreaW) = std::max(At(context.ebp, AreaW), float(c.screenRight));
        At(context.ebp, AreaH) = std::max(At(context.ebp, AreaH), float(c.screenBottom));
    }

    bool Install()
    {
        const auto draw = Image::Named("_ZN3gml17draw_sprite_tiledEPNS_9GMLSpriteEidd");
        const auto getter = Image::Named("_ZNK3gml9GMLSprite11GetSpriteIdEv");
        uint8_t* loop = Code::FindOnce("Draw sprite tiled loop", draw, "D9 45 B8 D8 45 D4 D9 5D B8 D9 45 AC D9 5D A8");
        uint8_t* area = Code::FindOnce("Draw sprite tiled area", draw, "D9 45 D8 D8 45 D4 D9 55 D8 D9 45 B8 DF E9");
        uint8_t* ret = draw ? Code::FindOnce("Draw sprite tiled return", draw, "83 C4 5C 5B 5E 5F 5D C3") : nullptr;
        if (!loop || !area || !ret || !Code::FindOnce("Sprite index getter", getter, "8B 45 08 8B 40 04 5D C3"))
        {
            Log("Draw sprite tiled: layout mismatch");
            return false;
        }
        skip = ret + 7;
        scanlines = SpriteTable::Index("Interface/sprScanlines");
        if (scanlines < 0) Log("Scanlines sprite not found");
        else Log("Scanlines sprite %d", scanlines);
        return Code::HookEntry(draw.begin, SkipScanlines) && Code::Hook(loop, 6, CoverScreen, 6);
    }
}

namespace Splash
{
    int savedWidth = 0, savedHeight = 0;

    void Begin(HookContext&)
    {
        const int w = App::RenderWidth(), h = App::RenderHeight();
        if (w <= 0 || h <= 0) return;
        savedWidth = w;
        savedHeight = h;
        const double fitW = std::min(double(w), h * 16.0 / 9.0);
        App::Field(App::renderWidthField) = int(std::lround(fitW));
        App::Field(App::renderHeightField) = int(std::lround(fitW * 9.0 / 16.0));
    }

    void End(HookContext&)
    {
        if (!savedWidth) return;
        App::Field(App::renderWidthField) = savedWidth;
        App::Field(App::renderHeightField) = savedHeight;
        savedWidth = savedHeight = 0;
    }

    bool Install()
    {
        const auto draw = Image::Named("_ZN13CSplashScreen6RenderEPN5Phyre10PRendering9PRendererE");
        uint8_t* done = Code::FindOnce("Splash draw end", draw, "83 C4 20 5B 5E 5D C3");
        uint8_t* uses = Code::FindOnce("Splash icon scale", draw, "D8 35 ?? ?? ?? ?? D9 5D EC A1 ?? ?? ?? ?? 89 04 24 E8");
        if (!done || !uses)
        {
            Log("Splash draw: layout mismatch");
            return false;
        }
        return Code::HookEntry(draw.begin, Begin) && Code::Hook(done, 5, End, 5);
    }
}

namespace Mouse
{
    enum Local : int { ViewX = -0x88, ViewW = -0x84, MouseX = -0x7c, MouseY = -0x70 };
    constexpr uint32_t cursorXField = 0x88;
    constexpr uint32_t cursorYField = 0x8C;

    void Map(HookContext& context)
    {
        const auto& v = View::visible;
        if (!v.valid || v.viewport.w <= 0 || v.viewport.h <= 0) return;
        const int viewX = *reinterpret_cast<int*>(context.ebp + ViewX);
        const int viewW = *reinterpret_cast<int*>(context.ebp + ViewW);
        const int viewY = static_cast<int>(context.edi);
        if (viewW != v.stockW) return;
        const auto* input = reinterpret_cast<const uint8_t*>(context.ebx);
        const double winW = App::Field(App::windowWidthField), winH = App::Field(App::windowHeightField);
        if (winW <= 0 || winH <= 0) return;
        const double rtW = App::RenderWidth(), rtH = App::RenderHeight();
        const double fx = Code::Read<int>(input + cursorXField) / winW;
        const double fy = Code::Read<int>(input + cursorYField) / winH;
        const double mx = std::clamp((fx * rtW - v.viewport.x) / v.viewport.w, 0.0, 1.0);
        const double my = std::clamp((fy * rtH - v.viewport.y) / v.viewport.h, 0.0, 1.0);
        *reinterpret_cast<float*>(context.ebp + MouseX) = float(viewX + v.offsetX + mx * v.width);
        *reinterpret_cast<float*>(context.ebp + MouseY) = float(viewY + v.offsetY + my * v.height);
    }

    int Remap(int raw, int windowSize, double vpPos, double vpSize, int offset, int visibleSize, int stockSize)
    {
        const double frac = std::clamp((raw - vpPos) / vpSize, 0.0, 1.0);
        return int(std::lround((offset + frac * visibleSize) * windowSize / stockSize));
    }

    void WindowMouse(HookContext& context, bool vertical)
    {
        const auto& v = View::visible;
        if (!v.valid || v.viewport.w <= 0 || v.viewport.h <= 0 || v.stockW <= 0 || v.stockH <= 0) return;
        const int raw = static_cast<int>(context.eax);
        const int windowSize = *reinterpret_cast<int*>(context.ebp - 0xc);
        context.eax = static_cast<uint32_t>(vertical
            ? Remap(raw, windowSize, v.viewport.y, v.viewport.h, v.offsetY, v.height, v.stockH)
            : Remap(raw, windowSize, v.viewport.x, v.viewport.w, v.offsetX, v.width, v.stockW));
    }

    bool Install()
    {
        const auto handle = Image::Named("_ZN12InputManager12handleInputsEv");
        const auto getX = Image::Named("_ZN3gml19display_mouse_get_xEv");
        const auto getY = Image::Named("_ZN3gml19display_mouse_get_yEv");
        uint8_t* map = Code::FindOnce("Mouse mapping", handle,
            "DB 83 88 00 00 00 DB 82 C4 01 00 00 DE F9 DE C9 DE C1 D9 5D 84 F3 0F 2C 55 84");
        const char* getterTail = "8B 55 F4 39 D0 0F 4F C2 89 45 E4 DB 45 E4 C9 C3";
        uint8_t* tailX = Code::FindOnce("Window mouse x", getX, getterTail);
        uint8_t* tailY = Code::FindOnce("Window mouse y", getY, getterTail);
        if (!map || !tailX || !tailY || !Code::FindOnce("Window mouse x field", getX, "8B 90 C4 01 00 00")
            || !Code::FindOnce("Window mouse y field", getY, "8B 90 C8 01 00 00"))
        {
            Log("Mouse: layout mismatch");
            return false;
        }
        return Code::Hook(map + 21, 5, Map, 5)
            && Code::Hook(tailX + 8, 6, [](HookContext& context) { WindowMouse(context, false); }, 6)
            && Code::Hook(tailY + 8, 6, [](HookContext& context) { WindowMouse(context, true); }, 6);
    }
}

namespace Window
{
    bool ReturnConstant(const char* symbol, const char* pattern, int value)
    {
        const auto function = Image::Named(symbol);
        uint8_t* body = Code::FindOnce(symbol, function, pattern);
        uint8_t code[6] = { 0xB8, 0, 0, 0, 0, 0xC3 };
        std::memcpy(code + 1, &value, 4);
        return body && body == function.begin && Code::Write(body, code, sizeof code);
    }

    template <typename Function>
    Function* Loaded(const char* name)
    {
        return reinterpret_cast<Function*>(dlsym(RTLD_DEFAULT, name));
    }

    bool ReadScreenSize(int& width, int& height)
    {
        struct Monitor
        {
            unsigned long name;
            int primary, automatic, outputs, x, y, width, height, millimeterWidth, millimeterHeight;
            unsigned long* outputList;
        };
        const auto openDisplay = Loaded<void*(const char*)>("XOpenDisplay");
        const auto closeDisplay = Loaded<int(void*)>("XCloseDisplay");
        const auto rootWindow = Loaded<unsigned long(void*)>("XDefaultRootWindow");
        const auto defaultScreen = Loaded<int(void*)>("XDefaultScreen");
        const auto displayWidth = Loaded<int(void*, int)>("XDisplayWidth");
        const auto displayHeight = Loaded<int(void*, int)>("XDisplayHeight");
        if (!openDisplay || !closeDisplay || !rootWindow || !defaultScreen || !displayWidth || !displayHeight)
            return false;
        void* const display = openDisplay(nullptr);
        if (!display)
            return false;
        const int screen = defaultScreen(display);
        width = displayWidth(display, screen);
        height = displayHeight(display, screen);
        if (void* const extension = dlopen("libXrandr.so.2", RTLD_NOW | RTLD_LOCAL))
        {
            using GetMonitors = Monitor*(void*, unsigned long, int, int*);
            using FreeMonitors = void(Monitor*);
            const auto getMonitors = reinterpret_cast<GetMonitors*>(dlsym(extension, "XRRGetMonitors"));
            const auto freeMonitors = reinterpret_cast<FreeMonitors*>(dlsym(extension, "XRRFreeMonitors"));
            int count = 0;
            Monitor* const monitors = getMonitors && freeMonitors ? getMonitors(display, rootWindow(display), 1, &count) : nullptr;
            for (int i = 0; monitors && i < count; ++i)
                if (count == 1 || monitors[i].primary)
                {
                    width = monitors[i].width;
                    height = monitors[i].height;
                }
            if (monitors)
                freeMonitors(monitors);
        }
        closeDisplay(display);
        return width > 0 && height > 0;
    }

    bool Install()
    {
        constexpr int useGameSize = 1;
        const bool followsScreen = settings.width <= 0 || settings.height <= 0;
        if (settings.width == useGameSize || (followsScreen && !ReadScreenSize(settings.width, settings.height)))
        {
            Log("Window: using the size chosen in the launcher");
            return true;
        }
        const bool ok = ReturnConstant("_ZNK10GameConfig8GetWidthEv", "55 89 E5 8B 45 08 8B 40 04 5D C3", settings.width)
            && ReturnConstant("_ZNK10GameConfig9GetHeightEv", "55 89 E5 8B 45 08 8B 40 08 5D C3", settings.height);
        if (ok)
            Log("Window: %dx%d", settings.width, settings.height);
        return ok;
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
    if (!Image::Load())
        return;
    fixFolder = ModuleFolder();
    logFile = std::fopen((fixFolder + "/HotlineMiami_ARFix.log").c_str(), "w");
    Log("HotlineMiami_ARFix 1.2.0 (Linux)");
    ReadConfig(false);
    if (!settings.enabled)
        return;
    const bool core = App::CheckFields() && Room::Find() && RenderSize::Install() && View::Install();
    if (!core)
    {
        Log("Aspect ratio fix disabled");
        return;
    }
    const bool hud = Hud::Install();
    const bool tiled = TiledSprite::Install();
    const bool splash = Splash::Install();
    const bool mouse = Mouse::Install();
    const bool window = Window::Install();
    Log("Aspect ratio on, HUD %d, Tiled %d, Splash %d, Mouse %d, Window %d", hud, tiled, splash, mouse, window);
}

}

extern "C" void AarDispatch(HookContext* context)
{
    const uint32_t index = context->slot;
    if (index >= Code::maxHooks || !Code::callbacks[index])
        return;
    context->slot = reinterpret_cast<uint32_t>(Code::resumes[index]);
    Code::callbacks[index](*context);
}
