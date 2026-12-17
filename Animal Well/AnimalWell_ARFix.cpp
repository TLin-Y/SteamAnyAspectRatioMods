#include "stdafx.h"
#include "helper.hpp"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <vector>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>

namespace
{
    HMODULE thisModule = nullptr;

    namespace Config
    {
        bool enabled = true;
        int width = 1280;
        int height = 800;
        bool showNeighbours = true;
        float brightness = 100.0f;
        bool hudAtScreenEdge = true;
    }

    namespace LiveConfig
    {
        constexpr int framesBetweenChecks = 60;
        constexpr float minBrightness = 50.0f;
        constexpr float maxBrightness = 300.0f;
        std::filesystem::path path;
        std::filesystem::file_time_type lastWrite{};
        int framesUntilCheck = framesBetweenChecks;

        float ClampBrightness(float brightness)
        {
            return (brightness >= minBrightness && brightness <= maxBrightness) ? brightness : 100.0f;
        }

        void Poll()
        {
            if (--framesUntilCheck > 0)
                return;
            framesUntilCheck = framesBetweenChecks;
            std::error_code error;
            const auto written = std::filesystem::last_write_time(path, error);
            if (error || written == lastWrite)
                return;
            lastWrite = written;
            std::ifstream file(path);
            inipp::Ini<char> ini;
            ini.parse(file);
            ini.strip_trailing_comments();
            float brightness = Config::brightness;
            inipp::get_value(ini.sections["View"], "Brightness", brightness);
            brightness = ClampBrightness(brightness);
            if (brightness != Config::brightness)
            {
                Config::brightness = brightness;
                SPDLOG_INFO("Brightness changed to {}%", brightness);
            }
        }
    }

    namespace Image
    {
        std::uint8_t* base = nullptr;
        std::uint8_t* end = nullptr;

        void Init()
        {
            base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
            const auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
            end = base + nt->OptionalHeader.SizeOfImage;
        }

        bool Readable(const MEMORY_BASIC_INFORMATION& region);

        bool Contains(const void* p, std::size_t size = 1)
        {
            const auto* b = static_cast<const std::uint8_t*>(p);
            MEMORY_BASIC_INFORMATION region{};
            return b >= base && b + size <= end && VirtualQuery(b, &region, sizeof(region)) && Readable(region) &&
                   b + size <= static_cast<const std::uint8_t*>(region.BaseAddress) + region.RegionSize;
        }

        std::uint8_t* RipTarget(std::uint8_t* displacement, int bytesAfterDisplacement = 0)
        {
            return displacement + 4 + bytesAfterDisplacement + *reinterpret_cast<std::int32_t*>(displacement);
        }

        std::int32_t Imm(const std::uint8_t* p)
        {
            return *reinterpret_cast<const std::int32_t*>(p);
        }

        bool Readable(const MEMORY_BASIC_INFORMATION& region)
        {
            constexpr DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            return region.State == MEM_COMMIT && (region.Protect & readable) && !(region.Protect & (PAGE_GUARD | PAGE_NOACCESS));
        }

        std::vector<std::uint8_t*> FindAll(const char* pattern)
        {
            const auto bytes = Memory::PatternToBytes(pattern);
            const std::size_t length = bytes.size();
            std::vector<std::uint8_t*> hits;
            auto* from = base;
            while (from < end)
            {
                MEMORY_BASIC_INFORMATION region{};
                if (!VirtualQuery(from, &region, sizeof(region)))
                    break;
                auto* regionEnd = std::min(static_cast<std::uint8_t*>(region.BaseAddress) + region.RegionSize, end);
                if (Readable(region) && from + length <= regionEnd)
                {
                    const auto* last = regionEnd - length;
                    for (auto* p = from; p <= last; ++p)
                    {
                        p = static_cast<std::uint8_t*>(std::memchr(p, bytes[0], last - p + 1));
                        if (!p)
                            break;
                        std::size_t i = 1;
                        while (i < length && (bytes[i] == -1 || p[i] == bytes[i]))
                            ++i;
                        if (i == length)
                            hits.push_back(p);
                    }
                }
                from = regionEnd;
            }
            return hits;
        }

        std::uint8_t* FindUnique(const char* pattern)
        {
            const auto hits = FindAll(pattern);
            return hits.size() == 1 ? hits.front() : nullptr;
        }

        std::uint8_t* FindUniqueIn(std::uint8_t* from, std::size_t length, const char* pattern)
        {
            std::uint8_t* found = nullptr;
            for (auto* hit : FindAll(pattern))
                if (hit >= from && hit < from + length)
                {
                    if (found)
                        return nullptr;
                    found = hit;
                }
            return found;
        }

        template <typename T>
        T* DataSectionSlack()
        {
            const auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
            const auto* section = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
            {
                if (std::memcmp(section->Name, ".data", 6) != 0)
                    continue;
                const auto used = reinterpret_cast<std::uintptr_t>(base) + section->VirtualAddress + section->Misc.VirtualSize;
                const auto slot = (used + 63) & ~std::uintptr_t(63);
                const auto pageEnd = (used + 0xFFF) & ~std::uintptr_t(0xFFF);
                if (slot + sizeof(T) <= pageEnd)
                    return new (reinterpret_cast<void*>(slot)) T{};
            }
            return nullptr;
        }

        template <typename T>
        void Write(void* at, T value)
        {
            Memory::Write(static_cast<std::uint8_t*>(at), value);
        }
    }

    bool Guarded(bool (*install)())
    {
        __try
        {
            return install();
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    namespace Canvas
    {
        constexpr int roomWidth = 320;
        constexpr int roomHeight = 176;
        constexpr int designWidth = 320;
        constexpr int designHeight = 180;

        int windowWidth = 0, windowHeight = 0;
        int width = designWidth, height = designHeight;
        int offsetX = 0, offsetY = 0;

        void Compute()
        {
            MONITORINFO monitor{sizeof(monitor)};
            GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor);
            const int monitorWidth = monitor.rcMonitor.right - monitor.rcMonitor.left;
            const int monitorHeight = monitor.rcMonitor.bottom - monitor.rcMonitor.top;
            windowWidth = Config::width > 0 && Config::height > 0 ? Config::width : monitorWidth;
            windowHeight = Config::width > 0 && Config::height > 0 ? Config::height : monitorHeight;
            if (windowWidth > monitorWidth || windowHeight > monitorHeight)
            {
                const double shrink = std::min(double(monitorWidth) / windowWidth, double(monitorHeight) / windowHeight);
                windowWidth = int(windowWidth * shrink);
                windowHeight = int(windowHeight * shrink);
            }
            const int scale = std::max(1, std::min(windowWidth / designWidth, windowHeight / roomHeight));
            width = std::max(designWidth, (windowWidth + scale - 1) / scale);
            height = std::max(designHeight, (windowHeight + scale - 1) / scale);
            offsetX = (width - designWidth) / 2;
            offsetY = (height - designHeight) / 2;
        }
    }

    namespace Sites
    {
        struct PairSite
        {
            std::uint8_t* widthImm;
            std::uint8_t* heightImm;
        };

        std::vector<PairSite> sizePairs;
        std::uint8_t* lightsWidthImm = nullptr;
        std::uint8_t* lightsHeightImm = nullptr;
        float* sizeVector = nullptr;
        float* lightsSizeVector = nullptr;
        std::vector<std::uint8_t*> viewportLoads;
        std::uint8_t* lightCellHeightImm = nullptr;
        std::uint8_t* lightCellWidthShift = nullptr;
        std::uint8_t* shaderSizeImm = nullptr;
        float* fullScreenQuad = nullptr;
        std::uint8_t* touchWidth = nullptr;
        std::uint8_t* touchHeight = nullptr;
        std::uint8_t* touchDone = nullptr;
        std::uint8_t* fit = nullptr;
        std::uint8_t* mouse = nullptr;
        std::uintptr_t* platform = nullptr;
        std::int32_t windowSizeOffset = 0;
        std::int32_t mouseGetterOffset = 0;
        std::int32_t translationDepthOffset = 0;
        std::int32_t translationStackOffset = 0;
        std::int32_t batchCountOffset = 0;
        int batchCapacity = 0;
        std::uint8_t* modeTest = nullptr;
        std::uint8_t* monitorRect = nullptr;
        std::uint8_t* modeCheck = nullptr;
        std::uint8_t* fullscreenFlag = nullptr;
        std::uint8_t* fillRect = nullptr;
        std::uint8_t* sprite = nullptr;
        std::uintptr_t wipeTopReturn = 0;
        std::uintptr_t wipeBottomReturn = 0;
        std::uint8_t* upload = nullptr;
        std::uint8_t* uploadDone = nullptr;
        std::uint8_t* roomTiles = nullptr;
        std::uint8_t* lightTranslation = nullptr;
        std::uint8_t* gameHud = nullptr;
        std::uint8_t* quadVertices = nullptr;
        std::uint8_t* tileAt = nullptr;
        std::uint8_t* tileFlags = nullptr;
        std::uint8_t* emitTile = nullptr;
        const char* missing = nullptr;

        template <typename T>
        bool Need(T value, const char* name)
        {
            if (!value && !missing)
                missing = name;
            return bool(value);
        }

        float* VectorLoadedAs(float x, float y)
        {
            float* found = nullptr;
            for (auto* hit : Image::FindAll("0F 28 05 ?? ?? ?? ??"))
            {
                auto* target = reinterpret_cast<float*>(Image::RipTarget(hit + 3));
                if (!Image::Contains(target, 16) || target[0] != x || target[1] != y || target[2] != 0.0f || target[3] != 0.0f)
                    continue;
                if (found && found != target)
                    return nullptr;
                found = target;
            }
            return found;
        }

        bool AllAgree(const char* pattern, int at, std::int32_t& value)
        {
            const auto hits = Image::FindAll(pattern);
            if (hits.empty())
                return false;
            value = Image::Imm(hits.front() + at);
            return std::all_of(hits.begin(), hits.end(), [&](std::uint8_t* hit) { return Image::Imm(hit + at) == value; });
        }

        std::uint8_t* CallTarget(std::uint8_t* call)
        {
            return call && call[0] == 0xE8 ? Image::RipTarget(call + 1) : nullptr;
        }

        bool FindSizePairs()
        {
            for (auto* hit : Image::FindAll("41 B8 40 01 00 00 41 B9 B4 00 00 00"))
                sizePairs.push_back({hit + 2, hit + 8});
            auto* edxForm = Image::FindUnique("BA 40 01 00 00 41 B8 B4 00 00 00");
            if (sizePairs.size() != 29 || !edxForm)
                return false;
            sizePairs.push_back({edxForm + 1, edxForm + 7});
            return true;
        }

        bool FindViewportLoads()
        {
            auto* width = Image::RipTarget(touchWidth + 4);
            auto* height = Image::RipTarget(touchHeight + 4);
            if (*reinterpret_cast<float*>(width) != 320.0f || *reinterpret_cast<float*>(height) != 180.0f)
                return false;
            for (auto* hit : Image::FindAll("F3 0F 10 ?? ?? ?? ?? ?? F3 0F 10"))
                if ((hit[3] & 0xC7) == 0x05 && (hit[11] & 0xC7) == 0x05 && Image::RipTarget(hit + 4) == width && Image::RipTarget(hit + 12) == height)
                    viewportLoads.push_back(hit);
            return viewportLoads.size() == 4;
        }

        bool FindFullScreenQuad()
        {
            const auto corners = Image::FindAll("00 00 A0 43 00 00 34 43 00 00 80 44 00 00 00 45");
            if (corners.size() != 2 || corners[1] != corners[0] + 96)
                return false;
            fullScreenQuad = reinterpret_cast<float*>(corners[0] - 64);
            int widths = 0, heights = 0;
            for (int vertex = 0; vertex < 6; ++vertex)
            {
                widths += fullScreenQuad[vertex * 8] == 320.0f;
                heights += fullScreenQuad[vertex * 8 + 1] == 180.0f;
            }
            return widths == 3 && heights == 3;
        }

        bool FindRoomTileCalls()
        {
            tileAt = CallTarget(Image::FindUniqueIn(roomTiles, 0x1A0, "E8 ?? ?? ?? ?? 44 8B 38"));
            tileFlags = CallTarget(Image::FindUniqueIn(roomTiles, 0x1A0, "E8 ?? ?? ?? ?? 66 44 85 F0"));
            emitTile = CallTarget(Image::FindUniqueIn(roomTiles, 0x1A0, "E8 ?? ?? ?? ?? EB 96"));
            return tileAt && tileFlags && emitTile;
        }

        bool Locate()
        {
            Need(FindSizePairs(), "render target sizes");
            Need(lightsWidthImm = Image::FindUnique("41 B9 00 05 00 00"), "light buffer width");
            Need(lightsHeightImm = Image::FindUnique("C7 44 24 20 D0 02 00 00"), "light buffer height");
            Need(sizeVector = VectorLoadedAs(320.0f, 180.0f), "canvas size vector");
            Need(lightsSizeVector = VectorLoadedAs(1280.0f, 720.0f), "light size vector");
            Need(lightCellHeightImm = Image::FindUnique("69 C0 B4 00 00 00 0F 57 C9"), "light cell height");
            if (Need(lightCellWidthShift = Image::FindUnique("83 E0 03 C1 E0 06 8D 04 80"), "light cell width"))
                lightCellWidthShift += 3;
            Need(shaderSizeImm = Image::FindUnique("48 B8 00 00 A0 43 00 00 34 43"), "shader canvas size");
            Need(touchWidth = Image::FindUnique("F3 0F 59 0D ?? ?? ?? ?? F3 0F 11 0E"), "touch width");
            Need(touchHeight = Image::FindUnique("F3 0F 59 1D ?? ?? ?? ?? F3 0F 11 5E 04"), "touch height");
            Need(touchDone = Image::FindUnique("89 D8 48 83 C4 38"), "touch result");
            if (touchWidth && touchHeight)
                Need(FindViewportLoads(), "viewport sizes");
            Need(FindFullScreenQuad(), "full screen quad");
            Need(fit = Image::FindUnique("56 57 48 83 EC 68 44 0F 29 4C 24 50 44 0F 29 44 24 40 0F 29 7C 24 30 0F 29 74 24 20 48 89 D6 48 89 CF 48 8B 05 ?? ?? ?? ?? 48 8B 80 ?? ?? ?? ??"), "picture fit");
            Need(mouse = Image::FindUnique("56 57 48 83 EC 78 44 0F 29 4C 24 60 44 0F 29 44 24 50 0F 29 7C 24 40 0F 29 74 24 30 48 89 CE 48 8B 05 ?? ?? ?? ?? 48 8D 4C 24 28 FF 90 ?? ?? ?? ??"), "mouse position");
            if (fit && mouse)
            {
                platform = reinterpret_cast<std::uintptr_t*>(Image::RipTarget(fit + 37));
                windowSizeOffset = Image::Imm(fit + 44);
                mouseGetterOffset = Image::Imm(mouse + 45);
                Need(reinterpret_cast<std::uintptr_t*>(Image::RipTarget(mouse + 34)) == platform, "platform");
            }
            Need(AllAgree("48 63 B1 ?? ?? ?? ?? F2 0F 10 8C F1 ?? ?? ?? ??", 3, translationDepthOffset) &&
                     AllAgree("48 63 B1 ?? ?? ?? ?? F2 0F 10 8C F1 ?? ?? ?? ??", 12, translationStackOffset),
                 "translation stack");
            std::int32_t capacity = 0;
            Need(AllAgree("48 63 B1 ?? ?? ?? ?? 48 81 FE ?? ?? ?? ??", 3, batchCountOffset) &&
                     AllAgree("48 63 B1 ?? ?? ?? ?? 48 81 FE ?? ?? ?? ??", 10, capacity) && capacity > 40,
                 "sprite batches");
            batchCapacity = capacity;
            if (Need(modeTest = Image::FindUnique("89 C6 84 DB"), "window mode"))
                modeTest += 2;
            Need(monitorRect = Image::FindUnique("8B 44 24 44 8B 4C 24 48"), "monitor rect");
            if (Need(modeCheck = Image::FindUnique("8A 0D ?? ?? ?? ?? 38 C1"), "window mode check"))
                fullscreenFlag = Image::RipTarget(modeCheck + 2);
            Need(fillRect = Image::FindUnique("41 57 41 56 41 55 41 54 56 57 55 53 48 81 EC 88 00 00 00 0F 29 74 24 70 44 89 CE 44 89 C7 89 D5"), "rectangle fill");
            Need(sprite = Image::FindUnique("48 83 EC 78 0F 29 7C 24 60 0F 29 74 24 50 F3 0F 2A 84 24 B8 00 00 00"), "sprite draw");
            auto* wipeTop = Image::FindUnique("41 B8 40 01 00 00 E8 ?? ?? ?? ?? F3 44 0F 58 C6");
            auto* wipeBottom = Image::FindUnique("31 C9 41 B8 40 01 00 00 E8");
            if (Need(wipeTop && wipeBottom && CallTarget(wipeTop + 6) == fillRect && CallTarget(wipeBottom + 8) == fillRect, "room wipe"))
            {
                wipeTopReturn = reinterpret_cast<std::uintptr_t>(wipeTop + 11);
                wipeBottomReturn = reinterpret_cast<std::uintptr_t>(wipeBottom + 13);
            }
            Need(upload = Image::FindUnique("48 8B 8F 60 07 00 00"), "constant upload");
            Need(uploadDone = Image::FindUnique("48 8D 97 B0 05 00 00"), "constant upload end");
            auto* getter = Image::FindUnique("48 89 C8 48 8B 0D ?? ?? ?? ?? 48 63 91 ?? ?? ?? ?? 48 8B 8C D1 ?? ?? ?? ?? 48 89 08 C3");
            if (Need(getter && reinterpret_cast<std::uintptr_t*>(Image::RipTarget(getter + 6)) == platform &&
                         Image::Imm(getter + 13) == translationDepthOffset && Image::Imm(getter + 21) == translationStackOffset,
                     "light position translation"))
                lightTranslation = getter;
            auto* gameHudCall = Image::FindUnique("4C 89 F1 4C 89 EA 49 89 E8 E8 ?? ?? ?? ?? 31 C9 E8");
            Need(gameHud = gameHudCall ? CallTarget(gameHudCall + 9) : nullptr, "game HUD");
            Need(quadVertices = Image::FindUnique("0F 28 02 0F 29 82 80 00 00 00 0F 28 42 10 0F 29 82 90 00 00 00"), "quad vertices");
            if (Need(roomTiles = Image::FindUnique("41 57 41 56 41 55 41 54 56 57 55 53 48 83 EC 68 4C 89 4C 24 60"), "room tiles"))
                Need(FindRoomTileCalls(), "room tile helpers");
            return !missing;
        }
    }

    namespace Shaders
    {
        std::uint32_t Rotl(std::uint32_t x, int c)
        {
            return (x << c) | (x >> (32 - c));
        }

        void Transform(std::uint32_t state[4], const std::uint8_t* block)
        {
            static const int shifts[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                                           4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
            static std::uint32_t sines[64];
            static bool ready = false;
            if (!ready)
            {
                for (int i = 0; i < 64; ++i)
                    sines[i] = std::uint32_t(std::fabs(std::sin(double(i + 1))) * 4294967296.0);
                ready = true;
            }
            std::uint32_t words[16];
            std::memcpy(words, block, 64);
            std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
            for (int i = 0; i < 64; ++i)
            {
                std::uint32_t f;
                int g;
                if (i < 16)
                {
                    f = (b & c) | (~b & d);
                    g = i;
                }
                else if (i < 32)
                {
                    f = (d & b) | (~d & c);
                    g = (5 * i + 1) % 16;
                }
                else if (i < 48)
                {
                    f = b ^ c ^ d;
                    g = (3 * i + 5) % 16;
                }
                else
                {
                    f = c ^ (b | ~d);
                    g = (7 * i) % 16;
                }
                f = f + a + sines[i] + words[g];
                a = d;
                d = c;
                c = b;
                b = b + Rotl(f, shifts[i]);
            }
            state[0] += a;
            state[1] += b;
            state[2] += c;
            state[3] += d;
        }

        void Checksum(const std::uint8_t* blob, std::uint32_t size, std::uint32_t out[4])
        {
            const std::uint8_t* data = blob + 20;
            const std::uint32_t length = size - 20, bits = length * 8;
            std::uint32_t state[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
            const std::uint32_t whole = length - length % 64;
            for (std::uint32_t at = 0; at < whole; at += 64)
                Transform(state, data + at);
            const std::uint32_t rest = length - whole;
            std::uint8_t block[64] = {};
            const std::uint32_t tail = (bits >> 2) | 1;
            if (rest >= 56)
            {
                std::memcpy(block, data + whole, rest);
                block[rest] = 0x80;
                Transform(state, block);
                std::memset(block, 0, 64);
                std::memcpy(block, &bits, 4);
                std::memcpy(block + 60, &tail, 4);
                Transform(state, block);
            }
            else
            {
                std::memcpy(block, &bits, 4);
                std::memcpy(block + 4, data + whole, rest);
                block[4 + rest] = 0x80;
                std::memcpy(block + 60, &tail, 4);
                Transform(state, block);
            }
            std::memcpy(out, state, 16);
        }

        std::uint32_t Bits(float value)
        {
            std::uint32_t bits;
            std::memcpy(&bits, &value, 4);
            return bits;
        }

        struct Program
        {
            std::uint8_t* blob;
            std::uint32_t size;
            std::uint32_t chunk;
            std::uint32_t* tokens;
            std::uint32_t count;
        };

        template <typename Visit>
        void ForEachProgram(Visit visit)
        {
            const auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(Image::base + reinterpret_cast<PIMAGE_DOS_HEADER>(Image::base)->e_lfanew);
            const auto* section = IMAGE_FIRST_SECTION(nt);
            for (int s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section)
            {
                if (std::memcmp(section->Name, ".rdata", 6) != 0)
                    continue;
                std::uint8_t* data = Image::base + section->VirtualAddress;
                const std::uint32_t length = section->Misc.VirtualSize;
                for (std::uint32_t at = 0; at + 32 < length; at += 4)
                {
                    if (std::memcmp(data + at, "DXBC", 4) != 0)
                        continue;
                    std::uint8_t* blob = data + at;
                    const std::uint32_t size = *reinterpret_cast<std::uint32_t*>(blob + 24);
                    const std::uint32_t chunks = *reinterpret_cast<std::uint32_t*>(blob + 28);
                    if (size < 64 || at + size > length || chunks > 32)
                        continue;
                    std::uint32_t sum[4];
                    Checksum(blob, size, sum);
                    if (std::memcmp(sum, blob + 4, 16) != 0)
                        continue;
                    at += size - 4;
                    for (std::uint32_t c = 0; c < chunks; ++c)
                    {
                        const std::uint32_t chunk = *reinterpret_cast<std::uint32_t*>(blob + 32 + 4 * c);
                        if (chunk + 8 > size || std::memcmp(blob + chunk, "SHEX", 4) != 0)
                            continue;
                        const std::uint32_t chunkLength = *reinterpret_cast<std::uint32_t*>(blob + chunk + 4);
                        if (chunk + 8 + chunkLength > size)
                            continue;
                        visit(Program{blob, size, chunk, reinterpret_cast<std::uint32_t*>(blob + chunk + 8), chunkLength / 4});
                    }
                }
            }
        }

        void Reseal(const Program& program)
        {
            Checksum(program.blob, program.size, reinterpret_cast<std::uint32_t*>(program.blob + 4));
        }

        int PatchCanvasLiterals(bool apply)
        {
            const struct
            {
                std::uint32_t from, to;
            } literals[] = {{Bits(320.0f), Bits(float(Canvas::width))},       {Bits(180.0f), Bits(float(Canvas::height))},
                            {Bits(1.0f / 320), Bits(1.0f / Canvas::width)},   {Bits(1.0f / 180), Bits(1.0f / Canvas::height)},
                            {Bits(1.0f / 1280), Bits(1.0f / (Canvas::width * 4))},  {Bits(1.0f / 720), Bits(1.0f / (Canvas::height * 4))},
                            {320, std::uint32_t(Canvas::width)},               {180, std::uint32_t(Canvas::height)}};
            int shaders = 0;
            ForEachProgram([&](const Program& program) {
                int replaced = 0;
                DWORD protection = 0;
                if (apply)
                    VirtualProtect(program.blob, program.size, PAGE_READWRITE, &protection);
                for (std::uint32_t t = 0; t < program.count; ++t)
                    for (const auto& literal : literals)
                        if (program.tokens[t] == literal.from)
                        {
                            if (apply)
                                program.tokens[t] = literal.to;
                            ++replaced;
                            break;
                        }
                if (apply)
                {
                    if (replaced)
                        Reseal(program);
                    VirtualProtect(program.blob, program.size, protection, &protection);
                }
                shaders += replaced > 0;
            });
            return shaders;
        }
    }

    namespace RoomAnchoring
    {
        using Tokens = std::vector<std::uint32_t>;

        struct Edit
        {
            const char* name;
            Tokens find;
            Tokens replace;
            int applied = 0;
        };

        std::vector<std::vector<std::uint8_t>> movedPrograms;

        Tokens Join(std::initializer_list<Tokens> parts)
        {
            Tokens joined;
            for (const auto& part : parts)
                joined.insert(joined.end(), part.begin(), part.end());
            return joined;
        }

        Tokens Immediate(float x, float y, float z, float w)
        {
            return {0x00004002, Shaders::Bits(x), Shaders::Bits(y), Shaders::Bits(z), Shaders::Bits(w)};
        }

        std::vector<Edit> Edits()
        {
            const float x = -float(Canvas::offsetX), y = -float(Canvas::offsetY);
            const Tokens pixelZw = {0x001000c2, 0, 0x00101406, 2, 0x00208406, 2, 0};
            const Tokens shadowPixel = {0x00100032, 0, 0x00101046, 2, 0x00208046, 2, 0};
            const Tokens shadowJitter = {0x09000032, 0x00100012, 0, 0x0010000a, 0, 0x00004001, 0x43670000, 0x0010001a, 0};
            const Tokens causticsScale = {0x09000037, 0x00100012, 0, 0x0010000a, 0, 0x00004001, 0x3dcccccd, 0x00004001, 0x3d4ccccd};
            const Tokens fogSeed = {0x08000036, 0x001000a2, 1, 0x00004002, 0, 0, 0, 0x447a0000,
                                    0x0a000032, 0x00100032, 1, 0x00101046, 2, 0x00208046, 2, 0, 0x00100046, 1};
            const float lift = -0.05f * float(Canvas::designHeight) / float(Canvas::height);
            std::vector<Edit> edits;
            edits.push_back({"light bands", Join({{0x08000038}, pixelZw}), Join({{0x0d000032}, pixelZw, Immediate(0, 0, x, y)})});
            edits.push_back({"water caustics", Join({causticsScale, {0x07000038, 0x00100032, 0, 0x00100006, 0, 0x00101046, 2}}),
                             Join({causticsScale, {0x0a000000, 0x00100062, 0, 0x00101106, 2}, Immediate(0, x / Canvas::width, y / Canvas::height, 0),
                                   {0x07000038, 0x00100032, 0, 0x00100006, 0, 0x00100596, 0}})});
            edits.push_back({"shadow outline", Join({{0x08000038}, shadowPixel, shadowJitter}), Join({{0x0d000032}, shadowPixel, Immediate(x, y, 0, 0), shadowJitter})});
            edits.push_back({"fog", fogSeed, Join({fogSeed, {0x0a000000, 0x00100032, 1, 0x00100046, 1}, Immediate(x, y, 0, 0)})});
            edits.push_back({"glow lift", Join({{0x0a000000, 0x00100032, 0, 0x00100046, 0}, Immediate(0, -0.05f, 0, 0)}),
                             Join({{0x0a000000, 0x00100032, 0, 0x00100046, 0}, Immediate(0, lift, 0, 0)})});
            return edits;
        }

        bool Apply(Tokens& tokens, Edit& edit)
        {
            bool changed = false;
            for (std::size_t at = 0; at + edit.find.size() <= tokens.size();)
            {
                if (!std::equal(edit.find.begin(), edit.find.end(), tokens.begin() + at))
                {
                    ++at;
                    continue;
                }
                tokens.erase(tokens.begin() + at, tokens.begin() + at + edit.find.size());
                tokens.insert(tokens.begin() + at, edit.replace.begin(), edit.replace.end());
                at += edit.replace.size();
                ++edit.applied;
                changed = true;
            }
            return changed;
        }

        std::uint64_t* FindTableSlot(const Shaders::Program& program)
        {
            const auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(Image::base + reinterpret_cast<PIMAGE_DOS_HEADER>(Image::base)->e_lfanew);
            const auto* section = IMAGE_FIRST_SECTION(nt);
            std::uint64_t* found = nullptr;
            int hits = 0;
            for (int s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section)
            {
                if ((section->Characteristics & (IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE)) != (IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE))
                    continue;
                auto* slots = reinterpret_cast<std::uint64_t*>(Image::base + section->VirtualAddress);
                const std::size_t count = section->Misc.VirtualSize / 8;
                for (std::size_t i = 0; i + 1 < count; ++i)
                    if (slots[i] == reinterpret_cast<std::uint64_t>(program.blob) && slots[i + 1] == program.size)
                    {
                        found = slots + i;
                        ++hits;
                    }
            }
            return hits == 1 ? found : nullptr;
        }

        bool Move(const Shaders::Program& program, const Tokens& tokens)
        {
            auto* slot = FindTableSlot(program);
            if (!slot)
                return false;
            const std::uint32_t oldBytes = program.count * 4, newBytes = std::uint32_t(tokens.size() * 4);
            const std::uint32_t tail = program.chunk + 8 + oldBytes;
            std::vector<std::uint8_t> moved(program.blob, program.blob + program.chunk + 8);
            moved.resize(moved.size() + newBytes);
            std::memcpy(moved.data() + program.chunk + 8, tokens.data(), newBytes);
            moved.insert(moved.end(), program.blob + tail, program.blob + program.size);
            const std::uint32_t growth = newBytes - oldBytes, size = std::uint32_t(moved.size());
            *reinterpret_cast<std::uint32_t*>(moved.data() + program.chunk + 4) = newBytes;
            *reinterpret_cast<std::uint32_t*>(moved.data() + program.chunk + 12) = std::uint32_t(tokens.size());
            *reinterpret_cast<std::uint32_t*>(moved.data() + 24) = size;
            const std::uint32_t chunks = *reinterpret_cast<std::uint32_t*>(moved.data() + 28);
            for (std::uint32_t c = 0; c < chunks; ++c)
            {
                auto* offset = reinterpret_cast<std::uint32_t*>(moved.data() + 32 + 4 * c);
                if (*offset > program.chunk)
                    *offset += growth;
            }
            Shaders::Checksum(moved.data(), size, reinterpret_cast<std::uint32_t*>(moved.data() + 4));
            movedPrograms.push_back(std::move(moved));
            const std::uint64_t entry[2] = {reinterpret_cast<std::uint64_t>(movedPrograms.back().data()), size};
            Memory::PatchBytes(reinterpret_cast<std::uint8_t*>(slot), reinterpret_cast<const char*>(entry), sizeof(entry));
            return true;
        }

        void Install()
        {
            if (!Canvas::offsetX && !Canvas::offsetY)
                return;
            auto edits = Edits();
            int failed = 0;
            Shaders::ForEachProgram([&](const Shaders::Program& program) {
                Tokens tokens(program.tokens, program.tokens + program.count);
                bool changed = false;
                for (auto& edit : edits)
                    changed |= Apply(tokens, edit);
                if (!changed)
                    return;
                if (tokens.size() == program.count)
                {
                    DWORD protection = 0;
                    VirtualProtect(program.blob, program.size, PAGE_READWRITE, &protection);
                    std::memcpy(program.tokens, tokens.data(), tokens.size() * 4);
                    Shaders::Reseal(program);
                    VirtualProtect(program.blob, program.size, protection, &protection);
                }
                else if (!Move(program, tokens))
                    ++failed;
            });
            for (const auto& edit : edits)
                if (edit.applied == 0)
                    SPDLOG_WARN("Shader pattern not found: {}", edit.name);
            if (failed)
                SPDLOG_WARN("{} shaders could not be moved", failed);
        }
    }

    namespace Translation
    {
        std::uint8_t* Platform()
        {
            return reinterpret_cast<std::uint8_t*>(*Sites::platform);
        }

        float* Current()
        {
            auto* platform = Platform();
            const int depth = *reinterpret_cast<int*>(platform + Sites::translationDepthOffset);
            return reinterpret_cast<float*>(platform + Sites::translationStackOffset + depth * 8);
        }

        void ApplyCanvasOffset()
        {
            auto* platform = Platform();
            if (!platform)
                return;
            auto* base = reinterpret_cast<float*>(platform + Sites::translationStackOffset);
            base[0] = float(Canvas::offsetX);
            base[1] = float(Canvas::offsetY);
        }
    }

    namespace Resize
    {
        struct SizeCells
        {
            float width;
            float height;
        };

        SizeCells* cells = nullptr;

        void RedirectRipLoad(std::uint8_t* displacement, const void* target)
        {
            const auto* next = displacement + 4;
            Image::Write<std::int32_t>(displacement, std::int32_t(static_cast<const std::uint8_t*>(target) - next));
        }

        bool Install()
        {
            cells = Image::DataSectionSlack<SizeCells>();
            if (!cells)
                return false;
            cells->width = float(Canvas::width);
            cells->height = float(Canvas::height);
            for (const auto& pair : Sites::sizePairs)
            {
                if (pair.heightImm[4] == 0xE8 && Image::RipTarget(pair.heightImm + 5) == Sites::sprite)
                    continue;
                Image::Write<std::int32_t>(pair.widthImm, Canvas::width);
                Image::Write<std::int32_t>(pair.heightImm, Canvas::height);
            }
            Image::Write<std::int32_t>(Sites::lightsWidthImm + 2, Canvas::width * 4);
            Image::Write<std::int32_t>(Sites::lightsHeightImm + 4, Canvas::height * 4);
            Image::Write<float>(Sites::sizeVector, float(Canvas::width));
            Image::Write<float>(Sites::sizeVector + 1, float(Canvas::height));
            Image::Write<float>(Sites::lightsSizeVector, float(Canvas::width * 4));
            Image::Write<float>(Sites::lightsSizeVector + 1, float(Canvas::height * 4));
            for (auto* load : Sites::viewportLoads)
            {
                RedirectRipLoad(load + 4, &cells->width);
                RedirectRipLoad(load + 12, &cells->height);
            }
            RedirectRipLoad(Sites::touchWidth + 4, &cells->width);
            RedirectRipLoad(Sites::touchHeight + 4, &cells->height);
            Image::Write<std::int32_t>(Sites::lightCellHeightImm + 2, Canvas::height);
            const std::uint8_t lightCellWidth[6] = {0x69, 0xC0, std::uint8_t(Canvas::width), std::uint8_t(Canvas::width >> 8), 0, 0};
            Memory::PatchBytes(Sites::lightCellWidthShift, reinterpret_cast<const char*>(lightCellWidth), 6);
            float quad[48];
            std::memcpy(quad, Sites::fullScreenQuad, sizeof(quad));
            for (int vertex = 0; vertex < 6; ++vertex)
            {
                if (quad[vertex * 8] == 320.0f)
                    quad[vertex * 8] = float(Canvas::width);
                if (quad[vertex * 8 + 1] == 180.0f)
                    quad[vertex * 8 + 1] = float(Canvas::height);
            }
            Memory::PatchBytes(reinterpret_cast<std::uint8_t*>(Sites::fullScreenQuad), reinterpret_cast<const char*>(quad), sizeof(quad));
            Image::Write<float>(Sites::shaderSizeImm + 2, float(Canvas::width));
            Image::Write<float>(Sites::shaderSizeImm + 6, float(Canvas::height));
            Shaders::PatchCanvasLiterals(true);
            RoomAnchoring::Install();
            return true;
        }
    }

    namespace Neighbours
    {
        void EndFrame();
    }

    namespace Picture
    {
        SafetyHookInline fitHook;

        void Fit(int* offset, int* size)
        {
            const auto* window = reinterpret_cast<int*>(Translation::Platform() + Sites::windowSizeOffset);
            const int scale = std::max(1, std::min(window[0] / Canvas::width, window[1] / Canvas::height));
            size[0] = Canvas::width * scale;
            size[1] = Canvas::height * scale;
            offset[0] = (window[0] - size[0]) / 2;
            offset[1] = (window[1] - size[1]) / 2;
            Translation::ApplyCanvasOffset();
            LiveConfig::Poll();
            Neighbours::EndFrame();
        }

        bool Install()
        {
            fitHook = safetyhook::create_inline(Sites::fit, reinterpret_cast<void*>(&Fit));
            return bool(fitHook);
        }
    }

    namespace Centering
    {
        constexpr std::size_t lightsOffset = 0x2E0;
        constexpr std::size_t colorGainOffset = 0x520;
        constexpr std::size_t mapOffset = 0x548;
        constexpr std::size_t playerOffset = 0x558;
        constexpr std::size_t waterOffset = 0x588;
        constexpr std::size_t changedEnd = waterOffset + 4;
        constexpr int lightCount = 16;
        constexpr int lightStride = 4;
        constexpr int waterGlowReach = 100;

        SafetyHookMid fillHook, uploadHook, uploadDoneHook;
        std::uint8_t savedConstants[changedEnd - lightsOffset];

        bool IsFullCanvas(const safetyhook::Context& ctx)
        {
            return std::uint32_t(ctx.rcx) == 0 && std::uint32_t(ctx.rdx) == 0 && std::uint32_t(ctx.r8) == std::uint32_t(Canvas::width) &&
                   std::uint32_t(ctx.r9) == std::uint32_t(Canvas::height);
        }

        void CoverCanvas(safetyhook::Context& ctx)
        {
            ctx.rcx = std::uint32_t(-Canvas::offsetX);
            ctx.rdx = std::uint32_t(-Canvas::offsetY);
        }

        void WidenWipe(safetyhook::Context& ctx)
        {
            int top = int(ctx.rdx), height = int(ctx.r9);
            if (top == 0)
            {
                top = -Canvas::offsetY;
                height += Canvas::offsetY;
            }
            else if (top + height == Canvas::designHeight)
                height += Canvas::height - Canvas::designHeight - Canvas::offsetY;
            ctx.rcx = std::uint32_t(-Canvas::offsetX);
            ctx.rdx = std::uint32_t(top);
            ctx.r8 = std::uint32_t(Canvas::width);
            ctx.r9 = std::uint32_t(height);
        }

        void OnFill(safetyhook::Context& ctx)
        {
            const auto caller = *reinterpret_cast<std::uintptr_t*>(ctx.rsp);
            if (caller == Sites::wipeTopReturn || caller == Sites::wipeBottomReturn)
                WidenWipe(ctx);
            else if (IsFullCanvas(ctx))
                CoverCanvas(ctx);
        }

        void Shift(float* position)
        {
            position[0] += float(Canvas::offsetX);
            position[1] += float(Canvas::offsetY);
        }

        void OnUpload(safetyhook::Context& ctx)
        {
            auto* block = reinterpret_cast<std::uint8_t*>(ctx.rdi);
            std::memcpy(savedConstants, block + lightsOffset, sizeof(savedConstants));
            auto* lights = reinterpret_cast<float*>(block + lightsOffset);
            for (int i = 0; i < lightCount; ++i)
                Shift(lights + i * lightStride);
            Shift(reinterpret_cast<float*>(block + mapOffset));
            Shift(reinterpret_cast<float*>(block + playerOffset));
            auto* water = reinterpret_cast<float*>(block + waterOffset);
            *water = *water < float(Canvas::designHeight) ? *water + float(Canvas::offsetY) : float(Canvas::height + waterGlowReach);
            auto* gain = reinterpret_cast<float*>(block + colorGainOffset);
            for (int channel = 0; channel < 3; ++channel)
                gain[channel] *= 100.0f / Config::brightness;
        }

        void OnUploadDone(safetyhook::Context& ctx)
        {
            std::memcpy(reinterpret_cast<std::uint8_t*>(ctx.rdi) + lightsOffset, savedConstants, sizeof(savedConstants));
        }

        bool Install()
        {
            fillHook = safetyhook::create_mid(Sites::fillRect, OnFill);
            uploadHook = safetyhook::create_mid(Sites::upload, OnUpload);
            uploadDoneHook = safetyhook::create_mid(Sites::uploadDone, OnUploadDone);
            return fillHook && uploadHook && uploadDoneHook;
        }
    }

    namespace Lights
    {
        SafetyHookInline translationHook;

        float* TranslationInRoom(float* out)
        {
            const float* translation = Translation::Current();
            out[0] = translation[0] - float(Canvas::offsetX);
            out[1] = translation[1] - float(Canvas::offsetY);
            return out;
        }

        bool Install()
        {
            translationHook = safetyhook::create_inline(Sites::lightTranslation, reinterpret_cast<void*>(&TranslationInRoom));
            return bool(translationHook);
        }
    }

    namespace Hud
    {
        constexpr int quadVertexCount = 4;
        constexpr int vertexFloats = 8;
        constexpr float bandHeight = 20.0f;

        SafetyHookInline gameHook;
        SafetyHookMid quadHook;
        int drawing = 0;

        template <SafetyHookInline* hook>
        void Draw(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d, std::uint64_t e)
        {
            ++drawing;
            hook->call<void>(a, b, c, d, e);
            --drawing;
        }

        bool Wrap(SafetyHookInline& hook, std::uint8_t* target, void* wrapper)
        {
            hook = safetyhook::create_inline(target, wrapper, safetyhook::InlineHook::StartDisabled);
            return hook && hook.enable().has_value();
        }

        void OnQuad(safetyhook::Context& ctx)
        {
            if (!drawing)
                return;
            auto* vertices = reinterpret_cast<float*>(ctx.rdx);
            float centerY = 0.0f;
            for (int v = 0; v < quadVertexCount; ++v)
                centerY += vertices[v * vertexFloats + 1] / quadVertexCount;
            const float designY = centerY - float(Canvas::offsetY);
            float shift = 0.0f;
            if (designY > Canvas::designHeight - bandHeight)
                shift = float(Canvas::offsetY);
            else if (designY < bandHeight)
                shift = -float(Canvas::offsetY);
            for (int v = 0; v < quadVertexCount; ++v)
                vertices[v * vertexFloats + 1] += shift;
        }

        bool Install()
        {
            if (Canvas::offsetY == 0)
                return true;
            quadHook = safetyhook::create_mid(Sites::quadVertices, OnQuad);
            return quadHook && Wrap(gameHook, Sites::gameHud, reinterpret_cast<void*>(&Draw<&gameHook>));
        }
    }

    namespace Neighbours
    {
        constexpr int worldWidth = 20;
        constexpr int firstRow = 4;
        constexpr int rowCount = 16;
        constexpr int roomTilesWide = 40;
        constexpr int roomTilesHigh = 22;
        constexpr int tileSize = 8;
        constexpr int batchReserve = 20;
        constexpr int batchMargin = 30;

        using TileAt = std::uint32_t* (*)(std::uint16_t* room, int x, int y, int layer);
        using TileFlags = std::uint16_t (*)(std::uint16_t* room, int x, int y, int layer);
        using EmitTile = void (*)(int x, int y, std::uint16_t room, int tileX, int tileY, int layer, std::uint32_t tile, std::uint64_t a, std::uint64_t b);

        SafetyHookInline roomTilesHook;
        std::vector<std::pair<int, int>> offsets;
        int frameBatches = 0, frameCalls = 0, callBudget = 0;

        int BatchCount()
        {
            return *reinterpret_cast<int*>(Translation::Platform() + Sites::batchCountOffset);
        }

        void EndFrame()
        {
            if (offsets.empty() || !Translation::Platform())
                return;
            const int others = BatchCount() - frameBatches;
            const int budget = Sites::batchCapacity - batchMargin - others;
            callBudget = frameCalls ? std::max(0, budget / frameCalls) : 0;
            frameBatches = 0;
            frameCalls = 0;
        }

        std::uint16_t Neighbour(std::uint16_t room, int dx, int dy)
        {
            const int x = ((room & 0xFF) + dx % worldWidth + worldWidth) % worldWidth;
            const int y = (((room >> 8) & 0xFF) - firstRow + dy % rowCount + rowCount) % rowCount + firstRow;
            return std::uint16_t(x | (y << 8));
        }

        bool DrawVisibleTiles(std::uint16_t room, int layer, std::uint64_t a, std::uint64_t b, std::uint16_t skipFlags, int dx, int dy, int start)
        {
            const int left = -Canvas::offsetX - dx * Canvas::roomWidth;
            const int top = -Canvas::offsetY - dy * Canvas::roomHeight;
            const int firstX = std::max(0, int(std::floor(left / double(tileSize))));
            const int lastX = std::min(roomTilesWide - 1, (left + Canvas::width + tileSize - 1) / tileSize);
            const int firstY = std::max(0, int(std::floor(top / double(tileSize))));
            const int lastY = std::min(roomTilesHigh - 1, (top + Canvas::height + tileSize - 1) / tileSize);
            const auto tileAt = reinterpret_cast<TileAt>(Sites::tileAt);
            const auto tileFlags = reinterpret_cast<TileFlags>(Sites::tileFlags);
            const auto emit = reinterpret_cast<EmitTile>(Sites::emitTile);
            for (int y = firstY; y <= lastY; ++y)
                for (int x = firstX; x <= lastX; ++x)
                {
                    const int batches = BatchCount();
                    if (batches - start >= callBudget || batches >= Sites::batchCapacity - batchReserve)
                        return false;
                    std::uint16_t here = room;
                    const std::uint32_t tile = *tileAt(&here, x, y, layer);
                    if (tileFlags(&here, x, y, layer) & skipFlags)
                        continue;
                    emit(x * tileSize, y * tileSize, here, x, y, layer, tile, a, b);
                }
            return true;
        }

        void DrawRoomTiles(std::uint64_t room, std::uint64_t layer, std::uint64_t a, std::uint64_t b, std::uint64_t skipFlags)
        {
            float* translation = Translation::Current();
            const int start = BatchCount();
            ++frameCalls;
            for (const auto& [dx, dy] : offsets)
            {
                const float x = translation[0], y = translation[1];
                translation[0] += float(dx * Canvas::roomWidth);
                translation[1] += float(dy * Canvas::roomHeight);
                const bool drawn = DrawVisibleTiles(Neighbour(std::uint16_t(room), dx, dy), int(layer), a, b, std::uint16_t(skipFlags), dx, dy, start);
                translation[0] = x;
                translation[1] = y;
                if (!drawn)
                    break;
            }
            frameBatches += BatchCount() - start;
            roomTilesHook.call<void>(room, layer, a, b, skipFlags);
        }

        bool Install()
        {
            const int roomsLeft = (Canvas::offsetX + Canvas::roomWidth - 1) / Canvas::roomWidth;
            const int roomsRight = (Canvas::width - Canvas::offsetX - Canvas::designWidth + Canvas::roomWidth - 1) / Canvas::roomWidth;
            const int roomsUp = (Canvas::offsetY + Canvas::roomHeight - 1) / Canvas::roomHeight;
            const int roomsDown = std::max(0, (Canvas::height - Canvas::offsetY - Canvas::designHeight + Canvas::roomHeight - 1) / Canvas::roomHeight);
            for (int dy = -roomsUp; dy <= roomsDown; ++dy)
                for (int dx = -roomsLeft; dx <= roomsRight; ++dx)
                    if (dx || dy)
                        offsets.emplace_back(dx, dy);
            if (offsets.empty())
                return true;
            std::stable_sort(offsets.begin(), offsets.end(),
                             [](const auto& l, const auto& r) { return l.first * l.first + l.second * l.second < r.first * r.first + r.second * r.second; });
            roomTilesHook = safetyhook::create_inline(Sites::roomTiles, reinterpret_cast<void*>(&DrawRoomTiles), safetyhook::InlineHook::StartDisabled);
            return roomTilesHook && roomTilesHook.enable().has_value();
        }
    }

    namespace Pointer
    {
        SafetyHookInline mouseHook;
        SafetyHookMid touchDoneHook;

        float* MouseToCanvas(float* out)
        {
            using GetMouse = void (*)(int*);
            int position[2] = {};
            (*reinterpret_cast<GetMouse*>(Translation::Platform() + Sites::mouseGetterOffset))(position);
            int offset[2], size[2];
            Picture::Fit(offset, size);
            const float scale = float(size[0]) / float(Canvas::width);
            out[0] = std::floor((position[0] - offset[0]) / scale) - float(Canvas::offsetX);
            out[1] = std::floor((position[1] - offset[1]) / scale) - float(Canvas::offsetY);
            return out;
        }

        void OnTouchDone(safetyhook::Context& ctx)
        {
            if (!(ctx.rbx & 0xFF))
                return;
            auto* out = reinterpret_cast<float*>(ctx.rsi);
            out[0] -= float(Canvas::offsetX);
            out[1] -= float(Canvas::offsetY);
        }

        bool Install()
        {
            mouseHook = safetyhook::create_inline(Sites::mouse, reinterpret_cast<void*>(&MouseToCanvas));
            touchDoneHook = safetyhook::create_mid(Sites::touchDone, OnTouchDone);
            return mouseHook && touchDoneHook;
        }
    }

    namespace Window
    {
        SafetyHookMid modeHook, rectHook, checkHook;

        void ForceBorderless(safetyhook::Context& ctx)
        {
            ctx.rbx = (ctx.rbx & ~0xFFull) | 1;
        }

        void CenterOnMonitor(safetyhook::Context& ctx)
        {
            auto* rect = reinterpret_cast<LONG*>(ctx.rsp + 0x3C);
            const LONG monitorWidth = rect[2] - rect[0], monitorHeight = rect[3] - rect[1];
            const LONG width = std::min<LONG>(Canvas::windowWidth, monitorWidth);
            const LONG height = std::min<LONG>(Canvas::windowHeight, monitorHeight);
            rect[0] += (monitorWidth - width) / 2;
            rect[1] += (monitorHeight - height) / 2;
            rect[2] = rect[0] + width;
            rect[3] = rect[1] + height;
        }

        bool Install()
        {
            modeHook = safetyhook::create_mid(Sites::modeTest, ForceBorderless);
            rectHook = safetyhook::create_mid(Sites::monitorRect, CenterOnMonitor);
            checkHook = safetyhook::create_mid(Sites::modeCheck, [](safetyhook::Context&) { *Sites::fullscreenFlag = 1; });
            return modeHook && rectHook && checkHook;
        }
    }

    bool ReadConfig(const std::filesystem::path& path)
    {
        std::ifstream file(path);
        if (!file)
        {
            SPDLOG_INFO("No INI found: using defaults.");
            return true;
        }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", Config::enabled);
        inipp::get_value(ini.sections["Resolution"], "Width", Config::width);
        inipp::get_value(ini.sections["Resolution"], "Height", Config::height);
        inipp::get_value(ini.sections["View"], "ShowNeighbours", Config::showNeighbours);
        inipp::get_value(ini.sections["View"], "Brightness", Config::brightness);
        inipp::get_value(ini.sections["HUD"], "ScreenEdge", Config::hudAtScreenEdge);
        if (LiveConfig::ClampBrightness(Config::brightness) != Config::brightness)
        {
            SPDLOG_ERROR("Invalid [View] Brightness {} (allowed {} to {}), using 100.", Config::brightness, LiveConfig::minBrightness, LiveConfig::maxBrightness);
            Config::brightness = 100.0f;
        }
        std::error_code error;
        LiveConfig::path = path;
        LiveConfig::lastWrite = std::filesystem::last_write_time(path, error);
        SPDLOG_INFO("Enabled={}, Resolution={}x{}, ShowNeighbours={}, Brightness={}, HUD ScreenEdge={}", Config::enabled, Config::width,
                    Config::height, Config::showNeighbours, Config::brightness, Config::hudAtScreenEdge);
        return true;
    }

    void Initialize()
    {
        wchar_t modulePath[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(thisModule, modulePath, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return;
        const auto directory = std::filesystem::path(modulePath).parent_path();
        try
        {
            auto logger = spdlog::rotating_logger_mt(sFixName, (directory / (sFixName + ".log")).string(), 1024 * 1024, 1);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
        }
        catch (const spdlog::spdlog_ex& error)
        {
            OutputDebugStringA(error.what());
            return;
        }
        SPDLOG_INFO("{} v{}", sFixName, sFixVersion);
        if (!ReadConfig(directory / (sFixName + ".ini")) || !Config::enabled)
            return;

        Image::Init();
        Canvas::Compute();
        if (!Guarded(Sites::Locate))
        {
            SPDLOG_ERROR("Unsupported game version: {} not found. The game runs unchanged.", Sites::missing ? Sites::missing : "code");
            return;
        }
        const int shaders = Shaders::PatchCanvasLiterals(false);
        if (shaders == 0)
        {
            SPDLOG_ERROR("Unsupported game version: shaders not found. The game runs unchanged.");
            return;
        }
        SPDLOG_INFO("Window {}x{}, canvas {}x{}, room offset {},{}, {} shaders", Canvas::windowWidth, Canvas::windowHeight, Canvas::width,
                    Canvas::height, Canvas::offsetX, Canvas::offsetY, shaders);
        if (!Guarded(Resize::Install) || !Guarded(Picture::Install) || !Guarded(Centering::Install) || !Guarded(Lights::Install) || !Guarded(Pointer::Install))
        {
            SPDLOG_ERROR("Unsupported game version: patching failed.");
            return;
        }
        if (Config::hudAtScreenEdge && !Guarded(Hud::Install))
            SPDLOG_ERROR("Unsupported game version: HUD stays in the 16:9 area.");
        if (Config::showNeighbours && !Guarded(Neighbours::Install))
            SPDLOG_ERROR("Unsupported game version: neighbouring rooms are not drawn.");
        if (!Guarded(Window::Install))
            SPDLOG_ERROR("Unsupported game version: window size not set.");
        SPDLOG_INFO("Installed.");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        thisModule = module;
        DisableThreadLibraryCalls(module);
        Initialize();
    }
    return TRUE;
}
