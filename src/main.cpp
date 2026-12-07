// WinIsland - a Dynamic-Island-style status bar for Windows
#include "island.h"
#include <ole2.h>
#include <algorithm>

static bool SendToIsland(ULONG_PTR id, const void* data, DWORD size) {
    HWND w = FindWindowW(kWindowClass, nullptr);
    if (!w) return false;
    COPYDATASTRUCT cds{id, size, (void*)data};
    SendMessageTimeoutW(w, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 2000, nullptr);
    return true;
}

static std::wstring ArgAfter(const wchar_t* cmd, const wchar_t* flag) {
    const wchar_t* p = wcsstr(cmd, flag);
    if (!p) return {};
    p += wcslen(flag);
    while (*p == L' ') ++p;
    std::wstring v;
    if (*p == L'"') {
        ++p;
        while (*p && *p != L'"') v += *p++;
    } else {
        while (*p && *p != L' ') v += *p++;
    }
    return v;
}

static LONG WINAPI OnCrash(EXCEPTION_POINTERS* ep) {
    wchar_t b[160];
    HMODULE mod = nullptr;
    void* addr = ep->ExceptionRecord->ExceptionAddress;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &mod);
    wchar_t name[MAX_PATH] = L"?";
    if (mod) GetModuleFileNameW(mod, name, MAX_PATH);
    swprintf_s(b, L"CRASH code 0x%08X at %s+0x%llX", ep->ExceptionRecord->ExceptionCode, wcsrchr(name, L'\\') ? wcsrchr(name, L'\\') + 1 : name,
               (unsigned long long)((BYTE*)addr - (BYTE*)mod));
    LogError(b);
    return EXCEPTION_CONTINUE_SEARCH;
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR cmd, int) {
    SetUnhandledExceptionFilter(OnCrash);
    if (!cmd) cmd = (PWSTR)L"";
    // Modes used by Claude Code (they pipe JSON on stdin)
    if (wcsstr(cmd, L"--claude-hook")) return Claude::RunHookClient();
    if (wcsstr(cmd, L"--claude-status")) return Claude::RunStatusClient();

    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\WinIsland.Singleton");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (wcsstr(cmd, L"--dump")) {  // save the island's next frame as a PNG (for testing)
            std::wstring path = ArgAfter(cmd, L"--dump");
            SendToIsland(kCopyDataDump, path.c_str(), (DWORD)(path.size() * sizeof(wchar_t)));
            return 0;
        }
        if (wcsstr(cmd, L"--notify")) {  // --notify "Title" "optional text"
            std::wstring rest = wcsstr(cmd, L"--notify") + 8, title, sub;
            size_t i = 0;
            auto next = [&](std::wstring& out) {
                while (i < rest.size() && rest[i] == L' ') ++i;
                if (i < rest.size() && rest[i] == L'"') {
                    ++i;
                    while (i < rest.size() && rest[i] != L'"') out += rest[i++];
                    ++i;
                } else {
                    while (i < rest.size() && rest[i] != L' ') out += rest[i++];
                }
            };
            next(title);
            while (i < rest.size() && rest[i] == L' ') ++i;
            sub = rest.substr(std::min(i, rest.size()));
            while (!sub.empty() && (sub.back() == L' ' || sub.back() == L'\t')) sub.pop_back();
            if (sub.size() >= 2 && sub.front() == L'"' && sub.back() == L'"') sub = sub.substr(1, sub.size() - 2);
            std::wstring msg = title + L'\x1f' + sub;
            SendToIsland(kCopyDataNotify, msg.c_str(), (DWORD)(msg.size() * sizeof(wchar_t)));
            return 0;
        }
        if (wcsstr(cmd, L"--click")) {  // --click dx dy  (test helper)
            float xy[2] = {0, 0};
            swscanf_s(wcsstr(cmd, L"--click") + 7, L"%f %f", &xy[0], &xy[1]);
            SendToIsland(kCopyDataClick, xy, sizeof(xy));
            return 0;
        }
        if (wcsstr(cmd, L"--state")) {  // --state "file.json" (test helper)
            std::wstring path = ArgAfter(cmd, L"--state");
            SendToIsland(kCopyDataState, path.c_str(), (DWORD)(path.size() * sizeof(wchar_t)));
            return 0;
        }
        if (wcsstr(cmd, L"--perf")) {  // --perf "report.txt": scripted open/close test with frame timings
            std::wstring path = ArgAfter(cmd, L"--perf");
            SendToIsland(kCopyDataPerf, path.c_str(), (DWORD)(path.size() * sizeof(wchar_t)));
            return 0;
        }
        if (wcsstr(cmd, L"--scroll")) {  // test: --scroll down|up on the Dev repository list
            int a = wcsstr(cmd, L"up") ? 6 : 5;
            SendToIsland(kCopyDataAction, &a, sizeof(a));
            return 0;
        }
        if (wcsstr(cmd, L"--mini")) {  // toggle the teardrop
            int a = 3;
            SendToIsland(kCopyDataAction, &a, sizeof(a));
            return 0;
        }
        if (wcsstr(cmd, L"--dock")) {  // --dock top|bottom|left|right [0..1]
            const wchar_t* p = wcsstr(cmd, L"--dock") + 6;
            wchar_t edge[16] = {};
            float pos = 0.5f;
            swscanf_s(p, L"%15s %f", edge, (unsigned)std::size(edge), &pos);
            int e = _wcsicmp(edge, L"bottom") == 0 ? 1 : _wcsicmp(edge, L"left") == 0 ? 2 : _wcsicmp(edge, L"right") == 0 ? 3 : 0;
            int a = 100 + e * 1000 + (int)(std::clamp(pos, 0.f, 1.f) * 999);
            SendToIsland(kCopyDataAction, &a, sizeof(a));
            return 0;
        }
        if (wcsstr(cmd, L"--copy-text")) {  // --copy-text (snip an area) / --copy-text-clipboard (image already copied)
            int a = wcsstr(cmd, L"--copy-text-clipboard") ? 2 : 1;
            SendToIsland(kCopyDataAction, &a, sizeof(a));
            return 0;
        }
        if (wcsstr(cmd, L"--media")) {  // --media play|next|prev
            std::wstring a = ArgAfter(cmd, L"--media");
            int c = a == L"next" ? 1 : a == L"prev" ? 2 : 0;
            SendToIsland(kCopyDataMedia, &c, sizeof(c));
            return 0;
        }
        // "--open home|apps|claude|timer|settings" opens that page
        static const wchar_t* pages[] = {L"home", L"apps", L"dev", L"tools", L"claude", L"timer", L"settings"};
        int page = -1;
        std::wstring o = ArgAfter(cmd, L"--open");
        for (int i = 0; i < 7; ++i)
            if (_wcsicmp(o.c_str(), pages[i]) == 0) page = i;
        SendToIsland(kCopyDataShow, &page, sizeof(page));
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);
    EnableDarkMenus();

    int rc = 1;
    {
        Island island;
        if (island.Create(hi)) rc = island.Run();
    }
    OleUninitialize();
    if (single) CloseHandle(single);
    // Background threads may still be blocked in system calls; exit without waiting on them.
    ExitProcess(rc);
}
