// WinIsland - shared helpers and definitions
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <wrl/client.h>
#include <string>
#include <string_view>
#include <vector>
#include <cstdint>
#include <functional>
#include <mutex>
#include <deque>
#include <thread>
#include <condition_variable>
#include <atomic>
#include <iterator>

using Microsoft::WRL::ComPtr;

// Window messages used across modules
enum : UINT {
    WM_APP_MEDIA = WM_APP + 1,  // media info changed
    WM_APP_VOLUME,              // wParam: packed volume, lParam: 1 = capture device
    WM_APP_AUDIODEV,            // default audio device changed
    WM_APP_RADIO,               // radio state / network name changed
    WM_APP_CLAUDE,              // claude log scan finished
    WM_APP_APPBAR,              // appbar notifications (fullscreen detection)
    WM_APP_VOLKEY,              // intercepted volume key (wParam = vk)
    WM_APP_RENDER,              // coalesced redraw request
    WM_APP_BRIGHT,              // brightness value read (wParam = percent)
    WM_APP_FOREGROUND,          // foreground window changed
    WM_APP_BACKDROP,            // the screen behind the island changed
    WM_APP_DOWNLOAD,            // a download finished (lParam = new std::wstring* path)
    WM_APP_DEV,                 // dev page data refreshed
    WM_APP_NOTICE,              // a WhatsApp / Outlook / ... notification arrived (or access state changed)
    WM_APP_OCR,                 // screenshot text recognised (wParam 1 = ok, lParam = new std::wstring*)
    WM_APP_SERVERS,             // background dev-server scan (lParam = new std::vector<DevServer>*)
    WM_APP_GITHUB,              // GitHub CI / notifications poll finished (lParam = new GhResult*)
    WM_APP_STATUS,              // background task result text (lParam = new std::wstring*)
};

// Two editions are built from this source (see build.ps1):
//   WinIsland-dev.exe  everything (WINISLAND_DEV defined)
//   WinIsland.exe      without the developer features: Dev page, Claude Code, developer tools and alerts
#ifdef WINISLAND_DEV
constexpr bool kDev = true;
constexpr wchar_t kAppTitle[] = L"WinIsland Dev 1.1";
#else
constexpr bool kDev = false;
constexpr wchar_t kAppTitle[] = L"WinIsland 1.1";
#endif

constexpr wchar_t kWindowClass[] = L"WinIslandWnd";
constexpr ULONG_PTR kCopyDataHook = 0xC1A0DE;
constexpr ULONG_PTR kCopyDataShow = 0x5110;
constexpr ULONG_PTR kCopyDataStatus = 0xC1A0D5;  // Claude Code status line (plan limits)
constexpr ULONG_PTR kCopyDataDump = 0xD0D0;      // save the next frame as PNG (testing)
constexpr ULONG_PTR kCopyDataMedia = 0x3ED1A;    // media command from the command line
constexpr ULONG_PTR kCopyDataAction = 0xAC7;     // 1 = copy text from a new snip, 2 = from the clipboard image
constexpr ULONG_PTR kCopyDataNotify = 0x707;
constexpr ULONG_PTR kCopyDataClick = 0xC11C;     // test: click at island-relative DIPs (x from the island centre, y from its top)
constexpr ULONG_PTR kCopyDataPerf = 0x9E8F;
constexpr ULONG_PTR kCopyDataState = 0x57A7;     // test: write the island's state + clickable areas as JSON (path)      // run a scripted animation test and write timings (path)     // --notify "title" "text"

inline std::wstring Widen(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

inline std::string Narrow(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

inline std::wstring ToLower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

inline bool StartsWithI(std::wstring_view s, std::wstring_view p) {
    return s.size() >= p.size() && _wcsnicmp(s.data(), p.data(), p.size()) == 0;
}

inline bool ContainsI(const std::wstring& s, const std::wstring& needle) {
    return ToLower(s).find(ToLower(needle)) != std::wstring::npos;
}

inline std::wstring ExePath() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
    return std::wstring(buf, n);
}

inline std::wstring EnvPath(const wchar_t* var) {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(var, buf, (DWORD)std::size(buf));
    return (n && n < std::size(buf)) ? std::wstring(buf, n) : std::wstring();
}

inline std::wstring DataDir() {
    std::wstring d = EnvPath(L"APPDATA") + L"\\WinIsland";
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

inline bool ReadAllBytes(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    out.resize((size_t)sz.QuadPart);
    DWORD rd = 0;
    bool ok = sz.QuadPart == 0 || ReadFile(h, out.data(), (DWORD)sz.QuadPart, &rd, nullptr);
    CloseHandle(h);
    out.resize(rd);
    return ok;
}

inline bool WriteAllBytesAtomic(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &wr, nullptr) && wr == data.size();
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

// Current UTC time as FILETIME ticks (100ns)
inline uint64_t NowTicks() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}
constexpr uint64_t kTicksPerSec = 10000000ull;

inline std::wstring FormatCount(double v) {
    wchar_t b[32];
    if (v >= 1e9) swprintf_s(b, L"%.1fB", v / 1e9);
    else if (v >= 1e6) swprintf_s(b, L"%.1fM", v / 1e6);
    else if (v >= 1e4) swprintf_s(b, L"%.0fK", v / 1e3);
    else if (v >= 1e3) swprintf_s(b, L"%.1fK", v / 1e3);
    else swprintf_s(b, L"%.0f", v);
    return b;
}

inline std::wstring FormatAgo(uint64_t ticks) {
    uint64_t now = NowTicks();
    uint64_t s = now > ticks ? (now - ticks) / kTicksPerSec : 0;
    wchar_t b[32];
    if (s < 60) return L"just now";
    if (s < 3600) swprintf_s(b, L"%llum ago", s / 60);
    else if (s < 86400) swprintf_s(b, L"%lluh ago", s / 3600);
    else swprintf_s(b, L"%llud ago", s / 86400);
    return b;
}

// Appends a line to %APPDATA%\WinIsland\error.log (keeps the app running after unexpected errors)
inline void LogError(const std::wstring& what) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t ts[32];
    swprintf_s(ts, L"%04d-%02d-%02d %02d:%02d:%02d ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::string line = Narrow(std::wstring(ts) + what) + "\r\n";
    HANDLE f = CreateFileW((DataDir() + L"\\error.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wr;
    WriteFile(f, line.data(), (DWORD)line.size(), &wr, nullptr);
    CloseHandle(f);
}

// A single background thread (COM MTA) that runs queued jobs in order.
class Worker {
public:
    void Start(std::function<void()> init);
    void Post(std::function<void()> job);
    void Stop();
private:
    std::thread t_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> q_;
    bool stop_ = false;
};
