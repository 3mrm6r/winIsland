// Developer & laptop tools: clipboard converters, Flutter/Android devices, GitHub CI, battery health,
// responsive preview, terminal command alerts.
#pragma once
#include "common.h"

namespace tools {

// ---- clipboard converters
enum ClipKind { CK_None, CK_Json, CK_Jwt, CK_Base64, CK_Color, CK_Text };
struct ClipInfo {
    ClipKind kind = CK_None;
    std::wstring text;     // clipboard text
    std::wstring preview;  // one-line description
    uint32_t color = 0;    // for CK_Color (0xRRGGBB)
    std::wstring hex, rgb, hsl;
};
ClipInfo AnalyzeClipboard();
bool JsonFormat(const std::wstring& in, bool pretty, std::wstring& out);
bool JwtDecode(const std::wstring& in, std::wstring& out, std::wstring& summary);
bool Base64Decode(const std::wstring& in, std::wstring& out);
std::wstring Base64Encode(const std::wstring& in);
std::wstring UrlEncode(const std::wstring& in);

// ---- Flutter / Android
struct AndroidDevice {
    std::wstring id, name, state;  // state: device, offline, unauthorized
    bool emulator = false;
};
std::wstring AndroidSdk();
std::vector<AndroidDevice> AdbDevices();
std::vector<std::wstring> Avds();
void StartEmulator(const std::wstring& avd);
bool IsFlutterProject(const std::wstring& dir);
bool IsFlutterSdk(const std::wstring& dir);  // the Flutter SDK itself is not one of your projects
void FlutterRun(const std::wstring& dir);

// ---- battery health (design vs full-charge capacity)
struct BatteryHealth {
    bool ok = false;
    int healthPct = 0;
    unsigned designMWh = 0, fullMWh = 0, cycles = 0;
};
BatteryHealth ReadBatteryHealth();
void OpenChargeLimitSettings();  // MyASUS on ASUS laptops, else Windows battery settings

// ---- GitHub Actions / notifications
struct CiRun {
    bool ok = false;           // request worked
    bool running = false;
    std::wstring conclusion;   // success, failure, cancelled...
    std::wstring name, url, branch;
    int64_t id = 0;
    std::wstring error;        // e.g. "private repo: install GitHub CLI"
};
bool HasGh();
CiRun LatestRun(const std::wstring& ownerRepo, const std::wstring& branch);
struct GhNote { std::wstring id, title, repo, reason, url; };
std::vector<GhNote> GitHubNotifications();  // needs gh (signed in)

// ---- web
void ResponsivePreview(const std::wstring& url);

// ---- terminal alerts (PowerShell profile hook)
bool TerminalAlertsInstalled();
bool SetTerminalAlerts(bool on, std::wstring& err);

// ---- ASUS laptops (same ACPI interface Armoury Crate / G-Helper use; no admin needed)
bool AsusAvailable();
void AsusPerfMode(int mode);      // 0 balanced/performance, 1 turbo, 2 silent
void AsusChargeLimit(int pct);   // 20..100

// ---- your GitHub repositories (needs gh signed in)
struct RemoteRepo { std::wstring nameWithOwner, url; bool isPrivate = false; uint64_t pushed = 0; };
std::vector<RemoteRepo> MyGitHubRepos(int limit);

// ---- screen recording (Snipping Tool)
void StartScreenRecording();

}  // namespace tools
