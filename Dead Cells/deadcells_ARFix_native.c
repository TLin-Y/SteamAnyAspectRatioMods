#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __APPLE__
#include <mach/mach.h>
kern_return_t mach_vm_region(vm_map_t task, mach_vm_address_t* address, mach_vm_size_t* size, vm_region_flavor_t flavor, vm_region_info_t info, mach_msg_type_number_t* count, mach_port_t* object);
#endif

enum { OMov = 0, OFloat = 2, OSDiv = 10, OToSFloat = 60, OToInt = 62, OSetThis = 41, OJSGte = 49, OJAlways = 58, HOBJ = 11 };

typedef struct { int32_t op, p1, p2, p3; void* extra; } HlOpcode;
typedef struct { int32_t findex, nregs, nops, ref; void* type; void* regs; HlOpcode* ops; void* debug; void* obj; void* name; } HlFunction;
typedef struct { int32_t kind; uint8_t* obj; void* vobjProto; void* markBits; } HlType;
typedef struct { const uint16_t* name; int32_t findex, pindex, hashedName; } HlProto;
_Static_assert(sizeof(HlOpcode) == 24 && sizeof(HlFunction) == 64 && sizeof(HlType) == 32 && sizeof(HlProto) == 24, "64-bit HashLink");

typedef struct { int version, nints, nfloats, nstrings, ntypes, nglobals, nnatives, nfunctions; } Header;

static char folder[4096];
static FILE* logFile;
static Header header;
static const double* bootFloats;
static bool fillEnabled = true;
static double fov = 1.0;
static int stagePatched, fovPatched;
static bool done;

typedef struct { uintptr_t start, end; bool readable, writable, anonymous; } Region;
static Region regions[8192];
static int regionCount;

static void Log(const char* level, const char* format, ...)
{
    if (!logFile) return;
    time_t now = time(NULL);
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", localtime(&now));
    fprintf(logFile, "[%s] [%s] ", stamp, level);
    va_list args;
    va_start(args, format);
    vfprintf(logFile, format, args);
    va_end(args);
    fputc('\n', logFile);
    fflush(logFile);
}

#ifdef __APPLE__
static void ReadRegions(void)
{
    regionCount = 0;
    mach_vm_address_t address = 0;
    while (regionCount < 8192) {
        mach_vm_size_t size = 0;
        vm_region_extended_info_data_t info;
        mach_msg_type_number_t count = VM_REGION_EXTENDED_INFO_COUNT;
        mach_port_t object = MACH_PORT_NULL;
        if (mach_vm_region(mach_task_self(), &address, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &count, &object) != KERN_SUCCESS) break;
        regions[regionCount++] = (Region){ address, address + size, (info.protection & VM_PROT_READ) != 0, (info.protection & VM_PROT_WRITE) != 0, !info.external_pager };
        address += size;
    }
}
#else
static void ReadRegions(void)
{
    regionCount = 0;
    FILE* maps = fopen("/proc/self/maps", "r");
    if (!maps) return;
    char line[512];
    while (regionCount < 8192 && fgets(line, sizeof line, maps)) {
        unsigned long start, end;
        char perms[5] = {0};
        unsigned long offset, inode;
        char dev[16];
        int consumed = 0;
        if (sscanf(line, "%lx-%lx %4s %lx %15s %lu %n", &start, &end, perms, &offset, dev, &inode, &consumed) < 6) continue;
        const char* path = line + consumed;
        regions[regionCount++] = (Region){ start, end, perms[0] == 'r', perms[1] == 'w', inode == 0 && (path[0] == '\n' || path[0] == '\0' || strncmp(path, "[heap]", 6) == 0) };
    }
    fclose(maps);
}
#endif

static bool Readable(uintptr_t start, size_t size)
{
    const uintptr_t end = start + size;
    for (int i = 0; i < regionCount && start < end; ++i) {
        if (regions[i].start <= start && start < regions[i].end) {
            if (!regions[i].readable) return false;
            start = regions[i].end;
            i = -1;
        }
    }
    return start >= end;
}

static bool ReadHeader(void)
{
    char path[4200];
    snprintf(path, sizeof path, "%s/hlboot.dat", folder);
    FILE* file = fopen(path, "rb");
    if (!file) return false;
    static uint8_t data[1 << 20];
    const size_t size = fread(data, 1, sizeof data, file);
    fclose(file);
    if (size < 64 || memcmp(data, "HLB", 3) != 0) return false;
    header.version = data[3];
    size_t pos = 4;
    #define INDEX() ({ int b = data[pos++], v; if (!(b & 0x80)) v = b & 0x7F; else if (!(b & 0x40)) { v = data[pos++] | ((b & 31) << 8); if (b & 0x20) v = -v; } else { v = ((b & 31) << 24) | (data[pos] << 16) | (data[pos + 1] << 8) | data[pos + 2]; pos += 3; if (b & 0x20) v = -v; } v; })
    INDEX();
    header.nints = INDEX();
    header.nfloats = INDEX();
    header.nstrings = INDEX();
    if (header.version >= 5) INDEX();
    header.ntypes = INDEX();
    header.nglobals = INDEX();
    header.nnatives = INDEX();
    header.nfunctions = INDEX();
    if (header.version >= 4) INDEX();
    INDEX();
    #undef INDEX
    const size_t floatsPos = pos + 4 * (size_t)header.nints;
    if (header.nfloats > 0 && floatsPos + 8 * (size_t)header.nfloats <= size) {
        double* copy = malloc(8 * (size_t)header.nfloats);
        if (copy) memcpy(copy, data + floatsPos, 8 * (size_t)header.nfloats);
        bootFloats = copy;
    }
    return header.nfunctions > 0 && header.ntypes > 0;
}

static bool IsFunctionArray(uintptr_t p)
{
    if (!p || !Readable(p, sizeof(HlFunction) * header.nfunctions)) return false;
    const HlFunction* f = (const HlFunction*)p;
    for (int i = 0; i < header.nfunctions; i += header.nfunctions / 64 + 1) {
        if (f[i].findex < 0 || f[i].findex >= header.nfunctions + header.nnatives || f[i].nops <= 0
            || !Readable((uintptr_t)f[i].ops, sizeof(HlOpcode))) return false;
    }
    return true;
}

static bool IsTypeArray(uintptr_t p)
{
    if (!p || !Readable(p, sizeof(HlType) * header.ntypes)) return false;
    const HlType* t = (const HlType*)p;
    for (int i = 0; i < header.ntypes; ++i) {
        if (t[i].kind < 0 || t[i].kind > 22) return false;
    }
    return true;
}

static bool IsFloatArray(uintptr_t p)
{
    const size_t size = 8 * (size_t)header.nfloats;
    return p && bootFloats && Readable(p, size) && memcmp((const void*)p, bootFloats, size) == 0;
}

static uintptr_t* FindField(uintptr_t* code, bool (*pred)(uintptr_t))
{
    for (int i = 6; i < 40; ++i) {
        if (Readable((uintptr_t)&code[i], sizeof(uintptr_t)) && pred(code[i])) return &code[i];
    }
    return NULL;
}

static uintptr_t* FindCode(void)
{
    for (int r = 0; r < regionCount; ++r) {
        if (!regions[r].readable || !regions[r].writable || !regions[r].anonymous) continue;
        const int32_t* p = (const int32_t*)regions[r].start;
        const size_t count = (regions[r].end - regions[r].start) / 4;
        for (size_t i = 0; i + 80 < count; ++i, ++p) {
            if (p[0] != header.version || p[1] != header.nints || p[2] != header.nfloats || p[3] != header.nstrings) continue;
            const int skip = p[4] == header.ntypes ? 0 : 1;
            if (p[4 + skip] != header.ntypes || p[7 + skip] != header.nfunctions) continue;
            if (((uintptr_t)p & 7) != 0) continue;
            uintptr_t* code = (uintptr_t*)p;
            if (FindField(code, IsFunctionArray)) return code;
        }
    }
    return NULL;
}

static bool NameEquals(const uint16_t* text, const char* expected)
{
    if (!text || !Readable((uintptr_t)text, 2 * (strlen(expected) + 1))) return false;
    for (size_t i = 0;; ++i) {
        if (text[i] != (uint16_t)(unsigned char)expected[i]) return false;
        if (!expected[i]) return true;
    }
}

static HlFunction* FindMethod(const HlType* types, HlFunction* functions, const char* typeName, const char* methodName)
{
    int findex = -1;
    for (int i = 0; i < header.ntypes && findex < 0; ++i) {
        const uint8_t* obj = types[i].obj;
        if (types[i].kind != HOBJ || !obj || !Readable((uintptr_t)obj, 48)) continue;
        if (!NameEquals(*(const uint16_t* const*)(obj + 16), typeName)) continue;
        const int nproto = *(const int32_t*)(obj + 4);
        const HlProto* protos = *(const HlProto* const*)(obj + 40);
        if (nproto <= 0 || !Readable((uintptr_t)protos, sizeof(HlProto) * nproto)) continue;
        for (int j = 0; j < nproto && findex < 0; ++j) {
            if (NameEquals(protos[j].name, methodName)) findex = protos[j].findex;
        }
    }
    for (int i = 0; i < header.nfunctions && findex >= 0; ++i) {
        if (functions[i].findex == findex) return &functions[i];
    }
    return NULL;
}

static void PatchStage(HlFunction* f)
{
    HlOpcode* hits[2];
    int count = 0;
    HlOpcode* o = f->ops;
    for (int k = 1; k + 3 < f->nops; ++k) {
        if (o[k].op == OJSGte && o[k].p3 == 2 && o[k - 1].op == OToInt && o[k - 1].p1 == o[k].p1
            && o[k + 1].op == OMov && o[k + 1].p2 == o[k].p1 && o[k + 2].op == OJAlways && o[k + 2].p1 == 1
            && o[k + 3].op == OMov && o[k + 3].p1 == o[k + 1].p1 && o[k + 3].p2 == o[k].p2) {
            if (count < 2) hits[count] = &o[k];
            ++count;
        }
    }
    if (count != 2) return;
    for (int i = 0; i < 2; ++i) hits[i]->p1 = hits[i]->p2;
    stagePatched = 2;
}

static void PatchFov(HlFunction* f, uintptr_t* code)
{
    uintptr_t* floatsField = FindField(code, IsFloatArray);
    int32_t* nfloats = (int32_t*)code + 2;
    if (!floatsField || *nfloats != header.nfloats) return;
    const double* floats = (const double*)*floatsField;
    HlOpcode* hit = NULL;
    int count = 0;
    HlOpcode* o = f->ops;
    for (int k = 2; k + 1 < f->nops; ++k) {
        if (o[k].op == OSDiv && o[k - 1].op == OFloat && o[k - 1].p1 == o[k].p3 && o[k - 2].op == OToSFloat
            && o[k - 2].p1 == o[k].p2 && o[k + 1].op == OSetThis && o[k + 1].p2 == o[k].p1
            && o[k - 1].p2 >= 0 && o[k - 1].p2 < header.nfloats && floats[o[k - 1].p2] == 4.0) {
            hit = &o[k - 1];
            ++count;
        }
    }
    if (count != 1) return;
    double* table = malloc(8 * ((size_t)header.nfloats + 1));
    if (!table) return;
    memcpy(table, floats, 8 * (size_t)header.nfloats);
    table[header.nfloats] = 4.0 * fov;
    *floatsField = (uintptr_t)table;
    hit->p2 = header.nfloats;
    *nfloats = header.nfloats + 1;
    fovPatched = 1;
}

static void LoadConfiguration(void)
{
    char path[4200];
    snprintf(path, sizeof path, "%s/deadcells_ARFix.ini", folder);
    FILE* file = fopen(path, "r");
    if (!file) return;
    char line[256], section[64] = "";
    while (fgets(line, sizeof line, file)) {
        char key[64], value[64];
        if (sscanf(line, " [%63[^]]]", section) == 1) continue;
        if (sscanf(line, " %63[^= ] = %63s", key, value) != 2) continue;
        if (!strcmp(section, "AspectRatio") && !strcmp(key, "Enabled")) fillEnabled = !strcmp(value, "true") || !strcmp(value, "1");
        if (!strcmp(section, "View") && !strcmp(key, "FOV")) fov = atof(value);
    }
    fclose(file);
    if (!(fov >= 0.25 && fov <= 4.0)) {
        Log("warning", "Invalid FOV; using 1.0.");
        fov = 1.0;
    }
}

static void Patch(void)
{
    ReadRegions();
    uintptr_t* code = FindCode();
    if (!code) return;
    done = true;
    HlFunction* functions = (HlFunction*)*FindField(code, IsFunctionArray);
    uintptr_t* typesField = FindField(code, IsTypeArray);
    if (!typesField) {
        Log("warning", "Game type table not found.");
        return;
    }
    HlFunction* onResize = FindMethod((const HlType*)*typesField, functions, "Main", "onResize");
    if (fillEnabled && onResize) PatchStage(onResize);
    if (fov != 1.0 && onResize) PatchFov(onResize, code);
    Log("info", "Bytecode found (version %d, %d functions). Main.onResize %s.", header.version, header.nfunctions, onResize ? "found" : "not found");
    Log("info", "Stage clamps removed: %d. FOV applied: %d.", stagePatched, fovPatched);
    if (fillEnabled && !stagePatched) Log("warning", "Main.onResize not patched; black bars remain.");
    if (fov != 1.0 && !fovPatched) Log("warning", "FOV not applied; the game keeps its default view size.");
}

static void TryPatch(void)
{
    static int attempts;
    if (!done && header.nfunctions && attempts < 16) {
        ++attempts;
        Patch();
        if (!done && attempts == 16) Log("warning", "Game bytecode not found in memory; nothing patched.");
    }
}

#ifdef __APPLE__
extern void hl_alloc_init(void* alloc);

static void AllocInit(void* alloc)
{
    TryPatch();
    hl_alloc_init(alloc);
}

__attribute__((used, section("__DATA,__interpose"))) static const void* interposers[2] = { (const void*)AllocInit, (const void*)hl_alloc_init };
#else
void hl_alloc_init(void* alloc)
{
    static void (*real)(void*);
    if (!real) real = (void (*)(void*))dlsym(RTLD_NEXT, "hl_alloc_init");
    TryPatch();
    real(alloc);
}
#endif

__attribute__((constructor)) static void Start(void)
{
    Dl_info info;
    if (!dladdr((void*)Start, &info) || !info.dli_fname) return;
    snprintf(folder, sizeof folder, "%s", info.dli_fname);
    char* slash = strrchr(folder, '/');
    if (!slash) return;
    *slash = '\0';
    char path[4200];
    snprintf(path, sizeof path, "%s/deadcells_ARFix.log", folder);
    logFile = fopen(path, "w");
    Log("info", "Dead Cells Any Aspect Ratio fix 1.2.0 (native) loaded.");
    LoadConfiguration();
    Log("info", "Config: AspectRatio=%s, FOV=%.2f", fillEnabled ? "true" : "false", fov);
    if (!ReadHeader()) Log("warning", "hlboot.dat not readable; nothing patched.");
}
