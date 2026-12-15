#include "stdafx.h"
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
#include <iterator>
#include <set>
#include <string>
#include <vector>

#if !defined(_M_X64)
#error Dragon's Dogma 2 is a 64-bit game. Compile this project as x64.
#endif

namespace fs = std::filesystem;

namespace
{
    HMODULE exeModule = GetModuleHandleW(nullptr);
    HMODULE thisModule = nullptr;
    fs::path FixPath;
    constexpr char sConfigFile[] = "DD2_ARFix.ini";
    constexpr char sLogFile[] = "DD2_ARFix.log";
    constexpr float BaseAspect = 16.0f / 9.0f;

    struct Settings
    {
        int width = 0;
        int height = 0;
        bool borderless = true;
        float fovScale = 1.0f;
        bool alignToEdges = true;
        bool disableVignette = true;
    } settings;

    std::atomic<float> windowAspect{ 0.0f };

    bool NarrowerThan16x9(float aspect)
    {
        return aspect > 0.1f && aspect < BaseAspect - 0.01f;
    }

    template <typename T>
    T& At(std::uintptr_t base, size_t offset)
    {
        return *reinterpret_cast<T*>(base + offset);
    }

    std::uintptr_t Rva(const void* p)
    {
        return reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(exeModule);
    }

    bool ReadPtr(std::uintptr_t address, std::uintptr_t& value)
    {
        __try {
            value = *reinterpret_cast<const std::uintptr_t*>(address);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return false;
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

    template <typename F>
    void ForEachChunk(std::uintptr_t start, size_t size, F&& visit)
    {
        constexpr size_t ChunkSize = 1 << 20;
        static std::vector<std::uint8_t> buffer(ChunkSize);
        for (size_t offset = 0; offset < size; offset += ChunkSize) {
            const size_t n = (std::min)(ChunkSize, size - offset);
            if (ReadMemory(start + offset, buffer.data(), n) && visit(buffer.data(), n, start + offset)) return;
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

    void ScanRegion(const std::vector<int>& pattern, std::uint8_t* start, size_t size, std::vector<std::uint8_t*>& found)
    {
        const size_t n = pattern.size();
        __try {
            for (size_t i = 0; i + n <= size; ++i) {
                if (start[i] != pattern[0]) continue;
                size_t j = 1;
                while (j < n && (pattern[j] < 0 || start[i + j] == pattern[j])) ++j;
                if (j == n) found.push_back(start + i);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }

    std::vector<std::uint8_t*> FindAll(const char* pattern)
    {
        const auto bytes = ParsePattern(pattern);
        std::vector<std::uint8_t*> found;
        for (const auto& r : ImageRegions(true)) ScanRegion(bytes, r.start, r.size, found);
        return found;
    }

    std::uint8_t* FindUnique(const char* pattern, const char* what)
    {
        const auto sites = FindAll(pattern);
        if (sites.size() == 1) return sites[0];
        SPDLOG_ERROR("{} found {} times (expected 1); left unchanged.", what, sites.size());
        return nullptr;
    }

    constexpr size_t DisplayTypeOffset = 0x70;
    constexpr size_t OutputSizeOffset = 0x30;
    std::uintptr_t sceneViewType = 0;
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
        if (!Read(address, tdb) || tdb.version < 74 || tdb.version > 90) return false;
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
        ForEachChunk(start, size, [&](const std::uint8_t* data, size_t n, std::uintptr_t address) {
            for (size_t i = 0; i + 8 <= n; i += 4) {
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

    std::vector<std::uintptr_t> FindSceneViews(std::set<std::uintptr_t>& arenas, bool full, size_t& scanned, bool& grew)
    {
        std::vector<std::uintptr_t> views;
        std::set<std::uintptr_t> found;
        const auto scan = [&](const MEMORY_BASIC_INFORMATION& mbi) {
            if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE || mbi.Protect != PAGE_READWRITE) return;
            const size_t before = views.size();
            scanned += mbi.RegionSize;
            ForEachChunk(reinterpret_cast<std::uintptr_t>(mbi.BaseAddress), mbi.RegionSize, [&](const std::uint8_t* data, size_t n, std::uintptr_t address) {
                const auto* words = reinterpret_cast<const std::uintptr_t*>(data);
                for (size_t i = 0; i < n / sizeof(std::uintptr_t); ++i) {
                    if (words[i] == sceneViewType) views.push_back(address + i * sizeof(std::uintptr_t));
                }
                return false;
            });
            if (views.size() != before) found.insert(reinterpret_cast<std::uintptr_t>(mbi.AllocationBase));
        };
        MEMORY_BASIC_INFORMATION mbi{};
        const auto next = [&] { return reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize; };
        if (full) {
            for (std::uintptr_t addr = 0x10000; addr < 0x7FFFFFFF0000ull && VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)); addr = next()) scan(mbi);
            grew = !std::includes(arenas.begin(), arenas.end(), found.begin(), found.end());
            if (grew) SPDLOG_INFO("Scene views found in {} memory arenas.", found.size());
            arenas = found;
        } else {
            for (auto arena : arenas) {
                for (std::uintptr_t addr = arena; VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))
                    && reinterpret_cast<std::uintptr_t>(mbi.AllocationBase) == arena; addr = next()) scan(mbi);
            }
        }
        return views;
    }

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
        if (f.scale != 1.0f || f.self != view + 0x120) return -1;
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
            for (size_t i = 0; i + 32 <= r.size; ++i) {
                const std::uint8_t* p = r.start + i;
                if (p[1] != 0x63 || p[3] != 0x08 || (p[0] != 0x48 && p[0] != 0x4C) || (p[2] & 0xC0) != 0x40 || (p[2] & 7) == 4) continue;
                for (const std::uint8_t* q = p + 4; q < p + 16; ++q) {
                    if ((q[0] != 0x48 && q[0] != 0x4C) || q[1] != 0x8D || (q[2] & 0xC7) != 0x05) continue;
                    std::int32_t displacement = 0;
                    std::memcpy(&displacement, q + 3, 4);
                    if (auto* setter = TwoArgumentStubTarget(const_cast<std::uint8_t*>(q) + 7 + displacement + setVignettingOffset)) setters.insert(setter);
                    break;
                }
            }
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
        std::set<std::uintptr_t> arenas;
        std::set<int> logged;
        double slowest[2]{};
        unsigned fullInterval = 50, nextFull = 0;
        for (unsigned tick = 0;; ++tick) {
            Sleep(200);
            const float aspect = windowAspect.load(std::memory_order_relaxed);
            if (aspect <= 0.0f) continue;
            const int target = UniformDisplayType(aspect);
            const bool full = arenas.empty() || tick >= nextFull;
            size_t scanned = 0;
            LARGE_INTEGER t0{}, t1{}, frequency{};
            QueryPerformanceCounter(&t0);
            bool grew = false;
            const auto views = FindSceneViews(arenas, full, scanned, grew);
            if (full) {
                fullInterval = grew ? 50 : (std::min)(fullInterval * 2, 400u);
                nextFull = tick + fullInterval;
            }
            QueryPerformanceCounter(&t1);
            QueryPerformanceFrequency(&frequency);
            const double ms = 1000.0 * (t1.QuadPart - t0.QuadPart) / frequency.QuadPart;
            if (ms > slowest[full] * 1.5 + 1.0) {
                slowest[full] = ms;
                SPDLOG_INFO("Scene view {} scan: {} MB in {:.1f} ms.", full ? "full" : "arena", scanned >> 20, ms);
            }
            for (auto view : views) {
                const int old = SetDisplayType(view, target);
                if (old >= 0 && logged.insert(old << 8 | target).second) {
                    SPDLOG_INFO("Scene view display type {} set to {}.", old, target);
                }
            }
        }
    }

    SafetyHookMid highlightHook{};

    void InstallHighlightFix()
    {
        auto* site = FindUnique(
            "4C 8D B4 24 ?? ?? ?? ?? C4 C1 6A 5A 46 04 C5 BB 59 0D ?? ?? ?? ?? C5 FB 59 05 ?? ?? ?? ?? C5 F3 5E C0 C5 FB 5A C0 C5 C2 59 C0",
            "Menu highlight code");
        if (!site) return;
        const auto constantAt = [](std::uint8_t* instruction) {
            std::int32_t displacement = 0;
            std::memcpy(&displacement, instruction + 4, sizeof(displacement));
            return *reinterpret_cast<const double*>(instruction + 8 + displacement);
        };
        if (constantAt(site + 14) != 9.0 || constantAt(site + 22) != 16.0) {
            SPDLOG_ERROR("Menu highlight code has unexpected constants; left unchanged.");
            return;
        }
        highlightHook = safetyhook::create_mid(site + 0x26, [](SafetyHookContext& ctx) {
            const float aspect = windowAspect.load(std::memory_order_relaxed);
            if (!NarrowerThan16x9(aspect)) return;
            ctx.xmm0.f32[0] = 1.0f;
            ctx.xmm6.f32[0] *= BaseAspect / aspect;
        });
        if (highlightHook) SPDLOG_INFO("Menu highlight hook installed at RVA 0x{:X}.", Rva(site + 0x26));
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
        if (std::fabs(aspect - windowAspect.load(std::memory_order_relaxed)) > 0.01f) return;
        const bool vertical = At<std::uint8_t>(camera, 0x40) != 0;
        const float widen = vertical ? (std::max)(1.0f, BaseAspect / aspect) : (std::max)(1.0f, aspect / BaseAspect);
        if (widen == 1.0f && settings.fovScale == 1.0f) return;
        const float angle = 2.0f * std::atan(std::tan(ctx.xmm0.f32[0] * 0.5f * settings.fovScale) * widen);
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

    constexpr int Hidden = -1;
    constexpr int CenterTop = 3;
    constexpr int CenterCenter = 4;
    constexpr int CenterBottom = 5;
    constexpr int FitScale = 2;

    struct GuiPanel
    {
        const char* view;
        const char* path;
        int anchor;
        bool hud;
    };

    constexpr GuiPanel guiPanels[] = {
        { "ui020301", "PNL_All", CenterBottom, true },
        { "ui020401", "PNL_Pawncommand", CenterBottom, true },
        { "ui020901", "PNL_Playergauge", CenterBottom, true },
        { "ui020901", "PNL_Icon_Status_All", CenterBottom, true },
        { "ui010201", "PNL_top", CenterBottom, true },
        { "ui011601", "PNL_Main/PNL_Keyguide", CenterBottom, true },
        { "ui040205", "PNL_Main/PNL_MenuMap/PNL_Title", CenterTop, true },
        { "ui080102", "PNL_Main", CenterTop, true },
        { "ui021501", "PNL_Top", CenterTop, true },
        { "ui021701", "PNL_Main", CenterTop, true },
        { "ui023301", "PNL_Main", CenterTop, true },
        { "ui012203", "main/letterbox", Hidden, false },
    };

    std::atomic<std::uint32_t> loggedPanels{ 0 };

    bool ReadNodeName(std::uintptr_t node, char* name, size_t capacity)
    {
        __try {
            const auto text = At<std::uintptr_t>(node, 0x10);
            if (!text) return false;
            size_t i = 0;
            for (; i + 1 < capacity; ++i) {
                const wchar_t c = At<wchar_t>(text, i * 2);
                if (!c) break;
                name[i] = c < 128 ? static_cast<char>(c) : '?';
            }
            name[i] = 0;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return false;
    }

    bool ViewNameIs(std::uintptr_t view, const char* wanted)
    {
        __try {
            const auto component = At<std::uintptr_t>(view, 0x20);
            const auto gameObject = component ? At<std::uintptr_t>(component, 0x10) : 0;
            const auto name = gameObject ? At<std::uintptr_t>(gameObject, 0x28) : 0;
            if (!name) return false;
            const auto length = At<std::uint32_t>(name, 0x10);
            size_t i = 0;
            for (; wanted[i]; ++i) {
                if (i >= length || At<wchar_t>(name, 0x14 + i * 2) != static_cast<wchar_t>(wanted[i])) return false;
            }
            return i == length;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return false;
    }

    bool NodeIsAt(std::uintptr_t node, const GuiPanel& panel)
    {
        char path[96];
        std::strncpy(path, panel.path, sizeof(path) - 1);
        path[sizeof(path) - 1] = 0;
        for (char* end = path + std::strlen(path);;) {
            char* segment = end;
            while (segment > path && segment[-1] != '/') --segment;
            char name[64];
            if (!ReadNodeName(node, name, sizeof(name)) || std::strcmp(name, segment) || !ReadPtr(node + 0x30, node) || !node) return false;
            if (segment == path) break;
            end = segment - 1;
            *end = 0;
        }
        return ViewNameIs(node, panel.view);
    }

    bool ApplyPanelLayout(std::uintptr_t node, const GuiPanel& panel)
    {
        __try {
            auto& flags = At<std::uint64_t>(node, 0x50);
            if (panel.anchor == Hidden) {
                if (!(flags & 1)) return false;
                flags &= ~1ull;
                return true;
            }
            const bool adjusted = (flags >> 16) & 1;
            const int anchor = static_cast<int>((flags >> 41) & 0xF);
            std::uint64_t wanted = flags;
            if (adjusted && (anchor == CenterCenter || anchor == panel.anchor)) {
                wanted = (wanted & ~(0xFull << 41)) | (static_cast<std::uint64_t>(panel.anchor) << 41);
            } else if (!adjusted && anchor == 0) {
                wanted = (wanted & ~((0xFull << 41) | (3ull << 47))) | (1ull << 16)
                    | (static_cast<std::uint64_t>(panel.anchor) << 41) | (static_cast<std::uint64_t>(FitScale) << 47);
            }
            if (wanted == flags) return false;
            flags = wanted;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return false;
    }

    void LayoutListedPanel(std::uintptr_t node)
    {
        const float aspect = windowAspect.load(std::memory_order_relaxed);
        if (aspect <= 0.0f || std::fabs(aspect - BaseAspect) <= 0.01f) return;
        const bool narrow = NarrowerThan16x9(aspect);
        char name[64];
        if (!ReadNodeName(node, name, sizeof(name))) return;
        for (size_t i = 0; i < std::size(guiPanels); ++i) {
            const auto& panel = guiPanels[i];
            if (panel.hud && (!narrow || !settings.alignToEdges)) continue;
            const char* leaf = std::strrchr(panel.path, '/');
            if (std::strcmp(name, leaf ? leaf + 1 : panel.path) || !NodeIsAt(node, panel)) continue;
            if (ApplyPanelLayout(node, panel) && !(loggedPanels.fetch_or(1u << i) & (1u << i))) {
                SPDLOG_INFO("GUI {}/{} laid out for the full screen.", panel.view, panel.path);
            }
            return;
        }
    }

    SafetyHookMid guiLayoutHook{};

    void InstallGuiLayoutHook()
    {
        auto* site = FindUnique(
            "48 8B 4E 20 48 8B 7E 30 48 85 C9 74 ?? 48 83 79 10 00 74 ?? E8 ?? ?? ?? ?? 85 C0 75 ?? F6 46 52 01 0F 85",
            "GUI layout code");
        if (!site) return;
        guiLayoutHook = safetyhook::create_mid(site + 0x1D, [](SafetyHookContext& ctx) { LayoutListedPanel(ctx.rsi); });
        if (guiLayoutHook) SPDLOG_INFO("GUI layout hook installed at RVA 0x{:X}.", Rva(site + 0x1D));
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
        RECT frame{ 0, 0, settings.width, settings.height };
        if (!settings.borderless) {
            AdjustWindowRectEx(&frame, static_cast<DWORD>(desiredStyle), GetMenu(window) != nullptr,
                static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)));
        }
        const int outerWidth = frame.right - frame.left;
        const int outerHeight = frame.bottom - frame.top;
        const RECT bounds = settings.borderless ? monitor.rcMonitor : monitor.rcWork;
        const int x = bounds.left + (bounds.right - bounds.left - outerWidth) / 2;
        const int y = bounds.top + (bounds.bottom - bounds.top - outerHeight) / 2;

        RECT current{};
        GetWindowRect(window, &current);
        if (style == desiredStyle && current.left == x && current.top == y
            && current.right - current.left == outerWidth && current.bottom - current.top == outerHeight) {
            return;
        }
        if (style != desiredStyle) SetWindowLongPtrW(window, GWL_STYLE, desiredStyle);
        SetWindowPos(window, nullptr, x, y, outerWidth, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SPDLOG_INFO("Window client size set to {}x{}; borderless={}.", settings.width, settings.height, settings.borderless);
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
            auto logger = std::make_shared<spdlog::logger>("DD2_ARFix",
                std::make_shared<spdlog::sinks::rotating_file_sink_mt>((FixPath / sLogFile).string(), 5 * 1024 * 1024, 1));
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            SPDLOG_INFO("Dragon's Dogma 2 Any Aspect Ratio fix initialized.");
            return true;
        } catch (...) {
            return false;
        }
    }

    void LoadConfiguration()
    {
        const fs::path path = FixPath / sConfigFile;
        if (!fs::exists(path)) {
            std::ofstream(path) << "[Resolution]\nWidth = 0\nHeight = 0\nBorderless = true\n\n"
                                << "[FOV]\nFOVScale = 1.0\n\n"
                                << "[HUD]\nAlignToEdges = true\n\n"
                                << "[Graphics]\nDisableVignette = true\n";
        }
        if (std::ifstream iniFile(path); iniFile) {
            inipp::Ini<char> ini;
            ini.parse(iniFile);
            ini.strip_trailing_comments();
            inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
            inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
            inipp::get_value(ini.sections["Resolution"], "Borderless", settings.borderless);
            inipp::get_value(ini.sections["FOV"], "FOVScale", settings.fovScale);
            inipp::get_value(ini.sections["HUD"], "AlignToEdges", settings.alignToEdges);
            inipp::get_value(ini.sections["Graphics"], "DisableVignette", settings.disableVignette);
        }
        if (settings.width < 0 || settings.height < 0 || settings.width > 16384 || settings.height > 16384
            || (settings.width == 0) != (settings.height == 0)) {
            SPDLOG_ERROR("Invalid resolution {}x{}; using the in-game resolution.", settings.width, settings.height);
            settings.width = settings.height = 0;
        }
        if (!(settings.fovScale > 0.0f && settings.fovScale <= 2.0f)) {
            SPDLOG_ERROR("FOVScale {} out of range (0 - 2.0); using 1.0.", settings.fovScale);
            settings.fovScale = 1.0f;
        }
        SPDLOG_INFO("Config: Resolution {}x{} borderless={}, FOVScale={:.3f}, AlignToEdges={}, DisableVignette={}.",
            settings.width, settings.height, settings.borderless, settings.fovScale, settings.alignToEdges, settings.disableVignette);
    }

    DWORD WINAPI MainThread(void*)
    {
        if (!InitializeLogging()) return 1;
        LoadConfiguration();
        if (HANDLE thread = CreateThread(nullptr, 0, DisplayTypeThread, nullptr, 0, nullptr)) CloseHandle(thread);
        Sleep(5000);
        InstallFOVHooks();
        InstallHighlightFix();
        InstallGuiLayoutHook();
        for (;;) {
            if (HWND window = FindGameWindow()) {
                if (settings.width) ResizeWindow(window);
                TrackWindowAspect(window);
            }
            Sleep(1000);
        }
    }

    void LoadCompatModuleFirst(HMODULE self)
    {
        WCHAR path[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(self, path, MAX_PATH);
        WCHAR* slash = length && length < MAX_PATH ? wcsrchr(path, L'\\') : nullptr;
        if (!slash || wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"DD2_Compat.asi") != 0) return;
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
