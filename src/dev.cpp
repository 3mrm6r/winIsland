#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include "dev.h"
#include "json.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <shlobj.h>
#include <shellapi.h>
#include <setupapi.h>
#include <initguid.h>
#include <devpkey.h>
#include <tlhelp32.h>
#include <algorithm>
#include <set>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "setupapi.lib")

namespace dev {

// ------------------------------------------------------------------ dev servers
static std::wstring ProcessPath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return {};
    wchar_t buf[MAX_PATH * 2];
    DWORD n = (DWORD)std::size(buf);
    std::wstring p;
    if (QueryFullProcessImageNameW(h, 0, buf, &n)) p.assign(buf, n);
    CloseHandle(h);
    return p;
}

static bool IsDevProcess(const std::wstring& path, std::wstring& name) {
    std::wstring l = ToLower(path);
    auto slash = l.find_last_of(L'\\');
    name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    std::wstring ln = ToLower(name);
    if (ln.size() > 4 && ln.compare(ln.size() - 4, 4, L".exe") == 0) {
        name.resize(name.size() - 4);
        ln.resize(ln.size() - 4);
    }
    static const wchar_t* dev[] = {L"node", L"deno", L"bun", L"python", L"pythonw", L"py", L"dotnet", L"java", L"javaw",
                                   L"ruby", L"php", L"php-cgi", L"go", L"uvicorn", L"gunicorn", L"flask", L"iisexpress",
                                   L"nginx", L"httpd", L"caddy", L"hugo", L"jekyll", L"rails", L"ollama", L"postgres",
                                   L"mysqld", L"redis-server", L"mongod", L"esbuild", L"vite", L"dart",
                                   L"dartaotruntime", L"flutter", L"pnpm", L"yarn", L"npx", L"live-server", L"wrangler"};
    for (auto* d : dev)
        if (ln == d) return true;
    static const wchar_t* skip[] = {L"claude", L"brave", L"chrome", L"msedge", L"firefox", L"spotify", L"steam", L"discord",
                                    L"code", L"devenv", L"winisland", L"teams", L"onedrive", L"nvidia", L"armoury", L"asus"};
    for (auto* s : skip)
        if (ln.find(s) != std::wstring::npos) return false;
    // Your own builds: anything running from a project or bin\Debug|Release folder
    return l.find(L"\\source\\repos\\") != std::wstring::npos || l.find(L"\\bin\\debug\\") != std::wstring::npos ||
           l.find(L"\\bin\\release\\") != std::wstring::npos || l.find(L"\\projects\\") != std::wstring::npos;
}

std::vector<DevServer> ListServers() {
    std::vector<DevServer> out;
    std::set<int> seen;
    auto add = [&](DWORD pid, int port) {
        if (port < 1024 || seen.count(port)) return;
        std::wstring path = ProcessPath(pid), name;
        if (path.empty() || !IsDevProcess(path, name)) return;
        seen.insert(port);
        out.push_back({port, pid, name});
    };
    for (ULONG family : {AF_INET, AF_INET6}) {
        DWORD size = 0;
        GetExtendedTcpTable(nullptr, &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
        std::vector<BYTE> buf(size + 256);
        if (GetExtendedTcpTable(buf.data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR) continue;
        if (family == AF_INET) {
            auto* t = (MIB_TCPTABLE_OWNER_PID*)buf.data();
            for (DWORD i = 0; i < t->dwNumEntries; ++i) add(t->table[i].dwOwningPid, ntohs((u_short)t->table[i].dwLocalPort));
        } else {
            auto* t = (MIB_TCP6TABLE_OWNER_PID*)buf.data();
            for (DWORD i = 0; i < t->dwNumEntries; ++i) add(t->table[i].dwOwningPid, ntohs((u_short)t->table[i].dwLocalPort));
        }
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.port < b.port; });
    return out;
}

// ------------------------------------------------------------------ projects / git
static std::wstring UrlDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            o += s[i];
        }
    }
    return Widen(o);
}

static std::wstring FromFileUri(const std::string& uri) {
    if (uri.rfind("file:///", 0) != 0) return {};
    std::wstring p = UrlDecode(uri.substr(8));
    for (auto& c : p) if (c == L'/') c = L'\\';
    if (p.size() > 1 && p[1] == L':') p[0] = (wchar_t)towupper(p[0]);
    return p;
}

std::vector<std::wstring> RecentFolders() {
    std::vector<std::wstring> out;
    std::string text;
    if (!ReadAllBytes(EnvPath(L"APPDATA") + L"\\Code\\User\\globalStorage\\storage.json", text)) return out;
    json::Value v;
    if (!json::Parse(text, v)) return out;
    auto addUri = [&](const json::Value* w) {
        if (!w) return;
        std::wstring p = FromFileUri(w->GetStr("folder"));
        if (!p.empty() && std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    };
    if (auto* ws = v.Find("windowsState")) {
        addUri(ws->Find("lastActiveWindow"));
        if (auto* open = ws->Find("openedWindows"); open && open->IsArray())
            for (auto& w : open->arr) addUri(&w);
    }
    if (auto* bw = v.Find("backupWorkspaces")) {
        if (auto* f = bw->Find("folders"); f && f->IsArray())
            for (auto& e : f->arr) {
                std::wstring p = FromFileUri(e.GetStr("folderUri"));
                if (!p.empty() && std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
            }
    }
    return out;
}

bool Run(const std::wstring& cmdline, const std::wstring& dir, std::string& out, DWORD timeoutMs);
static bool RunCapture(const std::wstring& cmdline, const std::wstring& dir, std::string& out, DWORD timeoutMs) {
    return Run(cmdline, dir, out, timeoutMs);
}
bool Run(const std::wstring& cmdline, const std::wstring& dir, std::string& out, DWORD timeoutMs) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    std::wstring cl = cmdline;
    BOOL ok = CreateProcessW(nullptr, cl.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return false; }
    char buf[4096];
    DWORD n;
    ULONGLONG end = GetTickCount64() + timeoutMs;
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
            if (!ReadFile(rd, buf, std::min<DWORD>(avail, sizeof(buf)), &n, nullptr) || !n) break;
            out.append(buf, n);
            if (out.size() > (1 << 20)) break;
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) {
            while (ReadFile(rd, buf, sizeof(buf), &n, nullptr) && n) out.append(buf, n);
            break;
        }
        if (GetTickCount64() > end) { TerminateProcess(pi.hProcess, 1); break; }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    return code == 0;
}

std::wstring GitRoot(const std::wstring& dir) {
    std::wstring d = dir;
    for (int i = 0; i < 8 && d.size() > 3; ++i) {
        if (GetFileAttributesW((d + L"\\.git").c_str()) != INVALID_FILE_ATTRIBUTES) return d;
        auto k = d.find_last_of(L'\\');
        if (k == std::wstring::npos || k < 3) break;
        d.resize(k);
    }
    return {};
}

uint64_t LastActivity(const std::wstring& dir) {
    uint64_t best = 0;
    for (const wchar_t* f : {L"\\.git\\index", L"\\.git\\HEAD", L"\\.git\\FETCH_HEAD", L""}) {
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (GetFileAttributesExW((dir + f).c_str(), GetFileExInfoStandard, &fa)) {
            uint64_t t = ((uint64_t)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime;
            best = std::max(best, t);
        }
    }
    return best;
}

std::vector<std::wstring> FindLocalRepos() {
    std::vector<std::wstring> out, bases;
    std::wstring home = EnvPath(L"USERPROFILE");
    PWSTR docs = nullptr, desk = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) { bases.push_back(docs); bases.push_back(std::wstring(docs) + L"\\GitHub"); CoTaskMemFree(docs); }
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desk))) { bases.push_back(desk); CoTaskMemFree(desk); }
    for (const wchar_t* b : {L"\\source\\repos", L"\\Projects", L"\\projects", L"\\dev", L"\\code", L"\\repos", L"\\src", L"\\git", L"\\StudioProjects"})
        bases.push_back(home + b);
    std::set<std::wstring> seen;
    for (auto& base : bases) {
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileExW((base + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchLimitToDirectories, nullptr, 0);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
            std::wstring p = base + L"\\" + fd.cFileName;
            if (GetFileAttributesW((p + L"\\.git").c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            if (seen.insert(ToLower(p)).second) out.push_back(p);
        } while (FindNextFileW(f, &fd) && out.size() < 80);
        FindClose(f);
    }
    return out;
}

void GitStatus(DevProject& p) {
    auto slash = p.path.find_last_of(L'\\');
    p.name = slash == std::wstring::npos ? p.path : p.path.substr(slash + 1);
    // find the repository root (a .git folder or file) from this folder upward
    std::wstring d = p.path;
    bool found = false;
    for (int i = 0; i < 8 && !d.empty(); ++i) {
        if (GetFileAttributesW((d + L"\\.git").c_str()) != INVALID_FILE_ATTRIBUTES) { found = true; break; }
        auto k = d.find_last_of(L'\\');
        if (k == std::wstring::npos || k < 3) break;
        d.resize(k);
    }
    p.git = found;
    if (!found) return;
    p.root = d;
    // GitHub remote (origin) from .git/config
    std::string cfg;
    if (ReadAllBytes(d + L"\\.git\\config", cfg)) {
        size_t o = cfg.find("[remote \"origin\"]");
        size_t u = o == std::string::npos ? std::string::npos : cfg.find("url = ", o);
        if (u != std::string::npos) {
            std::string url = cfg.substr(u + 6, cfg.find('\n', u) - u - 6);
            while (!url.empty() && (url.back() == '\r' || url.back() == ' ')) url.pop_back();
            size_t g = url.find("github.com");
            if (g != std::string::npos) {
                std::string rest = url.substr(g + 11);
                if (rest.size() > 4 && rest.compare(rest.size() - 4, 4, ".git") == 0) rest.resize(rest.size() - 4);
                if (std::count(rest.begin(), rest.end(), '/') == 1) p.github = Widen(rest);
            }
        }
    }
    std::string out;
    if (!RunCapture(L"git --no-optional-locks status --porcelain=v2 --branch", p.path, out, 4000)) return;
    int changed = 0;
    size_t pos = 0;
    while (pos < out.size()) {
        size_t e = out.find('\n', pos);
        std::string line = out.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? out.size() : e + 1;
        if (line.rfind("# branch.head ", 0) == 0) p.branch = Widen(line.substr(14));
        else if (line.rfind("# branch.ab ", 0) == 0) sscanf_s(line.c_str() + 12, "+%d -%d", &p.ahead, &p.behind);
        else if (!line.empty() && line[0] != '#') ++changed;
    }
    if (p.branch == L"(detached)") p.branch = L"detached";
    p.changed = changed;
}

// ------------------------------------------------------------------ power mode (Windows "Power mode" slider)
static const GUID kOverlayEfficiency = {0x961cc777, 0x2547, 0x4f9d, {0x81, 0x74, 0x7d, 0x86, 0x18, 0x1b, 0x8a, 0x7a}};
static const GUID kOverlayBalanced = {0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0}};
static const GUID kOverlayPerformance = {0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}};

int GetPowerMode() {
    HMODULE m = LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto fn = m ? (DWORD(WINAPI*)(GUID*))GetProcAddress(m, "PowerGetEffectiveOverlayScheme") : nullptr;
    GUID g{};
    if (!fn || fn(&g) != 0) return -1;
    if (IsEqualGUID(g, kOverlayEfficiency)) return 0;
    if (IsEqualGUID(g, kOverlayPerformance)) return 2;
    return 1;
}

void SetPowerMode(int mode) {
    HMODULE m = LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto fn = m ? (DWORD(WINAPI*)(GUID))GetProcAddress(m, "PowerSetActiveOverlayScheme") : nullptr;
    if (fn) fn(mode == 0 ? kOverlayEfficiency : mode == 2 ? kOverlayPerformance : kOverlayBalanced);
}

// ------------------------------------------------------------------ dark mode
static const wchar_t kPersonalize[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

bool IsDarkMode() {
    DWORD v = 1, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kPersonalize, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v == 0;
}

void SetDarkMode(bool dark) {
    DWORD v = dark ? 0 : 1;
    RegSetKeyValueW(HKEY_CURRENT_USER, kPersonalize, L"AppsUseLightTheme", REG_DWORD, &v, sizeof(v));
    RegSetKeyValueW(HKEY_CURRENT_USER, kPersonalize, L"SystemUsesLightTheme", REG_DWORD, &v, sizeof(v));
    DWORD_PTR r;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 200, &r);
}

// ------------------------------------------------------------------ launching
void OpenUrl(const std::wstring& url) {
    AllowSetForegroundWindow(ASFW_ANY);
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void OpenInEditor(const std::wstring& dir) {
    AllowSetForegroundWindow(ASFW_ANY);
    std::wstring code = EnvPath(L"LOCALAPPDATA") + L"\\Programs\\Microsoft VS Code\\Code.exe";
    if (GetFileAttributesW(code.c_str()) == INVALID_FILE_ATTRIBUTES) code = EnvPath(L"ProgramFiles") + L"\\Microsoft VS Code\\Code.exe";
    if (GetFileAttributesW(code.c_str()) != INVALID_FILE_ATTRIBUTES)
        ShellExecuteW(nullptr, L"open", code.c_str(), (L"\"" + dir + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    else
        ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void OpenTerminal(const std::wstring& dir) {
    AllowSetForegroundWindow(ASFW_ANY);
    if ((INT_PTR)ShellExecuteW(nullptr, L"open", L"wt.exe", (L"-d \"" + dir + L"\"").c_str(), nullptr, SW_SHOWNORMAL) <= 32)
        ShellExecuteW(nullptr, L"open", L"powershell.exe", L"-NoExit", dir.c_str(), SW_SHOWNORMAL);
}

bool StopProcess(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!h) return false;
    bool ok = TerminateProcess(h, 1) != FALSE;
    CloseHandle(h);
    return ok;
}

static DWORD ParentOf(DWORD pid, std::wstring& parentName) {
    DWORD ppid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (pe.th32ProcessID == pid) { ppid = pe.th32ParentProcessID; break; }
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok && ppid; ok = Process32NextW(snap, &pe))
        if (pe.th32ProcessID == ppid) { parentName = pe.szExeFile; break; }
    CloseHandle(snap);
    return parentName.empty() ? 0 : ppid;
}

static DWORD ListenerOn(int port) {
    for (ULONG family : {AF_INET, AF_INET6}) {
        DWORD size = 0;
        GetExtendedTcpTable(nullptr, &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
        std::vector<BYTE> buf(size + 256);
        if (GetExtendedTcpTable(buf.data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR) continue;
        if (family == AF_INET) {
            auto* t = (MIB_TCPTABLE_OWNER_PID*)buf.data();
            for (DWORD i = 0; i < t->dwNumEntries; ++i) if (ntohs((u_short)t->table[i].dwLocalPort) == port) return t->table[i].dwOwningPid;
        } else {
            auto* t = (MIB_TCP6TABLE_OWNER_PID*)buf.data();
            for (DWORD i = 0; i < t->dwNumEntries; ++i) if (ntohs((u_short)t->table[i].dwLocalPort) == port) return t->table[i].dwOwningPid;
        }
    }
    return 0;
}

static bool Kill(DWORD pid, DWORD* err = nullptr) {
    HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!h) { if (err) *err = GetLastError(); return false; }
    bool ok = TerminateProcess(h, 1) != FALSE;
    WaitForSingleObject(h, 3000);
    CloseHandle(h);
    return ok;
}

std::wstring StopServer(const DevServer& s) {
    std::wstring parent;
    DWORD ppid = ParentOf(s.pid, parent);
    DWORD err = 0;
    if (!Kill(s.pid, &err))
        return err == ERROR_ACCESS_DENIED ? L"Can't stop " + s.proc + L": it runs as administrator" : L"Couldn't stop " + s.proc;
    std::wstring lp = ToLower(parent);
    bool shellParent = lp.empty();
    for (const wchar_t* sh : {L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"bash.exe", L"wsl.exe", L"windowsterminal.exe", L"openconsole.exe",
                              L"conhost.exe", L"code.exe", L"devenv.exe", L"explorer.exe", L"services.exe", L"svchost.exe", L"claude.exe",
                              L"winisland.exe", L"winisland-dev.exe", L"rider64.exe", L"idea64.exe", L"studio64.exe"})
        if (lp == sh) shellParent = true;
    for (int i = 0; i < 12; ++i) {  // did something start it again?
        Sleep(250);
        DWORD again = ListenerOn(s.port);
        if (!again) continue;
        std::wstring p2;
        DWORD pp2 = ParentOf(again, p2);
        if (!shellParent && ppid && pp2 == ppid) {  // its launcher restarted it: stop both
            Kill(again);
            Kill(ppid);
            Sleep(400);
            if (DWORD third = ListenerOn(s.port)) Kill(third);
            std::wstring launcher = parent.size() > 4 ? parent.substr(0, parent.size() - 4) : parent;
            return L"Stopped " + s.proc + L" and its launcher " + launcher;
        }
        return L":" + std::to_wstring(s.port) + L" started again by itself";
    }
    return L"Stopped " + s.proc + L" on :" + std::to_wstring(s.port);
}

void CopyText(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (g) {
        memcpy(GlobalLock(g), text.c_str(), bytes);
        GlobalUnlock(g);
        SetClipboardData(CF_UNICODETEXT, g);
    }
    CloseClipboard();
}

// ------------------------------------------------------------------ Bluetooth battery
static const DEVPROPKEY kBtBattery = {{0x104EA319, 0x6EE2, 0x4701, {0xBD, 0x47, 0x8D, 0xDB, 0xF4, 0x25, 0xBB, 0xE5}}, 2};

static uint64_t ParseAddress(const std::wstring& id) {
    // BTHLE\DEV_FDC6C3EC4A33\...   or   BTHENUM\{...}_...\8&...&0&A1B2C3D4E5F6_C00000000
    auto hex12 = [](const std::wstring& s, size_t at, uint64_t& v) {
        if (at + 12 > s.size()) return false;
        v = 0;
        for (size_t i = at; i < at + 12; ++i) {
            wchar_t c = s[i];
            int d = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'A' && c <= L'F' ? c - L'A' + 10 : c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1;
            if (d < 0) return false;
            v = v << 4 | (uint64_t)d;
        }
        return true;
    };
    uint64_t v = 0;
    size_t p = id.find(L"DEV_");
    if (p != std::wstring::npos && hex12(id, p + 4, v)) return v;
    p = id.rfind(L"_C0");
    if (p != std::wstring::npos && p >= 12 && hex12(id, p - 12, v)) return v;
    return 0;
}

std::vector<BtBattery> BluetoothBatteries() {
    std::vector<BtBattery> out;
    for (const wchar_t* en : {L"BTHENUM", L"BTHLE"}) {
        HDEVINFO set = SetupDiGetClassDevsW(nullptr, en, nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
        if (set == INVALID_HANDLE_VALUE) continue;
        SP_DEVINFO_DATA d{sizeof(d)};
        for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &d); ++i) {
            DEVPROPTYPE type;
            BYTE pct = 0;
            if (!SetupDiGetDevicePropertyW(set, &d, &kBtBattery, &type, &pct, sizeof(pct), nullptr, 0)) continue;
            wchar_t id[512], name[256] = {};
            if (!SetupDiGetDeviceInstanceIdW(set, &d, id, 512, nullptr)) continue;
            SetupDiGetDevicePropertyW(set, &d, &DEVPKEY_Device_FriendlyName, &type, (BYTE*)name, sizeof(name), nullptr, 0);
            uint64_t addr = ParseAddress(id);
            bool connected = false;
            try {
                using namespace winrt::Windows::Devices::Bluetooth;
                if (wcsncmp(id, L"BTHLE", 5) == 0) {
                    auto dev = BluetoothLEDevice::FromBluetoothAddressAsync(addr).get();
                    connected = dev && dev.ConnectionStatus() == BluetoothConnectionStatus::Connected;
                } else {
                    auto dev = BluetoothDevice::FromBluetoothAddressAsync(addr).get();
                    connected = dev && dev.ConnectionStatus() == BluetoothConnectionStatus::Connected;
                }
            } catch (...) {}
            if (!connected) continue;
            std::wstring n = name;
            for (const wchar_t* suf : {L" Hands-Free AG", L" Hands-Free", L" Avrcp Transport", L" Stereo"}) {
                size_t k = n.find(suf);
                if (k != std::wstring::npos) n.resize(k);
            }
            if (std::none_of(out.begin(), out.end(), [&](auto& b) { return b.name == n; })) out.push_back({n, (int)pct});
        }
        SetupDiDestroyDeviceInfoList(set);
    }
    return out;
}

}  // namespace dev

// ------------------------------------------------------------------ downloads watcher
void DownloadWatcher::Start(HWND notify) {
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &p))) return;
    std::wstring folder = p;
    CoTaskMemFree(p);
    dir_ = CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (dir_ == INVALID_HANDLE_VALUE) return;
    t_ = std::thread([this, folder, notify] {
        std::vector<BYTE> buf(32 * 1024);
        while (!stop_) {
            DWORD got = 0;
            if (!ReadDirectoryChangesW(dir_, buf.data(), (DWORD)buf.size(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &got, nullptr, nullptr))
                break;
            if (stop_) break;
            if (!got) continue;
            auto isPartial = [](const std::wstring& name) {
                std::wstring l = ToLower(name);
                for (const wchar_t* ext : {L".crdownload", L".part", L".partial", L".tmp", L".download", L".opdownload"})
                    if (l.size() >= wcslen(ext) && l.compare(l.size() - wcslen(ext), wcslen(ext), ext) == 0) return true;
                return StartsWithI(name, L"Unconfirmed ");
            };
            bool oldWasPartial = false;
            for (auto* fni = (FILE_NOTIFY_INFORMATION*)buf.data();;) {
                std::wstring name(fni->FileName, fni->FileNameLength / sizeof(wchar_t));
                if (fni->Action == FILE_ACTION_RENAMED_OLD_NAME) oldWasPartial = isPartial(name);
                // A browser finishes a download by renaming "file.crdownload" / "file.part" to "file"
                if (fni->Action == FILE_ACTION_RENAMED_NEW_NAME && oldWasPartial) {
                    oldWasPartial = false;
                    if (!isPartial(name) && name[0] != L'.' && name[0] != L'~') {
                        std::wstring full = folder + L"\\" + name;
                        Sleep(400);  // let the browser finish the rename
                        WIN32_FILE_ATTRIBUTE_DATA fa{};
                        if (GetFileAttributesExW(full.c_str(), GetFileExInfoStandard, &fa) &&
                            !(fa.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN)) &&
                            (fa.nFileSizeLow || fa.nFileSizeHigh))
                            PostMessageW(notify, WM_APP_DOWNLOAD, 0, (LPARAM)new std::wstring(full));
                    }
                }
                if (!fni->NextEntryOffset) break;
                fni = (FILE_NOTIFY_INFORMATION*)((BYTE*)fni + fni->NextEntryOffset);
            }
        }
    });
}

void DownloadWatcher::Stop() {
    stop_ = true;
    if (dir_ != INVALID_HANDLE_VALUE) {
        CancelIoEx(dir_, nullptr);
        if (t_.joinable()) t_.detach();
    }
}
