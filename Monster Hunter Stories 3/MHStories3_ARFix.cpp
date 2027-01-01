#include "stdafx.h"
#include "version.h"
#include <windows.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#if !defined(_M_X64)
#error Monster Hunter Stories 3 is a 64-bit game. Compile this project as x64.
#endif

namespace fs = std::filesystem;

namespace
{
    HMODULE exeModule = GetModuleHandleW(nullptr);
    HMODULE thisModule = nullptr;
    fs::path FixPath;
    constexpr char sConfigFile[] = "MHStories3_ARFix.ini";
    constexpr char sLogFile[] = "MHStories3_ARFix.log";
    constexpr wchar_t sCompatFile[] = L"MHStories3_Compat.asi";
    constexpr char sFrameworkConfig[] = "re2_fw_config.txt";
    constexpr float BaseAspect = 16.0f / 9.0f;

    struct Settings
    {
        bool aspectRatio = true;
        int width = 0;
        int height = 0;
        bool borderless = true;
        float fovScale = 1.0f;
        bool disableVignette = true;
        bool detailedTrees = true;
        bool alignToEdges = true;
        bool skipIntro = true;
    } settings;

    std::atomic<float> windowAspect{ 0.0f };
    std::atomic<float> fovScale{ 1.0f };
    std::atomic<bool> aspectEnabled{ true };
    std::atomic<bool> hudEnabled{ true };
    std::atomic<bool> partyPageFills{ false };
    std::atomic<bool> savePageShown{ false };
    std::atomic<bool> movieShown{ false };
    std::atomic<bool> takingPortraits{ false };
    const HANDLE displayChanged = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    template <typename T>
    T& At(std::uintptr_t base, size_t offset)
    {
        return *reinterpret_cast<T*>(base + offset);
    }

    std::uintptr_t Rva(const void* p)
    {
        return reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(exeModule);
    }

    bool ReadMemory(std::uintptr_t address, void* out, size_t size)
    {
        SIZE_T done = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), out, size, &done) && done == size;
    }

    template <typename T>
    bool Read(std::uintptr_t address, T& value)
    {
        return ReadMemory(address, &value, sizeof(T));
    }

    constexpr size_t ChunkOverlap = 64;

    template <typename F>
    void ForEachChunk(std::uintptr_t start, size_t size, F&& visit)
    {
        constexpr size_t ChunkSize = 1 << 20;
        thread_local std::vector<std::uint8_t> buffer(ChunkSize + ChunkOverlap);
        for (size_t offset = 0; offset < size; offset += ChunkSize) {
            const size_t n = (std::min)(ChunkSize, size - offset);
            const size_t extra = (std::min)(ChunkOverlap, size - offset - n);
            if (ReadMemory(start + offset, buffer.data(), n + extra) && visit(buffer.data(), n, n + extra, start + offset)) return;
        }
    }

    struct Region
    {
        std::uint8_t* start;
        size_t size;
    };

    std::vector<Region> ImageRegions(bool executableOnly)
    {
        std::vector<Region> regions;
        auto base = reinterpret_cast<std::uint8_t*>(exeModule);
        auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
        std::uint8_t* end = base + nt->OptionalHeader.SizeOfImage;
        constexpr DWORD executable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

        MEMORY_BASIC_INFORMATION mbi{};
        for (std::uint8_t* addr = base; addr < end; addr = static_cast<std::uint8_t*>(mbi.BaseAddress) + mbi.RegionSize) {
            if (!VirtualQuery(addr, &mbi, sizeof(mbi))) break;
            if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) continue;
            if (executableOnly && !(mbi.Protect & executable)) continue;
            auto start = static_cast<std::uint8_t*>(mbi.BaseAddress);
            regions.push_back({ start, (std::min)(static_cast<size_t>(end - start), mbi.RegionSize) });
        }
        return regions;
    }

    std::vector<int> ParsePattern(const char* text)
    {
        std::vector<int> bytes;
        for (const char* c = text; *c;) {
            if (*c == ' ') { ++c; continue; }
            if (*c == '?') { bytes.push_back(-1); while (*c == '?') ++c; continue; }
            bytes.push_back(static_cast<int>(strtoul(std::string(c, 2).c_str(), nullptr, 16)));
            c += 2;
        }
        return bytes;
    }

    std::vector<std::uint8_t*> FindAll(const char* pattern)
    {
        const auto bytes = ParsePattern(pattern);
        const size_t n = bytes.size();
        std::vector<std::uint8_t*> found;
        for (const auto& r : ImageRegions(true)) {
            ForEachChunk(reinterpret_cast<std::uintptr_t>(r.start), r.size, [&](const std::uint8_t* data, size_t size, size_t available, std::uintptr_t address) {
                for (size_t i = 0; i < size && i + n <= available; ++i) {
                    if (data[i] != bytes[0]) continue;
                    size_t j = 1;
                    while (j < n && (bytes[j] < 0 || data[i + j] == bytes[j])) ++j;
                    if (j == n) found.push_back(reinterpret_cast<std::uint8_t*>(address + i));
                }
                return false;
            });
        }
        return found;
    }

    bool FrameworkLoaded()
    {
        const HMODULE framework = GetModuleHandleW(L"dinput8.dll");
        return framework && GetProcAddress(framework, "igGetCurrentContext");
    }

    bool FrameworkFixesAspect()
    {
        if (!FrameworkLoaded()) return false;
        std::ifstream config(FixPath / sFrameworkConfig);
        for (std::string line; std::getline(config, line);) {
            if (line.rfind("Graphics_UltrawideFix=", 0) == 0) return line.find("true") != std::string::npos;
        }
        return false;
    }

    constexpr size_t DisplayTypeOffset = 0x70;
    constexpr size_t OutputSizeOffset = 0x30;
    std::uintptr_t sceneViewType = 0;
    std::uintptr_t guiViewType = 0;
    std::uintptr_t guiPanelType = 0;
    std::uintptr_t guiRectType = 0;
    std::uintptr_t guiTextureType = 0;
    std::int32_t setVignettingOffset = 0;
    std::int32_t logoUpdateOffset = 0;
    std::int32_t cutInUpdateOffset = 0;
    std::int32_t portraitUpdateOffset = 0;
    std::int32_t panelPositionOffset = 0;
    std::int32_t mouseInsideOffset = 0;
    std::int32_t treeDetailSetterOffset = 0;
    std::uint8_t* managedCode = nullptr;

    struct TypeDatabaseHeader
    {
        std::uint32_t magic, version, numTypes, pad0[4], numImpls, pad1[14], poolSize, pad2[3];
        std::uintptr_t types, impls, methods, methodImpls, pad3[10], pool;
    };
    static_assert(offsetof(TypeDatabaseHeader, poolSize) == 0x58 && offsetof(TypeDatabaseHeader, types) == 0x68
        && offsetof(TypeDatabaseHeader, methods) == 0x78 && offsetof(TypeDatabaseHeader, pool) == 0xD8);

    std::int32_t FindMethod(const TypeDatabaseHeader& tdb, const std::vector<char>& pool, const std::vector<std::uint8_t>& impls,
        const std::uint8_t* record, const char* wanted)
    {
        std::uint32_t mask = 1;
        while (mask < tdb.poolSize) mask <<= 1;
        --mask;
        std::uint64_t implBits = 0, methodBits = 0;
        std::memcpy(&implBits, record + 8, 8);
        std::memcpy(&methodBits, record + 0x20, 8);
        const auto impl = (implBits >> 38) & 0x3FFFF;
        const auto first = (methodBits >> 22) & 0x3FFFFF;
        std::uint16_t count = 0;
        std::memcpy(&count, impls.data() + impl * 0x30 + 0x18, 2);
        const size_t wantedSize = std::strlen(wanted) + 1;
        for (std::uint32_t i = 0; i < count && i < 4096; ++i) {
            std::uint32_t method[3]{}, methodImpl[3]{};
            if (!ReadMemory(tdb.methods + (first + i) * 0xC, method, sizeof(method))
                || !ReadMemory(tdb.methodImpls + (method[1] & 0x7FFFF) * 0xC, methodImpl, sizeof(methodImpl))) return 0;
            const auto name = methodImpl[2] & mask;
            if (name + wantedSize <= pool.size() && !std::memcmp(pool.data() + name, wanted, wantedSize)) return static_cast<std::int32_t>(method[2]);
        }
        return 0;
    }

    bool ReadTypes(std::uintptr_t address)
    {
        TypeDatabaseHeader tdb{};
        if (!Read(address, tdb) || tdb.version < 71 || tdb.version > 90) return false;
        if (!tdb.numTypes || tdb.numTypes >= (1u << 19) || !tdb.numImpls || tdb.numImpls >= (1u << 19)
            || !tdb.poolSize || tdb.poolSize >= (1u << 28)) return false;
        std::vector<std::uint8_t> types(tdb.numTypes * 0x50ull), impls(tdb.numImpls * 0x30ull);
        std::vector<char> pool(tdb.poolSize);
        if (!ReadMemory(tdb.types, types.data(), types.size()) || !ReadMemory(tdb.impls, impls.data(), impls.size())
            || !ReadMemory(tdb.pool, pool.data(), pool.size())) return false;

        const auto named = [&](std::uint64_t names, const char* name, const char* ns) {
            const auto at = [&](std::uint64_t offset, const char* text) {
                const size_t n = std::strlen(text) + 1;
                return offset + n <= pool.size() && !std::memcmp(pool.data() + offset, text, n);
            };
            return (at(names & 0xFFFFFFFF, name) && at(names >> 32, ns))
                || (at(names & 0xFFFFFFF, name) && at((names >> 28) & 0xFFFFFFF, ns));
        };

        std::uintptr_t sceneView = 0;
        const std::uint8_t* toneMapping = nullptr;
        const std::uint8_t* logoState = nullptr;
        const std::uint8_t* cutInBackground = nullptr;
        const std::uint8_t* portraitManager = nullptr;
        const std::uint8_t* guiUtility = nullptr;
        const std::uint8_t* guiBase = nullptr;
        const std::uint8_t* treeSettings = nullptr;
        for (std::uint32_t i = 0; i < tdb.numTypes; ++i) {
            const auto* record = types.data() + i * 0x50ull;
            std::uint64_t implBits = 0, names = 0;
            std::memcpy(&implBits, record + 8, 8);
            const auto impl = (implBits >> 38) & 0x3FFFF;
            if (impl >= tdb.numImpls) continue;
            std::memcpy(&names, impls.data() + impl * 0x30, 8);
            if (named(names, "SceneView", "via")) std::memcpy(&sceneView, record + 0x40, 8);
            else if (named(names, "View", "via.gui")) std::memcpy(&guiViewType, record + 0x40, 8);
            else if (named(names, "Panel", "via.gui")) std::memcpy(&guiPanelType, record + 0x40, 8);
            else if (named(names, "Rect", "via.gui")) std::memcpy(&guiRectType, record + 0x40, 8);
            else if (named(names, "Texture", "via.gui")) std::memcpy(&guiTextureType, record + 0x40, 8);
            else if (named(names, "ToneMapping", "via.render")) toneMapping = record;
            else if (named(names, "cGameStateLogo", "app")) logoState = record;
            else if (named(names, "BattleCutInBackground", "app")) cutInBackground = record;
            else if (named(names, "GUICaptureManager", "app")) portraitManager = record;
            else if (named(names, "GUIUtilApp", "app")) guiUtility = record;
            else if (named(names, "GUIBaseApp", "app")) guiBase = record;
            else if (named(names, "SpeedTreeMasterInstance", "via.speedtree")) treeSettings = record;
        }
        if (!sceneView) return false;
        sceneViewType = sceneView;
        if (toneMapping) setVignettingOffset = FindMethod(tdb, pool, impls, toneMapping, "setVignetting");
        if (logoState) logoUpdateOffset = FindMethod(tdb, pool, impls, logoState, "update");
        if (cutInBackground) cutInUpdateOffset = FindMethod(tdb, pool, impls, cutInBackground, "lateUpdate");
        if (portraitManager) portraitUpdateOffset = FindMethod(tdb, pool, impls, portraitManager, "update");
        if (guiUtility) panelPositionOffset = FindMethod(tdb, pool, impls, guiUtility, "getObjectPositionByGlobalPositon");
        if (guiBase) mouseInsideOffset = FindMethod(tdb, pool, impls, guiBase, "isMouseCursorOverWindowArea");
        if (treeSettings) treeDetailSetterOffset = FindMethod(tdb, pool, impls, treeSettings, "set_LodBias");
        SPDLOG_INFO("Type database version {} found.", tdb.version);
        return true;
    }

    bool ScanForTypes(std::uintptr_t start, size_t size)
    {
        bool found = false;
        ForEachChunk(start, size, [&](const std::uint8_t* data, size_t n, size_t available, std::uintptr_t address) {
            for (size_t i = 0; i < n && i + 8 <= available; i += 4) {
                std::uint32_t magic = 0;
                std::memcpy(&magic, data + i, 4);
                if (magic == 0x00424454u && ReadTypes(address + i)) return found = true;
            }
            return false;
        });
        return found;
    }

    std::vector<Region> PrivateRegions()
    {
        std::vector<Region> regions;
        MEMORY_BASIC_INFORMATION mbi{};
        for (std::uint8_t* addr = nullptr; VirtualQuery(addr, &mbi, sizeof(mbi)); addr = static_cast<std::uint8_t*>(mbi.BaseAddress) + mbi.RegionSize) {
            if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE) continue;
            if (mbi.Protect != PAGE_READWRITE && mbi.Protect != PAGE_READONLY) continue;
            regions.push_back({ static_cast<std::uint8_t*>(mbi.BaseAddress), mbi.RegionSize });
        }
        return regions;
    }

    bool FindSceneViewType()
    {
        for (int attempt = 0; attempt < 60; ++attempt) {
            for (const auto& r : ImageRegions(false)) {
                if (ScanForTypes(reinterpret_cast<std::uintptr_t>(r.start), r.size)) return true;
            }
            for (const auto& r : PrivateRegions()) {
                if (ScanForTypes(reinterpret_cast<std::uintptr_t>(r.start), r.size)) return true;
            }
            Sleep(2000);
        }
        return false;
    }

    int UniformDisplayType(float aspect)
    {
        struct Uniform { int type; float aspect; };
        constexpr Uniform uniforms[] = { { 1, 4.0f / 3.0f }, { 3, 16.0f / 10.0f }, { 2, 16.0f / 9.0f },
            { 4, 21.0f / 9.0f }, { 5, 32.0f / 9.0f }, { 6, 48.0f / 9.0f } };
        for (const auto& u : uniforms) {
            if (std::fabs(aspect - u.aspect) <= u.aspect * 0.01f) return u.type;
        }
        if (aspect > BaseAspect) return 0;
        for (const auto& u : uniforms) {
            if (u.aspect > aspect) return u.type;
        }
        return 2;
    }

    class ObjectScanner
    {
    public:
        ObjectScanner(const std::uintptr_t& type, const char* what) : type(type), what(what) {}

        std::vector<std::uintptr_t> Scan(unsigned maxInterval = 400)
        {
            nextFull = (std::min)(nextFull, tick + maxInterval);
            const bool full = arenas.empty() || tick >= nextFull;
            ++tick;
            size_t scanned = 0;
            bool grew = false;
            LARGE_INTEGER t0{}, t1{}, frequency{};
            QueryPerformanceCounter(&t0);
            auto objects = Find(full, scanned, grew);
            if (full) {
                fullInterval = grew ? 50 : (std::min)(fullInterval * 2, maxInterval);
                nextFull = tick + fullInterval;
            }
            QueryPerformanceCounter(&t1);
            QueryPerformanceFrequency(&frequency);
            const double ms = 1000.0 * (t1.QuadPart - t0.QuadPart) / frequency.QuadPart;
            if (ms > slowest[full] * 1.5 + 1.0) {
                slowest[full] = ms;
                SPDLOG_INFO("{} {} scan: {} MB in {:.1f} ms.", what, full ? "full" : "arena", scanned >> 20, ms);
            }
            return objects;
        }

    private:
        std::vector<std::uintptr_t> Find(bool full, size_t& scanned, bool& grew)
        {
            std::vector<std::uintptr_t> objects;
            std::set<std::uintptr_t> found;
            const auto scan = [&](const MEMORY_BASIC_INFORMATION& mbi) {
                if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE || mbi.Protect != PAGE_READWRITE) return;
                const size_t before = objects.size();
                scanned += mbi.RegionSize;
                ForEachChunk(reinterpret_cast<std::uintptr_t>(mbi.BaseAddress), mbi.RegionSize, [&](const std::uint8_t* data, size_t n, size_t, std::uintptr_t address) {
                    const auto* words = reinterpret_cast<const std::uintptr_t*>(data);
                    for (size_t i = 0; i < n / sizeof(std::uintptr_t); ++i) {
                        if (words[i] == type) objects.push_back(address + i * sizeof(std::uintptr_t));
                    }
                    return false;
                });
                if (objects.size() != before) found.insert(reinterpret_cast<std::uintptr_t>(mbi.AllocationBase));
            };
            MEMORY_BASIC_INFORMATION mbi{};
            const auto next = [&] { return reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize; };
            if (full) {
                for (std::uintptr_t addr = 0x10000; addr < 0x7FFFFFFF0000ull && VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)); addr = next()) scan(mbi);
                grew = !std::includes(arenas.begin(), arenas.end(), found.begin(), found.end());
                if (grew) SPDLOG_INFO("{} found in {} memory arenas.", what, found.size());
                arenas = found;
            } else {
                for (auto arena : arenas) {
                    for (std::uintptr_t addr = arena; VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))
                        && reinterpret_cast<std::uintptr_t>(mbi.AllocationBase) == arena; addr = next()) scan(mbi);
                }
            }
            return objects;
        }

        const std::uintptr_t& type;
        const char* what;
        std::set<std::uintptr_t> arenas;
        unsigned tick = 0, fullInterval = 50, nextFull = 0;
        double slowest[2]{};
    };

    struct SceneViewFields
    {
        std::uint8_t pad0[0x28];
        std::uintptr_t self;
        float width, height;
        std::uint8_t pad1[0x70 - 0x38];
        std::int32_t displayType;
        std::uint8_t pad2[0x84 - 0x74];
        float scale;
    };
    static_assert(offsetof(SceneViewFields, displayType) == DisplayTypeOffset && offsetof(SceneViewFields, width) == OutputSizeOffset
        && offsetof(SceneViewFields, scale) == 0x84);

    int SetDisplayType(std::uintptr_t view, int target)
    {
        SceneViewFields f{};
        if (!Read(view, f) || f.displayType == target || f.displayType < 0 || f.displayType > 0x20) return -1;
        for (float size : { f.width, f.height }) {
            if (!(size >= 64.0f && size < 65536.0f && size == std::floor(size))) return -1;
        }
        if (f.scale != 1.0f || f.self < view + 0x100 || f.self > view + 0x180) return -1;
        const std::int32_t value = target;
        SIZE_T done = 0;
        if (!WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(view + DisplayTypeOffset), &value, sizeof(value), &done)) return -1;
        return f.displayType;
    }

    struct OutputFields
    {
        std::uint8_t pad0[0x60];
        std::uint32_t width, height;
        std::uint8_t pad1[0x9E - 0x68];
        bool hasDrawingSize;
        float drawingWidth, drawingHeight;
    };
    static_assert(offsetof(OutputFields, hasDrawingSize) == 0x9E && offsetof(OutputFields, drawingWidth) == 0xA0);

    void FitDrawingSize(std::uintptr_t view, float aspect)
    {
        constexpr size_t OutputOffset = 0x10;
        constexpr float MinSize = 64.0f, MaxSize = 16384.0f;
        std::uintptr_t output = 0;
        OutputFields f{};
        if (!Read(view + OutputOffset, output) || !output || !Read(output, f) || !f.hasDrawingSize || !f.width || !f.height) return;
        const float windowWidth = static_cast<float>(f.width), windowHeight = static_cast<float>(f.height);
        if (std::fabs(windowWidth / windowHeight - aspect) > aspect * 0.01f) return;
        for (float size : { windowWidth, windowHeight, f.drawingWidth, f.drawingHeight }) {
            if (!(size >= MinSize && size <= MaxSize && size == std::floor(size))) return;
        }
        const bool useGameResolution = settings.width == 0;
        const float scale = useGameResolution ? (std::min)(1.0f, (std::max)(f.drawingWidth / windowWidth, f.drawingHeight / windowHeight)) : 1.0f;
        const float fitted[] = { std::round(windowWidth * scale), std::round(windowHeight * scale) };
        if (fitted[0] == f.drawingWidth && fitted[1] == f.drawingHeight) return;
        SIZE_T done = 0;
        if (WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(output + offsetof(OutputFields, drawingWidth)), fitted, sizeof(fitted), &done)) {
            SPDLOG_INFO("Drawing size {}x{} is now {}x{}.", f.drawingWidth, f.drawingHeight, fitted[0], fitted[1]);
        }
    }

    constexpr std::int32_t VignettingDisable = 2;
    SafetyHookMid vignetteHook{};

    bool InImage(const std::uint8_t* p, size_t size)
    {
        const auto image = reinterpret_cast<std::uintptr_t>(exeModule);
        const auto imageSize = reinterpret_cast<PIMAGE_NT_HEADERS>(image + reinterpret_cast<PIMAGE_DOS_HEADER>(image)->e_lfanew)->OptionalHeader.SizeOfImage;
        return reinterpret_cast<std::uintptr_t>(p) >= image && Rva(p) + size <= imageSize;
    }

    std::uint8_t* TwoArgumentStubTarget(std::uint8_t* stub)
    {
        std::uint8_t code[11]{};
        if (!InImage(stub, sizeof(code)) || !ReadMemory(reinterpret_cast<std::uintptr_t>(stub), code, sizeof(code))
            || std::memcmp(code, "\x48\x89\xD1\x44\x89\xC2\xE9", 7)) return nullptr;
        std::int32_t displacement = 0;
        std::memcpy(&displacement, code + 7, 4);
        auto* target = stub + 11 + displacement;
        return InImage(target, 16) ? target : nullptr;
    }

    std::uint8_t* FindVignettingSetter()
    {
        std::set<std::uint8_t*> setters;
        for (const auto& r : ImageRegions(true)) {
            ForEachChunk(reinterpret_cast<std::uintptr_t>(r.start), r.size, [&](const std::uint8_t* data, size_t size, size_t available, std::uintptr_t address) {
                for (size_t i = 0; i < size && i + 32 <= available; ++i) {
                    const std::uint8_t* p = data + i;
                    if (p[1] != 0x63 || p[3] != 0x08 || (p[0] != 0x48 && p[0] != 0x4C) || (p[2] & 0xC0) != 0x40 || (p[2] & 7) == 4) continue;
                    for (const std::uint8_t* q = p + 4; q < p + 16; ++q) {
                        if ((q[0] != 0x48 && q[0] != 0x4C) || q[1] != 0x8D || (q[2] & 0xC7) != 0x05) continue;
                        std::int32_t displacement = 0;
                        std::memcpy(&displacement, q + 3, 4);
                        auto* next = reinterpret_cast<std::uint8_t*>(address + (q - data) + 7);
                        if (auto* setter = TwoArgumentStubTarget(next + displacement + setVignettingOffset)) {
                            setters.insert(setter);
                            managedCode = next + displacement;
                        }
                        break;
                    }
                }
                return false;
            });
        }
        if (setters.size() == 1) return *setters.begin();
        SPDLOG_ERROR("ToneMapping.setVignetting resolved to {} functions (expected 1); vignette left unchanged.", setters.size());
        return nullptr;
    }

    template <size_t Length>
    std::uint8_t* FindInMethod(std::int32_t offset, const std::uint8_t (&pattern)[Length], size_t range)
    {
        std::vector<std::uint8_t> code(range);
        auto* method = managedCode && offset ? managedCode + offset : nullptr;
        if (!method || !InImage(method, range) || !ReadMemory(reinterpret_cast<std::uintptr_t>(method), code.data(), range)) return nullptr;
        const auto match = std::search(code.begin(), code.end(), std::begin(pattern), std::end(pattern));
        return match == code.end() ? nullptr : method + (match - code.begin());
    }

    void InstallVignetteFix()
    {
        if (!setVignettingOffset) {
            SPDLOG_ERROR("ToneMapping.setVignetting not found; vignette left unchanged.");
            return;
        }
        auto* setter = FindVignettingSetter();
        if (!setter || !settings.disableVignette) return;
        vignetteHook = safetyhook::create_mid(setter, [](SafetyHookContext& ctx) { ctx.rdx = VignettingDisable; });
        if (vignetteHook) SPDLOG_INFO("Vignette hook installed at RVA 0x{:X}.", Rva(setter));
    }

    float WidenedFOV(std::uintptr_t camera, float aspect, float angle)
    {
        const bool vertical = At<std::uint8_t>(camera, 0x40) != 0;
        const float widen = !aspectEnabled.load(std::memory_order_relaxed) ? 1.0f
            : vertical ? (std::max)(1.0f, BaseAspect / aspect) : (std::max)(1.0f, aspect / BaseAspect);
        const float scale = fovScale.load(std::memory_order_relaxed);
        if (widen == 1.0f && scale == 1.0f) return angle;
        return (std::min)(2.0f * std::atan(std::tan(angle * 0.5f * scale) * widen), 3.0f);
    }

    SafetyHookMid cutInHook{};

    void FitCutInBackground(SafetyHookContext& ctx)
    {
        constexpr float Radians = 3.14159265f / 180.0f;
        const float angle = At<float>(ctx.rcx, 0x38) * Radians;
        const float aspect = At<float>(ctx.rcx, 0x44);
        if (angle > 0.0f && aspect > 0.0f) ctx.xmm6.f32[0] *= std::tan(WidenedFOV(ctx.rcx, aspect, angle) * 0.5f) / std::tan(angle * 0.5f);
    }

    void InstallCutInFix()
    {
        constexpr std::uint8_t heightReady[] = { 0xC5, 0xFB, 0x5A, 0xF0, 0xC5, 0xCA, 0x59, 0x79, 0x44 };
        auto* found = FindInMethod(cutInUpdateOffset, heightReady, 0x200);
        if (!found) {
            SPDLOG_ERROR("Battle cut-in code not recognised; its background is left unchanged.");
            return;
        }
        cutInHook = safetyhook::create_mid(found + 4, FitCutInBackground);
        if (cutInHook) SPDLOG_INFO("Battle cut-in fix installed at RVA 0x{:X}.", Rva(found + 4));
    }

    SafetyHookMid logoHook{};

    void SkipLogos(SafetyHookContext& ctx)
    {
        constexpr size_t PhaseOffset = 0x50, LogosShownOffset = 0x55;
        constexpr std::int32_t FirstLogo = 8, AfterLogos = 0x17;
        auto& phase = At<std::int32_t>(ctx.rdx, PhaseOffset);
        if (phase != FirstLogo) return;
        At<bool>(ctx.rdx, LogosShownOffset) = true;
        phase = AfterLogos;
    }

    void InstallIntroSkip()
    {
        constexpr std::uint8_t phaseSwitch[] = { 0x8B, 0x42, 0x50, 0x48, 0x83, 0xF8, 0x1F };
        if (!FindInMethod(logoUpdateOffset, phaseSwitch, 0x40)) {
            SPDLOG_ERROR("Start-up logo code not recognised; the logos are left unchanged.");
            return;
        }
        logoHook = safetyhook::create_mid(managedCode + logoUpdateOffset, SkipLogos);
        if (logoHook) SPDLOG_INFO("Start-up logo skip installed at RVA 0x{:X}.", Rva(managedCode + logoUpdateOffset));
    }

    SafetyHookMid portraitHook{};

    void WatchPortraits(SafetyHookContext& ctx)
    {
        constexpr size_t RequestsOffset = 0x80, CountOffset = 0x18;
        const auto requests = At<std::uintptr_t>(ctx.rdx, RequestsOffset);
        takingPortraits.store(requests && At<std::int32_t>(requests, CountOffset) > 0, std::memory_order_relaxed);
    }

    void InstallPortraitFix()
    {
        constexpr std::uint8_t requestCheck[] = { 0x48, 0x8B, 0x82, 0x80, 0x00, 0x00, 0x00, 0x83, 0x78, 0x18, 0x00 };
        if (!FindInMethod(portraitUpdateOffset, requestCheck, 0x20)) {
            SPDLOG_ERROR("Portrait code not recognised; dialogue portraits are left unchanged.");
            return;
        }
        portraitHook = safetyhook::create_mid(managedCode + portraitUpdateOffset, WatchPortraits);
        if (portraitHook) SPDLOG_INFO("Portrait fix installed at RVA 0x{:X}.", Rva(managedCode + portraitUpdateOffset));
    }

    SafetyHookMid worldPanelHook{};
    std::atomic<float> centredPanelRatio{ 1.0f };

    void MoveFromEdgeToCentre(SafetyHookContext& ctx)
    {
        constexpr float HalfWidth = 960.0f, HalfHeight = 540.0f;
        const float ratio = centredPanelRatio.load(std::memory_order_relaxed);
        ctx.xmm7.f32[0] -= HalfWidth * (std::max)(ratio - 1.0f, 0.0f);
        ctx.xmm8.f32[0] -= HalfHeight * (std::max)(1.0f / ratio - 1.0f, 0.0f);
    }

    void InstallWorldPanelFix()
    {
        constexpr std::uint8_t storePosition[] = { 0xC5, 0xFA, 0x11, 0x3E, 0xC5, 0x7A, 0x11, 0x46, 0x04 };
        auto* found = FindInMethod(panelPositionOffset, storePosition, 0x180);
        if (!found) {
            SPDLOG_ERROR("Panel position code not recognised; panels placed in the world are left unchanged.");
            return;
        }
        worldPanelHook = safetyhook::create_mid(found, MoveFromEdgeToCentre);
        if (worldPanelHook) SPDLOG_INFO("World panel fix installed at RVA 0x{:X}.", Rva(found));
    }

    SafetyHookMid mouseAreaHook{};

    void FitMouseToWidescreenLimits(SafetyHookContext& ctx)
    {
        auto* position = reinterpret_cast<float*>(ctx.rbx);
        const float ratio = centredPanelRatio.load(std::memory_order_relaxed);
        position[0] /= (std::max)(ratio, 1.0f);
        position[1] *= (std::min)(ratio, 1.0f);
    }

    void InstallMouseAreaFix()
    {
        constexpr std::uint8_t compareWithLimits[] = { 0xC5, 0xFA, 0x10, 0x03, 0xC5, 0xF1, 0x57, 0xC9, 0xC5, 0xF8, 0x2E, 0xC8 };
        auto* found = FindInMethod(mouseInsideOffset, compareWithLimits, 0x180);
        if (!found) {
            SPDLOG_ERROR("Mouse area code not recognised; some buttons may not react to the mouse.");
            return;
        }
        mouseAreaHook = safetyhook::create_mid(found, FitMouseToWidescreenLimits);
        if (mouseAreaHook) SPDLOG_INFO("Mouse area fix installed at RVA 0x{:X}.", Rva(found));
    }

    void KeepDistantTreesDetailed(float aspect)
    {
        constexpr std::uint8_t loadInstance[] = { 0x48, 0x8B, 0x0D };
        constexpr size_t LoadLength = 7, DetailOffset = 0x78;
        constexpr float UltrawideRatio = 1.2f, TripleScreenRatio = 2.0f;
        static bool logged = false;
        const float ratio = aspect / BaseAspect;
        if (!settings.detailedTrees || !treeDetailSetterOffset || ratio < UltrawideRatio) return;
        const auto* setter = managedCode + treeDetailSetterOffset;
        if (!InImage(setter, 16) || std::memcmp(setter, loadInstance, sizeof(loadInstance)) || setter[LoadLength] != 0xE9) {
            if (!std::exchange(logged, true)) SPDLOG_ERROR("Tree detail code not recognised; distant trees are left unchanged.");
            return;
        }
        std::int32_t displacement = 0, current = 0;
        std::uintptr_t instance = 0;
        std::memcpy(&displacement, setter + sizeof(loadInstance), sizeof(displacement));
        if (!Read(reinterpret_cast<std::uintptr_t>(setter) + LoadLength + displacement, instance) || !instance || !Read(instance + DetailOffset, current)) return;
        const std::int32_t wanted = ratio > TripleScreenRatio ? -2 : -1;
        if (current <= wanted) return;
        reinterpret_cast<void (*)(void*, std::int32_t)>(const_cast<std::uint8_t*>(setter))(nullptr, wanted);
        if (!std::exchange(logged, true)) SPDLOG_INFO("Tree detail {} set to {}.", current, wanted);
    }

    DWORD WINAPI DisplayTypeThread(void*)
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        if (!FindSceneViewType()) {
            SPDLOG_ERROR("Scene view type not found; the picture stays 16:9.");
            return 1;
        }
        InstallVignetteFix();
        if (settings.skipIntro) InstallIntroSkip();
        InstallCutInFix();
        InstallPortraitFix();
        InstallWorldPanelFix();
        InstallMouseAreaFix();
        ObjectScanner scanner(sceneViewType, "Scene views");
        std::set<int> logged;
        for (;;) {
            WaitForSingleObject(displayChanged, 200);
            const float aspect = windowAspect.load(std::memory_order_relaxed);
            if (aspect <= 0.0f || !aspectEnabled.load(std::memory_order_relaxed)) continue;
            KeepDistantTreesDetailed(aspect);
            const int target = UniformDisplayType(movieShown.load(std::memory_order_relaxed) ? BaseAspect : aspect);
            for (auto view : scanner.Scan()) {
                FitDrawingSize(view, aspect);
                const int old = SetDisplayType(view, target);
                if (old >= 0 && logged.insert(old << 8 | target).second) {
                    SPDLOG_INFO("Scene view display type {} set to {}.", old, target);
                }
            }
        }
    }

    enum Anchor { TopLeft, CenterLeft, BottomLeft, TopCenter, Center, BottomCenter, TopRight, CenterRight, BottomRight };

    constexpr size_t FlagsOffset = 0x50, DirtyOffset = 0x4E, ComponentOffset = 0x20, NextOffset = 0x38, ChildOffset = 0x118;
    constexpr size_t PositionOffset = 0x60, ScaleOffset = 0x80;
    constexpr size_t ShapeHalfSizeOffset = 0xF0, ShapePositionOffset = 0x100;
    constexpr int AdjustShift = 16, AnchorShift = 41, ScaleShift = 47;
    constexpr std::uint64_t LayoutMask = 1ull << AdjustShift | 0xFull << AnchorShift | 3ull << ScaleShift;
    constexpr std::uint8_t TransformDirty = 1, ShapeDirty = 4;

    constexpr std::uint64_t Proportional(Anchor anchor)
    {
        return 1ull << AdjustShift | static_cast<std::uint64_t>(anchor) << AnchorShift | 2ull << ScaleShift;
    }
    constexpr std::uint64_t Stretched = 1ull << ScaleShift;
    constexpr std::uint64_t CoverFlag = 1ull << 62;
    constexpr std::uint64_t Cover = CoverFlag | Stretched;
    constexpr std::uint64_t Unchanged = ~0ull;
    constexpr std::uint64_t ShrunkFlag = 1ull << 63;

    constexpr std::uint64_t Shrunk(Anchor anchor)
    {
        return ShrunkFlag | Proportional(anchor);
    }

    constexpr int AnchorRow(std::uint64_t layout) { return static_cast<int>(layout >> AnchorShift & 0xF) % 3; }
    constexpr int AnchorColumn(std::uint64_t layout) { return static_cast<int>(layout >> AnchorShift & 0xF) / 3; }

    struct LayoutRule
    {
        const char* view;
        const char* node;
        std::uint64_t layout;
    };

    constexpr char WholeView[] = "";
    constexpr char Root[] = "RootWindow";

    constexpr LayoutRule layoutRules[] = {
        { "GUI010000", WholeView, Proportional(BottomCenter) },
        { "GUI030000", WholeView, Stretched },
        { "GUI030010", WholeView, Proportional(BottomRight) },
        { "GUI030800", Root, Proportional(Center) },
        { "GUI030900", WholeView, Proportional(BottomRight) },
        { "GUI031100", Root, Proportional(BottomCenter) },
        { "GUI031103", Root, Proportional(BottomCenter) },
        { "GUI031200", Root, Proportional(TopCenter) },
        { "GUI031300", "PNL_BattleTurn", Proportional(TopLeft) },
        { "GUI031300", "PNL_BattleKeyGuide", Proportional(BottomLeft) },
        { "GUI031400", WholeView, Proportional(BottomLeft) },
        { "GUI031500", Root, Proportional(BottomRight) },
        { "GUI032102", WholeView, Proportional(BottomRight) },
        { "GUI032001", "PNL_BattleInfo_TotalDamageCenter", Proportional(Center) },
        { "GUI032001", "PNL_BattleInfo_TotalDamage", Proportional(TopLeft) },
        { "GUI031104", Root, Shrunk(Center) },
        { "GUI032121", Root, Proportional(Center) },
        { "GUI032200", Root, Shrunk(Center) },
        { "GUI032300", Root, Shrunk(TopCenter) },
        { "GUI032310", Root, Shrunk(Center) },
        { "GUI032700", Root, Stretched },
        { "GUI032700", "PNL_Parts00_00", Proportional(BottomLeft) },
        { "GUI032700", "PNL_InfoArrow_00", Proportional(BottomLeft) },
        { "GUI032700", "PNL_InfoArrow_Target", Proportional(Center) },
        { "GUI032320", Root, Proportional(Center) },
        { "GUI040001", WholeView, Cover },
        { "GUI040400", WholeView, Proportional(BottomCenter) },
        { "GUI040401", WholeView, Proportional(BottomCenter) },
        { "GUI040402", WholeView, Proportional(BottomCenter) },
        { "GUI040403", WholeView, Proportional(BottomCenter) },
        { "GUI040404", WholeView, Proportional(BottomCenter) },
    };

    constexpr const char* unchangedViews[] = {
        "Fade", "GUI030400", "GUI030901", "GUI031600", "GUI031710", "GUI031900", "GUI032000",
    };

    bool StaysUnchanged(const std::string& name)
    {
        return std::any_of(std::begin(unchangedViews), std::end(unchangedViews), [&](const char* prefix) { return name.rfind(prefix, 0) == 0; });
    }

    bool IsMenuPage(const std::string& name)
    {
        return name.rfind("GUI04", 0) == 0 || name == "GUI010420";
    }

    template <typename T>
    bool Write(std::uintptr_t address, const T& value)
    {
        SIZE_T done = 0;
        return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), &value, sizeof(T), &done) && done == sizeof(T);
    }

    void MarkDirty(std::uintptr_t node, std::uint8_t bit)
    {
        std::uint8_t dirty = 0;
        if (Read(node + DirtyOffset, dirty)) Write(node + DirtyOffset, static_cast<std::uint8_t>(dirty | bit));
    }

    struct Size
    {
        float width, height;
    };

    void SetScale(std::uintptr_t node, Size wanted)
    {
        Size scale{};
        if (!Read(node + ScaleOffset, scale) || (scale.width == wanted.width && scale.height == wanted.height)) return;
        Write(node + ScaleOffset, wanted);
        MarkDirty(node, TransformDirty);
    }

    std::string ObjectName(std::uintptr_t component)
    {
        std::uintptr_t gameObject = 0, text = 0;
        std::uint32_t length = 0;
        wchar_t wide[64]{};
        if (!component || !Read(component + 0x10, gameObject) || !gameObject
            || !Read(gameObject + 0x28, text) || !text || !Read(text + 0x10, length) || length == 0 || length >= std::size(wide)
            || !ReadMemory(text + 0x14, wide, length * sizeof(wchar_t))) return {};
        std::string name;
        for (std::uint32_t i = 0; i < length; ++i) name += wide[i] < 128 ? static_cast<char>(wide[i]) : '?';
        return name;
    }

    std::string ViewName(std::uintptr_t view)
    {
        std::uintptr_t component = 0;
        return Read(view + ComponentOffset, component) ? ObjectName(component) : std::string{};
    }

    std::string NodeName(std::uintptr_t node)
    {
        std::uintptr_t text = 0;
        wchar_t wide[64]{};
        if (!Read(node + 0x10, text) || !text || !ReadMemory(text, wide, sizeof(wide))) return {};
        std::string name;
        for (size_t i = 0; i < std::size(wide) && wide[i]; ++i) name += wide[i] < 128 ? static_cast<char>(wide[i]) : '?';
        return name;
    }

    std::uintptr_t FindPanel(std::uintptr_t first, const std::string& wanted, int depth = 0)
    {
        std::uintptr_t node = first;
        for (int count = 0; node && count < 64; ++count) {
            if (NodeName(node) == wanted) return node;
            if (!Read(node + NextOffset, node)) break;
        }
        node = first;
        for (int count = 0; node && count < 64 && depth < 3; ++count) {
            std::uintptr_t type = 0, child = 0;
            if (Read(node, type) && type == guiPanelType && Read(node + ChildOffset, child)) {
                if (const auto found = FindPanel(child, wanted, depth + 1)) return found;
            }
            if (!Read(node + NextOffset, node)) break;
        }
        return 0;
    }

    std::uintptr_t FindNode(std::uintptr_t view, const std::string& wanted)
    {
        std::uintptr_t node = 0;
        if (wanted.empty()) return view;
        if (!Read(view + ChildOffset, node) || !node || wanted == Root) return node;
        return Read(node + ChildOffset, node) ? FindPanel(node, wanted) : 0;
    }

    constexpr Size ScreenHalfSize{ 960.0f, 540.0f };

    struct Shape
    {
        Size half, position;
    };

    struct Screen
    {
        float ratio = 1.0f;
        bool active = false;

        bool Wide() const { return ratio > 1.0f; }
        Size Extra() const
        {
            constexpr float Margin = 2.0f;
            return { Wide() ? 2.0f * ScreenHalfSize.width * (ratio - 1.0f) + Margin : 0.0f,
                Wide() ? 0.0f : 2.0f * ScreenHalfSize.height * (1.0f / ratio - 1.0f) + Margin };
        }
        std::uint64_t Layout(std::uint64_t layout) const
        {
            if (!Wide()) return layout & CoverFlag ? Stretched : layout;
            if (layout & CoverFlag || !(layout >> AdjustShift & 1)) return layout & CoverFlag ? Proportional(Center) : layout;
            return Proportional(Center);
        }
    };

    bool IsBackdropTexture(const std::string& name, bool wide)
    {
        return name.find("Bg") != std::string::npos || name == "tex_Capture" || name == "tex_Demo"
            || (!wide && (name == "tex_Monster" || name == "tex_Player"));
    }

    bool IsLetterboxBar(const std::string& name)
    {
        return name.rfind("rect_TBLine", 0) == 0;
    }

    bool IsCharacterPicture(const std::string& name)
    {
        return name == "PNL_CharactorFace" || name == "PNL_ScrollFilter";
    }

    class BackdropFitter
    {
    public:
        void Fit(std::uintptr_t node, std::uint64_t layout, const Screen& screen, bool pastAdjusted, int depth = 0)
        {
            for (int count = 0; node && count < 256; ++count) {
                std::uintptr_t type = 0, next = 0, child = 0;
                std::uint64_t flags = 0;
                if (!Read(node, type) || !Read(node + NextOffset, next)) return;
                if (type == guiRectType || type == guiTextureType) {
                    FitShape(node, type, layout, screen);
                } else if ((depth == 0 || type == guiPanelType) && depth < 8 && Read(node + FlagsOffset, flags)
                    && (depth == 0 || pastAdjusted || !(flags >> AdjustShift & 1)) && Read(node + ChildOffset, child)) {
                    if (layout & ShrunkFlag && IsCharacterPicture(NodeName(node))) SetScale(node, { screen.active && screen.Wide() ? screen.ratio : 1.0f, 1.0f });
                    Fit(child, layout, screen, pastAdjusted, depth + 1);
                }
                node = next;
            }
        }

    private:
        static bool Near(float a, float b) { return std::fabs(a - b) <= 0.5f; }
        static bool Same(const Shape& a, const Shape& b) { return !std::memcmp(&a, &b, sizeof(Shape)); }

        static bool FullScreen(const Shape& shape, bool centered)
        {
            const bool covers = shape.half.width >= ScreenHalfSize.width - 0.5f && shape.half.height >= ScreenHalfSize.height - 0.5f
                && (Near(shape.half.width, ScreenHalfSize.width) || Near(shape.half.height, ScreenHalfSize.height));
            return covers && (Near(shape.position.height, 0.0f) || (centered && Near(shape.position.height, ScreenHalfSize.height)));
        }

        static float Shift(float extra, int anchor, bool centered)
        {
            return centered ? extra * 0.5f * static_cast<float>(1 - anchor) : extra * -0.5f * static_cast<float>(anchor);
        }

        void FitShape(std::uintptr_t node, std::uintptr_t type, std::uint64_t layout, const Screen& screen)
        {
            Shape shape{};
            if (!Read(node + ShapeHalfSizeOffset, shape.half) || !Read(node + ShapePositionOffset, shape.position)
                || shape.half.width < ScreenHalfSize.width - 0.5f) return;
            const auto known = fitted.find(node);
            const bool ours = known != fitted.end() && Same(known->second.now, shape);
            const Shape original = ours ? known->second.original : shape;
            std::uint64_t flags = 0;
            if (!Read(node + FlagsOffset, flags)) return;
            constexpr std::uint64_t CenterPoint = 5;
            const bool centered = (flags >> AnchorShift & 0xF) == CenterPoint;
            const bool outward = layout & ShrunkFlag && (flags >> AnchorShift & 3) == 0
                && (screen.Wide() || original.half.height > ScreenHalfSize.height);
            const std::string name = NodeName(node);
            const bool bar = type == guiRectType && IsLetterboxBar(name);
            if (!ours) {
                if (known != fitted.end()) fitted.erase(known);
                if (!bar && !outward && (!FullScreen(original, centered) || (type == guiTextureType && !IsBackdropTexture(name, screen.Wide())))) return;
            }
            Shape wanted = original;
            if (screen.active && bar) {
                wanted.half.height = 0.0f;
            } else if (screen.active && outward) {
                wanted.half.width += screen.Extra().width * 0.5f;
                if (!screen.Wide()) wanted.half.height += screen.Extra().height * 0.5f + std::fabs(original.position.height);
            } else if (screen.active) {
                Size extra = screen.Extra();
                if (layout & CoverFlag) extra.height = screen.Wide() ? extra.width * ScreenHalfSize.height / ScreenHalfSize.width : 0.0f;
                wanted.half.width += extra.width * 0.5f;
                wanted.half.height += extra.height * 0.5f;
                wanted.position.width += Shift(extra.width, screen.Wide() ? 1 : AnchorColumn(layout), centered);
                wanted.position.height += Shift(extra.height, screen.Wide() ? 1 : AnchorRow(layout), centered);
            }
            if (Same(wanted, shape)) return;
            Write(node + ShapeHalfSizeOffset, wanted.half);
            Write(node + ShapePositionOffset, wanted.position);
            MarkDirty(node, ShapeDirty);
            if (screen.active) fitted[node] = { original, wanted };
            else fitted.erase(node);
        }

        struct Fitted
        {
            Shape original, now;
        };
        std::map<std::uintptr_t, Fitted> fitted;
    };

    void ShrinkRoot(std::uintptr_t root, float scale, int row)
    {
        Size current{};
        if (!Read(root + ScaleOffset, current) || current.width != current.height || current.width == scale) return;
        Write(root + ScaleOffset, Size{ scale, scale });
        Write(root + PositionOffset, Size{ ScreenHalfSize.width * (1.0f - scale), ScreenHalfSize.height * static_cast<float>(row) * (1.0f - scale) });
        MarkDirty(root, TransformDirty);
    }

    bool LayoutFlagsKnown()
    {
        if (!FindAll("48 8B 42 50 48 C1 E8 29 83 E0 0F C3").empty() && !FindAll("48 8B 42 50 48 C1 E8 2F 83 E0 03 C3").empty()) return true;
        SPDLOG_ERROR("GUI layout flags have moved in this game version; the HUD is left unchanged.");
        return false;
    }

    struct Changed
    {
        std::string name;
        std::uint64_t original;
    };

    class LayoutChanger
    {
    public:
        void Apply(std::uintptr_t node, const std::string& name, std::uint64_t rule, const Screen& screen)
        {
            if (rule & ShrunkFlag) ShrinkRoot(node, screen.active && !screen.Wide() ? screen.ratio : 1.0f, AnchorRow(rule));
            if (rule & ShrunkFlag && !screen.Wide()) return;
            std::uint64_t flags = 0;
            if (!node || !Read(node + FlagsOffset, flags)) return;
            const std::uint64_t layout = flags & LayoutMask;
            auto entry = changed.find(node);
            if (entry != changed.end() && entry->second.name != name) {
                changed.erase(entry);
                entry = changed.end();
            }
            if (entry == changed.end()) {
                if (!screen.active) return;
                entry = changed.emplace(node, Changed{ name, layout }).first;
            }
            const std::uint64_t target = screen.active ? screen.Layout(rule) : entry->second.original;
            if (layout == target) return;
            Write(node + FlagsOffset, (flags & ~LayoutMask) | target);
            MarkDirty(node, TransformDirty);
        }

    private:
        std::map<std::uintptr_t, Changed> changed;
    };

    bool HasAdjustedNode(std::uintptr_t node, int depth = 0)
    {
        for (int count = 0; node && count < 64; ++count) {
            std::uintptr_t type = 0, next = 0, child = 0;
            std::uint64_t flags = 0;
            if (!Read(node, type) || !Read(node + NextOffset, next) || !Read(node + FlagsOffset, flags)) return false;
            if (depth == 0 || type == guiPanelType) {
                if (flags >> AdjustShift & 1) return true;
                if (depth < 3 && Read(node + ChildOffset, child) && HasAdjustedNode(child, depth + 1)) return true;
            }
            node = next;
        }
        return false;
    }

    void RefreshAdjustedNodes(std::uintptr_t node, int depth = 0)
    {
        for (int count = 0; node && count < 64; ++count) {
            std::uintptr_t type = 0, next = 0, child = 0;
            std::uint64_t flags = 0;
            if (!Read(node, type) || !Read(node + NextOffset, next) || !Read(node + FlagsOffset, flags)) return;
            if (flags >> AdjustShift & 1) MarkDirty(node, TransformDirty);
            if ((depth == 0 || type == guiPanelType) && depth < 4 && Read(node + ChildOffset, child)) RefreshAdjustedNodes(child, depth + 1);
            node = next;
        }
    }

    SafetyHookMid panelAnchorHook{};

    void AnchorPanelsToCentre(SafetyHookContext& ctx)
    {
        constexpr std::uint64_t ProportionalScale = 2;
        constexpr size_t AnchorEntrySize = 16;
        const auto flags = At<std::uint64_t>(ctx.rsi, FlagsOffset);
        if ((flags >> ScaleShift & 3) == ProportionalScale && centredPanelRatio.load(std::memory_order_relaxed) > 1.0f) ctx.rax = Center * AnchorEntrySize;
    }

    bool InstallPanelAnchorFix()
    {
        const auto anchorIndex = FindAll("48 C1 E9 29 C1 E1 04");
        const auto loads = FindAll("C5 7B 10 AC 03 20 03 00 00");
        if (anchorIndex.size() != 1 || loads.size() != 1 || loads[0] < anchorIndex[0] || loads[0] - anchorIndex[0] > 0x200) {
            SPDLOG_ERROR("Panel anchor code not recognised; the HUD is left unchanged.");
            return false;
        }
        panelAnchorHook = safetyhook::create_mid(loads[0], AnchorPanelsToCentre);
        if (panelAnchorHook) SPDLOG_INFO("Panel anchor fix installed at RVA 0x{:X}.", Rva(loads[0]));
        return static_cast<bool>(panelAnchorHook);
    }

    void FitDamageNumbers(std::uintptr_t root, const Screen& screen)
    {
        const Size scale = screen.active ? Size{ (std::min)(1.0f, 1.0f / screen.ratio), (std::min)(1.0f, screen.ratio) } : Size{ 1.0f, 1.0f };
        std::uintptr_t panel = 0;
        if (!Read(root + ChildOffset, panel)) return;
        for (int count = 0; panel && count < 64; ++count) {
            if (NodeName(panel).rfind("PNL_ButtleInfo_Damage", 0) == 0) SetScale(panel, scale);
            if (!Read(panel + NextOffset, panel)) return;
        }
    }

    struct TrackedView
    {
        std::uintptr_t component = 0, root = 0;
        std::string name;
        std::vector<const LayoutRule*> rules;
        std::uint64_t layout = Unchanged;
        bool fitted = false, stretchedRoot = false;
    };

    TrackedView Track(std::uintptr_t view, std::uintptr_t component, std::uintptr_t root)
    {
        TrackedView tracked{ component, root, ViewName(view) };
        std::uint64_t flags = 0;
        if (tracked.name.empty() || StaysUnchanged(tracked.name) || !Read(view + FlagsOffset, flags)) return tracked;
        for (const auto& rule : layoutRules) {
            if (tracked.name != rule.view) continue;
            tracked.rules.push_back(&rule);
            if ((rule.node == WholeView || rule.node == Root) && rule.layout != Stretched) tracked.layout = rule.layout;
        }
        if (!tracked.rules.empty()) return tracked;
        const std::uint64_t layout = flags & LayoutMask;
        std::uint64_t rootFlags = 0;
        constexpr std::uint64_t StretchedRoot = 1ull << AdjustShift | Stretched;
        if (layout == Stretched && Read(root + FlagsOffset, rootFlags) && (rootFlags & LayoutMask) == StretchedRoot) {
            tracked.stretchedRoot = true;
            tracked.layout = Proportional(Center);
            return tracked;
        }
        if ((layout != Proportional(TopLeft) && layout != Stretched) || HasAdjustedNode(root)) return tracked;
        tracked.layout = layout == Proportional(TopLeft) && IsMenuPage(tracked.name) ? layout : Proportional(Center);
        return tracked;
    }

    constexpr std::uint64_t HiddenFlag = 1ull << 4;
    constexpr char PartyPage[] = "GUI040400";
    constexpr char SavePage[] = "GUI050700";
    constexpr char FieldMarkers[] = "GUI030400";
    constexpr char DamageNumbers[] = "GUI032000";
    constexpr char MoviePlayer[] = "GUI100000";

    class ViewList
    {
    public:
        const std::vector<std::uintptr_t>& Update()
        {
            for (auto component : components) {
                if (!ValidView(component) || !Linked(component)) continue;
                Walk(component);
                return views;
            }
            components.clear();
            views.clear();
            if (const ULONGLONG now = GetTickCount64(); now >= nextScan) {
                nextScan = now + ScanInterval;
                for (auto view : scanner.Scan(1)) {
                    std::uintptr_t component = 0;
                    if (!Read(view + ComponentOffset, component) || ValidView(component) != view || !Linked(component)) continue;
                    Walk(component);
                    SPDLOG_INFO("GUI view list found with {} views.", views.size());
                    break;
                }
            }
            return views;
        }

    private:
        static constexpr size_t ViewOffset = 0x110, PreviousOffset = 0x20, FollowingOffset = 0x28, MaxViews = 4096;
        static constexpr ULONGLONG ScanInterval = 1500;

        std::uintptr_t ValidView(std::uintptr_t component)
        {
            std::uintptr_t view = 0, type = 0, back = 0;
            return component && Read(component + ViewOffset, view) && view && Read(view, type) && type == guiViewType
                && Read(view + ComponentOffset, back) && back == component ? view : 0;
        }

        bool Linked(std::uintptr_t component)
        {
            std::uintptr_t previous = 0, following = 0, back = 0, forth = 0;
            return Read(component + PreviousOffset, previous) && Read(component + FollowingOffset, following)
                && Read(previous + FollowingOffset, forth) && Read(following + PreviousOffset, back) && forth == component && back == component;
        }

        void Walk(std::uintptr_t start)
        {
            std::vector<std::uintptr_t> found{ start }, foundViews{ ValidView(start) };
            for (const size_t link : { FollowingOffset, PreviousOffset }) {
                std::uintptr_t component = start;
                while (found.size() < MaxViews && Read(component + link, component) && component != start) {
                    const auto view = ValidView(component);
                    if (!view) break;
                    found.push_back(component);
                    foundViews.push_back(view);
                }
            }
            components = std::move(found);
            views = std::move(foundViews);
        }

        ObjectScanner scanner{ guiViewType, "GUI views" };
        std::vector<std::uintptr_t> components, views;
        ULONGLONG nextScan = 0;
    };

    DWORD WINAPI HudThread(void*)
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        while (!sceneViewType) Sleep(1000);
        if (!guiViewType || !guiRectType || !guiTextureType || !guiPanelType) {
            SPDLOG_ERROR("GUI types not found; the HUD is left unchanged.");
            return 1;
        }
        if (!LayoutFlagsKnown() || !InstallPanelAnchorFix()) return 1;
        ViewList list;
        LayoutChanger changer;
        BackdropFitter backdrops;
        std::map<std::uintptr_t, TrackedView> trackedViews;
        Screen last;
        for (unsigned tick = 0;; ++tick) {
            Sleep(50);
            const float aspect = windowAspect.load(std::memory_order_relaxed);
            if (aspect <= 0.0f) continue;
            Screen screen{ aspect / BaseAspect };
            screen.active = hudEnabled.load(std::memory_order_relaxed) && aspectEnabled.load(std::memory_order_relaxed) && std::fabs(aspect - BaseAspect) > 0.01f;
            const bool restore = last.active && (!screen.active || screen.Wide() != last.Wide());
            if (restore) {
                screen = last;
                screen.active = false;
            }
            bool partyShown = false, saveShown = false, fieldLoaded = false, movie = false;
            const bool refit = restore || screen.active != last.active || screen.ratio != last.ratio;
            centredPanelRatio.store(screen.active ? screen.ratio : 1.0f, std::memory_order_relaxed);
            for (auto view : list.Update()) {
                std::uintptr_t type = 0, component = 0, root = 0;
                std::uint64_t flags = 0, rootFlags = 0;
                if (!Read(view, type) || type != guiViewType || !Read(view + ComponentOffset, component) || !Read(view + ChildOffset, root) || !root
                    || !Read(view + FlagsOffset, flags) || !Read(root + FlagsOffset, rootFlags)) continue;
                if (refit) RefreshAdjustedNodes(view);
                auto& tracked = trackedViews[view];
                if (tracked.component != component || tracked.root != root || tracked.name.empty()) tracked = Track(view, component, root);
                const bool shown = !((flags | rootFlags) & HiddenFlag);
                if (tracked.name == FieldMarkers) fieldLoaded = true;
                if (shown && tracked.name == PartyPage) partyShown = true;
                if (shown && tracked.name == SavePage) saveShown = true;
                if (shown && tracked.name == MoviePlayer) movie = true;
                if (!screen.active && !restore) continue;
                if (tracked.name == DamageNumbers) FitDamageNumbers(root, screen);
                if (tracked.rules.empty()) {
                    if (tracked.layout != Unchanged) changer.Apply(tracked.stretchedRoot ? root : view, tracked.name, tracked.layout, screen);
                } else {
                    for (const auto* rule : tracked.rules) changer.Apply(FindNode(view, rule->node), tracked.name + rule->node, rule->layout, screen);
                }
                if (!refit && tracked.fitted && !(shown && tick % 5 == 0)) continue;
                if (tracked.layout != Unchanged) backdrops.Fit(root, tracked.layout, screen, (tracked.layout & ShrunkFlag) != 0);
                tracked.fitted = true;
            }
            const bool narrow = screen.active && !screen.Wide();
            partyPageFills.store(narrow && partyShown, std::memory_order_relaxed);
            savePageShown.store(narrow && saveShown && !fieldLoaded, std::memory_order_relaxed);
            if (movieShown.exchange(movie) != movie) SetEvent(displayChanged);
            if (restore) trackedViews.clear();
            last = screen;
        }
    }

    std::vector<SafetyHookMid> projectionHooks;
    int projectionCameraReg = -1;

    std::uintptr_t ContextReg(const SafetyHookContext& ctx, int reg)
    {
        switch (reg) {
        case 0: return ctx.rax;
        case 1: return ctx.rcx;
        case 2: return ctx.rdx;
        case 3: return ctx.rbx;
        case 5: return ctx.rbp;
        case 6: return ctx.rsi;
        case 7: return ctx.rdi;
        default: return 0;
        }
    }

    void AdjustFOV(SafetyHookContext& ctx)
    {
        const std::uintptr_t camera = ContextReg(ctx, projectionCameraReg);
        if (!camera) return;
        const std::string name = ObjectName(camera);
        if (name.find("WipeCamera") != std::string::npos) {
            const float screen = windowAspect.load(std::memory_order_relaxed);
            if (name.find("_DEFAULT_") != std::string::npos) {
                const bool pictureWidened = screen > BaseAspect && hudEnabled.load(std::memory_order_relaxed);
                if (screen > 0.0f && !pictureWidened && aspectEnabled.load(std::memory_order_relaxed)) ctx.xmm8.f32[0] = At<float>(camera, 0x44) * BaseAspect / screen;
                return;
            }
            const float picture = aspectEnabled.load(std::memory_order_relaxed) && !partyPageFills.load(std::memory_order_relaxed) ? BaseAspect : screen;
            At<float>(camera, 0x44) = picture;
            ctx.xmm8.f32[0] = picture;
            if (picture == BaseAspect) return;
        }
        const float aspect = At<float>(camera, 0x44);
        const float window = windowAspect.load(std::memory_order_relaxed);
        if (std::fabs(aspect - window) > 0.01f) return;
        constexpr float WidestPortraitAngle = 20.0f * 3.14159265f / 180.0f;
        if (takingPortraits.load(std::memory_order_relaxed) && ctx.xmm0.f32[0] < WidestPortraitAngle && aspectEnabled.load(std::memory_order_relaxed)) {
            ctx.xmm8.f32[0] = BaseAspect;
            return;
        }
        if (savePageShown.load(std::memory_order_relaxed)) return;
        ctx.xmm0.f32[0] = WidenedFOV(camera, aspect, ctx.xmm0.f32[0]);
    }

    void InstallFOVHooks()
    {
        const auto sites = FindAll("C5 FA 10 ?? 38 C5 FA 59 05 ?? ?? ?? ?? C5 FA 59 05 ?? ?? ?? ?? C5 FA 10 ?? 30");
        if (sites.empty() || sites.size() > 4) {
            SPDLOG_ERROR("Camera projection code found {} times; FOV left unchanged.", sites.size());
            return;
        }
        for (auto site : sites) {
            const std::uint8_t modrm = site[3];
            const int reg = modrm & 7;
            if ((modrm & 0xC0) != 0x40 || reg == 4 || (site[24] & 7) != reg || (projectionCameraReg >= 0 && projectionCameraReg != reg)) {
                SPDLOG_ERROR("Unexpected camera projection code at RVA 0x{:X}; FOV left unchanged.", Rva(site));
                return;
            }
            projectionCameraReg = reg;
        }
        for (auto site : sites) {
            if (auto hook = safetyhook::create_mid(site + 21, AdjustFOV)) {
                SPDLOG_INFO("Camera FOV hook installed at RVA 0x{:X}.", Rva(site + 21));
                projectionHooks.push_back(std::move(hook));
            }
        }
    }

    struct WindowCandidate
    {
        HWND handle = nullptr;
        std::int64_t area = 0;
    };

    BOOL CALLBACK EnumGameWindow(HWND window, LPARAM parameter)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) || IsIconic(window)) return TRUE;
        RECT client{};
        if (!GetClientRect(window, &client)) return TRUE;
        auto& candidate = *reinterpret_cast<WindowCandidate*>(parameter);
        const auto area = static_cast<std::int64_t>(client.right) * client.bottom;
        if (client.right >= 320 && client.bottom >= 180 && area > candidate.area) {
            candidate.handle = window;
            candidate.area = area;
        }
        return TRUE;
    }

    HWND FindGameWindow()
    {
        WindowCandidate candidate{};
        EnumWindows(EnumGameWindow, reinterpret_cast<LPARAM>(&candidate));
        return candidate.handle;
    }

    void ResizeWindow(HWND window)
    {
        MONITORINFO monitor{ sizeof(MONITORINFO) };
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;

        const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        const LONG_PTR desiredStyle = settings.borderless
            ? (style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE)) | static_cast<LONG_PTR>(WS_POPUP)
            : style;
        const RECT bounds = settings.borderless ? monitor.rcMonitor : monitor.rcWork;
        const int boundsWidth = bounds.right - bounds.left;
        const int boundsHeight = bounds.bottom - bounds.top;
        const double fit = (std::min)({ 1.0, static_cast<double>(boundsWidth) / settings.width, static_cast<double>(boundsHeight) / settings.height });
        const int width = static_cast<int>(settings.width * fit);
        const int height = static_cast<int>(settings.height * fit);
        RECT frame{ 0, 0, width, height };
        if (!settings.borderless) {
            AdjustWindowRectEx(&frame, static_cast<DWORD>(desiredStyle), GetMenu(window) != nullptr,
                static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)));
        }
        const int outerWidth = frame.right - frame.left;
        const int outerHeight = frame.bottom - frame.top;
        const int x = bounds.left + (boundsWidth - outerWidth) / 2;
        const int y = bounds.top + (boundsHeight - outerHeight) / 2;

        RECT current{};
        GetWindowRect(window, &current);
        if (style == desiredStyle && current.left == x && current.top == y
            && current.right - current.left == outerWidth && current.bottom - current.top == outerHeight) {
            return;
        }
        if (style != desiredStyle) SetWindowLongPtrW(window, GWL_STYLE, desiredStyle);
        SetWindowPos(window, nullptr, x, y, outerWidth, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SPDLOG_INFO("Window client size set to {}x{}; borderless={}.", width, height, settings.borderless);
    }

    void TrackWindowAspect(HWND window)
    {
        RECT client{};
        if (!GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) return;
        const float aspect = static_cast<float>(client.right) / static_cast<float>(client.bottom);
        if (std::fabs(windowAspect.exchange(aspect) - aspect) > 0.001f) {
            SPDLOG_INFO("Window {}x{} (aspect {:.3f}).", client.right, client.bottom, aspect);
        }
    }

    bool InitializeLogging()
    {
        WCHAR dllPath[MAX_PATH] = {};
        if (GetModuleFileNameW(thisModule, dllPath, MAX_PATH) == 0) return false;
        FixPath = fs::path(dllPath).parent_path();
        std::ofstream(FixPath / sLogFile, std::ios::trunc);
        try {
            auto logger = std::make_shared<spdlog::logger>("MHStories3_ARFix",
                std::make_shared<spdlog::sinks::rotating_file_sink_mt>((FixPath / sLogFile).string(), 5 * 1024 * 1024, 1));
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            SPDLOG_INFO("Monster Hunter Stories 3 Any Aspect Ratio fix {} initialized.", sFixVersion);
            return true;
        } catch (...) {
            return false;
        }
    }

    fs::file_time_type configTime{};

    void LoadConfiguration()
    {
        const fs::path path = FixPath / sConfigFile;
        if (!fs::exists(path)) {
            std::ofstream(path) << "[AspectRatio]\nEnabled = true\n\n"
                                << "[Resolution]\nWidth = 0\nHeight = 0\nBorderless = true\n\n"
                                << "[FOV]\nFOVScale = 1.0\n\n"
                                << "[HUD]\nAlignToEdges = true\n\n"
                                << "[Intro]\nSkip = true\n\n"
                                << "[Graphics]\nDisableVignette = true\nDetailedTrees = true\n";
        }
        std::error_code error;
        configTime = fs::last_write_time(path, error);
        Settings loaded = settings;
        if (std::ifstream iniFile(path); iniFile) {
            inipp::Ini<char> ini;
            ini.parse(iniFile);
            ini.strip_trailing_comments();
            inipp::get_value(ini.sections["AspectRatio"], "Enabled", loaded.aspectRatio);
            inipp::get_value(ini.sections["Resolution"], "Width", loaded.width);
            inipp::get_value(ini.sections["Resolution"], "Height", loaded.height);
            inipp::get_value(ini.sections["Resolution"], "Borderless", loaded.borderless);
            inipp::get_value(ini.sections["FOV"], "FOVScale", loaded.fovScale);
            inipp::get_value(ini.sections["Graphics"], "DisableVignette", loaded.disableVignette);
            inipp::get_value(ini.sections["Graphics"], "DetailedTrees", loaded.detailedTrees);
            inipp::get_value(ini.sections["HUD"], "AlignToEdges", loaded.alignToEdges);
            inipp::get_value(ini.sections["Intro"], "Skip", loaded.skipIntro);
        }
        constexpr int useGameSize = 1;
        if (loaded.width == useGameSize) {
            loaded.width = loaded.height = 0;
        } else if (loaded.width <= 0 || loaded.height <= 0 || loaded.width > 16384 || loaded.height > 16384) {
            loaded.width = GetSystemMetrics(SM_CXSCREEN);
            loaded.height = GetSystemMetrics(SM_CYSCREEN);
        }
        if (!(loaded.fovScale > 0.0f && loaded.fovScale <= 2.0f)) {
            SPDLOG_ERROR("FOVScale {} out of range (0 - 2.0); using 1.0.", loaded.fovScale);
            loaded.fovScale = 1.0f;
        }
        settings = loaded;
        aspectEnabled.store(settings.aspectRatio);
        fovScale.store(settings.fovScale);
        hudEnabled.store(settings.alignToEdges);
        SPDLOG_INFO("Config: AspectRatio={}, Resolution {}x{} borderless={}, FOVScale={:.3f}, AlignToEdges={}, DisableVignette={}.",
            settings.aspectRatio, settings.width, settings.height, settings.borderless, settings.fovScale, settings.alignToEdges, settings.disableVignette);
    }

    bool ConfigurationChanged()
    {
        std::error_code error;
        const auto time = fs::last_write_time(FixPath / sConfigFile, error);
        return !error && time != configTime;
    }

    DWORD WINAPI MainThread(void*)
    {
        if (!InitializeLogging()) return 1;
        LoadConfiguration();
        const bool frameworkAspect = FrameworkFixesAspect();
        if (FrameworkLoaded()) {
            SPDLOG_INFO("REFramework is loaded; its ultrawide fix is {}.", frameworkAspect ? "on, so aspect ratio and FOV are left to it" : "off");
        }
        if (!frameworkAspect) {
            if (HANDLE thread = CreateThread(nullptr, 0, DisplayTypeThread, nullptr, 0, nullptr)) CloseHandle(thread);
            Sleep(5000);
            InstallFOVHooks();
            if (HANDLE thread = CreateThread(nullptr, 0, HudThread, nullptr, 0, nullptr)) CloseHandle(thread);
        }
        for (;;) {
            if (ConfigurationChanged()) LoadConfiguration();
            if (HWND window = FindGameWindow()) {
                if (settings.width) ResizeWindow(window);
                TrackWindowAspect(window);
            }
            Sleep(1000);
        }
    }

    void LoadCompatModuleFirst(HMODULE self)
    {
        if (FrameworkLoaded()) return;
        WCHAR path[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(self, path, MAX_PATH);
        WCHAR* slash = length && length < MAX_PATH ? wcsrchr(path, L'\\') : nullptr;
        if (!slash || wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), sCompatFile) != 0) return;
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) LoadLibraryW(path);
    }
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        thisModule = hModule;
        LoadCompatModuleFirst(hModule);
        if (HANDLE thread = CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr)) CloseHandle(thread);
    }
    return TRUE;
}
