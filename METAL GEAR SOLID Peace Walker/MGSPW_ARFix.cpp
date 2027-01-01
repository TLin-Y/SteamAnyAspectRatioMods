#include "stdafx.h"
#include "helper.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <d3d11.h>
#include <mfobjects.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    constexpr float designAspect = 16.0f / 9.0f;
    constexpr wchar_t gameExecutable[] = L"METAL GEAR SOLID PEACE WALKER.exe";

    enum class HudLayout { Centered = 0, Edges = 1, CenteredOnUltrawide = 2 };

    struct Settings
    {
        bool removeBars = true;
        bool adjustHud = true;
        bool skipIntro = true;
        float fieldOfView = 1.0f;
        HudLayout layout = HudLayout::CenteredOnUltrawide;
        float widestHud = 21.0f / 9.0f;
    };

    Settings settings;
    std::shared_ptr<spdlog::logger> logFile;
    std::filesystem::path modFolder;
}

namespace Host
{
    std::uint8_t* Base()
    {
        return reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    }

    std::filesystem::path PathOf(HMODULE module)
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())));
        return path;
    }

    using Range = std::pair<std::uint8_t*, std::uint8_t*>;

    std::span<const IMAGE_SECTION_HEADER> Sections()
    {
        const auto base = Base();
        const auto headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(
            base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        return { IMAGE_FIRST_SECTION(headers), headers->FileHeader.NumberOfSections };
    }

    Range Code()
    {
        const auto& text = Sections().front();
        return { Base() + text.VirtualAddress, Base() + text.VirtualAddress + text.Misc.VirtualSize };
    }

    bool IsCode(const void* address)
    {
        const auto [start, end] = Code();
        return address >= start && address < end;
    }

    std::vector<std::uint8_t*> Find(std::uint8_t* start, std::uint8_t* end, const char* text)
    {
        const auto pattern = Memory::PatternToBytes(text);
        const auto matches = [](std::uint8_t actual, int expected) { return expected < 0 || actual == expected; };
        std::vector<std::uint8_t*> found;
        for (auto at = start; (at = std::search(at, end, pattern.begin(), pattern.end(), matches)) != end; ++at)
            found.push_back(at);
        return found;
    }

    std::uint8_t* FindOnly(const char* feature, const char* pattern)
    {
        const auto [start, end] = Code();
        const auto found = Find(start, end, pattern);
        if (found.size() != 1)
        {
            logFile->error("{}: {} matches", feature, found.size());
            return nullptr;
        }
        logFile->info("{}: game+0x{:X}", feature, found.front() - Base());
        return found.front();
    }

    template <typename T>
    T* Target(std::uint8_t* displacement)
    {
        return reinterpret_cast<T*>(Memory::GetRelativeAddr(displacement));
    }
}

namespace Screen
{
    struct Size { int width, height; };

    constexpr char picturePattern[] =
        "48 63 86 ?? ?? 00 00 0F 57 C0 66 41 0F 6E D7 0F 5B D2 4C 89 A6 ?? ?? 00 00 49 8B 84 C5";
    constexpr std::size_t sizeTableOffset = 29;
    constexpr std::array<Size, 4> stockSizes{ { { 1280, 720 }, { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 } } };

    SafetyHookMid pictureHook;
    Size* sizes = nullptr;
    float stretch = 1.0f;
    int pictureWidth = 0;

    float Wider() { return std::max(1.0f, stretch); }
    float Taller() { return std::max(1.0f, 1.0f / stretch); }

    void SetSizes(float aspect)
    {
        stretch = aspect / designAspect;
        DWORD access = 0;
        VirtualProtect(sizes, sizeof(stockSizes), PAGE_READWRITE, &access);
        for (std::size_t i = 0; i < stockSizes.size(); ++i)
        {
            sizes[i].width = static_cast<int>(std::lround(static_cast<float>(stockSizes[i].width) * Wider()));
            sizes[i].height = static_cast<int>(std::lround(static_cast<float>(stockSizes[i].height) * Taller()));
        }
        VirtualProtect(sizes, sizeof(stockSizes), access, &access);
    }

    void FitPicture(SafetyHookContext& context)
    {
        const int width = static_cast<int>(context.r15);
        const int height = static_cast<int>(context.r14);
        if (width <= 0 || height <= 0)
            return;
        pictureWidth = width;
        SetSizes(static_cast<float>(width) / static_cast<float>(height));
        logFile->info("Picture shape {}x{}", width, height);
    }

    bool Install()
    {
        const auto picture = Host::FindOnly("Picture size", picturePattern);
        if (!picture)
            return false;
        std::uint32_t table = 0;
        std::memcpy(&table, picture + sizeTableOffset, sizeof(table));
        sizes = reinterpret_cast<Size*>(Host::Base() + table);
        if (std::memcmp(sizes, stockSizes.data(), sizeof(stockSizes)) != 0)
        {
            logFile->error("Picture sizes: unknown values");
            return false;
        }
        pictureHook = safetyhook::create_mid(picture, FitPicture);
        return true;
    }
}

namespace Surface
{
    using Screen::Size;

    constexpr char makePattern[] = "41 BC 80 07 00 00 41 BD 40 04 00 00 EB 0C 41 BC A0 05 00 00 41 BD 30 03 00 00";
    constexpr char filterPattern[] = "41 B9 80 07 00 00 41 BA 40 04 00 00 EB 0C 41 B9 A0 05 00 00 41 BA 30 03 00 00";
    constexpr char effectPattern[] = "B8 80 07 00 00 BA 40 04 00 00 EB 0A B8 A0 05 00 00 BA 30 03 00 00";
    constexpr char copyPattern[] = "48 BB A0 05 00 00 30 03 00 00";
    constexpr char createPattern[] = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 56 41 57 48 83 EC 40 45 33 FF 48 8B F9 48 8B 0D ?? ?? ?? ?? 41 8B F1 41 8B E8 44 8B F2";
    constexpr char resolvePattern[] = "69 D0 E0 01 00 00 45 33 C0 0F 57 C0 48 C1 E8 20 F3 0F 11 44 24 60";
    constexpr char texturePattern[] = "F3 0F 5E F0 F3 0F 59 F1 F3 0F 11 75 EB EB";
    constexpr char scalePattern[] = "8B C1 0F 57 F6 F3 48 0F 2A F0 F3 0F 5E 35 ?? ?? ?? ?? 45 84 C0";
    constexpr char clipPattern[] = "39 97 98 2A 00 00 75 ?? 44 39 87 9C 2A 00 00 75 ?? 39 87 A0 2A 00 00";
    constexpr std::uint32_t isDrawnOn = 0x400;
    constexpr std::ptrdiff_t resolveWidth = 0x40, textureScale = -0x19, textureSize = 0x24;
    constexpr std::ptrdiff_t targetWidth = -0x29, targetHeight = -0x25;

    SafetyHookMid makeHook, filterHook, effectHook, copyHook, resolveHook, textureHook, scaleHook, clipHook;
    SafetyHookInline createHook;
    Size stock{}, wide{};
    float widthScale = 1.0f, heightScale = 1.0f;
    thread_local bool isWide = false;

    struct Cut { float left, top, right, bottom; };
    thread_local std::optional<Cut> cut;

    bool IsReady() { return wide.width > 0; }

    float Detail()
    {
        const float needed = static_cast<float>(Screen::pictureWidth) / static_cast<float>(stock.width);
        return std::clamp(needed, 1.0f / Screen::Taller(), 1.0f);
    }

    int Scaled(int size, float scale) { return static_cast<int>(std::lround(static_cast<float>(size) * scale)); }

    void Make(SafetyHookContext& context)
    {
        stock = { static_cast<int>(context.r12), static_cast<int>(context.r13) };
        const float detail = Detail();
        wide = { Scaled(stock.width, Screen::Wider() * detail), Scaled(stock.height, Screen::Taller() * detail) };
        widthScale = static_cast<float>(wide.width) / static_cast<float>(stock.width);
        heightScale = static_cast<float>(wide.height) / static_cast<float>(stock.height);
        context.r12 = wide.width;
        context.r13 = wide.height;
        logFile->info("Drawing surface {}x{}", wide.width, wide.height);
    }

    void Filter(SafetyHookContext& context)
    {
        if (!IsReady())
            return;
        context.r9 = wide.width;
        context.r10 = wide.height;
    }

    void Effect(SafetyHookContext& context)
    {
        if (!IsReady())
            return;
        context.rax = wide.width;
        context.rdx = wide.height;
    }

    void Copy(SafetyHookContext& context)
    {
        if (IsReady())
            context.rbx = static_cast<std::uint64_t>(wide.height) << 32 | static_cast<std::uint32_t>(wide.width);
    }

    bool IsStock(int width, int height) { return IsReady() && width == stock.width && height == stock.height; }

    void* Create(void* owner, int width, int height, std::uint32_t flags)
    {
        const bool isWidened = flags & isDrawnOn && IsStock(width, height);
        return createHook.unsafe_call<void*>(owner, isWidened ? wide.width : width, isWidened ? wide.height : height, flags);
    }

    void Resolve(SafetyHookContext& context)
    {
        auto& width = *reinterpret_cast<int*>(context.rsp + resolveWidth);
        if (!IsStock(width, static_cast<int>(context.rdx)))
            return;
        width = wide.width;
        context.rdx = wide.height;
    }

    void ReadBack(SafetyHookContext& context)
    {
        const auto size = reinterpret_cast<const Size*>(context.r14 + textureSize);
        if (!IsReady() || size->width != wide.width || size->height != wide.height)
            return;
        *reinterpret_cast<float*>(context.rbp + textureScale) *= widthScale;
        context.xmm6.f32[0] *= heightScale;
    }

    void Scale(SafetyHookContext& context)
    {
        isWide = IsReady() && static_cast<int>(context.r15) == wide.width && static_cast<int>(context.r14) == wide.height;
        if (!isWide)
            return;
        context.rbx = static_cast<std::uint64_t>(stock.height) << 32 | static_cast<std::uint32_t>(stock.width);
        context.r15 = stock.width;
        context.r14 = stock.height;
        *reinterpret_cast<int*>(context.rbp + targetWidth) = stock.width;
        *reinterpret_cast<int*>(context.rbp + targetHeight) = stock.height;
    }

    void Clip(SafetyHookContext& context)
    {
        if (!isWide)
            return;
        if (cut)
        {
            const auto pixels = [](float part, int size) { return static_cast<std::uintptr_t>(std::lround(std::clamp(part, 0.0f, 1.0f) * static_cast<float>(size))); };
            context.rdx = pixels(cut->left, wide.width);
            context.rax = pixels(cut->right, wide.width);
            context.r8 = pixels(cut->top, wide.height);
            context.rcx = pixels(cut->bottom, wide.height);
            return;
        }
        const auto scaled = [](std::uintptr_t value, float scale) { return static_cast<std::uintptr_t>(std::lround(static_cast<float>(value & 0xFFFFFFFF) * scale)); };
        context.rdx = scaled(context.rdx, widthScale);
        context.rax = scaled(context.rax, widthScale);
        context.r8 = scaled(context.r8, heightScale);
        context.rcx = scaled(context.rcx, heightScale);
    }

    void Install()
    {
        const auto make = Host::FindOnly("Drawing surface", makePattern), filter = Host::FindOnly("Surface filter", filterPattern);
        const auto effect = Host::FindOnly("Surface effect", effectPattern);
        const auto copy = Host::FindOnly("Surface copy", copyPattern);
        const auto create = Host::FindOnly("Surface creation", createPattern), resolve = Host::FindOnly("Surface resolve", resolvePattern);
        const auto texture = Host::FindOnly("Surface texture", texturePattern);
        const auto scale = Host::FindOnly("Surface scale", scalePattern), clip = Host::FindOnly("Surface clip", clipPattern);
        if (!make || !filter || !effect || !copy || !create || !resolve || !texture || !scale || !clip)
            return;
        makeHook = safetyhook::create_mid(make + 26, Make);
        filterHook = safetyhook::create_mid(filter + 26, Filter);
        effectHook = safetyhook::create_mid(effect + 22, Effect);
        copyHook = safetyhook::create_mid(copy + 10, Copy);
        createHook = safetyhook::create_inline(create, Create);
        resolveHook = safetyhook::create_mid(resolve + 0x31, Resolve);
        textureHook = safetyhook::create_mid(texture + 4, ReadBack);
        scaleHook = safetyhook::create_mid(scale, Scale);
        clipHook = safetyhook::create_mid(clip, Clip);
    }
}

namespace Scene
{
    constexpr ULONGLONG memory = 500, interval = 250;
    constexpr int fewestDraws = 1000;

    ULONGLONG lastSeen = 0, countStarted = 0, comicEnded = 0;
    int draws = 0;
    bool isComic = false;

    bool IsShown() { return GetTickCount64() - lastSeen < memory; }

    void CountDraw()
    {
        const auto now = GetTickCount64();
        if (now - countStarted >= interval)
        {
            countStarted = now;
            draws = 0;
        }
        if (++draws < fewestDraws)
            return;
        lastSeen = now;
        if (isComic)
            comicEnded = now;
        isComic = false;
    }

    void NoteMovie()
    {
        if (!IsShown())
            isComic = true;
    }

    bool MayBeComic() { return isComic || GetTickCount64() - comicEnded < memory; }
}

namespace View
{
    constexpr float stockHeight = 272.0f / 480.0f;
    constexpr std::uint32_t isFlat = 0x10000;

    struct Camera
    {
        std::uint8_t matrices[0x240];
        std::uint32_t flags;
        std::uint8_t area[0xC];
        float heightToWidth;
        float zoom;
    };
    static_assert(offsetof(Camera, heightToWidth) == 0x250 && offsetof(Camera, zoom) == 0x254);

    constexpr char cameraPattern[] =
        "48 8B C4 48 89 58 10 48 89 68 18 56 57 41 56 48 81 EC C0 00 00 00 0F 29 70 D8 48 8B D9 0F 29 78 C8 0F 28 F2 "
        "F3 0F 10 BC 24 08 01 00 00 4C 8B C2 F3 0F 11 B1 54 02 00 00";
    constexpr char flatCameraPattern[] = "F3 0F 5E C3 F3 0F 5C C8 F3 0F 11 8B 94 01 00 00 E9";

    SafetyHookInline cameraHook;
    SafetyHookMid flatHook;

    void SetCamera(Camera* camera, const float* view, float zoom, float nearest, float farthest, float shiftX, float shiftY)
    {
        if (camera->flags & isFlat || Scene::isComic)
        {
            cameraHook.unsafe_call<void>(camera, view, zoom, nearest, farthest, shiftX, shiftY);
            return;
        }
        const float originalHeight = camera->heightToWidth;
        camera->heightToWidth = stockHeight / Screen::stretch;
        cameraHook.unsafe_call<void>(camera, view, zoom / (Screen::Wider() * settings.fieldOfView), nearest, farthest, shiftX, shiftY);
        camera->heightToWidth = originalHeight;
        camera->zoom = zoom;
    }

    void CenterFlatCamera(SafetyHookContext& context)
    {
        if (Scene::isComic)
            return;
        const auto projection = reinterpret_cast<float*>(context.rdi);
        projection[0] /= Screen::Wider();
        projection[12] /= Screen::Wider();
        projection[5] /= Screen::Taller();
        context.xmm1.f32[0] /= Screen::Taller();
    }

    void Install()
    {
        const auto camera = Host::FindOnly("Camera", cameraPattern);
        if (!camera)
            return;
        cameraHook = safetyhook::create_inline(camera, SetCamera);
        if (const auto flat = Host::FindOnly("Flat camera", flatCameraPattern); flat && settings.adjustHud)
            flatHook = safetyhook::create_mid(flat + 8, CenterFlatCamera);
    }
}

namespace Markers
{
    constexpr float centerX = 240.0f, centerY = 136.0f;

    constexpr char markerPattern[] = "48 83 EC 38 0F 28 1A 4C 8B C1 0F 29 74 24 20 0F 28 C3 F3 0F 59 05";
    constexpr char visibleMarkerPattern[] = "48 83 EC 38 0F 28 21 45 33 C9 0F 29 74 24 20 0F 28 C4 F3 0F 59 05";
    constexpr char offsetMarkerPattern[] = "48 83 EC 38 0F 28 22 4C 8B C1 0F 29 24 24 0F 28 C4 F3 0F 59 05";
    constexpr char mousePattern[] =
        "48 89 5C 24 18 55 56 57 41 56 41 57 48 83 EC 40 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 38 4C 8B FA 48 8B E9 E8";

    struct Point { float x, y; ULONGLONG time; };

    constexpr ULONGLONG pointMemory = 100;
    constexpr float pointReach = 24.0f;

    SafetyHookInline markerHook, visibleMarkerHook, offsetMarkerHook, mouseHook;
    std::array<Point, 64> points{};
    std::atomic<std::size_t> nextPoint = 0;

    bool IsAt(float x, float y)
    {
        const auto now = GetTickCount64();
        return std::any_of(points.begin(), points.end(), [&](const Point& point)
            { return now - point.time < pointMemory && std::abs(point.x - x) < pointReach && std::abs(point.y - y) < pointReach; });
    }

    void Remember(const float* position)
    {
        points[nextPoint++ % points.size()] = { position[0], position[1], GetTickCount64() };
    }

    void Place(float* position)
    {
        position[0] = centerX + (position[0] - centerX) * Screen::Wider();
        position[1] = centerY + (position[1] - centerY) * Screen::Taller();
    }

    int FindMarker(float* position, const float* world)
    {
        const int isVisible = markerHook.unsafe_call<int>(position, world);
        Place(position);
        if (isVisible)
            Remember(position);
        return isVisible;
    }

    std::uint8_t FindVisibleMarker(const float* world, float* position)
    {
        const auto isVisible = visibleMarkerHook.unsafe_call<std::uint8_t>(world, position);
        if (!position)
            return isVisible;
        Place(position);
        if (isVisible)
            Remember(position);
        return isVisible;
    }

    int FindMarkerOffset(float* position, const float* world)
    {
        const int isVisible = offsetMarkerHook.unsafe_call<int>(position, world);
        position[0] *= Screen::Wider();
        position[1] *= Screen::Taller();
        return isVisible;
    }

    std::uint8_t ReadMouse(float* x, float* y)
    {
        if (!mouseHook.unsafe_call<std::uint8_t>(x, y))
            return 0;
        *x = 0.5f + (*x - 0.5f) * Screen::Wider();
        *y = 0.5f + (*y - 0.5f) * Screen::Taller();
        const auto isInside = [](float value) { return value >= 0.0f && value <= 1.0f; };
        return isInside(*x) && isInside(*y);
    }

    void Hook(const char* feature, const char* pattern, SafetyHookInline& hook, auto replacement)
    {
        if (const auto function = Host::FindOnly(feature, pattern))
            hook = safetyhook::create_inline(function, replacement);
    }

    void Install()
    {
        Hook("Marker", markerPattern, markerHook, FindMarker);
        Hook("Visible marker", visibleMarkerPattern, visibleMarkerHook, FindVisibleMarker);
        Hook("Marker offset", offsetMarkerPattern, offsetMarkerHook, FindMarkerOffset);
        Hook("Mouse", mousePattern, mouseHook, ReadMouse);
    }
}

namespace Movie
{
    constexpr char bufferPattern[] = "FF 10 4C 89 A4 24 88 00 00 00 44 89 64 24 6C 44 89 64 24 68 48 8B 4C 24 58";
    constexpr std::size_t plainBufferSlot = 0x60, pictureBufferSlot = 0x58;
    constexpr std::size_t widthOffset = 0xAC, heightOffset = 0xB0;

    SafetyHookMid bufferHook;

    class PictureBuffer final : public IMF2DBuffer2
    {
    public:
        PictureBuffer(IMFMediaBuffer* source, int width, int height) : source(source), width(width), height(height)
        {
            source->AddRef();
        }

        STDMETHODIMP QueryInterface(REFIID id, void** result) override
        {
            const bool isKnown = id == __uuidof(IUnknown) || id == __uuidof(IMF2DBuffer) || id == __uuidof(IMF2DBuffer2);
            *result = isKnown ? this : nullptr;
            if (!isKnown)
                return E_NOINTERFACE;
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++references; }

        STDMETHODIMP_(ULONG) Release() override
        {
            const auto left = --references;
            if (left == 0)
                delete this;
            return left;
        }

        STDMETHODIMP Lock2D(BYTE** picture, LONG* pitch) override
        {
            BYTE* data = nullptr;
            DWORD size = 0;
            if (const auto result = source->Lock(&data, nullptr, &size); FAILED(result))
                return result;
            const auto lumaSize = static_cast<std::size_t>(width) * height;
            const auto chromaSize = lumaSize / 2;
            const auto paddedLuma = static_cast<std::size_t>(width) * ((height + 15) / 16 * 16);
            if (size < lumaSize + chromaSize)
            {
                source->Unlock();
                return E_NOT_SUFFICIENT_BUFFER;
            }
            const auto chromaStart = size >= paddedLuma + chromaSize ? paddedLuma : lumaSize;
            pixels.resize(paddedLuma + chromaSize);
            std::memcpy(pixels.data(), data, lumaSize);
            std::memcpy(pixels.data() + paddedLuma, data + chromaStart, chromaSize);
            source->Unlock();
            *picture = pixels.data();
            *pitch = width;
            return S_OK;
        }

        STDMETHODIMP Lock2DSize(MF2DBuffer_LockFlags, BYTE** picture, LONG* pitch, BYTE** start, DWORD* size) override
        {
            const auto result = Lock2D(picture, pitch);
            if (SUCCEEDED(result))
            {
                *start = *picture;
                *size = static_cast<DWORD>(pixels.size());
            }
            return result;
        }

        STDMETHODIMP Unlock2D() override { return S_OK; }
        STDMETHODIMP GetScanline0AndPitch(BYTE**, LONG*) override { return E_NOTIMPL; }
        STDMETHODIMP IsContiguousFormat(BOOL* isContiguous) override { *isContiguous = TRUE; return S_OK; }
        STDMETHODIMP GetContiguousLength(DWORD* size) override { return source->GetCurrentLength(size); }
        STDMETHODIMP ContiguousCopyTo(BYTE*, DWORD) override { return E_NOTIMPL; }
        STDMETHODIMP ContiguousCopyFrom(const BYTE*, DWORD) override { return E_NOTIMPL; }
        STDMETHODIMP Copy2DTo(IMF2DBuffer2*) override { return E_NOTIMPL; }

    private:
        ~PictureBuffer() { source->Release(); }

        std::atomic<ULONG> references = 1;
        IMFMediaBuffer* source;
        int width, height;
        std::vector<BYTE> pixels;
    };

    void ReplaceMissingBuffer(SafetyHookContext& context)
    {
        auto& picture = *reinterpret_cast<IMF2DBuffer2**>(context.rsp + pictureBufferSlot);
        const auto plain = *reinterpret_cast<IMFMediaBuffer**>(context.rsp + plainBufferSlot);
        if (picture || !plain)
            return;
        const auto player = reinterpret_cast<const std::uint8_t*>(context.rdi);
        picture = new PictureBuffer(plain, *reinterpret_cast<const int*>(player + widthOffset), *reinterpret_cast<const int*>(player + heightOffset));
    }

    void Install()
    {
        if (const auto buffer = Host::FindOnly("Movie buffer", bufferPattern))
            bufferHook = safetyhook::create_mid(buffer + 2, ReplaceMissingBuffer);
    }
}

namespace Intro
{
    constexpr char keysPattern[] = "0F B6 4E 02 48 8D 15 ?? ?? ?? ?? 0F B7 C7 F6 D1 80 E1 01 88 0C 10";
    constexpr char textCountPattern[] = "B8 DF F7 FF FF 41 89 75 18 66 23 D8 FF 0D";
    constexpr ULONGLONG pressTime = 80, pressInterval = 400, longestIntro = 60000;
    constexpr float titlePictureHeight = 1.5f;

    std::uint8_t* keys = nullptr;
    const int* textCount = nullptr;
    ULONGLONG started = 0;
    bool isRunning = false;

    void Stop()
    {
        isRunning = false;
        keys[VK_RETURN] = 0;
        logFile->info("Intro ended after {} ms", GetTickCount64() - started);
    }

    void Watch(float pictureHeight)
    {
        const auto time = GetTickCount64() - started;
        if (pictureHeight > titlePictureHeight || time > longestIntro)
            return Stop();
        keys[VK_RETURN] = *textCount == 0 && time % pressInterval < pressTime;
    }

    void Install()
    {
        const auto keyTable = Host::FindOnly("Keys", keysPattern);
        const auto texts = Host::FindOnly("Text count", textCountPattern);
        if (!keyTable || !texts)
            return;
        keys = Host::Target<std::uint8_t>(keyTable + 7);
        textCount = Host::Target<int>(texts + sizeof(textCountPattern) / 3);
        started = GetTickCount64();
        isRunning = true;
    }
}

struct Box { float left, top, right, bottom; };
struct Axis { float start, size; };
using Placement = std::pair<Axis, Axis>;
constexpr float designWidth = 480.0f, designHeight = 272.0f;

namespace Widgets
{
    struct Widget
    {
        Box box;
        ULONGLONG lastSeen;
        Box whole = {};
        std::size_t group = 0;
        float moveX = 0.0f, moveY = 0.0f;
    };

    constexpr ULONGLONG widgetMemory = 200, menuMemory = 500;
    constexpr float sameBox = 0.5f, groupGap = 4.0f, edgeReach = 64.0f;
    constexpr float panelWidth = 240.0f, panelHeight = 136.0f, iconWidth = 60.0f, iconHeight = 50.0f;

    std::vector<Widget> widgets;
    ULONGLONG menuSeen = 0;

    void NoteMenu() { menuSeen = GetTickCount64(); }

    bool UsesEdges()
    {
        const bool reachesEdges = settings.layout == HudLayout::Edges || (settings.layout == HudLayout::CenteredOnUltrawide && Screen::Taller() > 1.0f);
        return reachesEdges && Scene::IsShown() && GetTickCount64() - menuSeen >= menuMemory;
    }

    float MarginX()
    {
        const float widest = settings.widestHud > 0.0f ? std::max(1.0f, settings.widestHud / designAspect) : Screen::Wider();
        return designWidth * (std::min(Screen::Wider(), widest) - 1.0f) / 2.0f;
    }

    float MarginY() { return designHeight * (Screen::Taller() - 1.0f) / 2.0f; }

    Box Join(const Box& a, const Box& b)
    {
        return { std::min(a.left, b.left), std::min(a.top, b.top), std::max(a.right, b.right), std::max(a.bottom, b.bottom) };
    }

    bool AreClose(const Box& a, const Box& b)
    {
        return a.left <= b.right + groupGap && b.left <= a.right + groupGap && a.top <= b.bottom + groupGap && b.top <= a.bottom + groupGap;
    }

    bool IsSame(const Box& a, const Box& b)
    {
        return std::abs(a.left - b.left) < sameBox && std::abs(a.right - b.right) < sameBox
            && std::abs(a.top - b.top) < sameBox && std::abs(a.bottom - b.bottom) < sameBox;
    }

    float Toward(float before, float after, float margin)
    {
        if (std::min(before, after) > edgeReach || before == after)
            return 0.0f;
        return before < after ? -margin : margin;
    }

    void JoinGroups(std::size_t kept, std::size_t joined)
    {
        for (auto& widget : widgets)
            if (widget.group == joined)
                widget.group = kept;
    }

    void Arrange()
    {
        for (std::size_t i = 0; i < widgets.size(); ++i)
            widgets[i].group = i;
        for (std::size_t i = 0; i < widgets.size(); ++i)
            for (std::size_t j = 0; j < i; ++j)
                if (widgets[i].group != widgets[j].group && AreClose(widgets[i].box, widgets[j].box))
                    JoinGroups(widgets[j].group, widgets[i].group);
        for (auto& widget : widgets)
        {
            Box whole = widget.box;
            for (const auto& other : widgets)
                if (other.group == widget.group)
                    whole = Join(whole, other.box);
            const bool isPanel = whole.right - whole.left > panelWidth && whole.bottom - whole.top > panelHeight;
            widget.whole = whole;
            widget.moveX = isPanel ? 0.0f : Toward(whole.left, designWidth - whole.right, MarginX());
            widget.moveY = isPanel ? 0.0f : Toward(whole.top, designHeight - whole.bottom, MarginY());
        }
    }

    const Widget& Remember(const Box& box)
    {
        const auto now = GetTickCount64();
        const auto known = std::find_if(widgets.begin(), widgets.end(), [&](const Widget& widget) { return IsSame(widget.box, box); });
        if (known != widgets.end())
        {
            known->lastSeen = now;
            return *known;
        }
        std::erase_if(widgets, [&](const Widget& widget) { return now - widget.lastSeen > widgetMemory; });
        widgets.push_back({ box, now });
        Arrange();
        return widgets.back();
    }

    bool FollowsWorld(const Box& whole)
    {
        return whole.right - whole.left < iconWidth && whole.bottom - whole.top < iconHeight
            && Markers::IsAt((whole.left + whole.right) / 2.0f, (whole.top + whole.bottom) / 2.0f);
    }

    std::optional<Placement> Place(const Box& box)
    {
        if (!UsesEdges())
            return std::nullopt;
        const auto& widget = Remember(box);
        if ((widget.moveX == 0.0f && widget.moveY == 0.0f) || FollowsWorld(widget.whole))
            return std::nullopt;
        return Placement{ { widget.moveX / (designWidth * Screen::Wider()), 1.0f }, { widget.moveY / (designHeight * Screen::Taller()), 1.0f } };
    }
}

namespace Flat
{
    enum VertexFormat : std::uint32_t { Texture = 3, ScreenPosition = 1u << 23 };

    struct State
    {
        std::uint8_t start[0x30];
        float world[16], view[16], projection[16];
        std::uint8_t middle[0x374 - 0xF0];
        int clipLeft, clipTop, clipRight, clipBottom;
        std::uint8_t more[0x660 - 0x384];
        const std::uint8_t* vertices;
        const std::uint8_t* indices;
        std::uint32_t format;
        int shape;
        int count;
        std::uint8_t options[0x68C - 0x67C];
        int shader;
    };
    static_assert(offsetof(State, projection) == 0xB0 && offsetof(State, clipLeft) == 0x374 && offsetof(State, vertices) == 0x660 && offsetof(State, count) == 0x678 && offsetof(State, shader) == 0x68C);

    constexpr float tolerance = 1.5f;
    constexpr float thinnestPlate = 0.1f, smallestTriangle = 0.01f, smallestMovie = 1000.0f;
    constexpr float tickerTop = 240.0f, tickerHeight = 20.0f;
    constexpr std::size_t clipChanged = 0x394, textureOffset = 0x490;
    constexpr int largestPlate = 8, longestItem = 4096, darkest = 16;
    constexpr int colorBytes = 7, alphaByte = 3, positionFloats = 3;
    constexpr int triangleStrip = 4, shortIndices = 2, stripEnd = 0xFFFF;
    constexpr int movieShader = 9;
    constexpr float shapeTolerance = 0.01f;

    constexpr char drawPattern[] =
        "48 89 5C 24 18 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 80 48 81 EC 80 01 00 00 0F 29 B4 24 70 01 00 00";
    constexpr char applyPattern[] =
        "48 89 5C 24 20 55 56 57 48 8D 6C 24 B9 48 81 EC A0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 EF 48 8B F1 48 8B 0D";
    constexpr char areaPattern[] = "48 83 EC 48 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 38 0F 57 C0 8B C2 0F 57 C9 F3 48 0F 2A C0 41 8B C0";
    constexpr char contextPattern[] = "48 83 EC 28 FF 15 ?? ?? ?? ?? 4C 8B 0D ?? ?? ?? ?? 33 C9 44 8B C0 49 8D 41 30";

    SafetyHookInline drawHook, areaHook;
    thread_local std::optional<Placement> placement;
    thread_local bool isTicker = false;
    void (*applyState)(State*) = nullptr;
    ID3D11DeviceContext* (*getContext)() = nullptr;

    bool IsFlat(const State& state) { return state.projection[11] == 0.0f; }

    bool HasStockShape(const State& state)
    {
        return std::abs(std::abs(state.projection[5] / state.projection[0]) - designWidth / designHeight) < shapeTolerance;
    }

    std::array<float, 4> Transform(const std::array<float, 4>& point, const float* matrix)
    {
        std::array<float, 4> result{};
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                result[column] += point[row] * matrix[row * 4 + column];
        return result;
    }

    struct Layout { std::size_t color, position, stride; int colorType, positionType, indexType; };

    Layout ReadLayout(std::uint32_t format)
    {
        constexpr std::array<std::size_t, 4> sizes{ 0, 1, 2, 4 };
        std::size_t end = 0, alignment = 1;
        const auto add = [&](std::size_t count, std::size_t size)
        {
            if (size == 0)
                return end;
            const auto start = (end + size - 1) / size * size;
            end = start + count * size;
            alignment = std::max(alignment, size);
            return start;
        };
        add((format >> 14 & 7) + 1, sizes[format >> 9 & 3]);
        add(2, sizes[format & 3]);
        const auto colorType = static_cast<int>(format >> 2 & 7);
        const auto color = add(1, colorType == 0 ? 0 : colorType == colorBytes ? 4 : 2);
        add(3, sizes[format >> 5 & 3]);
        const auto positionType = static_cast<int>(format >> 7 & 3);
        const auto position = add(3, sizes[positionType]);
        return { color, position, (end + alignment - 1) / alignment * alignment, colorType, positionType, static_cast<int>(format >> 11 & 3) };
    }

    int VertexAt(const State& state, const Layout& layout, int index)
    {
        switch (layout.indexType)
        {
        case 1: return state.indices[index];
        case shortIndices: return reinterpret_cast<const std::uint16_t*>(state.indices)[index];
        case 3: return reinterpret_cast<const std::int32_t*>(state.indices)[index];
        default: return index;
        }
    }

    std::array<float, 4> ReadPosition(const State& state, const Layout& layout, int index)
    {
        std::array<float, 4> point{ 0.0f, 0.0f, 0.0f, 1.0f };
        std::memcpy(point.data(), state.vertices + index * layout.stride + layout.position, 3 * sizeof(float));
        return point;
    }

    std::pair<float, float> FindPoint(const State& state, const Layout& layout, int vertex)
    {
        auto point = ReadPosition(state, layout, vertex);
        if (state.format & ScreenPosition)
            return { point[0], point[1] };
        for (const auto matrix : { state.world, state.view, state.projection })
            point = Transform(point, matrix);
        const bool isStock = HasStockShape(state);
        const float wider = isStock ? 1.0f : Screen::Wider(), taller = isStock ? 1.0f : Screen::Taller();
        return { designWidth / 2 * (1.0f + point[0] * wider), designHeight / 2 * (1.0f - point[1] * taller) };
    }

    Box FindBox(const State& state, const Layout& layout)
    {
        constexpr float outside = 1e6f;
        Box box{ outside, outside, -outside, -outside };
        const auto add = [&](const std::pair<float, float>& point)
            { box = { std::min(box.left, point.first), std::min(box.top, point.second), std::max(box.right, point.first), std::max(box.bottom, point.second) }; };
        std::array<std::pair<float, float>, 3> corners{};
        int stripLength = 0;
        for (int i = 0; i < state.count; ++i)
        {
            const int vertex = VertexAt(state, layout, i);
            if (layout.indexType == shortIndices && vertex == stripEnd)
            {
                stripLength = 0;
                continue;
            }
            ++stripLength;
            corners = { corners[1], corners[2], FindPoint(state, layout, vertex) };
            if (state.shape != triangleStrip)
            {
                add(corners[2]);
                continue;
            }
            const auto& [first, second, third] = corners;
            const float area = (second.first - first.first) * (third.second - first.second) - (third.first - first.first) * (second.second - first.second);
            if (stripLength >= 3 && std::abs(area) > smallestTriangle)
                std::for_each(corners.begin(), corners.end(), add);
        }
        return box;
    }

    bool IsDark(const State& state, const Layout& layout)
    {
        if (layout.colorType != colorBytes)
            return false;
        const auto color = state.vertices + layout.color;
        return std::max({ color[0], color[1], color[2] }) < darkest;
    }

    bool IsVisible(const State& state, const Layout& layout)
    {
        if (layout.colorType != colorBytes)
            return true;
        for (int i = 0; i < state.count; ++i)
        {
            const int vertex = VertexAt(state, layout, i);
            if (layout.indexType == shortIndices && vertex == stripEnd)
                continue;
            if (state.vertices[vertex * layout.stride + layout.color + alphaByte] > 0)
                return true;
        }
        return false;
    }

    bool UsesWholeScreen(const State& state)
    {
        return state.clipLeft == 0 && state.clipTop == 0 && state.clipRight == designWidth - 1 && state.clipBottom == designHeight - 1;
    }

    bool IsPicture(const State& state, const Layout& layout)
    {
        if (state.shape == triangleStrip || state.count > largestPlate)
            return true;
        float width = 0.0f;
        for (int i = 0; i < state.count; ++i)
            width = std::max(width, ReadPosition(state, layout, i)[0]);
        return width >= smallestMovie;
    }

    Axis Reach(float start, float end, float design, float room)
    {
        const float margin = design * (room - 1.0f) / 2.0f;
        const float newStart = start <= tolerance ? std::min(start, -margin) : start;
        const float newEnd = end >= design - tolerance ? std::max(end, design + margin) : end;
        const float scale = (newEnd - newStart) / (end - start);
        const float whole = design * room;
        return { (newStart + margin - (start + margin) * scale) / whole, scale };
    }

    Placement CenterPicture()
    {
        const float width = 1.0f / Screen::Wider(), height = 1.0f / Screen::Taller();
        return { { (1.0f - width) / 2.0f, width }, { (1.0f - height) / 2.0f, height } };
    }

    std::optional<Placement> PlaceRaw(const State& state, const Layout& layout)
    {
        if (!UsesWholeScreen(state))
            return std::nullopt;
        auto place = CenterPicture();
        if (state.format & Texture)
            return IsPicture(state, layout) ? std::optional(place) : std::nullopt;
        const auto box = FindBox(state, layout);
        if (box.left <= tolerance && box.right >= designWidth - tolerance)
            return std::nullopt;
        if (const auto moved = Widgets::Place(box))
        {
            place.first.start += moved->first.start;
            place.second.start += moved->second.start;
        }
        return place;
    }

    std::optional<Placement> Place(const State& state)
    {
        const bool isRaw = state.format & ScreenPosition, isScene = !isRaw && !IsFlat(state);
        if (isScene)
            Scene::CountDraw();
        else if (state.shader == movieShader)
            Scene::NoteMovie();
        if (!isRaw && Scene::MayBeComic() && HasStockShape(state))
            return CenterPicture();
        if (isScene)
            return std::nullopt;
        if (!state.vertices || state.count <= 0 || state.count > longestItem)
            return std::nullopt;
        const auto layout = ReadLayout(state.format);
        if (layout.positionType != positionFloats || (layout.indexType != 0 && !state.indices))
            return std::nullopt;
        if (isRaw)
            return PlaceRaw(state, layout);
        if (!IsVisible(state, layout))
            return std::nullopt;
        const auto box = FindBox(state, layout);
        if (box.right - box.left < thinnestPlate || box.bottom - box.top < thinnestPlate)
            return std::nullopt;
        isTicker = state.format & Texture && box.top > tickerTop && box.bottom - box.top < tickerHeight
            && (box.left < 0.0f || box.right > designWidth);
        const bool spansWidth = box.left <= tolerance && box.right >= designWidth - tolerance;
        const bool spansHeight = box.top <= tolerance && box.bottom >= designHeight - tolerance;
        if (!spansWidth && !spansHeight)
            return Widgets::Place(box);
        if (spansWidth)
            Widgets::NoteMenu();
        const bool isPlainPlate = !(state.format & Texture) && state.count <= largestPlate;
        const bool isFade = spansWidth && spansHeight;
        if (!isPlainPlate || (!isFade && !IsDark(state, layout)))
            return std::nullopt;
        return Placement{ Reach(box.left, box.right, designWidth, Screen::Wider()), Reach(box.top, box.bottom, designHeight, Screen::Taller()) };
    }

    D3D11_VIEWPORT Move(D3D11_VIEWPORT area, const Placement& place)
    {
        area.TopLeftX += area.Width * place.first.start;
        area.TopLeftY += area.Height * place.second.start;
        area.Width *= place.first.size;
        area.Height *= place.second.size;
        return area;
    }

    std::pair<float, float> CutAxis(int first, int last, float design, float room, const Axis& axis)
    {
        const auto place = [&](float position) { return axis.start + axis.size * (0.5f + (position / design - 0.5f) / room); };
        return first == 0 && last == static_cast<int>(design) - 1 && !isTicker ? std::pair(0.0f, 1.0f) : std::pair(place(static_cast<float>(first)), place(static_cast<float>(last + 1)));
    }

    std::optional<Surface::Cut> FindCut(const State& state, const std::optional<Placement>& place)
    {
        if (state.format & ScreenPosition || (UsesWholeScreen(state) && !isTicker))
            return std::nullopt;
        const bool isStock = HasStockShape(state);
        const auto axes = place.value_or(Placement{ { 0.0f, 1.0f }, { 0.0f, 1.0f } });
        const auto [left, right] = CutAxis(state.clipLeft, state.clipRight, designWidth, isStock ? 1.0f : Screen::Wider(), axes.first);
        const auto [top, bottom] = CutAxis(state.clipTop, state.clipBottom, designHeight, isStock ? 1.0f : Screen::Taller(), axes.second);
        return Surface::Cut{ left, top, right, bottom };
    }

    void SetArea(void* renderer, int left, int top, int width, int height)
    {
        if (Surface::isWide && width == Surface::stock.width && height == Surface::stock.height)
        {
            width = Surface::wide.width;
            height = Surface::wide.height;
        }
        areaHook.unsafe_call<void>(renderer, left, top, width, height);
        if (!placement || left > 0 || top > 0)
            return;
        const auto area = Move({ static_cast<float>(left), static_cast<float>(top), static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f }, *placement);
        getContext()->RSSetViewports(1, &area);
    }

    void WatchIntro(const State& state)
    {
        const auto layout = ReadLayout(state.format);
        const bool isPicture = (state.format & Texture) && !(state.format & ScreenPosition) && IsFlat(state) && state.count <= largestPlate
            && state.vertices && layout.positionType == positionFloats && layout.indexType == 0;
        const auto box = isPicture ? FindBox(state, layout) : Box{};
        Intro::Watch(box.right - box.left >= designWidth ? (box.bottom - box.top) / designHeight : 0.0f);
    }

    std::optional<Surface::Size> TextureSize(const State& state)
    {
        const auto texture = *reinterpret_cast<const std::uint8_t* const*>(reinterpret_cast<const std::uint8_t*>(&state) + textureOffset);
        if (!(state.format & Texture) || !texture)
            return std::nullopt;
        return *reinterpret_cast<const Surface::Size*>(texture + Surface::textureSize);
    }

    void DrawPlaced(State* state, void* renderer, std::uint8_t isRepeated, const std::optional<Placement>& place)
    {
        if (!place)
            return drawHook.unsafe_call<void>(state, renderer, isRepeated);
        applyState(state);
        const auto context = getContext();
        UINT count = 1;
        D3D11_VIEWPORT whole{};
        context->RSGetViewports(&count, &whole);
        if (count == 0)
            return drawHook.unsafe_call<void>(state, renderer, isRepeated);
        const auto area = Move(whole, *place);
        context->RSSetViewports(1, &area);
        placement = place;
        drawHook.unsafe_call<void>(state, renderer, isRepeated);
        placement.reset();
        context->RSSetViewports(1, &whole);
    }

    namespace Flash
    {
        constexpr int bufferUnits = 256;

        ID3D11Texture2D* backup = nullptr;
        ID3D11Texture2D* black = nullptr;
        bool hasPicture = false, isShown = false, isBufferDraw = false;

        int BufferSize() { return bufferUnits * Surface::stock.width / static_cast<int>(designWidth); }
        bool IsBuffer(const Surface::Size& size) { return size.width == BufferSize() && size.height == BufferSize(); }

        ID3D11Texture2D* FindBuffer(ID3D11View* view)
        {
            if (!view)
                return nullptr;
            ID3D11Resource* resource = nullptr;
            ID3D11Texture2D* texture = nullptr;
            view->GetResource(&resource);
            resource->QueryInterface(&texture);
            resource->Release();
            if (!texture)
                return nullptr;
            D3D11_TEXTURE2D_DESC shape{};
            texture->GetDesc(&shape);
            if (IsBuffer({ static_cast<int>(shape.Width), static_cast<int>(shape.Height) }))
                return texture;
            texture->Release();
            return nullptr;
        }

        void Remember(const Surface::Size& source)
        {
            if (IsBuffer(source))
                return;
            ID3D11RenderTargetView* view = nullptr;
            getContext()->OMGetRenderTargets(1, &view, nullptr);
            if (const auto buffer = FindBuffer(view))
            {
                hasPicture = source.width != Surface::wide.width;
                buffer->Release();
            }
            if (view)
                view->Release();
        }

        ID3D11Texture2D* FindPicture()
        {
            std::array<ID3D11ShaderResourceView*, 8> views{};
            getContext()->PSGetShaderResources(0, static_cast<UINT>(views.size()), views.data());
            ID3D11Texture2D* picture = nullptr;
            for (const auto view : views)
            {
                if (!picture)
                    picture = FindBuffer(view);
                if (view)
                    view->Release();
            }
            return picture;
        }

        bool PrepareCopies(ID3D11Texture2D* picture)
        {
            if (backup && black)
                return true;
            D3D11_TEXTURE2D_DESC shape{};
            picture->GetDesc(&shape);
            shape.Usage = D3D11_USAGE_DEFAULT;
            shape.BindFlags = D3D11_BIND_RENDER_TARGET;
            shape.CPUAccessFlags = shape.MiscFlags = 0;
            ID3D11Device* device = nullptr;
            ID3D11RenderTargetView* view = nullptr;
            getContext()->GetDevice(&device);
            device->CreateTexture2D(&shape, nullptr, &backup);
            device->CreateTexture2D(&shape, nullptr, &black);
            if (black)
                device->CreateRenderTargetView(black, nullptr, &view);
            device->Release();
            if (!view)
                return false;
            constexpr std::array<float, 4> color{ 0.0f, 0.0f, 0.0f, 1.0f };
            getContext()->ClearRenderTargetView(view, color.data());
            view->Release();
            return backup != nullptr;
        }

        void DrawSides(State* state, void* renderer, std::uint8_t isRepeated)
        {
            const auto picture = FindPicture();
            if (!picture)
                return;
            if (PrepareCopies(picture))
            {
                const auto context = getContext();
                const auto [across, down] = CenterPicture();
                const bool isBeside = across.start > 0.0f;
                const float side = isBeside ? across.start : down.start;
                context->CopyResource(backup, picture);
                context->CopyResource(picture, black);
                for (const float start : { 0.0f, 1.0f - side })
                    DrawPlaced(state, renderer, isRepeated, isBeside ? Placement{ { start, side }, { 0.0f, 1.0f } } : Placement{ { 0.0f, 1.0f }, { start, side } });
                context->CopyResource(picture, backup);
            }
            picture->Release();
        }

        bool Draw(State* state, void* renderer, std::uint8_t isRepeated)
        {
            isBufferDraw = false;
            if (!(state->format & ScreenPosition))
            {
                isShown = false;
                return false;
            }
            const auto source = TextureSize(*state);
            if (!source || !state->vertices || state->count <= 0 || state->count > largestPlate)
                return false;
            const auto layout = ReadLayout(state->format);
            if (layout.positionType != positionFloats || layout.indexType != 0)
                return false;
            const auto box = FindBox(*state, layout);
            isBufferDraw = box.right < designWidth - tolerance || box.bottom < designHeight - tolerance;
            const bool isPicture = IsBuffer(*source) && hasPicture;
            const bool isGrain = isShown && source->width < bufferUnits;
            if (isBufferDraw || (!isPicture && !isGrain))
                return false;
            isShown = true;
            DrawPlaced(state, renderer, isRepeated, CenterPicture());
            if (isPicture)
                DrawSides(state, renderer, isRepeated);
            return true;
        }
    }

    void Draw(State* state, void* renderer, std::uint8_t isRepeated)
    {
        if (settings.adjustHud && Screen::stretch != 1.0f && Flash::Draw(state, renderer, isRepeated))
            return;
        if (Intro::isRunning)
            WatchIntro(*state);
        const bool isPlaced = settings.adjustHud && Screen::stretch != 1.0f;
        isTicker = false;
        const auto place = isPlaced ? Place(*state) : std::nullopt;
        Surface::cut = isPlaced ? FindCut(*state, place) : std::nullopt;
        auto& isClipChanged = *(reinterpret_cast<bool*>(state) + clipChanged);
        isClipChanged |= Surface::cut.has_value();
        DrawPlaced(state, renderer, isRepeated, place);
        isClipChanged |= Surface::cut.has_value();
        Surface::cut.reset();
        if (Flash::isBufferDraw)
            Flash::Remember(*TextureSize(*state));
    }

    void Install()
    {
        const auto draw = Host::FindOnly("Draw", drawPattern);
        const auto apply = Host::FindOnly("Draw state", applyPattern);
        const auto context = Host::FindOnly("Drawing context", contextPattern);
        const auto area = Host::FindOnly("Drawing area", areaPattern);
        if (!draw || !apply || !context || !area)
            return;
        applyState = reinterpret_cast<decltype(applyState)>(apply);
        getContext = reinterpret_cast<decltype(getContext)>(context);
        areaHook = safetyhook::create_inline(area, SetArea);
        drawHook = safetyhook::create_inline(draw, Draw);
    }
}

namespace Startup
{
    decltype(&GetSystemTimeAsFileTime) readSystemTime = nullptr;
    bool installed = false;

    float ReadRatio(const std::string& text)
    {
        const auto divider = text.find(':');
        const float width = std::strtof(text.c_str(), nullptr);
        const float height = divider == std::string::npos ? 1.0f : std::strtof(text.c_str() + divider + 1, nullptr);
        return height > 0.0f ? width / height : 0.0f;
    }

    void ReadSettings()
    {
        inipp::Ini<char> ini;
        if (std::ifstream file(modFolder / FIX_NAME ".ini"); file)
            ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", settings.removeBars);
        inipp::get_value(ini.sections["View"], "FOV", settings.fieldOfView);
        inipp::get_value(ini.sections["Intro"], "Skip", settings.skipIntro);
        inipp::get_value(ini.sections["HUD"], "Enabled", settings.adjustHud);
        int layout = static_cast<int>(settings.layout);
        inipp::get_value(ini.sections["HUD"], "Layout", layout);
        settings.layout = layout == 0 || layout == 1 ? static_cast<HudLayout>(layout) : HudLayout::CenteredOnUltrawide;
        if (std::string widest; inipp::get_value(ini.sections["HUD"], "MaxRatio", widest))
            settings.widestHud = ReadRatio(widest);
        settings.fieldOfView = std::clamp(settings.fieldOfView, 0.5f, 2.0f);
        logFile->info("AspectRatio {} FOV {} Skip {} HUD {} Layout {} MaxRatio {}", settings.removeBars,
            settings.fieldOfView, settings.skipIntro, settings.adjustHud, layout, settings.widestHud);
    }

    void InstallHooks()
    {
        installed = true;
        const auto started = GetTickCount64();
        if (!Screen::Install())
        {
            logFile->error("Unsupported game version");
            return;
        }
        Surface::Install();
        View::Install();
        Movie::Install();
        if (settings.adjustHud)
            Markers::Install();
        if (settings.skipIntro)
            Intro::Install();
        if (settings.adjustHud || settings.skipIntro)
            Flat::Install();
        logFile->info("Installed in {} ms", GetTickCount64() - started);
    }

    void WINAPI ReadSystemTimeOnceUnpacked(FILETIME* time)
    {
        if (!installed && Host::IsCode(_ReturnAddress()))
            InstallHooks();
        readSystemTime(time);
    }

    bool IsUnpacked()
    {
        const auto [start, end] = Host::Code();
        return !Host::Find(start, end, Screen::picturePattern).empty();
    }

    void Run()
    {
        logFile = std::make_shared<spdlog::logger>(FIX_NAME,
            std::make_shared<spdlog::sinks::basic_file_sink_mt>((modFolder / FIX_NAME ".log").string(), true));
        logFile->flush_on(spdlog::level::info);
        logFile->info("{} {}.{}.{}", FIX_NAME, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
        ReadSettings();
        if (!settings.removeBars)
            return;
        if (IsUnpacked())
            return InstallHooks();
        readSystemTime = reinterpret_cast<decltype(readSystemTime)>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetSystemTimeAsFileTime"));
        if (!Memory::HookIAT(GetModuleHandleW(nullptr), "KERNEL32.dll", reinterpret_cast<const void*>(readSystemTime),
            reinterpret_cast<void*>(ReadSystemTimeOnceUnpacked)))
            logFile->error("Startup function not found");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        modFolder = Host::PathOf(module).parent_path();
        if (_wcsicmp(Host::PathOf(nullptr).filename().c_str(), gameExecutable) == 0)
            Startup::Run();
    }
    return TRUE;
}
