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
#include <vector>

#if !defined(_M_X64)
#error Monster Hunter Wilds is a 64-bit game. Compile this project as x64.
#endif

namespace fs = std::filesystem;

namespace
{
    HMODULE exeModule = GetModuleHandleW(nullptr);
    HMODULE thisModule = nullptr;
    fs::path FixPath;
    constexpr char sConfigFile[] = "MHWilds_ARFix.ini";
    constexpr char sLogFile[] = "MHWilds_ARFix.log";
    constexpr wchar_t sCompatFile[] = L"MHWilds_Compat.asi";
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
        bool alignToEdges = true;
        int ultrawide = 100;
    } settings;

    std::atomic<float> windowAspect{ 0.0f };
    std::atomic<float> fovScale{ 1.0f };
    std::atomic<bool> aspectEnabled{ true };
    std::atomic<bool> hudEdges{ true };
    std::atomic<int> ultrawideLayout{ 100 };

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

    std::vector<std::uint8_t*> FindAll(const char* pattern);

    std::uint8_t* FindUnique(const char* pattern, const char* what)
    {
        const auto sites = FindAll(pattern);
        if (sites.size() == 1) return sites[0];
        SPDLOG_ERROR("{} found {} times (expected 1); left unchanged.", what, sites.size());
        return nullptr;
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
    std::int32_t setVignettingOffset = 0;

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
        for (std::uint32_t i = 0; i < tdb.numTypes; ++i) {
            const auto* record = types.data() + i * 0x50ull;
            std::uint64_t implBits = 0, names = 0;
            std::memcpy(&implBits, record + 8, 8);
            const auto impl = (implBits >> 38) & 0x3FFFF;
            if (impl >= tdb.numImpls) continue;
            std::memcpy(&names, impls.data() + impl * 0x30, 8);
            if (named(names, "SceneView", "via")) std::memcpy(&sceneView, record + 0x40, 8);
            else if (named(names, "View", "via.gui")) std::memcpy(&guiViewType, record + 0x40, 8);
            else if (named(names, "ToneMapping", "via.render")) toneMapping = record;
        }
        if (!sceneView) return false;
        sceneViewType = sceneView;
        if (toneMapping) setVignettingOffset = FindMethod(tdb, pool, impls, toneMapping, "setVignetting");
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
        if (f.scale != 1.0f || f.self < view + 0x100 || f.self > view + 0x140) return -1;
        const std::int32_t value = target;
        SIZE_T done = 0;
        if (!WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(view + DisplayTypeOffset), &value, sizeof(value), &done)) return -1;
        return f.displayType;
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
                        if (auto* setter = TwoArgumentStubTarget(next + displacement + setVignettingOffset)) setters.insert(setter);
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

    void InstallVignetteFix()
    {
        if (!setVignettingOffset) {
            SPDLOG_ERROR("ToneMapping.setVignetting not found; vignette left unchanged.");
            return;
        }
        auto* setter = FindVignettingSetter();
        if (!setter) return;
        vignetteHook = safetyhook::create_mid(setter, [](SafetyHookContext& ctx) { ctx.rdx = VignettingDisable; });
        if (vignetteHook) SPDLOG_INFO("Vignette hook installed at RVA 0x{:X}.", Rva(setter));
    }

    DWORD WINAPI DisplayTypeThread(void*)
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        if (!FindSceneViewType()) {
            SPDLOG_ERROR("Scene view type not found; the picture stays 16:9.");
            return 1;
        }
        if (settings.disableVignette) InstallVignetteFix();
        ObjectScanner scanner(sceneViewType, "Scene views");
        std::set<int> logged;
        for (;;) {
            Sleep(200);
            const float aspect = windowAspect.load(std::memory_order_relaxed);
            if (aspect <= 0.0f || !aspectEnabled.load(std::memory_order_relaxed)) continue;
            const int target = UniformDisplayType(aspect);
            for (auto view : scanner.Scan()) {
                const int old = SetDisplayType(view, target);
                if (old >= 0 && logged.insert(old << 8 | target).second) {
                    SPDLOG_INFO("Scene view display type {} set to {}.", old, target);
                }
            }
        }
    }

    constexpr int TopLeft = 0;
    constexpr int CenterLeft = 1;
    constexpr int BottomLeft = 2;
    constexpr int Center = 4;
    constexpr int AnchorShift = 40;
    constexpr std::uint64_t AnchorMask = 0xFull << AnchorShift;
    constexpr std::uint64_t ResolutionAdjust = 1ull << 16;

    struct BottomView
    {
        const char* name;
        bool withMinimap;
    };

    constexpr BottomView bottomViews[] = {
        { "GUI020006", false },
        { "GUI020007", false },
        { "GUI020008", false },
        { "GUI020009", true },
        { "GUI020200", true },
        { "GUI060010", false },
        { "GUI060011", false },
        { "GUI000008", false },
        { "GUI060001", true },
    };
    constexpr size_t MinimapRing = 6;
    constexpr std::uint64_t PanelHidden = 1ull << 4;

    bool ReadViewName(std::uintptr_t view, char* name, size_t capacity)
    {
        std::uintptr_t component = 0, gameObject = 0, text = 0;
        std::uint32_t length = 0;
        if (!Read(view + 0x20, component) || !component || !Read(component + 0x10, gameObject) || !gameObject
            || !Read(gameObject + 0x28, text) || !text || !Read(text + 0x10, length) || length == 0 || length >= capacity) return false;
        wchar_t wide[64]{};
        if (length >= std::size(wide) || !ReadMemory(text + 0x14, wide, length * sizeof(wchar_t))) return false;
        for (std::uint32_t i = 0; i < length; ++i) name[i] = wide[i] < 128 ? static_cast<char>(wide[i]) : '?';
        name[length] = 0;
        return true;
    }

    int ListedView(std::uintptr_t view)
    {
        char name[64];
        if (!ReadViewName(view, name, sizeof(name))) return -1;
        for (size_t i = 0; i < std::size(bottomViews); ++i) {
            if (!std::strcmp(name, bottomViews[i].name)) return static_cast<int>(i);
        }
        return -1;
    }

    int ViewAnchor(std::uintptr_t view)
    {
        std::uint64_t flags = 0;
        if (!Read(view + 0x50, flags) || !(flags & ResolutionAdjust)) return -1;
        return static_cast<int>((flags & AnchorMask) >> AnchorShift);
    }

    bool SetViewAnchor(std::uintptr_t view, int to)
    {
        std::uint64_t flags = 0;
        std::uint8_t dirty = 0;
        if (!Read(view + 0x50, flags)) return false;
        flags = (flags & ~AnchorMask) | (static_cast<std::uint64_t>(to) << AnchorShift);
        SIZE_T done = 0;
        if (!WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(view + 0x50), &flags, sizeof(flags), &done)) return false;
        if (Read(view + 0x4E, dirty)) {
            dirty |= 1;
            WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(view + 0x4E), &dirty, sizeof(dirty), &done);
        }
        return true;
    }

    bool MinimapShown(std::uintptr_t ring)
    {
        std::uintptr_t root = 0;
        std::uint64_t flags = 0;
        return !ring || !Read(ring + 0x118, root) || !root || !Read(root + 0x50, flags) || !(flags & PanelHidden);
    }

    DWORD WINAPI HudThread(void*)
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        while (!guiViewType) Sleep(1000);
        ObjectScanner scanner(guiViewType, "GUI views");
        std::vector<std::pair<std::uintptr_t, int>> listed;
        std::map<std::uintptr_t, int> originals;
        std::uint32_t logged = 0;
        for (unsigned tick = 0;; ++tick) {
            Sleep(50);
            const float aspect = windowAspect.load(std::memory_order_relaxed);
            if (aspect <= 0.0f) continue;
            const bool edges = hudEdges.load(std::memory_order_relaxed) && aspect < BaseAspect - 0.01f;
            if (tick % 10 == 0 && (edges || !listed.empty())) {
                const bool complete = listed.size() >= std::size(bottomViews);
                listed.clear();
                for (auto view : scanner.Scan(complete ? 400 : 20)) {
                    if (const int index = ListedView(view); index >= 0) listed.emplace_back(view, index);
                }
            }
            std::uintptr_t ring = 0;
            for (const auto& [view, index] : listed) {
                if (index == MinimapRing) ring = view;
            }
            const bool minimap = MinimapShown(ring);
            for (const auto& [view, index] : listed) {
                const bool down = edges && (!bottomViews[index].withMinimap || minimap);
                const int anchor = ViewAnchor(view);
                const auto original = originals.find(view);
                if (down && (anchor == TopLeft || anchor == CenterLeft || anchor == Center)) {
                    originals[view] = anchor;
                    if (SetViewAnchor(view, BottomLeft) && !(logged & (1u << index))) {
                        logged |= 1u << index;
                        SPDLOG_INFO("HUD view {} moved to the bottom edge.", bottomViews[index].name);
                    }
                } else if (!down && anchor == BottomLeft && original != originals.end()) {
                    SetViewAnchor(view, original->second);
                    originals.erase(original);
                }
            }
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
        const float aspect = At<float>(camera, 0x44);
        const float window = windowAspect.load(std::memory_order_relaxed);
        if (std::fabs(aspect - window) > 0.01f) return;
        const bool vertical = At<std::uint8_t>(camera, 0x40) != 0;
        const float widen = !aspectEnabled.load(std::memory_order_relaxed) ? 1.0f
            : vertical ? (std::max)(1.0f, BaseAspect / aspect) : (std::max)(1.0f, aspect / BaseAspect);
        const float scale = fovScale.load(std::memory_order_relaxed);
        if (widen == 1.0f && scale == 1.0f) return;
        const float angle = 2.0f * std::atan(std::tan(ctx.xmm0.f32[0] * 0.5f * scale) * widen);
        ctx.xmm0.f32[0] = (std::min)(angle, 3.0f);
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

    SafetyHookInline optionHook{};
    std::int32_t ultrawideOption = -1;
    std::atomic<int> loggedOptionValue{ -1 };

    std::int32_t OptionValue(void* context, std::int32_t id)
    {
        const auto value = optionHook.unsafe_call<std::int32_t>(context, id);
        if (id != ultrawideOption) return value;
        if (loggedOptionValue.exchange(value) != value) SPDLOG_INFO("Ultrawide HUD option read: {}.", value);
        return ultrawideLayout.load(std::memory_order_relaxed);
    }

    void InstallUltrawideHudHook()
    {
        auto* site = FindUnique(
            "E8 ?? ?? ?? ?? 29 D8 C5 FA 2A C0 C5 F2 2A CF C5 FA 5E C1 C5 FA 5D 0D ?? ?? ?? ?? C5 E8 57 D2 C5 FA C2 C2 01 C5 F8 55 F1 C5 F8 28 C6",
            "Ultrawide HUD option code");
        if (!site) return;
        std::uint8_t load[5]{};
        std::int32_t displacement = 0;
        if (!ReadMemory(reinterpret_cast<std::uintptr_t>(site - 5), load, sizeof(load)) || load[0] != 0xBA
            || !ReadMemory(reinterpret_cast<std::uintptr_t>(site + 1), &displacement, sizeof(displacement))) {
            SPDLOG_ERROR("Ultrawide HUD option code has an unexpected shape; left unchanged.");
            return;
        }
        std::memcpy(&ultrawideOption, load + 1, sizeof(ultrawideOption));
        auto* getter = site + 5 + displacement;
        if (!InImage(getter, 16)) return;
        optionHook = safetyhook::create_inline(getter, OptionValue, safetyhook::InlineHook::StartDisabled);
        if (optionHook && optionHook.enable()) SPDLOG_INFO("Option hook installed at RVA 0x{:X} (ultrawide option {}).", Rva(getter), ultrawideOption);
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
            auto logger = std::make_shared<spdlog::logger>("MHWilds_ARFix",
                std::make_shared<spdlog::sinks::rotating_file_sink_mt>((FixPath / sLogFile).string(), 5 * 1024 * 1024, 1));
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            SPDLOG_INFO("Monster Hunter Wilds Any Aspect Ratio fix {} initialized.", sFixVersion);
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
                                << "[HUD]\nAlignToEdges = true\nUltrawide = 100\n\n"
                                << "[Graphics]\nDisableVignette = true\n";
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
            inipp::get_value(ini.sections["HUD"], "AlignToEdges", loaded.alignToEdges);
            inipp::get_value(ini.sections["HUD"], "Ultrawide", loaded.ultrawide);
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
        hudEdges.store(settings.alignToEdges);
        settings.ultrawide = std::clamp(settings.ultrawide, 0, 100);
        ultrawideLayout.store(settings.ultrawide);
        SPDLOG_INFO("Config: AspectRatio={}, Resolution {}x{} borderless={}, FOVScale={:.3f}, AlignToEdges={}, Ultrawide={}, DisableVignette={}.",
            settings.aspectRatio, settings.width, settings.height, settings.borderless, settings.fovScale, settings.alignToEdges, settings.ultrawide, settings.disableVignette);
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
            InstallUltrawideHudHook();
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
