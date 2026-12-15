#include <windows.h>
#include <metahost.h>
#include <string>
#pragma comment(lib, "mscoree.lib")
#pragma comment(lib, "user32.lib")

static HMODULE g_self;

static std::wstring ModDir()
{
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_self, path, MAX_PATH);
    std::wstring dir = path;
    return dir.substr(0, dir.find_last_of(L"\\/") + 1);
}

static void LogFailure(const std::wstring& step, HRESULT hr)
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, (ModDir() + L"Celeste_ARFix.log").c_str(), L"a") == 0 && f)
    {
        fwprintf(f, L"loader: %s failed (0x%08lX)\n", step.c_str(), static_cast<unsigned long>(hr));
        fclose(f);
    }
}

static BOOL CALLBACK FindGameWindow(HWND hwnd, LPARAM found)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd)) return TRUE;
    *reinterpret_cast<bool*>(found) = true;
    return FALSE;
}

static void WaitForGameWindow()
{
    for (int i = 0; i < 600; i++)
    {
        bool found = false;
        EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&found));
        if (found) break;
        Sleep(500);
    }
    Sleep(2000);
}

static DWORD WINAPI StartManagedFix(LPVOID)
{
    WaitForGameWindow();
    ICLRMetaHost* metaHost = nullptr;
    ICLRRuntimeInfo* runtime = nullptr;
    ICLRRuntimeHost* host = nullptr;
    HRESULT hr = CLRCreateInstance(CLSID_CLRMetaHost, IID_PPV_ARGS(&metaHost));
    if (FAILED(hr)) { LogFailure(L"CLRCreateInstance", hr); return 1; }
    hr = metaHost->GetRuntime(L"v4.0.30319", IID_PPV_ARGS(&runtime));
    if (FAILED(hr)) { LogFailure(L"GetRuntime", hr); return 1; }
    hr = runtime->GetInterface(CLSID_CLRRuntimeHost, IID_PPV_ARGS(&host));
    if (FAILED(hr)) { LogFailure(L"GetInterface", hr); return 1; }

    const std::wstring dir = ModDir();
    const std::wstring assembly = dir + L"Celeste_ARFix.dll";
    for (int attempt = 0; attempt < 30; attempt++)
    {
        DWORD result = 0;
        hr = host->ExecuteInDefaultAppDomain(assembly.c_str(), L"CelesteARFix.Entry", L"Start", dir.c_str(), &result);
        if (SUCCEEDED(hr)) return 0;
        Sleep(1000);
    }
    LogFailure(L"ExecuteInDefaultAppDomain", hr);
    return 1;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_self = module;
        DisableThreadLibraryCalls(module);
        HANDLE thread = CreateThread(nullptr, 0, StartManagedFix, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
