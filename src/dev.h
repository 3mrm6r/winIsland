// Developer helpers: running dev servers, git status of projects, power mode, dark mode,
// download watcher and Bluetooth headset battery.
#pragma once
#include "common.h"

struct DevServer {
    int port = 0;
    DWORD pid = 0;
    std::wstring proc;  // process name without .exe
};

struct DevProject {
    std::wstring path, name, branch, root, github;  // github = "owner/repo" when origin is on GitHub
    int changed = -1;  // files changed (incl. untracked), -1 unknown / not a repo
    int ahead = 0, behind = 0;
    bool git = false;
    bool remoteOnly = false;  // on GitHub, not cloned on this PC
    bool isPrivate = false;
    std::wstring url;
    uint64_t active = 0;      // last activity (FILETIME ticks)
};

struct BtBattery {
    std::wstring name;
    int percent = -1;
};

namespace dev {
std::vector<DevServer> ListServers();                              // fast; any thread
std::vector<std::wstring> RecentFolders();                           // open VS Code folders
std::vector<std::wstring> FindLocalRepos();                          // git repos in source\repos, Documents, Desktop, Projects...
std::wstring GitRoot(const std::wstring& dir);                       // repo root containing dir, or empty
uint64_t LastActivity(const std::wstring& dir);
void GitStatus(DevProject& p);                                     // runs git; call on a worker thread
bool Run(const std::wstring& cmdline, const std::wstring& dir, std::string& out, DWORD timeoutMs);  // hidden process, captures output
int GetPowerMode();                                                // 0 efficiency, 1 balanced, 2 performance, -1 unknown
void SetPowerMode(int mode);
bool IsDarkMode();
void SetDarkMode(bool dark);
void OpenInEditor(const std::wstring& dir);
void OpenTerminal(const std::wstring& dir);
void OpenUrl(const std::wstring& url);
bool StopProcess(DWORD pid);
// Stops a dev server; if its launcher restarts it (e.g. "ollama app"), stops the launcher too. Blocking (~3 s).
std::wstring StopServer(const DevServer& s);
void CopyText(HWND owner, const std::wstring& text);
std::vector<BtBattery> BluetoothBatteries();                         // connected devices that report a battery level
}  // namespace dev

// Watches the Downloads folder and posts WM_APP_DOWNLOAD (lParam = new std::wstring*) for finished files.
class DownloadWatcher {
public:
    void Start(HWND notify);
    void Stop();

private:
    std::thread t_;
    HANDLE dir_ = INVALID_HANDLE_VALUE;
    std::atomic<bool> stop_{false};
};
