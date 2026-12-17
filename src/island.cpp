#include "island.h"
#include "json.h"
#include <shellapi.h>
#include <shellscalingapi.h>
#include <psapi.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <winrt/base.h>
#include <algorithm>
#include <cmath>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "dwmapi.lib")

// ------------------------------------------------------------------ constants
namespace col {
constexpr D2D1_COLOR_F Bg = Rgb(0x000000), Text = Rgb(0xf5f5f7), White = Rgb(0xffffff);
constexpr D2D1_COLOR_F Blue = Rgb(0x0a84ff), Green = Rgb(0x30d158), Orange = Rgb(0xff9f0a), Red = Rgb(0xff453a);
constexpr D2D1_COLOR_F Purple = Rgb(0xbf5af2), Teal = Rgb(0x64d2ff), Coral = Rgb(0xd97757), Yellow = Rgb(0xffd60a);
}  // namespace col

namespace glyph {
constexpr wchar_t Play = 0xE768, Pause = 0xE769, Prev = 0xE892, Next = 0xE893, Volume = 0xE767, Mute = 0xE74F;
constexpr wchar_t Bright = 0xE706, Wifi = 0xE701, Bt = 0xE702, Mic = 0xE720, Camera = 0xE722, Settings = 0xE713;
constexpr wchar_t Add = 0xE710, Minus = 0xE738, Home = 0xE80F, Apps = 0xE71D, Timer = 0xE916, Folder = 0xE8B7;
constexpr wchar_t Bolt = 0xE945, Music = 0xE8D6, Battery = 0xE83F, Code = 0xE943, Open = 0xE8A7, Download = 0xE896;
constexpr wchar_t Terminal = 0xE756, Moon = 0xE708, Tools = 0xE90F, Stop = 0xE71A, Phone = 0xE8EA, Record = 0xE7C8;
}  // namespace glyph

constexpr float kTop = 0.f;      // the island is attached to the screen edge
constexpr float kMargin = 14.f;  // shadow room
constexpr float kDotPad = 12.f;  // room for privacy dots
constexpr float kExpW = 480.f;
constexpr float kMaxH = 470.f;   // tallest page; the window is sized for it once

enum TimerIds : UINT {
    TM_ANIM = 1, TM_TICK, TM_STATS, TM_PEEK, TM_LEAVE, TM_NOTIFY, TM_OSD, TM_TRIM, TM_BLINK, TM_SNIP, TM_DONE, TM_CLAUDE, TM_BACKDROP,
    TM_DEV, TM_REFOCUS, TM_SERVERS, TM_TOOLS, TM_GITHUB, TM_RMENU
};

struct GhResult {
    std::vector<std::pair<std::wstring, tools::CiRun>> runs;
    std::vector<tools::GhNote> notes;
};

static std::wstring ShortPath(const std::wstring& p) {
    std::wstring home = EnvPath(L"USERPROFILE");
    if (!home.empty() && StartsWithI(p, home)) return L"~" + p.substr(home.size());
    return p;
}

static Island* g_self = nullptr;
static const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const GUID kGuidAcDc = {0x5D3E9A59, 0xE9D5, 0x4B00, {0xA6, 0xBD, 0xFF, 0x34, 0xFF, 0x51, 0x65, 0x48}};
static const GUID kGuidBattery = {0xA7AD8041, 0xB45A, 0x4CAE, {0x87, 0xA3, 0xEE, 0xCB, 0xB4, 0x68, 0xA9, 0xE1}};
static const GUID kGuidBrightness = {0x8ffee2c6, 0x2d01, 0x46be, {0xad, 0xb9, 0x39, 0x8a, 0xdd, 0xc5, 0xb4, 0xff}};

static std::wstring Mmss(int sec) {
    wchar_t b[32];
    if (sec >= 3600) swprintf_s(b, L"%d:%02d:%02d", sec / 3600, (sec / 60) % 60, sec % 60);
    else swprintf_s(b, L"%d:%02d", sec / 60, sec % 60);
    return b;
}

static std::wstring Pct(float f) {
    wchar_t b[16];
    swprintf_s(b, L"%.0f%%", std::clamp(f, 0.f, 1.f) * 100);
    return b;
}

static std::wstring Bytes(double v) {
    wchar_t b[32];
    if (v >= 1e9) swprintf_s(b, L"%.1f GB", v / 1e9);
    else if (v >= 1e6) swprintf_s(b, L"%.1f MB", v / 1e6);
    else if (v >= 1e3) swprintf_s(b, L"%.0f KB", v / 1e3);
    else swprintf_s(b, L"%.0f B", v);
    return b;
}

static std::wstring NowTime() {
    wchar_t b[64] = {};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, b, 64);
    return b;
}

static std::wstring NowDate() {
    wchar_t b[64] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, L"ddd, MMM d", b, 64, nullptr);
    return b;
}

static D2D1_COLOR_F UsageColor(double pct) {
    return pct >= 85 ? col::Red : pct >= 60 ? col::Orange : col::Green;
}

// On only if the entry starts this edition (turning it on replaces the other edition's entry)
static bool StartupEnabled() {
    wchar_t v[1024] = {};
    DWORD cb = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"WinIsland", RRF_RT_REG_SZ, nullptr, v, &cb) != ERROR_SUCCESS) return false;
    return _wcsicmp(v, (L"\"" + ExePath() + L"\"").c_str()) == 0;
}

static void SetStartup(bool on) {
    if (on) {
        std::wstring v = L"\"" + ExePath() + L"\"";
        RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, L"WinIsland", REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"WinIsland");
    }
}

// Developer settings only exist in the dev edition
static bool ToggleShown(int t, std::initializer_list<int> devOnly) {
    return kDev || std::find(devOnly.begin(), devOnly.end(), t) == devOnly.end();
}

static size_t SelfMemoryBytes() {
    PROCESS_MEMORY_COUNTERS_EX2 pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc))) return pmc.PrivateWorkingSetSize;
    PROCESS_MEMORY_COUNTERS_EX p1{};
    p1.cb = sizeof(p1);
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&p1, sizeof(p1));
    return p1.PrivateUsage;
}

// ================================================================== setup
double Island::Now() const {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)qpcFreq_.QuadPart;
}

bool Island::Create(HINSTANCE hi) {
    g_self = this;
    startTick_ = GetTickCount64();
    QueryPerformanceFrequency(&qpcFreq_);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.lpszClassName = kWindowClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kWindowClass, L"WinIsland",
                            WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, hi, this);
    if (!hwnd_) return false;

    cfg_.Load();
    if (!cfg_.seeded) {
        for (auto& [n, t] : apps::InitialApps(6)) cfg_.apps.push_back({n, t});
        cfg_.seeded = true;
        cfg_.Save();
    }
    LoadItems();
    tTotal_ = tRemain_ = cfg_.s.timerMinutes * 60;

    Place();
    if (!g_.Init(mon_)) return false;
    g_.Attach(hwnd_, winW_, winH_);
    bmpGen_ = g_.Generation();
    Shape s = TargetShape();
    w_.Snap(s.w);
    h_.Snap(s.h);
    r_.Snap(s.r);
    kind_ = s.kind;

    worker_.Start(nullptr);
    media_.Start(hwnd_, &worker_);
    audio_.Init(hwnd_);
    radios_.Start(hwnd_, &worker_);
    privacy_.Init();
    if constexpr (kDev) {
        claude_.Init(hwnd_);
        claude_.ScanAsync();
        hooks_ = Claude::HooksInstalled();
        statusLine_ = Claude::StatusLineState();
        if (hooks_ && statusLine_ == 0) {  // connected before plan limits existed: add the status line too
            std::wstring err;
            if (Claude::SetHooks(true, err)) statusLine_ = Claude::StatusLineState();
        }
    }
    brightness_ = Brightness::Get();
    Battery b = Battery::Read();
    lastAc_ = b.charging ? 1 : 0;
    lastBattery_ = b.percent;

    RegisterPowerSettingNotification(hwnd_, &kGuidAcDc, DEVICE_NOTIFY_WINDOW_HANDLE);
    RegisterPowerSettingNotification(hwnd_, &kGuidBattery, DEVICE_NOTIFY_WINDOW_HANDLE);
    RegisterPowerSettingNotification(hwnd_, &kGuidBrightness, DEVICE_NOTIFY_WINDOW_HANDLE);

    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = hwnd_;
    abd.uCallbackMessage = WM_APP_APPBAR;
    SHAppBarMessage(ABM_NEW, &abd);
    taskbarMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(hwnd_, WM_COPYDATA, MSGFLT_ALLOW, nullptr);

    if (RegisterHotKey(hwnd_, 1, MOD_WIN | MOD_ALT | MOD_NOREPEAT, 'I')) hotkeyText_ = L"Win+Alt+I";
    else if (RegisterHotKey(hwnd_, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'I')) hotkeyText_ = L"Ctrl+Alt+I";
    UpdateKeyHook();
    fgHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, WinEvent, 0, 0,
                              WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    RegisterDragDrop(hwnd_, new DropTarget(hwnd_, this));

    backdrop_.Start(&g_, hwnd_);
    downloads_.Start(hwnd_);
    notices_.Start(hwnd_, &worker_);
    AddClipboardFormatListener(hwnd_);
    if (RegisterHotKey(hwnd_, 2, MOD_WIN | MOD_SHIFT | MOD_NOREPEAT, 'T')) ocrHotkey_ = L"Win+Shift+T";
    else if (RegisterHotKey(hwnd_, 2, MOD_WIN | MOD_ALT | MOD_NOREPEAT, 'T')) ocrHotkey_ = L"Win+Alt+T";
    if constexpr (kDev) {
        SetTimer(hwnd_, TM_SERVERS, 8000, nullptr);
        ScanServers();
        DevRefresh(true);  // learn your projects (for GitHub CI) in the background
        terminalAlerts_ = tools::TerminalAlertsInstalled();
        SetTimer(hwnd_, TM_GITHUB, 20000, nullptr);
    }
    powerMode_ = dev::GetPowerMode();
    darkMode_ = dev::IsDarkMode();
    asus_ = tools::AsusAvailable();
    perfMode_ = cfg_.s.perfMode >= 0 ? cfg_.s.perfMode : powerMode_;
    if (asus_ && cfg_.s.chargeLimit > 0) tools::AsusChargeLimit(cfg_.s.chargeLimit);  // the limit resets after a restart
    Place();
    ApplyGlass();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    Render();
    SetTimer(hwnd_, TM_BLINK, 4000, nullptr);
    SetTimer(hwnd_, TM_TRIM, 8000, nullptr);
    return true;
}

int Island::Run() {
    MSG msg;
    for (;;) {
        HANDLE hs[2];
        int map[2], n = 0;
        for (int i = 0; i < 2; ++i)
            if (privacy_.Event(i)) { hs[n] = privacy_.Event(i); map[n++] = i; }
        bool vsync = animMode_ == 1 && visible_;
        DWORD r = vsync ? (n ? WaitForMultipleObjects(n, hs, FALSE, 0) : WAIT_TIMEOUT)
                        : MsgWaitForMultipleObjectsEx(n, hs, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (r < WAIT_OBJECT_0 + (DWORD)n) {
            bool m0 = privacy_.mic, c0 = privacy_.cam;
            privacy_.OnSignaled(map[r - WAIT_OBJECT_0]);
            if (m0 != privacy_.mic || c0 != privacy_.cam) Invalidate();
        }
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return (int)msg.wParam;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (animMode_ == 1 && visible_) {
            // One frame per display refresh: render, then wait for the compositor (vsync)
            double t0 = Now();
            g_.WaitFrame();  // one frame per display refresh
            OnAnim();
            if (!perfPath_.empty()) {
                double t1 = Now();
                perf_.frames++;
                perf_.waitSum += t1 - t0;
                perf_.waitMax = std::max(perf_.waitMax, t1 - t0);
                if (lastFrameEnd_ > 0) perf_.gapMax = std::max(perf_.gapMax, t1 - lastFrameEnd_);
                lastFrameEnd_ = t1;
            }
        }
    }
}

static HMONITOR MonitorByName(const std::wstring& name) {
    struct Ctx { const std::wstring* name; HMONITOR found; } c{&name, nullptr};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* c = (Ctx*)lp;
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(m, &mi) && *c->name == mi.szDevice) { c->found = m; return FALSE; }
        return TRUE;
    }, (LPARAM)&c);
    return c.found;
}

// Window placement. The window has one fixed size per orientation and hugs the chosen edge;
// the island sits inside it at the anchor (its position along the edge).
void Island::Place() {
    HMONITOR m = nullptr;
    if (cfg_.s.followActive) {
        HWND fg = GetForegroundWindow();
        if (fg) m = MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY);
    }
    if (!m && !cfg_.s.dockMonitor.empty()) m = MonitorByName(cfg_.s.dockMonitor);
    if (!m) m = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    mon_ = m;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(m, &mi);
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy);
    dpi_ = (float)dx;
    scale_ = dpi_ / 96.f;
    const RECT wk = mi.rcWork;
    const int edge = cfg_.s.dockEdge;
    const bool horiz = edge <= 1;
    const float pad = kMargin + kDotPad;
    if (horiz) {
        winW_ = (int)ceilf((kExpW + 2 * pad) * scale_);
        winH_ = (int)ceilf((kTop + kMaxH + kMargin) * scale_);
    } else {
        winW_ = (int)ceilf((kTop + kExpW + pad) * scale_);
        winH_ = (int)ceilf((kMaxH + 2 * pad) * scale_);
    }
    winW_ += winW_ & 1;
    auto clampi = [](int v, int lo, int hi) { return std::max(lo, std::min(v, hi)); };
    if (horiz) {
        int ax = wk.left + (int)(cfg_.s.dockPos * (wk.right - wk.left));
        winX_ = clampi(ax - winW_ / 2, wk.left, wk.right - winW_);
        winY_ = edge == 0 ? wk.top : wk.bottom - winH_;
        anchorX_ = (ax - winX_) / scale_;
        anchorY_ = 0;
    } else {
        int ay = wk.top + (int)(cfg_.s.dockPos * (wk.bottom - wk.top));
        winY_ = clampi(ay - winH_ / 2, wk.top, wk.bottom - winH_);
        winX_ = edge == 2 ? wk.left : wk.right - winW_;
        anchorX_ = 0;
        anchorY_ = (ay - winY_) / scale_;
    }
    centerX_ = winX_ + winW_ / 2;
    topY_ = winY_;
    if (hwnd_) {
        SetWindowPos(hwnd_, HWND_TOPMOST, winX_, winY_, winW_, winH_, SWP_NOACTIVATE);
        lastRgnR_ = -1;
        if (g_.Device()) g_.Attach(hwnd_, winW_, winH_);
    }
    // Capture area for the glass: the window plus blur room
    int extra = (int)(60 * scale_);
    RECT reg{winX_ - extra, winY_ - extra, winX_ + winW_ + extra, winY_ + winH_ + extra};
    IntersectRect(&reg, &reg, &mi.rcMonitor);
    backdrop_.Configure(m, reg);
    if (iconPx_ && iconPx_ != (int)lroundf(40 * scale_)) {
        std::lock_guard lk(iconMx_);
        iconCache_.clear();
        for (auto& it : apps_) it.bmp.Reset();
        for (auto& it : shelf_) it.bmp.Reset();
    }
}

// Where an island of W x H DIPs sits inside the window: against the docked edge, centred on the anchor
// but kept fully inside (so the full panel slides inward near corners).
D2D1_RECT_F Island::BoxFor(float W, float H) const {
    const float ww = winW_ / scale_, wh = winH_ / scale_, pad = kMargin + kDotPad;
    auto clampf = [](float v, float lo, float hi) { return std::max(lo, std::min(v, hi)); };
    switch (cfg_.s.dockEdge) {
        case 0: { float x = clampf(anchorX_ - W / 2, pad, ww - pad - W); return R(x, kTop, x + W, kTop + H); }
        case 1: { float x = clampf(anchorX_ - W / 2, pad, ww - pad - W); return R(x, wh - kTop - H, x + W, wh - kTop); }
        case 2: { float y = clampf(anchorY_ - H / 2, pad, wh - pad - H); return R(kTop, y, kTop + W, y + H); }
        default: { float y = clampf(anchorY_ - H / 2, pad, wh - pad - H); return R(ww - kTop - W, y, ww - kTop, y + H); }
    }
}

// Right-drag: stick to whichever edge of the monitor under the cursor is closest
void Island::DockAt(POINT p) {
    HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(m, &mi)) return;
    const RECT wk = mi.rcWork;
    long d[4] = {p.y - wk.top, wk.bottom - p.y, p.x - wk.left, wk.right - p.x};
    int edge = 0;
    for (int i = 1; i < 4; ++i)
        if (d[i] < d[edge]) edge = i;
    double pos = edge <= 1 ? (double)(p.x - wk.left) / std::max(1L, wk.right - wk.left)
                           : (double)(p.y - wk.top) / std::max(1L, wk.bottom - wk.top);
    pos = std::clamp(pos, 0.0, 1.0);
    bool primary = m == MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    std::wstring monName = primary ? L"" : mi.szDevice;
    if (edge == cfg_.s.dockEdge && fabs(pos - cfg_.s.dockPos) < 0.0005 && monName == cfg_.s.dockMonitor) return;
    cfg_.s.dockEdge = edge;
    cfg_.s.dockPos = pos;
    cfg_.s.dockMonitor = monName;
    Place();
    Retarget();
    if (animMode_ != 1) Render();
}

void Island::ResetPosition() {
    cfg_.s.dockEdge = 0;
    cfg_.s.dockPos = 0.5;
    cfg_.s.dockMonitor.clear();
    cfg_.Save();
    Place();
    Retarget();
    Status(L"Island moved back to the top centre");
}

void Island::ToggleMini() {
    cfg_.s.mini = !cfg_.s.mini;
    cfg_.Save();
    if (st_ != St::Collapsed) SetState(St::Collapsed);
    else Retarget();
}

void Island::ApplyGlass() {
    static const Palette black{Rgb(0x1c1c1e), Rgb(0x2c2c2e), Rgb(0x3a3a3c), Rgb(0x98989f), Rgb(0x636366)};
    static const Palette glass{Rgb(0xffffff, 0.08f), Rgb(0xffffff, 0.15f), Rgb(0xffffff, 0.24f), Rgb(0xc4c4ca), Rgb(0x92929a)};
    pal_ = cfg_.s.glass ? glass : black;
    // Keep the island out of screen captures so the glass never blurs its own pixels
    SetWindowDisplayAffinity(hwnd_, cfg_.s.glass ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
    backdrop_.Pause(!(cfg_.s.glass && visible_));
    if (!cfg_.s.glass) { backBmp_.Reset(); backTex_ = nullptr; }
    Invalidate();
}

void Island::ApplyVisibility() {
    bool v = !(fullscreen_ && cfg_.s.hideFullscreen);
    if (v == visible_) return;
    visible_ = v;
    interceptVol_ = cfg_.s.replaceVolumeOsd && cfg_.s.showOsd && visible_;
    backdrop_.Pause(!(cfg_.s.glass && visible_));
    if (v) {
        Place();
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        Render();
    } else {
        if (st_ != St::Collapsed) SetState(St::Collapsed);
        ShowWindow(hwnd_, SW_HIDE);
    }
    UpdateTimers();
}

// ================================================================== state & animation
Island::Shape Island::TargetShape() {
    switch (st_) {
        case St::Expanded: return {kExpW, PageHeight(page_), 36, K_Exp + page_};
        case St::Peek: return {370, 64, 32, K_Peek};
        case St::Osd: return {290, 42, 21, K_Osd};
        case St::Notify: return {380, 68, 34, K_Notify};
        case St::Drop: return {420, 116, 38, K_Drop};
        default: break;
    }
    if (cfg_.s.mini) return cfg_.s.dockEdge <= 1 ? Shape{40, 36, 20, K_Tear} : Shape{36, 40, 20, K_Tear};
    if (claude_.Attention()) return {230, 34, 17, K_Attention};
    bool media = cfg_.s.mediaCollapsed && mi_.has && mi_.playing;
    if (media) return tRunning_ ? Shape{256, 34, 17, K_MediaTimer} : Shape{220, 34, 17, K_Media};
    if (tRunning_) return {140, 34, 17, K_Timer};
    return {34, 34, 17, K_Robot};
}

float Island::KindWidth(int kind) const {
    switch (kind) {
        case K_Robot: return 34;
        case K_Tear: return cfg_.s.dockEdge <= 1 ? 40.f : 36.f;
        case K_Media: return 220;
        case K_MediaTimer: return 256;
        case K_Timer: return 140;
        case K_Attention: return 230;
        case K_Peek: return 370;
        case K_Osd: return 290;
        case K_Notify: return 380;
        case K_Drop: return 420;
        default: return kExpW;
    }
}

float Island::PageHeight(int page) {
    switch (page) {
        case PHome: return 398;
        case PApps: {
            int rows = std::clamp(((int)std::min<size_t>(apps_.size(), 17) + 1 + 5) / 6, 1, 3);
            return 184.f + rows * 76.f;
        }
        case PClaude: {
            int rows = std::clamp((int)claudeView_.sessions.size(), 1, 4);
            return 216.f + rows * 42.f + (hooks_ ? 12.f : 50.f);
        }
        case PTimer: return 280;
        case PTools: return kDev ? 390.f : 172.f;
        case PDev: {
            size_t ns, np;
            {
                std::lock_guard lk(devMx_);
                ns = servers_.size();
                np = projects_.size();
            }
            int srows = std::max(1, ((int)std::min<size_t>(ns, 6) + 1) / 2);
            float h = 52.f + 18 + srows * 40.f + 8 + 18 + std::max<size_t>(np, 1) * 42.f - 6 + 12;
            return std::min(h, kMaxH - 4);
        }
        default: return 52.f + (((int)Toggles().size() + 1) / 2) * 40.f + 4 + 28 + 14;
    }
}

bool Island::PageShown(int p) { return p >= 0 && p < PageCount && (kDev || (p != PDev && p != PClaude)); }

const std::vector<int>& Island::Toggles() {
    static const std::vector<int> list = [] {
        std::vector<int> v;
        for (int t = 0; t < TG_Count; ++t)
            if (ToggleShown(t, {TG_ServerAlerts, TG_Terminal, TG_GitHub, TG_ClaudeDone, TG_ClaudeHooks})) v.push_back(t);
        return v;
    }();
    return list;
}

// Windows power mode and dark mode can change outside the island
void Island::ReadModes() {
    powerMode_ = dev::GetPowerMode();
    darkMode_ = dev::IsDarkMode();
    if (cfg_.s.perfMode < 0) perfMode_ = powerMode_;
}

void Island::SetState(St s) {
    St old = st_;
    st_ = s;
    backdrop_.SetInterval(s == St::Collapsed ? 150 : 60);
    if (s == St::Expanded) {
        KillTimer(hwnd_, TM_TRIM);
        if (kDev && page_ == PClaude) {
            claude_.Ack();
            claudeView_ = claude_.View();
            claude_.ScanAsync();
        }
        if (page_ == PHome) { SampleStats(true); BtRefresh(); ReadModes(); }
        if (page_ == PApps) EnsureIcons();
        if (page_ == PDev) DevRefresh(true);
        if (page_ == PTools) ToolsOpen();
    }
    if (s == St::Peek) SampleStats(false);
    if (s == St::Collapsed) {
        dragSlider_ = 0;
        hot_ = {};
        if (old != St::Collapsed) SetTimer(hwnd_, TM_TRIM, 6000, nullptr);
    }
    if (s != St::Notify) KillTimer(hwnd_, TM_NOTIFY);
    if (s != St::Osd) KillTimer(hwnd_, TM_OSD);
    Retarget();
    UpdateTimers();
}

void Island::Retarget() {
    Shape t = TargetShape();
    bool changed = t.w != w_.t || t.h != h_.t || t.r != r_.t || t.kind != kind_;
    w_.t = t.w;
    h_.t = t.h;
    r_.t = t.r;
    if (t.kind != kind_) {
        prevKind_ = kind_;
        kind_ = t.kind;
        kindT_ = 0;
    }
    if (changed) Kick();
    else Invalidate();
}

void Island::Kick() {
    if (!visible_) return;
    if (animMode_ == 2) KillTimer(hwnd_, TM_ANIM);
    if (animMode_ != 1) lastFrame_ = Now();
    animMode_ = 1;
}

bool Island::NeedsContinuous() const {
    if (!visible_) return false;
    if ((kind_ == K_Media || kind_ == K_MediaTimer) && mi_.playing && cfg_.s.visualizer) return true;
    if (claude_.Attention() && (kind_ == K_Attention || kind_ == K_Robot)) return true;
    return false;
}

void Island::OnAnim() {
    double now = Now();
    float dt = (float)std::min(0.05, now - lastFrame_);
    lastFrame_ = now;
    const int sub = 4;
    for (int i = 0; i < sub; ++i) {
        w_.Step(dt / sub);
        h_.Step(dt / sub);
        r_.Step(dt / sub);
    }
    if (kindT_ < 1) kindT_ = std::min(1.f, kindT_ + dt / 0.24f);
    vizPhase_ += dt;
    bool springs = !(w_.Settled() && h_.Settled() && r_.Settled());
    if (!springs) {
        w_.Snap(w_.t);
        h_.Snap(h_.t);
        r_.Snap(r_.t);
    }
    Render();
    bool blink = blinkStart_ >= 0 && now - blinkStart_ < 0.2;
    bool fast = springs || kindT_ < 1 || blink;
    int mode = fast ? 1 : NeedsContinuous() ? 2 : 0;
    if (mode == animMode_) return;
    if (animMode_ == 2) KillTimer(hwnd_, TM_ANIM);
    animMode_ = mode;
    if (mode == 2) SetTimer(hwnd_, TM_ANIM, 50, nullptr);
    if (mode == 0) prevKind_ = K_None;
}

void Island::Invalidate() {
    if (!visible_) return;
    if (animMode_ == 1) return;
    if (!renderPending_) {
        renderPending_ = true;
        PostMessageW(hwnd_, WM_APP_RENDER, 0, 0);
    }
    if (NeedsContinuous() && animMode_ == 0) {
        animMode_ = 2;
        lastFrame_ = Now();
        SetTimer(hwnd_, TM_ANIM, 50, nullptr);
    }
}

void Island::SetTimerOn(UINT id, bool on, UINT ms) {
    bool& cur = timerOn_[id];
    if (on == cur) return;
    cur = on;
    if (on) SetTimer(hwnd_, id, ms, nullptr);
    else KillTimer(hwnd_, id);
}

void Island::UpdateTimers() {
    bool open = visible_ && (st_ == St::Peek || st_ == St::Expanded);
    SetTimerOn(TM_TICK, open || tRunning_, 1000);
    SetTimerOn(TM_STATS, visible_ && st_ == St::Expanded && page_ == PHome, 1500);
    SetTimerOn(TM_CLAUDE, visible_ && st_ == St::Expanded && page_ == PClaude, 15000);
    SetTimerOn(TM_DEV, visible_ && st_ == St::Expanded && page_ == PDev, 4000);
    SetTimerOn(TM_TOOLS, visible_ && st_ == St::Expanded && page_ == PTools, 5000);
}

// Dev page data: servers are cheap to list; git status runs git, so it is refreshed less often.
void Island::DevRefresh([[maybe_unused]] bool git) {
#ifdef WINISLAND_DEV
    if (devBusy_.exchange(true)) return;
    std::vector<std::wstring> claudeDirs;
    for (auto& s : claudeView_.sessions)
        if (!s.cwd.empty()) claudeDirs.push_back(s.cwd);
    HWND h = hwnd_;
    std::thread([this, git, claudeDirs, h] {
        auto servers = dev::ListServers();
        int pm = dev::GetPowerMode();
        bool dark = dev::IsDarkMode();
        std::vector<DevProject> projs;
        if (git) {
            // Folders you use (VS Code, Claude Code) first, then every git repo found in the usual places
            std::vector<std::pair<std::wstring, bool>> cands;  // path, used explicitly
            for (auto& d : dev::RecentFolders()) cands.push_back({d, true});
            for (const std::wstring& c : claudeDirs) cands.push_back({c, true});
            for (auto& r : dev::FindLocalRepos()) cands.push_back({r, false});
            std::set<std::wstring> seen;
            for (auto& cand : cands) {
                if (projs.size() >= 40) break;
                if (GetFileAttributesW(cand.first.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
                std::wstring root = dev::GitRoot(cand.first);
                if (root.empty() && !cand.second) continue;
                std::wstring path = root.empty() ? cand.first : root;
                if (tools::IsFlutterSdk(path)) continue;
                if (!seen.insert(ToLower(path)).second) continue;
                DevProject d;
                d.path = path;
                d.active = dev::LastActivity(path);
                projs.push_back(std::move(d));
            }
            // git status, 6 repos at a time
            std::atomic<size_t> next{0};
            std::vector<std::thread> pool;
            for (int t = 0; t < 6; ++t)
                pool.emplace_back([&projs, &next] {
                    for (size_t i = next++; i < projs.size(); i = next++) dev::GitStatus(projs[i]);
                });
            for (auto& t : pool) t.join();
            // drop plain folders that only hold other repos (e.g. ~\source\repos)
            std::vector<char> drop(projs.size(), 0);
            for (size_t i = 0; i < projs.size(); ++i) {
                if (projs[i].git) continue;
                std::wstring pre = ToLower(projs[i].path);
                if (!pre.empty() && pre.back() != L'\\') pre += L'\\';
                for (size_t j = 0; j < projs.size(); ++j)
                    if (j != i && ToLower(projs[j].path).rfind(pre, 0) == 0) { drop[i] = 1; break; }
            }
            std::vector<DevProject> kept;
            for (size_t i = 0; i < projs.size(); ++i)
                if (!drop[i]) kept.push_back(std::move(projs[i]));
            projs = std::move(kept);
            std::sort(projs.begin(), projs.end(), [](const DevProject& a, const DevProject& b) { return a.active > b.active; });
            // your GitHub repos that are not on this PC (needs the GitHub CLI)
            std::vector<tools::RemoteRepo> remote = tools::MyGitHubRepos(100);
            for (auto& r : remote) {
                bool cloned = false;
                for (auto& p : projs)
                    if (_wcsicmp(p.github.c_str(), r.nameWithOwner.c_str()) == 0) { cloned = true; p.isPrivate = r.isPrivate; p.url = r.url; }
                if (cloned) continue;
                DevProject d;
                d.remoteOnly = true;
                d.github = r.nameWithOwner;
                d.name = r.nameWithOwner.substr(r.nameWithOwner.find(L'/') + 1);
                d.url = r.url;
                d.isPrivate = r.isPrivate;
                d.active = r.pushed;
                projs.push_back(std::move(d));
            }
        }
        {
            std::lock_guard lk(devMx_);
            servers_ = std::move(servers);
            if (git) projects_ = std::move(projs);
            powerMode_ = pm;
            darkMode_ = dark;
            if (cfg_.s.perfMode < 0) perfMode_ = pm;
        }
        devBusy_ = false;
        PostMessageW(h, WM_APP_DEV, 0, 0);
    }).detach();
#endif
}

// Copy text from a screenshot: open the Windows snipping overlay; when the snip lands on the clipboard,
// recognise its text (WM_CLIPBOARDUPDATE) and put the text on the clipboard instead.
void Island::StartCopyText() {
    SetState(St::Collapsed);
    ocrPending_ = GetTickCount64();
    SetTimer(hwnd_, TM_SNIP, 250, nullptr);
}

// Background check for newly started dev servers (cheap: one TCP table read)
void Island::ScanServers() {
#ifdef WINISLAND_DEV
    if (scanBusy_.exchange(true)) return;
    HWND h = hwnd_;
    std::thread([this, h] {
        auto* list = new std::vector<DevServer>(dev::ListServers());
        scanBusy_ = false;
        if (!PostMessageW(h, WM_APP_SERVERS, 0, (LPARAM)list)) delete list;
    }).detach();
#endif
}

void Island::ToolsOpen() {
    if constexpr (kDev) clip_ = tools::AnalyzeClipboard();
    ToolsRefresh();
}

// Tools page data: battery health, and in the dev edition Android devices / emulators (adb) and the Flutter
// project. Runs off the UI thread.
void Island::ToolsRefresh() {
    if (toolsBusy_.exchange(true)) return;
#ifndef WINISLAND_DEV
    HWND hw = hwnd_;
    std::thread([this, hw] {
        auto bh = tools::ReadBatteryHealth();
        {
            std::lock_guard lk(devMx_);
            health_ = bh;
        }
        toolsBusy_ = false;
        PostMessageW(hw, WM_APP_DEV, 0, 0);
    }).detach();
#else
    std::vector<std::wstring> dirs;
    {
        std::lock_guard lk(devMx_);
        for (auto& p : projects_) dirs.push_back(p.path);
    }
    for (auto& s : claudeView_.sessions)
        if (!s.cwd.empty()) dirs.push_back(s.cwd);
    HWND h = hwnd_;
    std::thread([this, dirs, h] {
        auto devs = tools::AdbDevices();
        auto avds = tools::Avds();
        auto bh = tools::ReadBatteryHealth();
        std::wstring fdir;
        for (auto& d : dirs)
            if (tools::IsFlutterProject(d)) { fdir = d; break; }
        if (fdir.empty())
            for (auto& d : dev::RecentFolders())
                if (tools::IsFlutterProject(d)) { fdir = d; break; }
        {
            std::lock_guard lk(devMx_);
            devices_ = std::move(devs);
            avds_ = std::move(avds);
            health_ = bh;
            flutterDir_ = fdir;
        }
        toolsBusy_ = false;
        PostMessageW(h, WM_APP_DEV, 0, 0);
    }).detach();
#endif
}

#ifdef WINISLAND_DEV
void Island::ClipAction(int a) {
    std::wstring out, sum, msg;
    bool ok = true;
    switch (a) {
        case 1: ok = tools::JsonFormat(clip_.text, true, out); msg = L"Formatted JSON copied"; break;
        case 2: ok = tools::JsonFormat(clip_.text, false, out); msg = L"Minified JSON copied"; break;
        case 3: ok = tools::JwtDecode(clip_.text, out, sum); msg = L"Decoded JWT copied"; break;
        case 4: ok = tools::Base64Decode(clip_.text, out); msg = L"Decoded text copied"; break;
        case 5: out = tools::Base64Encode(clip_.text); msg = L"Base64 copied"; break;
        case 6: out = tools::UrlEncode(clip_.text); msg = L"URL-encoded text copied"; break;
        case 7: out = clip_.hex; msg = out + L" copied"; break;
        case 8: out = clip_.rgb; msg = out + L" copied"; break;
        case 9: out = clip_.hsl; msg = out + L" copied"; break;
        default: return;
    }
    if (!ok || out.empty()) { Status(L"Couldn't convert that"); return; }
    dev::CopyText(hwnd_, out);
    Status(L"✓ " + msg);
}
#endif

// Silent / Balanced / Performance / Turbo = Windows power mode + the ASUS fan & power profile (Armoury Crate modes)
void Island::SetPerfMode(int m) {
    m = std::clamp(m, 0, asus_ ? 3 : 2);
    dev::SetPowerMode(m == 0 ? 0 : m == 1 ? 1 : 2);
    if (asus_) tools::AsusPerfMode(m == 0 ? 2 : m == 3 ? 1 : 0);
    perfMode_ = m;
    powerMode_ = dev::GetPowerMode();
    cfg_.s.perfMode = m;
    cfg_.Save();
    Invalidate();
}

bool Island::Focusing() const {
    return focus_ || (tRunning_ && tMode_ == 1 && pomoPhase_ == 0) || fullscreen_;
}

void Island::SetFocus(bool on) {
    focus_ = on;
    if (!Focusing() && focusMissed_ > 0) {
        int n = focusMissed_;
        focusMissed_ = 0;
        std::wstring msg = std::to_wstring(n) + (n == 1 ? L" alert arrived while you were focused" : L" alerts arrived while you were focused");
        if (st_ == St::Expanded) Status(msg);
        else Notify(N_Info, L"Welcome back", msg);
    }
    Invalidate();
}

// GitHub Actions: latest run per project (public repos via the API, private via the GitHub CLI), plus
// GitHub notifications when the CLI is signed in. Polls every 3 minutes, every 45 s while a run is in progress.
void Island::GitHubPoll() {
#ifdef WINISLAND_DEV
    if (!cfg_.s.githubAlerts || ghBusy_.exchange(true)) return;
    std::vector<std::pair<std::wstring, std::wstring>> repos;
    {
        std::lock_guard lk(devMx_);
        for (auto& p : projects_)
            if (!p.github.empty() && !p.remoteOnly && repos.size() < 5) repos.push_back({p.github, p.branch});
    }
    HWND h = hwnd_;
    std::thread([this, repos, h] {
        auto* res = new GhResult();
        for (auto& [repo, branch] : repos) res->runs.push_back({repo, tools::LatestRun(repo, branch)});
        res->notes = tools::GitHubNotifications();
        ghBusy_ = false;
        if (!PostMessageW(h, WM_APP_GITHUB, 0, (LPARAM)res)) delete res;
    }).detach();
#endif
}

// Test helper: everything a test needs to check a click's effect, plus every clickable area
// (x from the island centre, y from its top - the same frame --click uses).
void Island::WriteState(const std::wstring& path) {
    static const char* hitNames[] = {"None", "Tab", "MediaPrev", "MediaPlay", "MediaNext", "Seek", "MediaFocus", "Wifi", "Bt", "Mic",
        "Shot", "VolIcon", "VolSlider", "BriSlider", "StatDisk", "App", "AppAdd", "Shelf", "ShelfClear", "ClaudeConnect",
        "OpenClaude", "TimerMode", "TimerPreset", "TimerAdj", "TimerStart", "TimerReset", "Toggle", "Quit", "DropApps",
        "DropShelf", "NotifyBody", "Server", "Project", "PowerMode", "DarkMode", "CopyText", "ServerStop", "Preview",
        "Emulator", "FlutterRun", "ClipAction", "ChargeLimit", "Record", "Focus", "CiOpen", "ResetPos", "ChargeSet"};
    static const char* states[] = {"collapsed", "peek", "expanded", "osd", "notify", "drop"};
    using json::Value;
    Value v = Value::MakeObject();
    v["state"] = Value::MakeString(states[(int)st_]);
    v["dev"] = Value::MakeBool(kDev);
    v["page"] = Value::MakeNumber(page_);
    v["kind"] = Value::MakeNumber(kind_);
    v["mini"] = Value::MakeBool(cfg_.s.mini);
    v["dockEdge"] = Value::MakeNumber(cfg_.s.dockEdge);
    v["dockPos"] = Value::MakeNumber(cfg_.s.dockPos);
    v["visible"] = Value::MakeBool(visible_);
    v["status"] = Value::MakeString(GetTickCount64() < statusUntil_ ? Narrow(status_) : "");
    v["notice"] = Value::MakeString(st_ == St::Notify ? Narrow(nTitle_ + L" | " + nSub_) : "");
    v["volume"] = Value::MakeNumber(audio_.Volume());
    v["muted"] = Value::MakeBool(audio_.Muted());
    v["micMuted"] = Value::MakeBool(audio_.MicMuted());
    v["brightness"] = Value::MakeNumber(brightness_);
    v["wifi"] = Value::MakeNumber(radios_.WifiState());
    v["bt"] = Value::MakeNumber(radios_.BtState());
    v["powerMode"] = Value::MakeNumber(powerMode_);
    v["darkMode"] = Value::MakeBool(darkMode_);
    v["focus"] = Value::MakeBool(focus_);
    v["diskIdx"] = Value::MakeNumber(diskIdx_);
    v["perfMode"] = Value::MakeNumber(perfMode_);
    v["asus"] = Value::MakeBool(asus_);
    v["chargeLimit"] = Value::MakeNumber(cfg_.s.chargeLimit);
    v["devScroll"] = Value::MakeNumber(devScroll_);
    v["hookThread"] = Value::MakeBool(hookThread_.joinable());
    Value m = Value::MakeObject();
    m["has"] = Value::MakeBool(mi_.has);
    m["playing"] = Value::MakeBool(mi_.playing);
    m["title"] = Value::MakeString(Narrow(mi_.title));
    m["app"] = Value::MakeString(Narrow(mi_.app));
    m["pos"] = Value::MakeNumber(mi_.Position());
    m["dur"] = Value::MakeNumber(mi_.durSec);
    m["canNext"] = Value::MakeBool(mi_.canNext);
    m["hasArt"] = Value::MakeBool((bool)artBmp_);
    v["media"] = m;
    Value t = Value::MakeObject();
    t["mode"] = Value::MakeNumber(tMode_);
    t["running"] = Value::MakeBool(tRunning_);
    t["paused"] = Value::MakeBool(tPaused_);
    t["remain"] = Value::MakeNumber(TimerRemain());
    t["total"] = Value::MakeNumber(tTotal_);
    v["timer"] = t;
    Value tg = Value::MakeArray();
    for (int i = 0; i < TG_Count; ++i) tg.arr.push_back(Value::MakeBool(GetToggle(i)));
    v["toggles"] = tg;
    Value sv = Value::MakeArray();
    {
        std::lock_guard lk(devMx_);
        for (auto& s : servers_) {
            Value o = Value::MakeObject();
            o["port"] = Value::MakeNumber(s.port);
            o["pid"] = Value::MakeNumber(s.pid);
            o["proc"] = Value::MakeString(Narrow(s.proc));
            sv.arr.push_back(o);
        }
        v["projects"] = Value::MakeNumber((double)projects_.size());
        v["devices"] = Value::MakeNumber((double)devices_.size());
        v["avds"] = Value::MakeNumber((double)avds_.size());
        v["health"] = Value::MakeNumber(health_.healthPct);
    }
    v["servers"] = sv;
    v["apps"] = Value::MakeNumber((double)apps_.size());
    v["shelf"] = Value::MakeNumber((double)shelf_.size());
    v["clipKind"] = Value::MakeNumber(clip_.kind);
    v["messages"] = Value::MakeNumber(notices_.GetState());
    v["glassBackdrop"] = Value::MakeBool((bool)backBmp_);
    v["ram"] = Value::MakeNumber(SelfMemoryBytes() / 1048576.0);
    float cx = (box_.left + box_.right) / 2;
    Value hs = Value::MakeArray();
    for (auto& h : hits_) {
        Value o = Value::MakeObject();
        o["id"] = Value::MakeString(h.id >= 0 && h.id < (int)std::size(hitNames) ? hitNames[h.id] : "?");
        o["arg"] = Value::MakeNumber(h.arg);
        o["x"] = Value::MakeNumber(roundf(((h.r.left + h.r.right) / 2 - cx) * 10) / 10);
        o["y"] = Value::MakeNumber(roundf(((h.r.top + h.r.bottom) / 2 - box_.top) * 10) / 10);
        hs.arr.push_back(o);
    }
    v["hits"] = hs;
    WriteAllBytesAtomic(path, json::Serialize(v));
}

// Scripted test: open Home, close, peek, close, open Dev, close; then write the timings.
void Island::PerfStep() {
    switch (perfStep_++) {
        case 0: page_ = PHome; SetState(St::Expanded); break;
        case 1: SetState(St::Collapsed); break;
        case 2: SetState(St::Peek); break;
        case 3: SetState(St::Collapsed); break;
        case 4: page_ = PSettings; SetState(St::Expanded); break;
        case 5: SetState(St::Collapsed); break;
        default: {
            wchar_t b[1024];
            auto ms = [](double s) { return s * 1000.0; };
            swprintf_s(b, L"frames %d (vsync loop)\r\nrenders %d\r\nrender avg %.2f ms max %.2f ms\r\npresent (GPU readback+ULW) avg %.2f ms max %.2f ms\r\nvsync wait avg %.2f ms max %.2f ms\r\nworst frame gap %.2f ms\r\nstats sample avg %.1f ms, worst latency %.1f ms (n=%d)\r\nRAM %.1f MB\r\n",
                       perf_.frames, perf_.renders, ms(perf_.renderSum / std::max(1, perf_.renders)), ms(perf_.renderMax),
                       ms(perf_.endSum / std::max(1, perf_.renders)), ms(perf_.endMax), ms(perf_.waitSum / std::max(1, perf_.frames)),
                       ms(perf_.waitMax), ms(perf_.gapMax), ms(perf_.statsSum / std::max(1, perf_.statsN)), ms(perf_.statsMax), perf_.statsN,
                       SelfMemoryBytes() / 1048576.0);
            WriteAllBytesAtomic(perfPath_, Narrow(b));
            perfPath_.clear();
            return;
        }
    }
    SetTimer(hwnd_, 99, 1600, nullptr);
}

void Island::BtRefresh() {
    if (radios_.BtState() != 1 || btBusy_.exchange(true)) return;
    HWND h = hwnd_;
    std::thread([this, h] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        auto list = dev::BluetoothBatteries();
        {
            std::lock_guard lk(devMx_);
            btBatt_ = std::move(list);
        }
        btBusy_ = false;
        PostMessageW(h, WM_APP_RENDER, 0, 0);
        winrt::uninit_apartment();
    }).detach();
}

void Island::SampleStats(bool gpu) {
    HWND h = hwnd_;
    if (statsBusy_.exchange(true)) return;
    bool withGpu = gpu && (statsCount_++ % 3 == 0);  // GPU counters are slow to read: every 3rd sample
    double posted = Now();
    std::thread([this, withGpu, h, posted] {
        double t0 = Now();
        stats_.Sample(withGpu);
        statsBusy_ = false;
        if (!perfPath_.empty()) {
            perf_.statsN++;
            perf_.statsSum += Now() - t0;
            perf_.statsMax = std::max(perf_.statsMax, Now() - posted);
        }
        PostMessageW(h, WM_APP_RENDER, 0, 0);
    }).detach();
}

void Island::Trim() {
    ULONGLONG now = GetTickCount64();
    if (st_ != St::Collapsed || animMode_ == 1 || dragOut_ || now - lastTrim_ < 30000) return;
    lastTrim_ = now;
    if (!statsBusy_.exchange(true)) std::thread([this] { stats_.Close(); statsBusy_ = false; }).detach();
    {
        std::lock_guard lk(iconMx_);
        iconCache_.clear();
    }
    for (auto& it : apps_) it.bmp.Reset();
    for (auto& it : shelf_) it.bmp.Reset();
    g_.Trim();
    HeapCompact(GetProcessHeap(), 0);
    SetProcessWorkingSetSizeEx(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1, 0);
}

// ================================================================== rendering
void Island::Render() {
    renderPending_ = false;
    if (!visible_ || !hwnd_) return;
    lastRender_ = Now();
    const double tStart = lastRender_;
    if (bmpGen_ != g_.Generation()) {  // render device was recreated
        bmpGen_ = g_.Generation();
        artBmp_.Reset();
        artVer_ = ~0ull;
        backBmp_.Reset();
        backTex_ = nullptr;
        backdrop_.DeviceChanged();
        for (auto& it : apps_) it.bmp.Reset();
        for (auto& it : shelf_) it.bmp.Reset();
        OnMedia();
    }
    float W = std::max(8.f, w_.x), H = std::max(8.f, h_.x);
    float rad = std::min({std::max(0.f, r_.x), H / 2, W / 2});
    D2D1_RECT_F box = BoxFor(W, H);
    box_ = box;
    const int edge = cfg_.s.dockEdge;
    const bool horiz = edge <= 1;
    // The island grows out of the screen edge: far corners rounded, small inward curves where it meets the edge
    const float along = horiz ? W : H, depth = horiz ? H : W;
    const float farRad = std::min({std::max(0.f, r_.x), along / 2, depth});
    const float flare = std::clamp(farRad * 0.6f, 6.f, 14.f);
    // Clickable area = the island + its edge curves (+3 px), plus the privacy dots when shown
    {
        bool dots = cfg_.s.privacyDots && (privacy_.mic || privacy_.cam);
        RECT rr{(LONG)floorf(box.left * scale_) - 3, (LONG)floorf(box.top * scale_) - 3, (LONG)ceilf(box.right * scale_) + 3,
                (LONG)ceilf(box.bottom * scale_) + 3};
        int rp = (int)(farRad * 2 * scale_) + 6;
        if (!EqualRect(&rr, &lastRgn_) || rp != lastRgnR_ || dots != lastRgnDots_) {
            HRGN rgn = CreateRoundRectRgn(rr.left, rr.top, rr.right + 1, rr.bottom + 1, rp, rp);
            LONG fp = (LONG)ceilf((flare + 2) * scale_);
            RECT strip = rr;  // square band along the screen edge, wide enough for the curves
            switch (edge) {
                case 0: strip = {rr.left - fp, rr.top, rr.right + fp, rr.top + fp + rp / 2}; break;
                case 1: strip = {rr.left - fp, rr.bottom - fp - rp / 2, rr.right + fp, rr.bottom}; break;
                case 2: strip = {rr.left, rr.top - fp, rr.left + fp + rp / 2, rr.bottom + fp}; break;
                default: strip = {rr.right - fp - rp / 2, rr.top - fp, rr.right, rr.bottom + fp}; break;
            }
            HRGN s = CreateRectRgnIndirect(&strip);
            CombineRgn(rgn, rgn, s, RGN_OR);
            DeleteObject(s);
            if (dots) {
                HRGN d = edge == 3 ? CreateRectRgn(rr.left - (LONG)(30 * scale_), rr.top, rr.left, rr.top + (LONG)(34 * scale_))
                                   : CreateRectRgn(rr.right, rr.top, rr.right + (LONG)(30 * scale_), rr.top + (LONG)(34 * scale_));
                CombineRgn(rgn, rgn, d, RGN_OR);
                DeleteObject(d);
            }
            SetWindowRgn(hwnd_, rgn, FALSE);  // the system owns rgn now
            lastRgn_ = rr;
            lastRgnR_ = rp;
            lastRgnDots_ = dots;
        }
    }

    bool glass = cfg_.s.glass;
    if (glass) {
        RECT interest{winX_ + (LONG)(box.left * scale_) - 30, winY_ + (LONG)(box.top * scale_) - 30,
                      winX_ + (LONG)(box.right * scale_) + 30, winY_ + (LONG)(box.bottom * scale_) + 30};
        backdrop_.SetInterest(interest);
        RECT reg;
        ComPtr<ID3D11Texture2D> tex = backdrop_.Texture(&reg, nullptr);
        if (tex.Get() != backTex_) {
            backTex_ = tex.Get();
            backBmp_ = g_.WrapTexture(tex.Get(), dpi_);
        }
        backRegion_ = reg;
    }
    g_.PrepareShadow(box, rad, dpi_);
    if (!g_.Begin(dpi_)) return;
    hits_.clear();

    float openness = std::clamp((std::max(W, H) - 34.f) / 280.f, 0.f, 1.f);
    g_.DrawShadow(edge == 1 ? -2.f : 2.f + 2.f * openness, glass ? 0.45f + 0.3f * openness : 0.7f);
    D2D1_POINT_2F origin{(backRegion_.left - winX_) / scale_, (backRegion_.top - winY_) / scale_};
    ComPtr<ID2D1Geometry> shape = g_.NotchGeometry(box, farRad, flare, edge, false);
    ComPtr<ID2D1Geometry> rim = g_.NotchGeometry(box, farRad, flare, edge, true);
    if (glass) g_.GlassGeo(shape.Get(), box, backBmp_.Get(), origin, kind_ == K_Tear ? 0.34f : 0.30f + 0.16f * openness);
    else g_.FillGeo(shape.Get(), col::Bg);

    if (kind_ == K_Tear) {
        // Minimized: a small round bump on the edge with the song artwork (or the robot) inside
        float a = std::clamp(kindT_ * 1.6f, 0.f, 1.f);
        float ar = std::max(4.f, std::min(along, depth) / 2 - 5);  // icon radius
        float d = depth - ar - 5;                                    // icon centre, measured from the edge
        float ca = horiz ? (box.left + box.right) / 2 : (box.top + box.bottom) / 2;
        float icx, icy;
        switch (edge) {
            case 0: icx = ca; icy = box.top + d; break;
            case 1: icx = ca; icy = box.bottom - d; break;
            case 2: icx = box.left + d; icy = ca; break;
            default: icx = box.right - d; icy = ca; break;
        }
        g_.alpha = a;
        if (mi_.has && artBmp_) {
            g_.Bitmap(artBmp_.Get(), R(icx - ar, icy - ar, icx + ar, icy + ar), ar);
            if (mi_.playing) g_.StrokeCircle(icx, icy, ar + 1.5f, WithA(Rgb(mi_.artColor), 0.7f), 1.5f);
        } else {
            DrawRobot(icx, icy + 1, ar / 13.f * 0.95f);
        }
        if (claude_.Attention()) g_.StrokeCircle(icx, icy, ar + 2.5f, WithA(col::Orange, 0.6f + 0.4f * sinf(vizPhase_ * 5.f)), 2.f);
        g_.alpha = 1;
    } else {
        g_.PushClipGeo(shape.Get());
        float cx = (box.left + box.right) / 2;
        float aPrev = std::clamp(1.f - kindT_ * 3.5f, 0.f, 1.f);
        float aCur = std::clamp((kindT_ - 0.15f) / 0.6f, 0.f, 1.f);
        if (prevKind_ != K_None && prevKind_ != kind_ && aPrev > 0) DrawKind(prevKind_, cx, box.top, aPrev, false);
        DrawKind(kind_, cx, box.top, aCur, aCur > 0.4f);
        g_.PopClip();
        g_.alpha = 1;
    }
    if (glass) g_.GlassRimGeo(rim.Get(), box, 1.f);
    else g_.StrokeGeo(rim.Get(), Rgb(0xffffff, 0.08f), 1.f);

    if (cfg_.s.privacyDots && (privacy_.mic || privacy_.cam)) {
        bool left = edge == 3;
        float dy = box.top + std::min(H, 34.f) / 2, dx = left ? box.left - 9 : box.right + 9;
        if (horiz) dx += left ? -flare : flare;
        if (privacy_.cam) { g_.FillCircle(dx, dy, 3.5f, col::Green); dx += left ? -9.f : 9.f; }
        if (privacy_.mic) g_.FillCircle(dx, dy, 3.5f, col::Orange);
    }
    double tEnd0 = Now();
    g_.End(dumpPath_, winX_, winY_);
    dumpPath_.clear();
    double tDone = Now();
    if (!perfPath_.empty()) {
        perf_.renders++;
        perf_.renderSum += tDone - tStart;
        perf_.renderMax = std::max(perf_.renderMax, tDone - tStart);
        perf_.endSum += tDone - tEnd0;
        perf_.endMax = std::max(perf_.endMax, tDone - tEnd0);
    }
}

void Island::AddHit(D2D1_RECT_F r, int id, int arg) {
    if (interactive_) hits_.push_back({r, id, arg});
}

bool Island::Hot(int id, int arg) const { return interactive_ && hot_.id == id && hot_.arg == arg; }

void Island::Card(D2D1_RECT_F r, float rad, bool hot) {
    if (cfg_.s.glass) g_.GlassCard(r, rad, 0.075f, hot);
    else g_.FillRRect(r, rad, hot ? pal_.card2 : pal_.card);
}

void Island::DrawKind(int kind, float cx, float top, float alpha, bool interactive) {
    if (alpha <= 0.01f) return;
    g_.alpha = alpha;
    interactive_ = interactive;
    float ox = cx - KindWidth(kind) / 2, oy = top;
    switch (kind) {
        case K_Robot: DrawRobot(ox + 17, oy + 18, 1.f); break;
        case K_Media: DrawMediaPill(ox, oy, 220, false); break;
        case K_MediaTimer: DrawMediaPill(ox, oy, 256, true); break;
        case K_Timer: DrawTimerPill(ox, oy); break;
        case K_Attention: DrawAttention(ox, oy); break;
        case K_Peek: DrawPeek(ox, oy); break;
        case K_Osd: DrawOsd(ox, oy); break;
        case K_Notify: DrawNotify(ox, oy); break;
        case K_Drop: DrawDrop(ox, oy); break;
        default:
            if (kind >= K_Exp) DrawExpanded(kind - K_Exp, ox, oy);
    }
    interactive_ = false;
}

// The little robot. s = scale (1.0 fits the 34px circle).
void Island::DrawRobot(float cx, float cy, float s) {
    int status = claude_.Aggregate();
    double now = Now();
    float open = 1.f;
    if (blinkStart_ >= 0 && now - blinkStart_ < 0.17) open = (float)fabs(1.0 - 2.0 * (now - blinkStart_) / 0.17);
    D2D1_COLOR_F ant = pal_.sub;
    float glow = 0;
    if (status == CS_Waiting) { ant = col::Orange; glow = 0.5f + 0.5f * sinf(vizPhase_ * 5.f); }
    else if (status == CS_Working) { ant = col::Coral; glow = 0.4f; }
    else if (status == CS_Done) { ant = col::Green; glow = 0.4f; }

    float top = cy - 4.5f * s;
    g_.Line(cx, top, cx, top - 3.6f * s, pal_.sub, 1.2f * s);
    if (glow > 0) g_.FillCircle(cx, top - 4.6f * s, 3.8f * s, WithA(ant, 0.35f * glow));
    g_.FillCircle(cx, top - 4.6f * s, 1.9f * s, ant);
    g_.FillRRect(R(cx - 10.6f * s, cy - 0.5f * s, cx - 8.6f * s, cy + 4.5f * s), 0.8f * s, pal_.sub);
    g_.FillRRect(R(cx + 8.6f * s, cy - 0.5f * s, cx + 10.6f * s, cy + 4.5f * s), 0.8f * s, pal_.sub);
    g_.FillRRect(R(cx - 9 * s, top, cx + 9 * s, cy + 8.5f * s), 4.2f * s, col::Text);
    float ey = cy + 2.f * s;
    if (status == CS_Done) {
        for (float ex : {-4.f, 4.f}) {
            g_.Line(cx + (ex - 1.7f) * s, ey + 0.9f * s, cx + ex * s, ey - 0.9f * s, col::Bg, 1.3f * s);
            g_.Line(cx + ex * s, ey - 0.9f * s, cx + (ex + 1.7f) * s, ey + 0.9f * s, col::Bg, 1.3f * s);
        }
    } else {
        float eh = std::max(0.7f, 4.2f * open) * s;
        D2D1_COLOR_F eye = status == CS_Waiting ? Rgb(0x8a4b00) : col::Bg;
        g_.FillRRect(R(cx - 5.4f * s, ey - eh / 2, cx - 2.6f * s, ey + eh / 2), 1.3f * s, eye);
        g_.FillRRect(R(cx + 2.6f * s, ey - eh / 2, cx + 5.4f * s, ey + eh / 2), 1.3f * s, eye);
    }
}

void Island::DrawViz(float x, float cy, float s, D2D1_COLOR_F c) {
    const float freq[4] = {7.1f, 9.3f, 6.2f, 8.4f}, ph[4] = {0.f, 1.3f, 2.6f, 0.7f};
    for (int i = 0; i < 4; ++i) {
        float h = mi_.playing ? (3.f + 9.f * fabsf(sinf(vizPhase_ * freq[i] * 0.6f + ph[i])) * (0.6f + 0.4f * sinf(vizPhase_ * 2.1f + i))) : 3.f;
        h = std::max(3.f, h) * s;
        float bx = x + i * 4.6f * s;
        g_.FillRRect(R(bx, cy - h / 2, bx + 2.6f * s, cy + h / 2), 1.3f * s, c);
    }
}

// Artwork, or a soft gradient tile with a music note when the app gives none
void Island::DrawArt(D2D1_RECT_F r, float rad) {
    if (artBmp_) {
        g_.Bitmap(artBmp_.Get(), r, rad);
        return;
    }
    float w = r.right - r.left;
    g_.FillRRect(r, rad, Rgb(0x5e5ce6, 0.55f));
    g_.FillRRect(R(r.left, r.top + (r.bottom - r.top) * 0.45f, r.right, r.bottom), rad, Rgb(0xbf5af2, 0.35f));
    g_.Glyph(glyph::Music, (r.left + r.right) / 2, (r.top + r.bottom) / 2,
             w > 60 ? Font::Icon24 : w > 36 ? Font::Icon16 : Font::Icon12, col::White);
}

void Island::DrawMediaPill(float ox, float oy, float w, bool withTimer) {
    DrawArt(R(ox + 6, oy + 5, ox + 30, oy + 29), 12);
    AddHit(R(ox + 2, oy + 1, ox + 34, oy + 33), H_MediaFocus);
    float right = withTimer ? ox + w - 70 : ox + w - 34;
    g_.Text(mi_.title, R(ox + 38, oy, right, oy + 34), Font::Body, col::Text);
    if (withTimer) g_.Text(Mmss(TimerRemain()), R(ox + w - 66, oy, ox + w - 12, oy + 34), Font::BodyBold, col::Orange, Align::Right);
    else if (cfg_.s.visualizer) DrawViz(ox + w - 28, oy + 17, 1.f, Rgb(mi_.artColor));
}

void Island::DrawTimerPill(float ox, float oy) {
    g_.Glyph(glyph::Timer, ox + 22, oy + 17, Font::Icon14, col::Orange);
    g_.Text(Mmss(TimerRemain()), R(ox + 40, oy, ox + 126, oy + 34), Font::BodyBold, col::Orange, Align::Right);
}

void Island::DrawAttention(float ox, float oy) {
    DrawRobot(ox + 19, oy + 18, 0.9f);
    g_.Text(claude_.AttentionText(), R(ox + 38, oy, ox + 230 - 26, oy + 34), Font::BodyBold, col::Orange);
    float p = 0.6f + 0.4f * sinf(vizPhase_ * 5.f);
    g_.FillCircle(ox + 230 - 15, oy + 17, 4.f * p, col::Orange);
}

void Island::DrawPeek(float ox, float oy) {
    const float w = 370;
    if (mi_.has) {
        D2D1_RECT_F art = R(ox + 10, oy + 10, ox + 54, oy + 54);
        DrawArt(art, 12);
        float txr = ox + w - 124;
        g_.Text(mi_.title, R(ox + 64, oy + 12, txr, oy + 31), Font::BodyBold, col::Text);
        g_.Text(mi_.artist.empty() ? mi_.app : mi_.artist, R(ox + 64, oy + 31, txr, oy + 49), Font::Small, pal_.sub);
        AddHit(art, H_MediaFocus);  // the artwork opens the player; the rest of the island opens WinIsland
        RoundButton(H_MediaPrev, 0, ox + w - 100, oy + 32, 15, glyph::Prev, Font::Icon14, true, false);
        RoundButton(H_MediaPlay, 0, ox + w - 63, oy + 32, 18, mi_.playing ? glyph::Pause : glyph::Play, Font::Icon16, true, true);
        RoundButton(H_MediaNext, 0, ox + w - 26, oy + 32, 15, glyph::Next, Font::Icon14, true, false);
    } else {
        DrawRobot(ox + 34, oy + 34, 1.35f);
        g_.Text(NowTime(), R(ox + 66, oy + 9, ox + 240, oy + 37), Font::Big, col::Text);
        std::wstring sub = tRunning_ ? L"Timer · " + Mmss(TimerRemain()) : NowDate();
#ifdef WINISLAND_DEV
        ClaudeLimits lim = claude_.Limits();
        if (!tRunning_ && lim.five >= 0 && lim.fiveReset > ClaudeNowUnix()) {
            wchar_t b[48];
            swprintf_s(b, L"  ·  Claude %.0f%%", lim.five);
            sub += b;
        }
#endif
        g_.Text(sub, R(ox + 66, oy + 37, ox + 280, oy + 54), Font::Small, tRunning_ ? col::Orange : pal_.sub);
        DrawBattery(ox + w - 18, oy + 32);
    }
}

void Island::DrawBattery(float right, float cy) {
    Battery b = Battery::Read();
    if (!b.present || b.percent < 0) return;
    wchar_t t[8];
    swprintf_s(t, L"%d%%", b.percent);
    g_.Text(t, R(right - 34, cy - 9, right, cy + 9), Font::Small, col::Text, Align::Right);
    float x1 = right - 64, x2 = right - 40;
    g_.StrokeRRect(R(x1, cy - 6, x2, cy + 6), 3.2f, pal_.sub, 1.2f);
    g_.FillRRect(R(x2 + 0.5f, cy - 2.5f, x2 + 2.2f, cy + 2.5f), 0.8f, pal_.sub);
    D2D1_COLOR_F c = b.charging ? col::Green : b.percent <= 20 ? col::Red : col::Text;
    float fw = (x2 - x1 - 4) * std::clamp(b.percent / 100.f, 0.05f, 1.f);
    g_.FillRRect(R(x1 + 2, cy - 4, x1 + 2 + fw, cy + 4), 1.8f, c);
    if (b.charging) g_.Glyph(glyph::Bolt, x1 - 8, cy, Font::Icon12, col::Green);
}

void Island::RoundButton(int id, int arg, float cx, float cy, float rad, wchar_t gl, Font f, bool enabled, bool filled) {
    bool hot = enabled && Hot(id, arg);
    if (filled) g_.FillCircle(cx, cy, rad, hot ? pal_.card3 : pal_.card2);
    else if (hot) g_.FillCircle(cx, cy, rad, pal_.card2);
    g_.Glyph(gl, cx, cy, f, enabled ? col::Text : pal_.dim);
    if (enabled) AddHit(R(cx - rad, cy - rad, cx + rad, cy + rad), id, arg);
}

void Island::DrawItemIcon(Item& it, D2D1_RECT_F r) {
    if (!it.bmp) {
        std::lock_guard lk(iconMx_);
        auto f = iconCache_.find(it.target);
        if (f != iconCache_.end() && !f->second.empty()) it.bmp = g_.MakeBitmap(f->second.data(), iconPx_, iconPx_);
    }
    if (it.bmp) {
        g_.Bitmap(it.bmp.Get(), r, 0);
        return;
    }
    float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, rad = (r.right - r.left) / 2;
    g_.FillCircle(cx, cy, rad, pal_.card3);
    std::wstring l = it.name.empty() ? L"?" : it.name.substr(0, 1);
    g_.Text(l, r, Font::Title, col::Text, Align::Center);
}

// ------------------------------------------------------------------ expanded
void Island::DrawExpanded(int page, float ox, float oy) {
    g_.Text(NowTime(), R(ox + 24, oy + 11, ox + 140, oy + 30), Font::Clock, col::Text);
    g_.Text(NowDate(), R(ox + 24, oy + 29, ox + 150, oy + 44), Font::Small, pal_.sub);

    const wchar_t icons[PageCount] = {glyph::Home, glyph::Apps, glyph::Code, glyph::Tools, 0, glyph::Timer, glyph::Settings};
    int shown = 0, slot = 0;
    for (int p = 0; p < PageCount; ++p) shown += PageShown(p);
    const float tw = 34, gap = 4, x0 = ox + kExpW / 2 - (shown * tw + (shown - 1) * gap) / 2;
    for (int p = 0; p < PageCount; ++p) {
        if (!PageShown(p)) continue;
        const float tx = x0 + slot++ * (tw + gap);
        D2D1_RECT_F r = R(tx, oy + 12, tx + tw, oy + 40);
        if (p == page) g_.FillRRect(r, 11, pal_.card2);
        else if (Hot(H_Tab, p)) g_.FillRRect(r, 11, pal_.card);
        float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
        if (p == PClaude) DrawRobot(cx, cy + 1, 0.62f);
        else g_.Glyph(icons[p], cx, cy, Font::Icon14, p == page ? col::Text : pal_.sub);
        if (p == PClaude && claude_.Attention()) g_.FillCircle(r.right - 5, r.top + 5, 3.5f, col::Orange);
        AddHit(r, H_Tab, p);
    }
    DrawBattery(ox + kExpW - 22, oy + 26);

    switch (page) {
        case PHome: DrawHome(ox, oy); break;
        case PApps: DrawApps(ox, oy); break;
#ifdef WINISLAND_DEV
        case PClaude: DrawClaude(ox, oy); break;
        case PDev: DrawDev(ox, oy); break;
#endif
        case PTools: DrawTools(ox, oy); break;
        case PTimer: DrawTimer(ox, oy); break;
        default: DrawSettings(ox, oy); break;
    }
}

void Island::DrawHome(float ox, float oy) {
    const float xl = ox + 16, xr = ox + kExpW - 16;
    // ---- now playing
    float y0 = oy + 52;
    D2D1_RECT_F art = R(xl, y0, xl + 72, y0 + 72);
    if (mi_.has && artBmp_)  // soft glow of the artwork colour behind the cover
        g_.FillRRect(R(art.left - 3, art.top - 3, art.right + 3, art.bottom + 3), 17, Rgb(mi_.artColor, 0.22f));
    if (mi_.has) DrawArt(art, 14);
    else {
        g_.FillRRect(art, 14, pal_.card2);
        g_.Glyph(glyph::Music, xl + 36, y0 + 36, Font::Icon24, pal_.sub);
    }
    float tx = xl + 86, tr = xr - 124;
    if (mi_.has) {
        g_.Text(mi_.title, R(tx, y0 + 1, tr, y0 + 21), Font::Title, col::Text);
        g_.Text(mi_.artist, R(tx, y0 + 22, tr, y0 + 40), Font::Body, pal_.sub);
        g_.Text(mi_.app, R(tx, y0 + 40, tr, y0 + 55), Font::Small, pal_.dim);
        AddHit(art, H_MediaFocus);
        RoundButton(H_MediaPrev, 0, xr - 100, y0 + 22, 17, glyph::Prev, Font::Icon14, true, false);
        RoundButton(H_MediaPlay, 0, xr - 60, y0 + 22, 21, mi_.playing ? glyph::Pause : glyph::Play, Font::Icon16, true, true);
        RoundButton(H_MediaNext, 0, xr - 20, y0 + 22, 17, glyph::Next, Font::Icon14, true, false);
        if (mi_.durSec > 1) {
            double pos = mi_.Position();
            float f = (float)std::clamp(pos / mi_.durSec, 0.0, 1.0);
            bool hot = Hot(H_Seek);
            float th = hot ? 3.f : 2.f;
            seekBar_ = R(tx, y0 + 62 - th, xr, y0 + 62 + th);
            g_.FillRRect(seekBar_, th, pal_.card3);
            g_.FillRRect(R(tx, seekBar_.top, tx + std::max(4.f, (xr - tx) * f), seekBar_.bottom), th, col::Text);
            if (hot) g_.FillCircle(tx + (xr - tx) * f, y0 + 62, 6, col::White);
            g_.Text(Mmss((int)pos), R(tx, y0 + 67, tx + 80, y0 + 81), Font::Small, pal_.sub);
            g_.Text(Mmss((int)mi_.durSec), R(xr - 80, y0 + 67, xr, y0 + 81), Font::Small, pal_.sub, Align::Right);
            if (mi_.canSeek) AddHit(R(tx, y0 + 54, xr, y0 + 70), H_Seek);
        }
    } else {
        g_.Text(L"Nothing playing", R(tx, y0 + 14, xr, y0 + 34), Font::Title, col::Text);
        g_.Text(L"Play music or a video in Spotify, YouTube or any app", R(tx, y0 + 36, xr, y0 + 54), Font::Small, pal_.sub);
    }

    // ---- quick toggles
    float y1 = y0 + 90, tw = (xr - xl - 24) / 4;
    std::wstring net = radios_.NetworkName();
    int wifi = radios_.WifiState(), bt = radios_.BtState();
    std::wstring btState = bt < 0 ? L"Unavailable" : bt ? L"On" : L"Off";
    {
        std::lock_guard lk(devMx_);
        if (bt == 1 && !btBatt_.empty()) btState = btBatt_[0].name + L" · " + std::to_wstring(btBatt_[0].percent) + L"%";
    }
    struct Tile { int id; wchar_t g; const wchar_t* label; std::wstring state; bool active; D2D1_COLOR_F on; };
    Tile tiles[4] = {
        {H_Wifi, glyph::Wifi, L"Wi-Fi", wifi < 0 ? L"Unavailable" : wifi ? (net.empty() || net == L"Ethernet" ? L"On" : net) : L"Off", wifi == 1, col::Blue},
        {H_Bt, glyph::Bt, L"Bluetooth", btState, bt == 1, col::Blue},
        {H_Mic, glyph::Mic, L"Mic", !audio_.HasMic() ? L"No mic" : audio_.MicMuted() ? L"Muted" : L"On", audio_.MicMuted(), col::Red},
        {H_Shot, glyph::Camera, L"Snip", L"Screenshot", false, col::Blue},
    };
    for (int i = 0; i < 4; ++i) {
        auto& t = tiles[i];
        D2D1_RECT_F r = R(xl + i * (tw + 8), y1, xl + i * (tw + 8) + tw, y1 + 50);
        if (i == 3) {  // two small buttons: screenshot | copy text from screenshot
            float hw = (tw - 6) / 2;
            D2D1_RECT_F a = R(r.left, r.top, r.left + hw, r.bottom), b = R(r.right - hw, r.top, r.right, r.bottom);
            Card(a, 16, Hot(H_Shot));
            Card(b, 16, Hot(H_CopyText));
            g_.Glyph(glyph::Camera, (a.left + a.right) / 2, y1 + 18, Font::Icon16, col::Text);
            g_.Text(L"Snip", R(a.left, y1 + 28, a.right, y1 + 44), Font::Small, pal_.sub, Align::Center);
            g_.Text(L"Aa", R(b.left, y1 + 7, b.right, y1 + 29), Font::Title, col::Text, Align::Center);
            g_.Text(L"Copy text", R(b.left, y1 + 28, b.right, y1 + 44), Font::Small, pal_.sub, Align::Center);
            AddHit(a, H_Shot);
            AddHit(b, H_CopyText);
            continue;
        }
        if (t.active) {
            g_.FillRRect(r, 16, WithA(t.on, cfg_.s.glass ? 0.85f : 1.f));
            if (cfg_.s.glass) g_.StrokeRRect(r, 16, Rgb(0xffffff, 0.18f), 1.f);
        } else {
            Card(r, 16, Hot(t.id));
        }
        g_.Glyph(t.g, r.left + 20, y1 + 25, Font::Icon16, t.active ? col::White : col::Text);
        g_.Text(t.label, R(r.left + 38, y1 + 8, r.right - 6, y1 + 25), Font::BodyBold, t.active ? col::White : col::Text);
        g_.Text(t.state, R(r.left + 38, y1 + 25, r.right - 6, y1 + 42), Font::Small, t.active ? WithA(col::White, 0.85f) : pal_.sub);
        AddHit(r, t.id);
    }

    // ---- sliders
    float y2 = y1 + 60;
    for (int s = 0; s < 2; ++s) {
        float y = y2 + s * 34;
        bool vol = s == 0;
        float f = vol ? audio_.Volume() : brightness_ / 100.f;
        bool avail = vol || brightness_ >= 0;
        wchar_t gl = vol ? (audio_.Muted() || audio_.Volume() < 0.005f ? glyph::Mute : glyph::Volume) : glyph::Bright;
        if (vol) RoundButton(H_VolIcon, 0, xl + 13, y + 14, 14, gl, Font::Icon14, true, false);
        else g_.Glyph(gl, xl + 13, y + 14, Font::Icon14, col::Text);
        D2D1_RECT_F tr2 = R(xl + 34, y + 2, xr, y + 26);
        slider_[s] = tr2;
        g_.FillRRect(tr2, 12, pal_.card2);
        if (avail) {
            float fill = (vol && audio_.Muted()) ? 0.f : std::clamp(f, 0.f, 1.f);
            float fw = 24 + (tr2.right - tr2.left - 24) * fill;
            g_.FillRRect(R(tr2.left, tr2.top, tr2.left + fw, tr2.bottom), 12, (vol && audio_.Muted()) ? pal_.card3 : col::Text);
            std::wstring label = (vol && audio_.Muted()) ? L"Muted" : Pct(f);
            g_.Text(label, R(tr2.right - 60, tr2.top, tr2.right - 12, tr2.bottom), Font::Small, fill > 0.86f ? col::Bg : pal_.sub,
                    Align::Right);
            AddHit(tr2, vol ? H_VolSlider : H_BriSlider);
        } else {
            g_.Text(L"Brightness control not available", tr2, Font::Small, pal_.dim, Align::Center);
        }
    }

    // ---- performance mode (Windows power mode + ASUS profile) and dark / light
    float yp = y2 + 70;
    {
        const wchar_t* modes[4] = {L"Silent", L"Balanced", L"Performance", L"Turbo"};
        const D2D1_COLOR_F mc[4] = {col::Green, col::Blue, col::Orange, col::Red};
        float segW = xr - xl - 118, sw = segW / 4;
        D2D1_RECT_F seg = R(xl, yp, xl + segW, yp + 32);
        Card(seg, 16);
        for (int m = 0; m < 4; ++m) {
            D2D1_RECT_F h = R(seg.left + m * sw + 3, yp + 3, seg.left + (m + 1) * sw - 3, yp + 29);
            bool enabled = m < 3 || asus_;
            bool sel = perfMode_ == m;
            if (sel) g_.FillRRect(h, 13, WithA(mc[m], 0.85f));
            else if (enabled && Hot(H_PowerMode, m)) g_.FillRRect(h, 13, pal_.card2);
            g_.Text(modes[m], h, Font::Small, sel ? col::White : enabled ? col::Text : pal_.dim, Align::Center);
            if (enabled) AddHit(h, H_PowerMode, m);
        }
        D2D1_RECT_F dk = R(xr - 110, yp, xr, yp + 32);
        Card(dk, 16, Hot(H_DarkMode));
        g_.Glyph(darkMode_ ? glyph::Moon : glyph::Bright, dk.left + 16, yp + 16, Font::Icon14, col::Text);
        g_.Text(darkMode_ ? L"Dark" : L"Light", R(dk.left + 30, yp, dk.right - 44, yp + 32), Font::Small, col::Text);
        D2D1_RECT_F tg = R(dk.right - 42, yp + 7, dk.right - 10, yp + 25);
        g_.FillRRect(tg, 9, darkMode_ ? col::Purple : pal_.card3);
        g_.FillCircle(darkMode_ ? tg.right - 9 : tg.left + 9, yp + 16, 7, col::White);
        AddHit(dk, H_DarkMode);
    }

    // ---- stats
    float y3 = yp + 42, cw = (xr - xl - 32) / 5;
    StatsSnap st = stats_.Snapshot();
    struct StatCard { const wchar_t* label; std::wstring value, sub; float frac; D2D1_COLOR_F c; int hit; };
    std::wstring diskSub, diskVal = L"—";
    float diskFrac = 0;
    if (!st.disks.empty()) {
        auto& d = st.disks[diskIdx_ % st.disks.size()];
        diskFrac = (float)(1 - d.freeGB / d.totalGB);
        diskVal = Pct(diskFrac);
        wchar_t b[48];
        swprintf_s(b, L"%c: %.0f GB free", d.letter, d.freeGB);
        diskSub = b;
    }
    wchar_t ramSub[48];
    swprintf_s(ramSub, L"%.1f / %.0f GB", st.ramUsedGB, st.ramTotalGB);
    StatCard cards[5] = {
        {L"CPU", Pct(st.cpu), L"Processor", st.cpu, col::Blue, 0},
        {L"Memory", Pct(st.ram), ramSub, st.ram, col::Purple, 0},
        {L"GPU", st.gpu < 0 ? L"—" : Pct(st.gpu), L"Graphics", std::max(0.f, st.gpu), col::Teal, 0},
        {L"Disk", diskVal, diskSub, diskFrac, col::Orange, H_StatDisk},
        {L"Network", L"↓ " + Bytes(st.netDown), L"↑ " + Bytes(st.netUp) + L"/s", -1, col::Green, 0},
    };
    for (int i = 0; i < 5; ++i) {
        auto& c = cards[i];
        float x = xl + i * (cw + 8);
        D2D1_RECT_F r = R(x, y3, x + cw, y3 + 70);
        Card(r, 14, c.hit && Hot(c.hit));
        g_.Text(c.label, R(x + 10, y3 + 7, x + cw - 6, y3 + 21), Font::Small, pal_.sub);
        g_.Text(c.value, R(x + 10, y3 + 21, x + cw - 4, y3 + 43), i == 4 ? Font::BodyBold : Font::Title, col::Text);
        g_.Text(c.sub, R(x + 10, y3 + 42, x + cw - 4, y3 + 56), Font::Small, pal_.dim);
        if (c.frac >= 0) {
            g_.FillRRect(R(x + 10, y3 + 60, x + cw - 10, y3 + 63), 1.5f, pal_.card3);
            g_.FillRRect(R(x + 10, y3 + 60, x + 10 + std::max(3.f, (cw - 20) * std::clamp(c.frac, 0.f, 1.f)), y3 + 63), 1.5f, c.c);
        }
        if (c.hit) AddHit(r, c.hit);
    }
}

void Island::DrawApps(float ox, float oy) {
    const float xl = ox + 16, xr = ox + kExpW - 16, tw = (xr - xl) / 6;
    g_.Text(L"Apps", R(xl, oy + 52, xl + 100, oy + 68), Font::Small, pal_.sub);
    g_.Text(L"Drop an app on the island or press +", R(xl + 100, oy + 52, xr, oy + 68), Font::Small, pal_.dim, Align::Right);
    int n = (int)std::min<size_t>(apps_.size(), 17);
    int total = n + 1;
    for (int i = 0; i < total; ++i) {
        float x = xl + (i % 6) * tw, ty = oy + 70 + (i / 6) * 76;
        D2D1_RECT_F tile = R(x + 2, ty, x + tw - 2, ty + 72);
        bool add = i == n;
        if (Hot(add ? H_AppAdd : H_App, add ? 0 : i)) Card(tile, 14, true);
        if (!add) {
            DrawItemIcon(apps_[i], R(x + tw / 2 - 20, ty + 8, x + tw / 2 + 20, ty + 48));
            g_.Text(apps_[i].name, R(x + 4, ty + 52, x + tw - 4, ty + 68), Font::Small, col::Text, Align::Center);
            AddHit(tile, H_App, i);
        } else {
            g_.FillCircle(x + tw / 2, ty + 28, 20, pal_.card2);
            g_.Glyph(glyph::Add, x + tw / 2, ty + 28, Font::Icon16, pal_.sub);
            g_.Text(L"Add", R(x + 4, ty + 52, x + tw - 4, ty + 68), Font::Small, pal_.sub, Align::Center);
            AddHit(tile, H_AppAdd);
        }
    }
    int rows = std::clamp((total + 5) / 6, 1, 3);
    float ys = oy + 70 + rows * 76 + 6;
    g_.Text(L"Shelf", R(xl, ys, xl + 100, ys + 16), Font::Small, pal_.sub);
    if (!shelf_.empty()) {
        D2D1_RECT_F cr = R(xr - 60, ys - 2, xr, ys + 18);
        g_.Text(L"Clear", cr, Font::Small, Hot(H_ShelfClear) ? col::Text : col::Blue, Align::Right);
        AddHit(cr, H_ShelfClear);
    }
    D2D1_RECT_F area = R(xl, ys + 18, xr, ys + 94);
    Card(area, 16);
    if (shelf_.empty()) {
        g_.Glyph(glyph::Folder, xl + 30, ys + 56, Font::Icon16, pal_.dim);
        g_.Text(L"Drag files onto the island to keep them here", R(xl + 48, ys + 18, xr - 12, ys + 94), Font::Small, pal_.dim);
    } else {
        for (int j = 0; j < (int)shelf_.size() && j < 6; ++j) {
            float x = xl + j * tw;
            D2D1_RECT_F tile = R(x + 4, ys + 22, x + tw - 4, ys + 90);
            if (Hot(H_Shelf, j)) g_.FillRRect(tile, 12, pal_.card2);
            DrawItemIcon(shelf_[j], R(x + tw / 2 - 16, ys + 28, x + tw / 2 + 16, ys + 60));
            g_.Text(shelf_[j].name, R(x + 6, ys + 64, x + tw - 6, ys + 82), Font::Small, col::Text, Align::Center);
            AddHit(tile, H_Shelf, j);
        }
    }
}

void Island::DrawClaude(float ox, float oy) {
    const float xl = ox + 16, xr = ox + kExpW - 16;
    auto& v = claudeView_;
    ClaudeLimits lim = claude_.Limits();
    int64_t nowUnix = ClaudeNowUnix();

    // ---- plan limits (from the Claude Code status line)
    float y0 = oy + 52;
    if (lim.Has()) {
        float cw = (xr - xl - 8) / 2;
        struct L { const wchar_t* label; double pct; int64_t reset; bool week; } rows[2] = {
            {L"Current session · 5 hours", lim.five, lim.fiveReset, false},
            {L"This week", lim.week, lim.weekReset, true},
        };
        for (int i = 0; i < 2; ++i) {
            float x = xl + i * (cw + 8);
            D2D1_RECT_F r = R(x, y0, x + cw, y0 + 74);
            Card(r, 16, Hot(H_OpenClaude, 10 + i));
            AddHit(r, H_OpenClaude, 10 + i);
            double pct = rows[i].pct;
            bool expired = rows[i].reset > 0 && rows[i].reset <= nowUnix;
            if (expired) pct = 0;
            g_.Text(rows[i].label, R(x + 12, y0 + 8, x + cw - 10, y0 + 22), Font::Small, pal_.sub);
            wchar_t b[16];
            if (pct >= 0) swprintf_s(b, L"%.0f%%", pct);
            else wcscpy_s(b, L"—");
            g_.Text(b, R(x + 12, y0 + 22, x + 90, y0 + 48), Font::Big, pct >= 0 ? UsageColor(pct) : col::Text);
            std::wstring when, at;
            if (expired) when = L"Window reset";
            else ClaudeResetLines(rows[i].reset, when, at);
            g_.Text(when, R(x + 84, y0 + 22, x + cw - 12, y0 + 36), Font::Small, pal_.sub, Align::Right);
            g_.Text(at, R(x + 84, y0 + 36, x + cw - 12, y0 + 50), Font::Small, pal_.dim, Align::Right);
            float f = (float)std::clamp(std::max(0.0, pct) / 100.0, 0.0, 1.0);
            g_.FillRRect(R(x + 12, y0 + 56, x + cw - 12, y0 + 62), 3, pal_.card3);
            if (f > 0) g_.FillRRect(R(x + 12, y0 + 56, x + 12 + std::max(6.f, (cw - 24) * f), y0 + 62), 3, UsageColor(pct));
        }
    } else {
        D2D1_RECT_F r = R(xl, y0, xr, y0 + 74);
        Card(r, 16, Hot(H_OpenClaude, 20));
        AddHit(r, H_OpenClaude, 20);
        g_.Text(L"Plan limits", R(xl + 14, y0 + 12, xr - 14, y0 + 30), Font::BodyBold, col::Text);
        g_.Text(L"View usage  ↗", R(xr - 140, y0 + 12, xr - 14, y0 + 30), Font::Small, col::Coral, Align::Right);
        const wchar_t* msg = !hooks_ ? L"Connect Claude Code below to see your 5-hour and weekly limits here"
                           : statusLine_ == 2 ? L"You already use your own status line, so limits can't be read"
                                              : L"Claude Code reports limits from terminal sessions. The desktop app doesn't share them";
        g_.Text(msg, R(xl + 14, y0 + 34, xr - 14, y0 + 52), Font::Small, pal_.sub);
    }

    // ---- token counts (from local transcripts)
    float y1 = y0 + 84, cw3 = (xr - xl - 16) / 3;
    wchar_t sub2[48];
    swprintf_s(sub2, L"%u msgs", v.msgs5h);
    struct C { const wchar_t* label; std::wstring value, sub; } cards[3] = {
        {L"Tokens today", FormatCount((double)v.todayIn + v.todayOut + v.todayCacheWrite), L""},
        {L"Last 5 hours", FormatCount((double)v.win5h), sub2},
        {L"Cache reads", FormatCount((double)v.todayCacheRead), v.model},
    };
    for (int i = 0; i < 3; ++i) {
        float x = xl + i * (cw3 + 8);
        Card(R(x, y1, x + cw3, y1 + 52), 14);
        g_.Text(cards[i].label, R(x + 12, y1 + 7, x + cw3 - 8, y1 + 21), Font::Small, pal_.sub);
        g_.Text(cards[i].value, R(x + 12, y1 + 21, x + cw3 - 8, y1 + 45), Font::Title, i == 0 ? col::Coral : col::Text);
        g_.Text(cards[i].sub, R(x + 60, y1 + 25, x + cw3 - 10, y1 + 43), Font::Small, pal_.dim, Align::Right);
    }

    // ---- sessions
    float y2 = y1 + 62;
    g_.Text(L"Sessions", R(xl, y2, xl + 120, y2 + 16), Font::Small, pal_.sub);
    D2D1_RECT_F open = R(xr - 110, y2 - 2, xr, y2 + 18);
    g_.Text(L"Open Claude  ↗", open, Font::Small, Hot(H_OpenClaude, 0) ? col::Text : col::Coral, Align::Right);
    AddHit(open, H_OpenClaude, 0);
    int rows = (int)std::min<size_t>(v.sessions.size(), 4);
    if (rows == 0) {
        D2D1_RECT_F r = R(xl, y2 + 18, xr, y2 + 54);
        Card(r, 12);
        g_.Text(v.found ? L"No Claude Code sessions in the last 3 hours" : L"Claude Code data not found (~/.claude)", r, Font::Small,
                pal_.dim, Align::Center);
    }
    for (int i = 0; i < rows; ++i) {
        auto& s = v.sessions[i];
        float ry = y2 + 18 + i * 42;
        D2D1_RECT_F rr = R(xl, ry, xr, ry + 36);
        Card(rr, 12, Hot(H_OpenClaude, 1 + i));
        AddHit(rr, H_OpenClaude, 1 + i);
        D2D1_COLOR_F dot = s.status == CS_Waiting ? col::Orange : s.status == CS_Working ? col::Coral
                         : s.status == CS_Done ? col::Green : pal_.dim;
        float dr = s.status == CS_Waiting ? 4.f * (0.7f + 0.3f * sinf(vizPhase_ * 5.f)) : 4.f;
        g_.FillCircle(xl + 16, ry + 18, dr, dot);
        g_.Text(s.project.empty() ? L"Session" : s.project, R(xl + 30, ry + 3, xr - 110, ry + 19), Font::BodyBold, col::Text);
        std::wstring stt = s.status == CS_Waiting ? (s.note.empty() ? L"Needs your input" : s.note)
                         : s.status == CS_Working ? L"Working…"
                         : s.status == CS_Done ? L"Finished · " + FormatAgo(s.last)
                                               : L"Idle · " + FormatAgo(s.last);
        g_.Text(stt, R(xl + 30, ry + 18, xr - 110, ry + 33), Font::Small, s.status == CS_Waiting ? col::Orange : pal_.sub);
        if (s.tokens) g_.Text(FormatCount((double)s.tokens) + L" tokens", R(xr - 110, ry, xr - 12, ry + 36), Font::Small, pal_.sub, Align::Right);
    }
    float y3 = y2 + 18 + std::max(rows, 1) * 42 + 2;
    bool showStatus = !status_.empty() && GetTickCount64() < statusUntil_;
    if (!hooks_) {
        D2D1_RECT_F br = R(xl, y3, xr, y3 + 32);
        g_.FillRRect(br, 12, WithA(col::Coral, Hot(H_ClaudeConnect) ? 0.34f : 0.22f));
        g_.Text(showStatus ? status_ : L"Connect Claude Code for live alerts & plan limits", br, Font::BodyBold, col::Coral, Align::Center);
        AddHit(br, H_ClaudeConnect);
    } else if (showStatus) {
        g_.Text(status_, R(xl, y3 - 4, xr, y3 + 10), Font::Small, col::Orange, Align::Center);
    }
}

void Island::DrawDev(float ox, float oy) {
    const float xl = ox + 16, xr = ox + kExpW - 16;
    std::vector<DevServer> sv;
    std::vector<DevProject> pj;
    {
        std::lock_guard lk(devMx_);
        sv = servers_;
        pj = projects_;
    }
    // ---- running dev servers (anything listening locally from node, python, dotnet... or your own builds)
    float y = oy + 52;
    g_.Text(L"Running dev servers", R(xl, y, xl + 220, y + 16), Font::Small, pal_.sub);
    if (!status_.empty() && GetTickCount64() < statusUntil_) g_.Text(status_, R(xl + 150, y, xr, y + 16), Font::Small, col::Green, Align::Right);
    else if (!sv.empty()) g_.Text(std::to_wstring(sv.size()) + L" running", R(xr - 120, y, xr, y + 16), Font::Small, col::Green, Align::Right);
    y += 18;
    int n = (int)std::min<size_t>(sv.size(), 6);
    if (n == 0) {
        D2D1_RECT_F r = R(xl, y, xr, y + 34);
        Card(r, 12);
        g_.Text(L"No dev servers running \u00B7 start one and it shows up here", r, Font::Small, pal_.dim, Align::Center);
        y += 40;
    } else {
        float cw = (xr - xl - 8) / 2;
        for (int i = 0; i < n; ++i) {
            float x = xl + (i % 2) * (cw + 8), ty = y + (i / 2) * 40;
            D2D1_RECT_F r = R(x, ty, x + cw, ty + 34);
            Card(r, 12, Hot(H_Server, i));
            g_.FillCircle(x + 14, ty + 17, 3.5f, col::Green);
            std::wstring port = L":" + std::to_wstring(sv[i].port);
            float pwid = g_.TextWidth(port, Font::BodyBold);
            g_.Text(port, R(x + 26, ty, x + 26 + pwid + 2, ty + 34), Font::BodyBold, col::Text);
            g_.Text(sv[i].proc, R(x + 32 + pwid, ty, x + cw - 56, ty + 34), Font::Small, pal_.sub);
            g_.Glyph(glyph::Open, x + cw - 44, ty + 17, Font::Icon12, pal_.sub);
            AddHit(r, H_Server, i);
            bool hs = Hot(H_ServerStop, i);
            g_.FillCircle(x + cw - 17, ty + 17, 11, WithA(col::Red, hs ? 0.45f : 0.22f));
            g_.Glyph(glyph::Stop, x + cw - 17, ty + 17, Font::Icon12, hs ? col::White : col::Red);
            AddHit(R(x + cw - 30, ty + 4, x + cw - 4, ty + 30), H_ServerStop, i);
        }
        y += ((n + 1) / 2) * 40;
    }

    // ---- repositories: everything on this PC + your GitHub repos (scroll with the mouse wheel)
    y += 8;
    int local = (int)std::count_if(pj.begin(), pj.end(), [](auto& p) { return !p.remoteOnly; });
    g_.Text(L"Repositories \u00B7 " + std::to_wstring(pj.size()), R(xl, y, xl + 200, y + 16), Font::Small, pal_.sub);
    std::wstring hint = tools::HasGh() ? std::to_wstring(local) + L" on this PC \u00B7 " + std::to_wstring(pj.size() - local) + L" only on GitHub"
                                       : L"install GitHub CLI for private repos & CI";
    g_.Text(hint, R(xl + 160, y, xr, y + 16), Font::Small, pal_.dim, Align::Right);
    y += 18;
    float listBottom = oy + PageHeight(PDev) - 12;
    devList_ = R(xl, y, xr + 8, listBottom);
    const float rowH = 42;
    float contentH = std::max<size_t>(pj.size(), 1) * rowH - 6;
    float maxScroll = std::max(0.f, contentH - (listBottom - y));
    devScroll_ = std::clamp(devScroll_, 0.f, maxScroll);
    if (pj.empty()) {
        D2D1_RECT_F r = R(xl, y, xr, y + 36);
        Card(r, 12);
        g_.Text(L"No git repositories found yet", r, Font::Small, pal_.dim, Align::Center);
        return;
    }
    g_.PushClip(R(xl - 2, y, xr + 2, listBottom), 0);
    for (int i = 0; i < (int)pj.size(); ++i) {
        float ry = y + i * rowH - devScroll_;
        if (ry + rowH < y || ry > listBottom) continue;
        auto& p = pj[i];
        D2D1_RECT_F r = R(xl, ry, xr, ry + 36);
        Card(r, 12, Hot(H_Project, i));
        g_.Glyph(glyph::Code, xl + 18, ry + 18, Font::Icon14, p.remoteOnly ? pal_.dim : col::Blue);
        g_.Text(p.name, R(xl + 36, ry + 3, xr - 150, ry + 19), Font::BodyBold, p.remoteOnly ? pal_.sub : col::Text);
        bool hasCi = !p.github.empty() && ci_.count(p.github) && !p.remoteOnly;
        std::wstring sub = p.remoteOnly ? L"github.com/" + p.github : ShortPath(p.path);
        g_.Text(sub, R(xl + 36, ry + 18, hasCi ? xr - 270 : xr - 150, ry + 33), Font::Small, pal_.dim);
        if (p.remoteOnly) {
            g_.Text(p.isPrivate ? L"private \u00B7 on GitHub" : L"on GitHub", R(xr - 150, ry + 3, xr - 12, ry + 19), Font::Small, pal_.sub, Align::Right);
            g_.Text(L"not on this PC", R(xr - 150, ry + 18, xr - 12, ry + 33), Font::Small, pal_.dim, Align::Right);
        } else if (p.git) {
            std::wstring br = p.branch.empty() ? L"git" : p.branch;
            if (p.ahead) br += L"  \u2191" + std::to_wstring(p.ahead);
            if (p.behind) br += L"  \u2193" + std::to_wstring(p.behind);
            g_.Text(br, R(xr - 150, ry + 3, xr - 12, ry + 19), Font::Small, pal_.sub, Align::Right);
            if (p.changed > 0)
                g_.Text(std::to_wstring(p.changed) + (p.changed == 1 ? L" change" : L" changes"), R(xr - 150, ry + 18, xr - 12, ry + 33),
                        Font::Small, col::Orange, Align::Right);
            else if (p.changed == 0)
                g_.Text(L"clean", R(xr - 150, ry + 18, xr - 12, ry + 33), Font::Small, col::Green, Align::Right);
        } else {
            g_.Text(L"not a git repo", R(xr - 150, ry, xr - 12, ry + 36), Font::Small, pal_.dim, Align::Right);
        }
        // hit area limited to the visible part of the list
        D2D1_RECT_F vis = R(r.left, std::max(r.top, y), r.right, std::min(r.bottom, listBottom));
        if (vis.bottom > vis.top + 6) AddHit(vis, H_Project, i);
        if (hasCi) {
            auto& run = ci_[p.github];
            std::wstring t;
            D2D1_COLOR_F c = pal_.dim;
            if (!run.ok) t = run.error;
            else if (!run.id) t = L"no CI runs";
            else if (run.running) { t = L"\u25CF CI running"; c = col::Yellow; }
            else if (run.conclusion == L"success") { t = L"\u2713 CI passed"; c = col::Green; }
            else if (run.conclusion == L"failure") { t = L"\u2717 CI failed"; c = col::Red; }
            else t = L"CI " + run.conclusion;
            D2D1_RECT_F cr = R(xr - 265, ry + 18, xr - 80, ry + 33);
            g_.Text(t, cr, Font::Small, c, Align::Right);
            if (!run.url.empty() && cr.top >= y && cr.bottom <= listBottom) AddHit(cr, H_CiOpen, i);
        }
    }
    g_.PopClip();
    if (maxScroll > 0) {  // scroll bar
        float trackH = listBottom - y, thumb = std::max(24.f, trackH * trackH / (contentH));
        float ty = y + (trackH - thumb) * (devScroll_ / maxScroll);
        g_.FillRRect(R(xr + 4, y, xr + 7, listBottom), 1.5f, pal_.card);
        g_.FillRRect(R(xr + 4, ty, xr + 7, ty + thumb), 1.5f, pal_.card3);
    }
}

// Tools: laptop (battery, recording, focus), and in the dev edition Flutter & Android, clipboard converters
// and the responsive preview
void Island::DrawTools(float ox, float oy) {
    const float xl = ox + 16, xr = ox + kExpW - 16;
    tools::BatteryHealth bh;
    {
        std::lock_guard lk(devMx_);
        bh = health_;
    }
    auto chip = [&](D2D1_RECT_F r, const std::wstring& text, int id, int arg, bool enabled, D2D1_COLOR_F accent) {
        bool hot = enabled && Hot(id, arg);
        g_.FillRRect(r, (r.bottom - r.top) / 2, enabled ? WithA(accent, hot ? 0.42f : 0.24f) : pal_.card);
        g_.Text(text, r, Font::Small, enabled ? col::Text : pal_.dim, Align::Center);
        if (enabled) AddHit(r, id, arg);
    };

    float y = oy + 52;
#ifdef WINISLAND_DEV
    std::vector<tools::AndroidDevice> devs;
    std::vector<std::wstring> avds;
    std::wstring fdir;
    std::vector<DevServer> sv;
    {
        std::lock_guard lk(devMx_);
        devs = devices_;
        avds = avds_;
        fdir = flutterDir_;
        sv = servers_;
    }
    // ---- Flutter & Android
    g_.Text(L"Flutter & Android", R(xl, y, xl + 200, y + 16), Font::Small, pal_.sub);
    std::wstring proj = fdir.empty() ? L"no Flutter project open" : L"project: " + fdir.substr(fdir.find_last_of(L'\\') + 1);
    g_.Text(proj, R(xl + 200, y, xr, y + 16), Font::Small, pal_.dim, Align::Right);
    y += 18;
    D2D1_RECT_F dc = R(xl, y, xr - 228, y + 40);
    Card(dc, 14);
    g_.Glyph(glyph::Phone, xl + 18, y + 20, Font::Icon16, devs.empty() ? pal_.dim : col::Green);
    std::wstring dtext;
    if (devs.empty()) dtext = tools::AndroidSdk().empty() ? L"Android SDK not found" : L"No phone or emulator connected";
    else {
        for (size_t i = 0; i < devs.size() && i < 2; ++i) {
            if (i) dtext += L"  ·  ";
            dtext += devs[i].name + (devs[i].state == L"device" ? L"" : L" (" + devs[i].state + L")");
        }
    }
    g_.Text(dtext, R(xl + 34, y, dc.right - 8, y + 40), Font::Small, devs.empty() ? pal_.sub : col::Text);
    bool emuRunning = std::any_of(devs.begin(), devs.end(), [](auto& d) { return d.emulator; });
    chip(R(xr - 220, y + 4, xr - 112, y + 36), emuRunning ? L"Emulator on" : L"Start emulator", H_Emulator, 0, !avds.empty() && !emuRunning, col::Green);
    chip(R(xr - 106, y + 4, xr, y + 36), L"flutter run", H_FlutterRun, 0, !fdir.empty(), col::Blue);
    y += 48;

    // ---- clipboard converters
    g_.Text(L"Clipboard", R(xl, y, xl + 120, y + 16), Font::Small, pal_.sub);
    if (!status_.empty() && GetTickCount64() < statusUntil_) g_.Text(status_, R(xl + 120, y, xr, y + 16), Font::Small, col::Green, Align::Right);
    y += 18;
    D2D1_RECT_F pc = R(xl, y, xr, y + 34);
    Card(pc, 12);
    if (clip_.kind == tools::CK_Color) {
        g_.FillRRect(R(xl + 8, y + 7, xl + 28, y + 27), 6, Rgb(clip_.color));
        g_.StrokeRRect(R(xl + 8, y + 7, xl + 28, y + 27), 6, Rgb(0xffffff, 0.25f), 1);
    }
    g_.Text(clip_.kind == tools::CK_None ? L"Copy some JSON, a JWT, Base64, a color or any text to convert it" : clip_.preview,
            R(xl + (clip_.kind == tools::CK_Color ? 36 : 12), y, xr - 12, y + 34), Font::Small,
            clip_.kind == tools::CK_None ? pal_.dim : col::Text);
    y += 40;
    struct A { const wchar_t* label; int arg; };
    std::vector<std::pair<std::wstring, int>> acts;
    switch (clip_.kind) {
        case tools::CK_Json: acts = {{L"Format JSON", 1}, {L"Minify JSON", 2}}; break;
        case tools::CK_Jwt: acts = {{L"Decode JWT", 3}}; break;
        case tools::CK_Base64: acts = {{L"Decode Base64", 4}, {L"Encode Base64", 5}}; break;
        case tools::CK_Color: acts = {{clip_.hex, 7}, {clip_.rgb, 8}, {clip_.hsl, 9}}; break;
        case tools::CK_Text: acts = {{L"Encode Base64", 5}, {L"URL encode", 6}}; break;
        default: break;
    }
    if (acts.empty()) {
        g_.Text(L"Converted text is copied back to the clipboard", R(xl, y, xr, y + 30), Font::Small, pal_.dim, Align::Center);
    } else {
        float aw = (xr - xl - 8 * (acts.size() - 1)) / acts.size();
        for (size_t i = 0; i < acts.size(); ++i)
            chip(R(xl + i * (aw + 8), y, xl + i * (aw + 8) + aw, y + 30), acts[i].first, H_ClipAction, acts[i].second, true, col::Purple);
    }
    y += 40;

    // ---- web
    g_.Text(L"Web", R(xl, y, xl + 120, y + 16), Font::Small, pal_.sub);
    y += 18;
    sv.erase(std::remove_if(sv.begin(), sv.end(), [](auto& s) {
                 std::wstring p = ToLower(s.proc);
                 return p == L"ollama" || p == L"postgres" || p == L"mysqld" || p == L"redis-server" || p == L"mongod";
             }), sv.end());
    std::wstring prev = sv.empty() ? L"Responsive preview · start a dev server first"
                                   : L"Responsive preview of localhost:" + std::to_wstring(sv[0].port) + L"  (phone · tablet · laptop)";
    chip(R(xl, y, xr, y + 34), prev, H_Preview, 0, !sv.empty(), col::Teal);
    y += 44;
#else
    if (!status_.empty() && GetTickCount64() < statusUntil_) g_.Text(status_, R(xl + 60, y, xr - 138, y + 16), Font::Small, col::Green, Align::Right);
#endif

    // ---- laptop
    g_.Text(L"Laptop", R(xl, y, xl + 120, y + 16), Font::Small, pal_.sub);
    y += 18;
    D2D1_RECT_F hc = R(xl, y, xr - 138, y + 40);
    Card(hc, 14);
    g_.Glyph(glyph::Battery, xl + 18, y + 20, Font::Icon16, bh.ok ? (bh.healthPct >= 80 ? col::Green : col::Orange) : pal_.dim);
    std::wstring ht;
    if (bh.ok) {
        wchar_t b[128];
        swprintf_s(b, L"Battery health %d%%  ·  %.0f of %.0f Wh", bh.healthPct, bh.fullMWh / 1000.0, bh.designMWh / 1000.0);
        ht = b;
        if (bh.cycles) ht += L"  ·  " + std::to_wstring(bh.cycles) + L" cycles";
    } else {
        ht = L"Battery health not available";
    }
    g_.Text(ht, R(xl + 34, y, hc.right - 8, y + 40), Font::Small, col::Text);
    if (asus_) {  // ASUS battery charge limit, set directly (same as MyASUS "battery care")
        const int lims[3] = {60, 80, 100};
        for (int i = 0; i < 3; ++i) {
            D2D1_RECT_F r = R(xr - 130 + i * 44, y + 4, xr - 130 + i * 44 + 40, y + 36);
            bool sel = cfg_.s.chargeLimit == lims[i] || (cfg_.s.chargeLimit == 0 && lims[i] == 100);
            g_.FillRRect(r, 16, sel ? WithA(col::Green, 0.8f) : Hot(H_ChargeSet, lims[i]) ? pal_.card2 : pal_.card);
            g_.Text(std::to_wstring(lims[i]) + L"%", r, Font::Small, sel ? col::White : col::Text, Align::Center);
            AddHit(r, H_ChargeSet, lims[i]);
        }
        g_.Text(L"charge limit", R(xr - 130, y - 13, xr, y + 1), Font::Small, pal_.dim, Align::Center);
    } else {
        chip(R(xr - 130, y + 4, xr, y + 36), L"Charge limit ↗", H_ChargeLimit, 0, true, col::Green);
    }
    y += 46;
    float hw = (xr - xl - 8) / 2;
    chip(R(xl, y, xl + hw, y + 34), L"●  Record screen", H_Record, 0, true, col::Red);
    D2D1_RECT_F fr = R(xl + hw + 8, y, xr, y + 34);
    Card(fr, 17, Hot(H_Focus));
    bool foc = Focusing();
    g_.StrokeCircle(fr.left + 18, y + 17, 6, foc ? col::Purple : pal_.sub, 2);
    std::wstring ft = focusMissed_ > 0 ? L"Focus mode · " + std::to_wstring(focusMissed_) + L" waiting" : L"Focus mode (silence alerts)";
    g_.Text(ft, R(fr.left + 32, y, fr.right - 50, y + 34), Font::Small, col::Text);
    D2D1_RECT_F tg = R(fr.right - 46, y + 8, fr.right - 12, y + 26);
    g_.FillRRect(tg, 9, focus_ ? col::Purple : pal_.card3);
    g_.FillCircle(focus_ ? tg.right - 9 : tg.left + 9, y + 17, 7, col::White);
    AddHit(fr, H_Focus);
}

void Island::DrawTimer(float ox, float oy) {
    const float xl = ox + 16, xr = ox + kExpW - 16, cx = ox + kExpW / 2;
    D2D1_RECT_F seg = R(cx - 100, oy + 52, cx + 100, oy + 80);
    Card(seg, 14);
    for (int m = 0; m < 2; ++m) {
        D2D1_RECT_F h = R(seg.left + m * 100 + 2, seg.top + 2, seg.left + m * 100 + 98, seg.bottom - 2);
        if (tMode_ == m) g_.FillRRect(h, 12, pal_.card3);
        g_.Text(m ? L"Pomodoro" : L"Timer", h, Font::BodyBold, tMode_ == m ? col::Text : pal_.sub, Align::Center);
        AddHit(h, H_TimerMode, m);
    }
    int rem = TimerRemain();
    g_.Text(Mmss(rem), R(xl + 60, oy + 84, xr - 60, oy + 144), Font::Huge, tRunning_ ? col::Orange : col::Text, Align::Center);
    RoundButton(H_TimerAdj, -1, xl + 30, oy + 114, 18, glyph::Minus, Font::Icon14, !tRunning_, true);
    RoundButton(H_TimerAdj, 1, xr - 30, oy + 114, 18, glyph::Add, Font::Icon14, !tRunning_, true);
    std::wstring phase;
    if (tMode_ == 1) phase = (pomoPhase_ == 0 ? L"Focus · round " : L"Break · round ") + std::to_wstring(pomoRound_);
    else phase = tRunning_ ? L"Running" : tPaused_ ? L"Paused" : L"Use − / + or pick a preset";
    g_.Text(phase, R(xl, oy + 146, xr, oy + 162), Font::Small, pal_.sub, Align::Center);
    float f = tTotal_ > 0 ? 1.f - (float)rem / tTotal_ : 0;
    g_.FillRRect(R(xl + 60, oy + 168, xr - 60, oy + 172), 2, pal_.card2);
    if (f > 0) g_.FillRRect(R(xl + 60, oy + 168, xl + 60 + (xr - xl - 120) * f, oy + 172), 2, col::Orange);

    float py = oy + 182;
    if (tMode_ == 0) {
        const int mins[6] = {1, 5, 10, 15, 25, 45};
        float pw = (xr - xl - 40) / 6;
        for (int i = 0; i < 6; ++i) {
            D2D1_RECT_F r = R(xl + i * (pw + 8), py, xl + i * (pw + 8) + pw, py + 30);
            if (tTotal_ == mins[i] * 60) g_.FillRRect(r, 15, pal_.card3);
            else Card(r, 15, Hot(H_TimerPreset, mins[i]));
            g_.Text(std::to_wstring(mins[i]) + L" min", r, Font::Small, tRunning_ ? pal_.dim : col::Text, Align::Center);
            if (!tRunning_) AddHit(r, H_TimerPreset, mins[i]);
        }
    } else {
        const wchar_t* labels[3] = {L"25 / 5 min", L"50 / 10 min", L"15 / 3 min"};
        const int works[3] = {25, 50, 15};
        float pw = (xr - xl - 16) / 3;
        for (int i = 0; i < 3; ++i) {
            D2D1_RECT_F r = R(xl + i * (pw + 8), py, xl + i * (pw + 8) + pw, py + 30);
            if (cfg_.s.pomoWork == works[i]) g_.FillRRect(r, 15, pal_.card3);
            else Card(r, 15, Hot(H_TimerPreset, 100 + i));
            g_.Text(labels[i], r, Font::Small, tRunning_ ? pal_.dim : col::Text, Align::Center);
            if (!tRunning_) AddHit(r, H_TimerPreset, 100 + i);
        }
    }
    float by = oy + 224;
    D2D1_RECT_F sb = R(xl, by, cx - 5, by + 40), rb = R(cx + 5, by, xr, by + 40);
    D2D1_COLOR_F sc = tRunning_ ? col::Orange : col::Green;
    g_.FillRRect(sb, 20, Hot(H_TimerStart) ? WithA(sc, 0.85f) : sc);
    g_.Text(tRunning_ ? L"Pause" : tPaused_ ? L"Resume" : L"Start", sb, Font::BodyBold, col::Bg, Align::Center);
    AddHit(sb, H_TimerStart);
    Card(rb, 20, Hot(H_TimerReset));
    g_.Text(L"Reset", rb, Font::BodyBold, col::Text, Align::Center);
    AddHit(rb, H_TimerReset);
}

void Island::DrawSettings(float ox, float oy) {
    const float xl = ox + 16, xr = ox + kExpW - 16, cw = (xr - xl - 12) / 2;
    static const wchar_t* labels[TG_Count] = {
        L"Liquid glass", L"Now playing when closed", L"Music visualizer", L"Replace volume popup",
        L"Volume & brightness popup", L"Hide in fullscreen apps", L"Mic & camera dots", L"Battery alerts", L"Download alerts", L"Message alerts",
#ifdef WINISLAND_DEV
        L"Dev server alerts", L"Terminal command alerts", L"GitHub CI alerts", L"Claude finished alerts", L"Connect Claude Code",
#else
        L"", L"", L"", L"", L"",  // developer settings, not shown in this edition
#endif
        L"Start with Windows", L"Follow active monitor", L"Peek on hover",
    };
    const int count = (int)Toggles().size();
    for (int k = 0; k < count; ++k) {
        const int i = Toggles()[k];
        float x = xl + (k % 2) * (cw + 12), y = oy + 52 + (k / 2) * 40;
        D2D1_RECT_F r = R(x, y, x + cw, y + 34);
        Card(r, 12, Hot(H_Toggle, i));
        g_.Text(labels[i], R(x + 12, y, x + cw - 54, y + 34), Font::Body, col::Text);
        bool on = GetToggle(i);
        D2D1_RECT_F sw = R(x + cw - 48, y + 7, x + cw - 12, y + 27);
        g_.FillRRect(sw, 10, on ? col::Green : pal_.card3);
        g_.FillCircle(on ? sw.right - 10 : sw.left + 10, y + 17, 8, col::White);
        AddHit(r, H_Toggle, i);
    }
    float y = oy + 52 + ((count + 1) / 2) * 40.f + 4;
    std::wstring info;
    if (!status_.empty() && GetTickCount64() < statusUntil_) info = status_;
    else {
        wchar_t b[128];
        auto ns = notices_.GetState();
        const wchar_t* msg = ns == NotificationReader::Allowed ? L"messages on"
                           : ns == NotificationReader::Denied ? L"messages need permission"
                           : ns == NotificationReader::NoIdentity ? L"messages need setup" : L"messages…";
        swprintf_s(b, L"%s  ·  %.0f MB  ·  %s  ·  %s", kAppTitle, SelfMemoryBytes() / 1048576.0,
                   hotkeyText_.empty() ? L"no hotkey" : hotkeyText_.c_str(), msg);
        info = b;
    }
    g_.Text(info, R(xl + 4, y, xr - 186, y + 28), Font::Small, pal_.dim);
    D2D1_RECT_F rp = R(xr - 180, y, xr - 80, y + 28);
    g_.FillRRect(rp, 14, Hot(H_ResetPos) ? pal_.card3 : pal_.card2);
    g_.Text(L"Reset position", rp, Font::Small, col::Text, Align::Center);
    AddHit(rp, H_ResetPos);
    D2D1_RECT_F q = R(xr - 72, y, xr, y + 28);
    g_.FillRRect(q, 14, WithA(col::Red, Hot(H_Quit) ? 0.34f : 0.2f));
    g_.Text(L"Quit", q, Font::BodyBold, col::Red, Align::Center);
    AddHit(q, H_Quit);
}

void Island::DrawOsd(float ox, float oy) {
    const float w = 290, cy = oy + 21;
    wchar_t g = osdKind_ == 1 ? glyph::Bright : osdKind_ == 2 ? glyph::Mic : (osdMuted_ || osdVal_ < 0.005f) ? glyph::Mute : glyph::Volume;
    g_.Glyph(g, ox + 24, cy, Font::Icon16, osdKind_ == 2 && osdMuted_ ? col::Red : col::Text);
    if (osdKind_ == 2) {
        g_.Text(osdMuted_ ? L"Microphone muted" : L"Microphone on", R(ox + 46, oy, ox + w - 16, oy + 42), Font::BodyBold,
                osdMuted_ ? col::Red : col::Text);
        return;
    }
    float x1 = ox + 46, x2 = ox + w - 58;
    g_.FillRRect(R(x1, cy - 3, x2, cy + 3), 3, pal_.card3);
    float f = osdMuted_ ? 0 : std::clamp(osdVal_, 0.f, 1.f);
    if (f > 0) g_.FillRRect(R(x1, cy - 3, x1 + std::max(6.f, (x2 - x1) * f), cy + 3), 3, col::Text);
    g_.Text(osdMuted_ ? L"Muted" : Pct(osdVal_), R(x2 + 6, oy, ox + w - 14, oy + 42), Font::Small, col::Text, Align::Right);
}

void Island::DrawNotify(float ox, float oy) {
    const float w = 380;
    float cx = ox + 36, cy = oy + 34;
    switch (nKind_) {
        case N_Claude:
        case N_ClaudeDone:
            g_.FillCircle(cx, cy, 22, nKind_ == N_Claude ? WithA(col::Orange, 0.24f) : WithA(col::Green, 0.22f));
            DrawRobot(cx, cy + 1, 1.15f);
            break;
        case N_Charging:
            g_.FillCircle(cx, cy, 22, WithA(col::Green, 0.24f));
            g_.Glyph(glyph::Bolt, cx, cy, Font::Icon20, col::Green);
            break;
        case N_LowBattery:
            g_.FillCircle(cx, cy, 22, WithA(col::Red, 0.24f));
            g_.Glyph(glyph::Battery, cx, cy, Font::Icon20, col::Red);
            break;
        case N_Timer:
            g_.FillCircle(cx, cy, 22, WithA(col::Orange, 0.24f));
            g_.Glyph(glyph::Timer, cx, cy, Font::Icon20, col::Orange);
            break;
        case N_Message:
            if (noticeIcon_) g_.Bitmap(noticeIcon_.Get(), R(cx - 21, cy - 21, cx + 21, cy + 21), 11);
            else {
                g_.FillCircle(cx, cy, 22, WithA(col::Green, 0.26f));
                g_.Glyph(0xE8BD, cx, cy, Font::Icon20, col::White);
            }
            break;
        case N_Ocr:
            g_.FillCircle(cx, cy, 22, WithA(col::Teal, 0.26f));
            g_.Text(L"Aa", R(cx - 20, cy - 20, cx + 20, cy + 20), Font::Title, col::White, Align::Center);
            break;
        case N_Server:
            g_.FillCircle(cx, cy, 22, WithA(col::Green, 0.26f));
            g_.Glyph(glyph::Code, cx, cy, Font::Icon20, col::Green);
            break;
        case N_Download:
            g_.FillCircle(cx, cy, 22, WithA(col::Blue, 0.28f));
            g_.Glyph(glyph::Download, cx, cy, Font::Icon20, col::Teal);
            break;
        case N_Ci:
        case N_GitHub: {
            bool fail = nTitle_.find(L"failed") != std::wstring::npos;
            D2D1_COLOR_F c = nKind_ == N_GitHub ? col::Blue : fail ? col::Red : col::Green;
            g_.FillCircle(cx, cy, 22, WithA(c, 0.28f));
            g_.Text(nKind_ == N_GitHub ? L"\u25C9" : fail ? L"\u2717" : L"\u2713", R(cx - 20, cy - 20, cx + 20, cy + 20), Font::Big, c, Align::Center);
            break;
        }
        case N_Custom:
            g_.FillCircle(cx, cy, 22, WithA(nTitle_.find(L"failed") != std::wstring::npos ? col::Red : col::Purple, 0.26f));
            g_.Glyph(glyph::Terminal, cx, cy, Font::Icon20, col::White);
            break;
        default:
            g_.FillCircle(cx, cy, 22, pal_.card2);
            g_.Glyph(glyph::Settings, cx, cy, Font::Icon20, col::Text);
    }
    bool claude = nKind_ == N_Claude || nKind_ == N_ClaudeDone, dl = nKind_ == N_Download;
    if (nKind_ == N_Message) g_.Text(nApp_, R(ox + w - 110, oy + 14, ox + w - 20, oy + 33), Font::Small, pal_.dim, Align::Right);
    g_.Text(nTitle_, R(ox + 68, oy + 14, ox + w - (claude || dl ? 80 : nKind_ == N_Message ? 112 : 18), oy + 33), Font::BodyBold, col::Text);
    g_.Text(nSub_, R(ox + 68, oy + 33, ox + w - 18, oy + 52), Font::Small, pal_.sub);
    if (claude) g_.Text(L"Open ↗", R(ox + w - 80, oy + 14, ox + w - 20, oy + 33), Font::Small, col::Coral, Align::Right);
    if (dl) g_.Text(L"Show ↗", R(ox + w - 80, oy + 14, ox + w - 20, oy + 33), Font::Small, col::Teal, Align::Right);
    AddHit(R(ox, oy, ox + w, oy + 68), H_NotifyBody);
}

void Island::DrawDrop(float ox, float oy) {
    for (int z = 0; z < 2; ++z) {
        D2D1_RECT_F r = R(ox + 12 + z * 204, oy + 12, ox + 204 + z * 204, oy + 104);
        bool hot = dropZone_ == z;
        if (hot) {
            g_.FillRRect(r, 26, WithA(col::Blue, 0.3f));
            g_.StrokeRRect(r, 26, col::Blue, 1.5f);
        } else {
            Card(r, 26);
        }
        float cx = (r.left + r.right) / 2;
        g_.Glyph(z ? glyph::Folder : glyph::Apps, cx, oy + 46, Font::Icon24, hot ? col::White : col::Text);
        g_.Text(z ? L"Keep on Shelf" : L"Add to Apps", R(r.left, oy + 66, r.right, oy + 86), Font::BodyBold,
                hot ? col::White : col::Text, Align::Center);
        AddHit(r, z ? H_DropShelf : H_DropApps);
    }
}

// ================================================================== input
const Island::Hit* Island::HitAt(float x, float y) const {
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it)
        if (InRect(it->r, x, y)) return &*it;
    return nullptr;
}

void Island::OnMouseMove(float x, float y, WPARAM keys) {
    if (!tracking_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        tracking_ = true;
    }
    // Only the island body counts as hovering (not its shadow)
    bool inside = InRect(R(box_.left - 2, box_.top - 2, box_.right + 2, box_.bottom + 2), x, y) || dragSlider_;
    if (inside && !hovering_) {
        hovering_ = true;
        KillTimer(hwnd_, TM_LEAVE);
        if (st_ == St::Collapsed && cfg_.s.peekOnHover && !cfg_.s.mini) SetTimer(hwnd_, TM_PEEK, 60, nullptr);
    } else if (!inside && hovering_) {
        hovering_ = false;
        KillTimer(hwnd_, TM_PEEK);
        if (!modal_ && (st_ == St::Peek || st_ == St::Expanded)) SetTimer(hwnd_, TM_LEAVE, st_ == St::Expanded ? 450 : 200, nullptr);
    }
    if (dragSlider_) {
        SliderTo(dragSlider_, x);
        return;
    }
    if ((keys & MK_LBUTTON) && press_.id == H_Shelf && !dragOut_) {
        if (abs((int)(x * scale_) - pressPt_.x) > 6 || abs((int)(y * scale_) - pressPt_.y) > 6) {
            int j = press_.arg;
            press_ = {};
            ReleaseCapture();
            if (j >= 0 && j < (int)shelf_.size()) {
                std::wstring path = shelf_[j].target;
                dragOut_ = true;
                apps::DragOut(hwnd_, path);
                dragOut_ = false;
                if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
                    for (size_t k = 0; k < shelf_.size(); ++k)
                        if (shelf_[k].target == path) { shelf_.erase(shelf_.begin() + k); break; }
                    SaveItems();
                    Retarget();
                }
            }
            return;
        }
    }
    const Hit* h = HitAt(x, y);
    HitRef nh = h ? HitRef{h->id, h->arg} : HitRef{};
    if (!(nh == hot_)) {
        hot_ = nh;
        Invalidate();
    }
}

void Island::OnDown(float x, float y) {
    const Hit* h = HitAt(x, y);
    press_ = h ? HitRef{h->id, h->arg} : HitRef{};
    pressPt_ = POINT{(LONG)(x * scale_), (LONG)(y * scale_)};
    pressConsumed_ = false;
    SetCapture(hwnd_);
    if (h && (h->id == H_VolSlider || h->id == H_BriSlider)) {
        dragSlider_ = h->id;
        SliderTo(h->id, x);
    } else if (!h && InRect(box_, x, y) && (st_ == St::Collapsed || st_ == St::Peek || st_ == St::Osd)) {
        BackgroundClick();  // open right away on press: feels instant
        pressConsumed_ = true;
    }
}

void Island::OnUp(float x, float y) {
    if (GetCapture() == hwnd_) ReleaseCapture();
    if (dragSlider_) {
        dragSlider_ = 0;
        press_ = {};
        return;
    }
    if (pressConsumed_) {
        pressConsumed_ = false;
        press_ = {};
        return;
    }
    const Hit* h = HitAt(x, y);
    HitRef p = press_;
    press_ = {};
    if (h && h->id == p.id && h->arg == p.arg) {
        if (h->id == H_Seek && mi_.durSec > 0) {
            float f = std::clamp((x - seekBar_.left) / std::max(1.f, seekBar_.right - seekBar_.left), 0.f, 1.f);
            media_.Seek(f * mi_.durSec);
            mi_.posSec = f * mi_.durSec;
            mi_.sampleTick = GetTickCount64();
            Invalidate();
            return;
        }
        Activate(h->id, h->arg);
    }
}

void Island::SliderTo(int id, float x) {
    int s = id == H_VolSlider ? 0 : 1;
    D2D1_RECT_F r = slider_[s];
    float f = std::clamp((x - r.left - 12) / std::max(1.f, r.right - r.left - 24), 0.f, 1.f);
    if (s == 0) audio_.SetVolume(f);
    else SetBrightness((int)lroundf(f * 100));
    Invalidate();
}

void Island::BackgroundClick() {
    switch (st_) {
        case St::Collapsed:
        case St::Peek:
        case St::Osd:
            if (claude_.Attention()) page_ = PClaude;
            SetState(St::Expanded);
            break;
        default: break;
    }
}

void Island::OnWheel(int delta, POINT screen) {
    float steps = delta / 120.f;
    POINT p = screen;
    ScreenToClient(hwnd_, &p);
    float x = p.x / scale_, y = p.y / scale_;
    if (st_ == St::Expanded && page_ == PDev && InRect(devList_, x, y)) {
        devScroll_ -= steps * 42 * 1.5f;  // clamped when drawn
        devScroll_ = std::max(0.f, devScroll_);
        Invalidate();
        return;
    }
    bool overBright = st_ == St::Expanded && page_ == PHome && InRect(slider_[1], x, y);
    if (overBright && brightness_ >= 0) {
        SetBrightness(std::clamp(brightness_ + (int)(steps * 5), 0, 100));
        Invalidate();
        return;
    }
    audio_.Step(steps * 0.02f);
    if (st_ == St::Expanded) Invalidate();
    else ShowOsd(0, audio_.Volume(), audio_.Muted());
}

int Island::Menu(std::initializer_list<std::pair<int, const wchar_t*>> items) {
    HMENU m = CreatePopupMenu();
    for (auto& [id, text] : items) {
        if (id == 0) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        else AppendMenuW(m, MF_STRING, id, text);
    }
    POINT pt;
    GetCursorPos(&pt);
    modal_ = true;
    SetForegroundWindow(hwnd_);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(m);
    modal_ = false;
    return cmd;
}

void Island::OnRight(float x, float y) {
    const Hit* h = HitAt(x, y);
    if (h && h->id == H_App && h->arg < (int)apps_.size()) {
        int i = h->arg;
        int c = Menu({{1, L"Open"}, {2, L"Open file location"}, {0, nullptr}, {3, L"Remove from WinIsland"}});
        if (c == 1) apps::Launch(apps_[i].target);
        else if (c == 2) apps::ShowInFolder(apps_[i].target);
        else if (c == 3) { apps_.erase(apps_.begin() + i); SaveItems(); Retarget(); }
    } else if (h && h->id == H_Shelf && h->arg < (int)shelf_.size()) {
        int j = h->arg;
        int c = Menu({{1, L"Open"}, {2, L"Show in folder"}, {0, nullptr}, {3, L"Remove from shelf"}});
        if (c == 1) apps::Launch(shelf_[j].target);
        else if (c == 2) apps::ShowInFolder(shelf_[j].target);
        else if (c == 3) { shelf_.erase(shelf_.begin() + j); SaveItems(); Retarget(); }
#ifdef WINISLAND_DEV
    } else if (h && h->id == H_Server) {
        DevServer s;
        {
            std::lock_guard lk(devMx_);
            if (h->arg >= (int)servers_.size()) return;
            s = servers_[h->arg];
        }
        std::wstring url = L"http://localhost:" + std::to_wstring(s.port);
        std::wstring stop = L"Stop " + s.proc + L" (PID " + std::to_wstring(s.pid) + L")";
        int c = Menu({{1, L"Open in browser"}, {2, L"Copy URL"}, {0, nullptr}, {3, stop.c_str()}});
        if (c == 1) dev::OpenUrl(url);
        else if (c == 2) dev::CopyText(hwnd_, url);
        else if (c == 3) {
            HWND hw = hwnd_;
            std::thread([s, hw] {
                auto* msg = new std::wstring(dev::StopServer(s));
                if (!PostMessageW(hw, WM_APP_STATUS, 0, (LPARAM)msg)) delete msg;
            }).detach();
        }
    } else if (h && h->id == H_Project) {
        DevProject pr;
        {
            std::lock_guard lk(devMx_);
            if (h->arg < (int)projects_.size()) pr = projects_[h->arg];
        }
        std::wstring gh = pr.url.empty() && !pr.github.empty() ? L"https://github.com/" + pr.github : pr.url;
        if (pr.remoteOnly) {
            int c = Menu({{1, L"Open on GitHub"}, {2, L"Clone into source\\repos"}, {3, L"Copy URL"}});
            if (c == 1) dev::OpenUrl(gh);
            else if (c == 2) {
                std::wstring repos = EnvPath(L"USERPROFILE") + L"\\source\\repos";
                CreateDirectoryW(repos.c_str(), nullptr);
                ShellExecuteW(nullptr, L"open", L"powershell.exe", (L"-NoExit -Command gh repo clone " + pr.github).c_str(), repos.c_str(), SW_SHOWNORMAL);
            } else if (c == 3) dev::CopyText(hwnd_, gh);
            return;
        }
        if (pr.path.empty()) return;
        int c = gh.empty() ? Menu({{1, L"Open in VS Code"}, {2, L"Open terminal here"}, {3, L"Open folder"}, {4, L"Copy path"}})
                           : Menu({{1, L"Open in VS Code"}, {2, L"Open terminal here"}, {3, L"Open folder"}, {4, L"Copy path"}, {5, L"Open on GitHub"}});
        if (c == 1) dev::OpenInEditor(pr.path);
        else if (c == 2) dev::OpenTerminal(pr.path);
        else if (c == 3) apps::Launch(pr.path);
        else if (c == 4) dev::CopyText(hwnd_, pr.path);
        else if (c == 5) dev::OpenUrl(gh);
#endif
    } else if (InRect(box_, x, y)) {
        const wchar_t* mini = cfg_.s.mini ? L"Restore island  (double right-click)" : L"Minimize to drop  (double right-click)";
#ifdef WINISLAND_DEV
        int c = Menu({{1, L"Open WinIsland"}, {2, L"Settings"}, {4, L"Open Claude"}, {0, nullptr}, {5, mini},
                      {6, L"Reset position"}, {0, nullptr}, {3, L"Quit WinIsland"}});
        if (c == 4) Claude::OpenApp();
#else
        int c = Menu({{1, L"Open WinIsland"}, {2, L"Settings"}, {0, nullptr}, {5, mini},
                      {6, L"Reset position"}, {0, nullptr}, {3, L"Quit WinIsland"}});
#endif
        if (c == 5) ToggleMini();
        else if (c == 6) ResetPosition();
        if (c == 1) SetState(St::Expanded);
        else if (c == 2) { page_ = PSettings; SetState(St::Expanded); }
        else if (c == 3) DestroyWindow(hwnd_);
    }
    if (!hovering_ && (st_ == St::Peek || st_ == St::Expanded)) SetTimer(hwnd_, TM_LEAVE, 600, nullptr);
    Invalidate();
}

// The top-level window whose title contains the current song (browsers put the tab title there)
HWND Island::FindMediaWindow() {
    struct Ctx { std::wstring needle; HWND found; } c{ToLower(mi_.title.substr(0, 40)), nullptr};
    if (c.needle.empty()) return nullptr;
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            auto* c = (Ctx*)lp;
            if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
            wchar_t b[512];
            int n = GetWindowTextW(h, b, 512);
            if (n > 0 && ToLower(std::wstring(b, n)).find(c->needle) != std::wstring::npos) {
                c->found = h;
                return FALSE;
            }
            return TRUE;
        },
        (LPARAM)&c);
    return c.found;
}

// Next track. YouTube only offers "next" to Windows for some videos, so for browsers we fall back to
// YouTube's own Shift+N shortcut (then return focus), and finally to jumping to the end (autoplay).
void Island::NextTrack() {
    if (mi_.canNext) { media_.Next(); return; }
    static const wchar_t* browsers[] = {L"Brave", L"Chrome", L"Edge", L"Opera", L"Vivaldi", L"Firefox"};
    bool browser = std::any_of(std::begin(browsers), std::end(browsers), [&](auto* b) { return mi_.app == b; });
    if (browser) {
        HWND w = FindMediaWindow();
        if (w && !IsIconic(w)) {
            HWND prev = GetForegroundWindow();
            SetForegroundWindow(w);
            if (GetForegroundWindow() == w) {
                INPUT in[4]{};
                for (auto& i : in) i.type = INPUT_KEYBOARD;
                in[0].ki.wVk = VK_SHIFT;
                in[1].ki.wVk = 'N';
                in[2].ki.wVk = 'N';
                in[2].ki.dwFlags = KEYEVENTF_KEYUP;
                in[3].ki.wVk = VK_SHIFT;
                in[3].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(4, in, sizeof(INPUT));
                if (prev && prev != w) {
                    refocus_ = prev;
                    SetTimer(hwnd_, TM_REFOCUS, 180, nullptr);
                }
                return;
            }
        }
    }
    if (mi_.canSeek && mi_.durSec > 3) media_.Seek(mi_.durSec - 0.5);
    else media_.Next();
}

// Brings the player to the front: the window showing the song (e.g. the Brave tab), else the app's
// main window (found by its process), else launches the app.
void Island::FocusMediaApp() {
    HWND w = FindMediaWindow();
    if (!w) {
        std::wstring a = ToLower(mi_.aumid), exe;
        if (a.find(L".exe") != std::wstring::npos) exe = a.substr(a.find_last_of(L"\\/") + 1);
        else if (a.find(L"spotify") != std::wstring::npos) exe = L"spotify.exe";
        else if (a.find(L"brave") != std::wstring::npos) exe = L"brave.exe";
        else if (a.find(L"chrome") != std::wstring::npos) exe = L"chrome.exe";
        else if (a.find(L"msedge") != std::wstring::npos) exe = L"msedge.exe";
        else if (a.find(L"firefox") != std::wstring::npos || a.find(L"308046b0af4a39cb") != std::wstring::npos) exe = L"firefox.exe";
        else if (a.find(L"vlc") != std::wstring::npos) exe = L"vlc.exe";
        if (!exe.empty()) {
            struct Ctx { std::wstring exe; HWND found; } c{exe, nullptr};
            EnumWindows(
                [](HWND h, LPARAM lp) -> BOOL {
                    auto* c = (Ctx*)lp;
                    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER) || GetWindowTextLengthW(h) == 0) return TRUE;
                    DWORD pid = 0;
                    GetWindowThreadProcessId(h, &pid);
                    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                    if (!p) return TRUE;
                    wchar_t buf[MAX_PATH];
                    DWORD n = MAX_PATH;
                    bool match = QueryFullProcessImageNameW(p, 0, buf, &n) && ToLower(PathFindFileNameW(buf)) == c->exe;
                    CloseHandle(p);
                    if (match) { c->found = h; return FALSE; }
                    return TRUE;
                },
                (LPARAM)&c);
            w = c.found;
        }
    }
    if (w) {
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
    } else if (!mi_.aumid.empty()) {
        apps::Launch(L"shell:AppsFolder\\" + mi_.aumid);
    }
}

void Island::Activate(int id, int arg) {
    switch (id) {
        case H_Tab:
            page_ = arg;
            if (kDev && arg == PClaude) {
                claude_.Ack();
                claudeView_ = claude_.View();
                claude_.ScanAsync();
            }
            if (arg == PHome) { SampleStats(true); BtRefresh(); ReadModes(); }
            if (arg == PApps) EnsureIcons();
            if (arg == PDev) { devScroll_ = 0; DevRefresh(true); }
            if (arg == PTools) ToolsOpen();
            Retarget();
            UpdateTimers();
            break;
        case H_MediaPrev: media_.Prev(); break;
        case H_CopyText: StartCopyText(); break;
#ifdef WINISLAND_DEV
        case H_ServerStop: {
            DevServer sv;
            {
                std::lock_guard lk(devMx_);
                if (arg < (int)servers_.size()) sv = servers_[arg];
            }
            if (!sv.pid) break;
            Status(L"Stopping " + sv.proc + L"\u2026");
            HWND h = hwnd_;
            std::thread([sv, h] {
                auto* msg = new std::wstring(dev::StopServer(sv));
                if (!PostMessageW(h, WM_APP_STATUS, 0, (LPARAM)msg)) delete msg;
            }).detach();
            break;
        }
        case H_Preview: {
            int port = 0;
            {
                std::lock_guard lk(devMx_);
                for (auto& s : servers_) {
                    std::wstring p = ToLower(s.proc);
                    if (p != L"ollama" && p != L"postgres" && p != L"mysqld" && p != L"redis-server" && p != L"mongod") { port = s.port; break; }
                }
            }
            if (port) {
                SetState(St::Collapsed);
                std::wstring url = L"http://localhost:" + std::to_wstring(port);
                std::thread([url] { tools::ResponsivePreview(url); }).detach();
            }
            break;
        }
        case H_Emulator: {
            std::wstring avd;
            {
                std::lock_guard lk(devMx_);
                if (!avds_.empty()) avd = avds_[0];
            }
            tools::StartEmulator(avd);
            Status(L"Starting " + avd + L"\u2026");
            break;
        }
        case H_FlutterRun: {
            std::wstring dir;
            {
                std::lock_guard lk(devMx_);
                dir = flutterDir_;
            }
            if (!dir.empty()) { tools::FlutterRun(dir); SetState(St::Collapsed); }
            break;
        }
        case H_ClipAction: ClipAction(arg); break;
#endif
        case H_ChargeLimit: tools::OpenChargeLimitSettings(); SetState(St::Collapsed); break;
        case H_Record: SetState(St::Collapsed); SetTimer(hwnd_, TM_SNIP + 1000, 300, nullptr); break;
        case H_Focus: SetFocus(!focus_); break;
        case H_ResetPos: ResetPosition(); break;
#ifdef WINISLAND_DEV
        case H_CiOpen: {
            std::wstring url, repo;
            {
                std::lock_guard lk(devMx_);
                if (arg < (int)projects_.size()) repo = projects_[arg].github;
            }
            if (auto it = ci_.find(repo); it != ci_.end() && !it->second.url.empty()) dev::OpenUrl(it->second.url);
            break;
        }
#endif
        case H_MediaNext: NextTrack(); break;
#ifdef WINISLAND_DEV
        case H_Server: {
            int port = 0;
            {
                std::lock_guard lk(devMx_);
                if (arg < (int)servers_.size()) port = servers_[arg].port;
            }
            if (port) dev::OpenUrl(L"http://localhost:" + std::to_wstring(port));
            break;
        }
        case H_Project: {
            DevProject pr;
            {
                std::lock_guard lk(devMx_);
                if (arg < (int)projects_.size()) pr = projects_[arg];
            }
            if (pr.remoteOnly && !pr.url.empty()) { dev::OpenUrl(pr.url); SetState(St::Collapsed); }
            else if (!pr.path.empty()) { dev::OpenInEditor(pr.path); SetState(St::Collapsed); }
            break;
        }
#endif
        case H_PowerMode: SetPerfMode(arg); break;
        case H_ChargeSet:
            tools::AsusChargeLimit(arg);
            cfg_.s.chargeLimit = arg;
            cfg_.Save();
            Status(L"Battery will stop charging at " + std::to_wstring(arg) + L"%");
            break;
        case H_DarkMode: {
            bool dark = !darkMode_;
            darkMode_ = dark;
            std::thread([dark] { dev::SetDarkMode(dark); }).detach();
            Invalidate();
            break;
        }
        case H_MediaPlay:
            media_.PlayPause();
            mi_.posSec = mi_.Position();
            mi_.sampleTick = GetTickCount64();
            mi_.playing = !mi_.playing;  // optimistic; corrected by the next media event
            Invalidate();
            break;
        case H_MediaFocus:
            FocusMediaApp();
            SetState(St::Collapsed);
            break;
        case H_Wifi: radios_.ToggleWifi(); break;
        case H_Bt: radios_.ToggleBt(); break;
        case H_Mic: audio_.SetMicMute(!audio_.MicMuted()); Invalidate(); break;
        case H_Shot:
            SetState(St::Collapsed);
            SetTimer(hwnd_, TM_SNIP, 280, nullptr);
            break;
        case H_VolIcon: audio_.SetMute(!audio_.Muted()); Invalidate(); break;
        case H_StatDisk: diskIdx_++; Invalidate(); break;
        case H_App:
            if (arg < (int)apps_.size()) {
                apps::Launch(apps_[arg].target);
                SetState(St::Collapsed);
            }
            break;
        case H_AppAdd: {
            modal_ = true;
            std::wstring t;
            bool ok = apps::PickApp(hwnd_, t);
            modal_ = false;
            if (ok) AddApps({t});
            if (!hovering_) SetTimer(hwnd_, TM_LEAVE, 800, nullptr);
            break;
        }
        case H_Shelf:
            if (arg < (int)shelf_.size()) apps::Launch(shelf_[arg].target);
            break;
        case H_ShelfClear: shelf_.clear(); SaveItems(); Retarget(); break;
#ifdef WINISLAND_DEV
        case H_ClaudeConnect: SetToggle(TG_ClaudeHooks, true); break;
        case H_OpenClaude:
            if (arg >= 10) {  // limit cards: open the usage page (exact limits + reset times)
                AllowSetForegroundWindow(ASFW_ANY);
                ShellExecuteW(nullptr, L"open", L"https://claude.ai/settings/usage", nullptr, nullptr, SW_SHOWNORMAL);
            } else {
                Claude::OpenApp();
            }
            SetState(St::Collapsed);
            break;
#endif
        case H_TimerMode:
            if (tMode_ != arg) {
                tMode_ = arg;
                TimerReset();
            }
            break;
        case H_TimerPreset:
            if (tRunning_) break;
            if (arg >= 100) {
                const int works[3] = {25, 50, 15}, breaks[3] = {5, 10, 3};
                cfg_.s.pomoWork = works[arg - 100];
                cfg_.s.pomoBreak = breaks[arg - 100];
            } else {
                cfg_.s.timerMinutes = arg;
            }
            cfg_.Save();
            TimerReset();
            break;
        case H_TimerAdj:
            if (tRunning_) break;
            if (tMode_ == 0) cfg_.s.timerMinutes = std::clamp(cfg_.s.timerMinutes + arg, 1, 180);
            else if (pomoPhase_ == 0) cfg_.s.pomoWork = std::clamp(cfg_.s.pomoWork + arg, 1, 120);
            else cfg_.s.pomoBreak = std::clamp(cfg_.s.pomoBreak + arg, 1, 60);
            cfg_.Save();
            tTotal_ = tRemain_ = (tMode_ == 0 ? cfg_.s.timerMinutes : pomoPhase_ == 0 ? cfg_.s.pomoWork : cfg_.s.pomoBreak) * 60;
            tPaused_ = false;
            Invalidate();
            break;
        case H_TimerStart: TimerStartPause(); break;
        case H_TimerReset: TimerReset(); break;
        case H_Toggle: SetToggle(arg, !GetToggle(arg)); break;
        case H_Quit: DestroyWindow(hwnd_); break;
        case H_NotifyBody:
#ifdef WINISLAND_DEV
            if (nKind_ == N_Claude || nKind_ == N_ClaudeDone) {
                claude_.Ack();
                Claude::OpenApp();
                SetState(St::Collapsed);
                break;
            }
#endif
            if (nKind_ == N_Timer) {
                page_ = PTimer;
                SetState(St::Expanded);
            } else if (nKind_ == N_Message) {
                apps::Launch(nAumid_.empty() ? L"" : L"shell:AppsFolder\\" + nAumid_);
                SetState(St::Collapsed);
            } else if ((nKind_ == N_Server || nKind_ == N_Ci || nKind_ == N_GitHub) && !nUrl_.empty()) {
                dev::OpenUrl(nUrl_);
                SetState(St::Collapsed);
            } else if (nKind_ == N_Download && !nPath_.empty()) {
                apps::ShowInFolder(nPath_);
                SetState(St::Collapsed);
            } else {
                SetState(St::Collapsed);
            }
            break;
        default: break;
    }
}

// ================================================================== drag & drop onto the island
DWORD Island::OnDragEnter(POINT) {
    if (dragOut_ || !visible_) return DROPEFFECT_NONE;
    dropZone_ = -1;
    hovering_ = true;
    KillTimer(hwnd_, TM_LEAVE);
    SetState(St::Drop);
    return DROPEFFECT_COPY;
}

DWORD Island::OnDragOver(POINT pt) {
    if (dragOut_) return DROPEFFECT_NONE;
    ScreenToClient(hwnd_, &pt);
    float x = pt.x / scale_, y = pt.y / scale_;
    int z = -1;
    for (auto& h : hits_)
        if (InRect(h.r, x, y)) z = h.id == H_DropApps ? 0 : h.id == H_DropShelf ? 1 : z;
    if (z != dropZone_) {
        dropZone_ = z;
        Invalidate();
    }
    return DROPEFFECT_COPY;
}

void Island::OnDragLeave() {
    if (dragOut_) return;
    hovering_ = false;
    SetState(St::Collapsed);
}

void Island::OnDrop(const std::vector<std::wstring>& items, POINT) {
    if (dragOut_) return;
    if (!items.empty()) {
        if (dropZone_ == 0) AddApps(items);
        else AddShelf(items);
    }
    page_ = PApps;
    SetState(St::Expanded);
    EnsureIcons();
    SetTimer(hwnd_, TM_LEAVE, 2500, nullptr);
}

// ================================================================== items (apps + shelf)
void Island::LoadItems() {
    apps_.clear();
    for (auto& a : cfg_.apps) apps_.push_back({a.name, a.target, nullptr});
    shelf_.clear();
    for (auto& f : cfg_.shelf) {
        Item it;
        it.target = f;
        it.name = PathFindFileNameW(f.c_str());
        shelf_.push_back(std::move(it));
    }
}

void Island::SaveItems() {
    cfg_.apps.clear();
    for (auto& a : apps_) cfg_.apps.push_back({a.name, a.target});
    cfg_.shelf.clear();
    for (auto& f : shelf_) cfg_.shelf.push_back(f.target);
    cfg_.Save();
}

void Island::AddApps(const std::vector<std::wstring>& targets) {
    for (auto& t : targets) {
        if (apps_.size() >= 17) { Status(L"The app grid is full (17). Remove one with right-click."); break; }
        bool dup = std::any_of(apps_.begin(), apps_.end(), [&](auto& a) { return _wcsicmp(a.target.c_str(), t.c_str()) == 0; });
        if (dup) continue;
        apps_.push_back({apps::DisplayName(t), t, nullptr});
    }
    SaveItems();
    EnsureIcons();
    Retarget();
}

void Island::AddShelf(const std::vector<std::wstring>& files) {
    for (auto& f : files) {
        shelf_.erase(std::remove_if(shelf_.begin(), shelf_.end(), [&](auto& s) { return _wcsicmp(s.target.c_str(), f.c_str()) == 0; }),
                     shelf_.end());
        Item it;
        it.target = f;
        it.name = PathFindFileNameW(f.c_str());
        shelf_.insert(shelf_.begin(), std::move(it));
    }
    if (shelf_.size() > 6) shelf_.resize(6);
    SaveItems();
    EnsureIcons();
    Retarget();
}

void Island::EnsureIcons() {
    if (iconsLoading_) return;
    iconPx_ = (int)lroundf(40 * scale_);
    std::vector<std::wstring> need;
    {
        std::lock_guard lk(iconMx_);
        for (auto* list : {&apps_, &shelf_})
            for (auto& it : *list)
                if (!it.bmp && !iconCache_.count(it.target)) need.push_back(it.target);
    }
    if (need.empty()) return;
    iconsLoading_ = true;
    int px = iconPx_;
    HWND hwnd = hwnd_;
    worker_.Post([this, need, px, hwnd] {
        for (auto& t : need) {
            std::vector<uint32_t> pixels;
            apps::GetIconPixels(t, px, pixels);
            std::lock_guard lk(iconMx_);
            iconCache_[t] = std::move(pixels);
        }
        PostMessageW(hwnd, WM_APP_RENDER, 1, 0);
    });
}

// ================================================================== features
void Island::ShowOsd(int kind, float val, bool muted) {
    if (!cfg_.s.showOsd || !visible_ || st_ == St::Expanded || st_ == St::Drop) return;
    osdKind_ = kind;
    osdVal_ = val;
    osdMuted_ = muted;
    if (st_ != St::Osd) SetState(St::Osd);
    else Invalidate();
    SetTimer(hwnd_, TM_OSD, 1600, nullptr);
}

void Island::Notify(int kind, const std::wstring& title, const std::wstring& sub) {
    bool quiet = kind == N_Message || kind == N_Download || kind == N_Server || kind == N_Ci || kind == N_GitHub || kind == N_ClaudeDone;
    if (quiet && Focusing()) {
        focusMissed_++;
        Invalidate();
        return;
    }
    if (!visible_ || st_ == St::Expanded || st_ == St::Drop) {
        Invalidate();
        return;
    }
    nKind_ = kind;
    nTitle_ = title;
    nSub_ = sub;
    SetState(St::Notify);
    SetTimer(hwnd_, TM_NOTIFY, kind == N_Claude ? 7000 : 4500, nullptr);
}

void Island::Status(const std::wstring& s) {
    status_ = s;
    statusUntil_ = GetTickCount64() + 7000;
    Invalidate();
}

void Island::SetBrightness(int v) {
    v = std::clamp(v, 0, 100);
    brightness_ = v;
    brightWant_ = v;
    if (brightBusy_.exchange(true)) return;
    worker_.Post([this] {
        int last = -1;
        for (;;) {
            int w = brightWant_;
            if (w != last) {
                Brightness::Set(w);
                last = w;
                continue;
            }
            brightBusy_ = false;
            if (brightWant_ == last || brightBusy_.exchange(true)) break;
        }
    });
}

void Island::OnMedia() {
    MediaInfo s = media_.Snapshot(false);
    if (s.artVersion != artVer_) {
        MediaInfo full = media_.Snapshot(true);
        artBmp_.Reset();
        if (!full.art.empty()) artBmp_ = g_.MakeBitmap(full.art.data(), full.artSize, full.artSize);
        artVer_ = full.artVersion;
        s.artColor = full.artColor;
    }
    bool visibleChange = s.has != mi_.has || s.playing != mi_.playing || s.title != mi_.title || s.artist != mi_.artist ||
                         s.artVersion != mi_.artVersion || s.canNext != mi_.canNext || s.canPrev != mi_.canPrev ||
                         fabs(s.durSec - mi_.durSec) > 0.5 || fabs(s.Position() - mi_.Position()) > 1.5;
    mi_ = std::move(s);
    if (!visibleChange) return;
    if (st_ == St::Collapsed && !(cfg_.s.mediaCollapsed && (mi_.playing || kind_ == K_Media || kind_ == K_MediaTimer))) {
        if (TargetShape().kind != kind_) Retarget();
        return;
    }
    Retarget();
}

void Island::OnPower(const POWERBROADCAST_SETTING* ps) {
    if (ps->DataLength < sizeof(DWORD)) return;
    DWORD val = *(const DWORD*)ps->Data;
    if (IsEqualGUID(ps->PowerSetting, kGuidBrightness)) {
        bool changed = (int)val != brightness_ && GetTickCount64() - startTick_ > 3000;
        brightness_ = (int)val;
        if (changed && st_ != St::Expanded) ShowOsd(1, val / 100.f, false);
        else Invalidate();
    } else if (IsEqualGUID(ps->PowerSetting, kGuidAcDc)) {
        int ac = val == 0 ? 1 : 0;
        if (lastAc_ >= 0 && ac != lastAc_ && cfg_.s.batteryAlerts) {
            Battery b = Battery::Read();
            wchar_t sub[64];
            swprintf_s(sub, L"Battery at %d%%", b.percent);
            Notify(ac ? N_Charging : N_Info, ac ? L"Charging" : L"On battery power", sub);
        }
        if (ac) warned20_ = warned10_ = false;
        lastAc_ = ac;
    } else if (IsEqualGUID(ps->PowerSetting, kGuidBattery)) {
        int pct = (int)val;
        lastBattery_ = pct;
        if (lastAc_ == 0 && cfg_.s.batteryAlerts) {
            wchar_t sub[64];
            swprintf_s(sub, L"%d%% remaining · plug in soon", pct);
            if (pct <= 10 && !warned10_) { warned10_ = warned20_ = true; Notify(N_LowBattery, L"Battery very low", sub); }
            else if (pct <= 20 && !warned20_) { warned20_ = true; Notify(N_LowBattery, L"Low battery", sub); }
        }
        Invalidate();
    }
}

bool Island::GetToggle(int t) {
    auto& s = cfg_.s;
    switch (t) {
        case TG_Glass: return s.glass;
        case TG_MediaCollapsed: return s.mediaCollapsed;
        case TG_Viz: return s.visualizer;
        case TG_ReplaceVol: return s.replaceVolumeOsd;
        case TG_Osd: return s.showOsd;
        case TG_HideFull: return s.hideFullscreen;
        case TG_Privacy: return s.privacyDots;
        case TG_Battery: return s.batteryAlerts;
        case TG_Downloads: return s.downloadAlerts;
        case TG_Terminal: return terminalAlerts_;
        case TG_GitHub: return s.githubAlerts;
        case TG_Messages: return s.messageAlerts;
        case TG_ServerAlerts: return s.serverAlerts;
        case TG_ClaudeDone: return s.claudeDoneAlerts;
        case TG_ClaudeHooks: return hooks_;
        case TG_Startup: return StartupEnabled();
        case TG_Follow: return s.followActive;
        case TG_Peek: return s.peekOnHover;
    }
    return false;
}

void Island::SetToggle(int t, bool v) {
    auto& s = cfg_.s;
    switch (t) {
        case TG_Glass: s.glass = v; ApplyGlass(); break;
        case TG_MediaCollapsed: s.mediaCollapsed = v; break;
        case TG_Viz: s.visualizer = v; break;
        case TG_ReplaceVol: s.replaceVolumeOsd = v; UpdateKeyHook(); break;
        case TG_Osd: s.showOsd = v; UpdateKeyHook(); break;
        case TG_HideFull: s.hideFullscreen = v; ApplyVisibility(); break;
        case TG_Privacy: s.privacyDots = v; break;
        case TG_Battery: s.batteryAlerts = v; break;
        case TG_Downloads: s.downloadAlerts = v; break;
        case TG_Messages:
            s.messageAlerts = v;
            if (v && notices_.GetState() == NotificationReader::NoIdentity) {
                std::wstring exe = ExePath();
                std::wstring script = exe.substr(0, exe.find_last_of(L'\\')) + L"\\..\\tools\\register-identity.ps1";
                if (GetFileAttributesW(script.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    ShellExecuteW(nullptr, L"open", L"powershell.exe", (L"-NoProfile -ExecutionPolicy Bypass -File \"" + script + L"\"").c_str(),
                                  nullptr, SW_SHOWNORMAL);
                    Status(L"Finish the setup window, then restart WinIsland");
                } else {
                    Status(L"Run tools\\register-identity.ps1 once to enable message alerts");
                }
            }
            else if (v && notices_.GetState() == NotificationReader::Denied) { Status(L"Allow WinIsland under Notifications access"); dev::OpenUrl(L"ms-settings:privacy-notifications"); }
            break;
        case TG_ServerAlerts: s.serverAlerts = v; break;
#ifdef WINISLAND_DEV
        case TG_Terminal: {
            std::wstring err;
            if (tools::SetTerminalAlerts(v, err)) {
                terminalAlerts_ = v;
                Status(v ? L"Terminal alerts on \u00B7 open a new PowerShell window" : L"Terminal alerts removed from your PowerShell profile");
            } else {
                Status(err);
            }
            break;
        }
        case TG_GitHub: s.githubAlerts = v; if (v) GitHubPoll(); break;
        case TG_ClaudeDone: s.claudeDoneAlerts = v; break;
        case TG_ClaudeHooks: {
            std::wstring err;
            if (Claude::SetHooks(v, err)) {
                hooks_ = v;
                statusLine_ = Claude::StatusLineState();
                Status(v ? L"Claude Code connected · alerts and limits update from your next reply" : L"Claude Code hooks removed");
            } else {
                Status(err);
            }
            break;
        }
#endif
        case TG_Startup: SetStartup(v); break;
        case TG_Follow: s.followActive = v; Place(); break;
        case TG_Peek: s.peekOnHover = v; break;
    }
    cfg_.Save();
    Retarget();
    Invalidate();
}

bool Island::InterceptVolume() const { return interceptVol_; }

// The volume-key hook sees every key press in Windows, and Windows waits for it before delivering the key.
// It therefore lives on its own thread that does nothing else, so typing never waits for the island's drawing.
void Island::UpdateKeyHook() {
    bool want = cfg_.s.replaceVolumeOsd && cfg_.s.showOsd;
    interceptVol_ = want && visible_;
    if (want && !hookThread_.joinable()) {
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        hookThread_ = std::thread([this, ready] {
            hookThreadId_ = GetCurrentThreadId();
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
            HHOOK hk = SetWindowsHookExW(WH_KEYBOARD_LL, KeyHook, GetModuleHandleW(nullptr), 0);
            MSG m;
            PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);  // create the message queue before signalling
            SetEvent(ready);
            while (GetMessageW(&m, nullptr, 0, 0) > 0) {}
            if (hk) UnhookWindowsHookEx(hk);
        });
        WaitForSingleObject(ready, 2000);
        CloseHandle(ready);
    } else if (!want && hookThread_.joinable()) {
        PostThreadMessageW(hookThreadId_, WM_QUIT, 0, 0);
        hookThread_.join();
        hookThreadId_ = 0;
    }
}

LRESULT CALLBACK Island::KeyHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g_self) {
        auto* k = (KBDLLHOOKSTRUCT*)lp;
        if ((k->vkCode == VK_VOLUME_UP || k->vkCode == VK_VOLUME_DOWN || k->vkCode == VK_VOLUME_MUTE) && g_self->InterceptVolume()) {
            if (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) PostMessageW(g_self->hwnd_, WM_APP_VOLKEY, k->vkCode, 0);
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void CALLBACK Island::WinEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (g_self && g_self->cfg_.s.followActive) PostMessageW(g_self->hwnd_, WM_APP_FOREGROUND, 0, 0);
}

// ================================================================== timer / pomodoro
int Island::TimerRemain() const {
    if (!tRunning_) return tRemain_;
    LONGLONG ms = (LONGLONG)tEnd_ - (LONGLONG)GetTickCount64();
    return ms > 0 ? (int)((ms + 999) / 1000) : 0;
}

void Island::TimerStartPause() {
    if (tRunning_) {
        tRemain_ = TimerRemain();
        tRunning_ = false;
        tPaused_ = true;
    } else {
        if (tRemain_ <= 0) tRemain_ = tTotal_;
        tEnd_ = GetTickCount64() + (ULONGLONG)tRemain_ * 1000;
        tRunning_ = true;
        tPaused_ = false;
    }
    UpdateTimers();
    Retarget();
}

void Island::TimerReset() {
    tRunning_ = tPaused_ = false;
    if (tMode_ == 1) {
        pomoPhase_ = 0;
        pomoRound_ = 1;
        tTotal_ = cfg_.s.pomoWork * 60;
    } else {
        tTotal_ = cfg_.s.timerMinutes * 60;
    }
    tRemain_ = tTotal_;
    UpdateTimers();
    Retarget();
}

void Island::TimerFinished() {
    MessageBeep(MB_ICONINFORMATION);
    if (tMode_ == 1) {
        wchar_t sub[96];
        if (pomoPhase_ == 0) {
            pomoPhase_ = 1;
            tTotal_ = cfg_.s.pomoBreak * 60;
            if (focusMissed_ && !focus_) { focusMissed_ = 0; }
            swprintf_s(sub, L"Take a %d-minute break", cfg_.s.pomoBreak);
            Notify(N_Timer, L"Focus session done", sub);
        } else {
            pomoPhase_ = 0;
            pomoRound_++;
            tTotal_ = cfg_.s.pomoWork * 60;
            swprintf_s(sub, L"Round %d · %d minutes of focus", pomoRound_, cfg_.s.pomoWork);
            Notify(N_Timer, L"Break's over", sub);
        }
        tRemain_ = tTotal_;
        tEnd_ = GetTickCount64() + (ULONGLONG)tTotal_ * 1000;
        tRunning_ = true;
    } else {
        tRunning_ = false;
        tRemain_ = tTotal_;
        wchar_t sub[64];
        swprintf_s(sub, L"Your %d-minute timer finished", tTotal_ / 60);
        Notify(N_Timer, L"Time's up!", sub);
    }
    UpdateTimers();
    Retarget();
}

// ================================================================== window procedure
LRESULT CALLBACK Island::WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_NCCREATE) {
        auto* self = (Island*)((CREATESTRUCTW*)lp)->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        self->hwnd_ = h;
    }
    auto* self = (Island*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!self) return DefWindowProcW(h, m, wp, lp);
    try {
        return self->Proc(m, wp, lp);
    } catch (const std::exception& e) {
        LogError(L"message 0x" + std::to_wstring(m) + L": " + Widen(e.what()));
    } catch (...) {
        LogError(L"message 0x" + std::to_wstring(m) + L": unknown exception");
    }
    return 0;
}

LRESULT Island::Proc(UINT m, WPARAM wp, LPARAM lp) {
    if (taskbarMsg_ && m == taskbarMsg_) {
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = hwnd_;
        abd.uCallbackMessage = WM_APP_APPBAR;
        SHAppBarMessage(ABM_NEW, &abd);
        return 0;
    }
    switch (m) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, hot_.id ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE:
            if (rDown_ && (wp & MK_RBUTTON)) {
                POINT p;
                GetCursorPos(&p);
                if (!rDragging_ && (abs(p.x - rStart_.x) > 6 || abs(p.y - rStart_.y) > 6)) {
                    rDragging_ = true;
                    rPending_ = false;
                    KillTimer(hwnd_, TM_RMENU);
                    if (st_ != St::Collapsed) SetState(St::Collapsed);
                }
                if (rDragging_) { DockAt(p); return 0; }
            }
            OnMouseMove(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_, wp);
            return 0;
        case WM_RBUTTONDOWN:
            rDown_ = true;
            rDragging_ = false;
            GetCursorPos(&rStart_);
            SetCapture(hwnd_);
            return 0;
        case WM_MOUSELEAVE:
            tracking_ = false;
            hovering_ = false;
            KillTimer(hwnd_, TM_PEEK);
            if (hot_.id) { hot_ = {}; Invalidate(); }
            if (!modal_ && !dragSlider_ && (st_ == St::Peek || st_ == St::Expanded))
                SetTimer(hwnd_, TM_LEAVE, st_ == St::Expanded ? 450 : 200, nullptr);
            return 0;
        case WM_LBUTTONDOWN: OnDown(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_); return 0;
        case WM_LBUTTONUP: OnUp(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_); return 0;
        case WM_RBUTTONUP: {
            bool dragged = rDragging_;
            rDown_ = rDragging_ = false;
            if (GetCapture() == hwnd_) ReleaseCapture();
            if (dragged) { cfg_.Save(); return 0; }
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            const Hit* h = HitAt(x, y);
            if (h && (h->id == H_App || h->id == H_Shelf || h->id == H_Server || h->id == H_Project)) { OnRight(x, y); return 0; }
            ULONGLONG now = GetTickCount64();
            if (rPending_ && now - rLastUp_ <= GetDoubleClickTime()) {  // double right-click
                rPending_ = false;
                KillTimer(hwnd_, TM_RMENU);
                ToggleMini();
            } else {  // wait to see whether a second click follows
                rPending_ = true;
                rLastUp_ = now;
                rPendingPt_ = {x, y};
                SetTimer(hwnd_, TM_RMENU, GetDoubleClickTime() + 10, nullptr);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            dragSlider_ = 0;
            if (rDragging_ && (HWND)lp != hwnd_) { rDragging_ = rDown_ = false; cfg_.Save(); }
            return 0;
        case WM_MOUSEWHEEL: OnWheel(GET_WHEEL_DELTA_WPARAM(wp), POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}); return 0;

        case WM_TIMER:
            switch (wp) {
                case TM_ANIM: if (animMode_ == 2) OnAnim(); break;
                case TM_TICK:
                    if (tRunning_ && TimerRemain() == 0) TimerFinished();
                    Invalidate();
                    break;
                case TM_STATS: SampleStats(true); break;
                case TM_CLAUDE: if (kDev) claude_.ScanAsync(); break;
                case TM_PEEK:
                    KillTimer(hwnd_, TM_PEEK);
                    if (hovering_ && st_ == St::Collapsed) SetState(St::Peek);
                    break;
                case TM_LEAVE:
                    KillTimer(hwnd_, TM_LEAVE);
                    if (!hovering_ && !modal_ && !dragSlider_ && (st_ == St::Peek || st_ == St::Expanded)) SetState(St::Collapsed);
                    break;
                case TM_NOTIFY:
                    if (hovering_) SetTimer(hwnd_, TM_NOTIFY, 1500, nullptr);
                    else SetState(St::Collapsed);
                    break;
                case TM_OSD:
                    KillTimer(hwnd_, TM_OSD);
                    SetState(hovering_ && cfg_.s.peekOnHover ? St::Peek : St::Collapsed);
                    break;
                case TM_TRIM: KillTimer(hwnd_, TM_TRIM); Trim(); break;
                case TM_BLINK: {
                    SetTimer(hwnd_, TM_BLINK, 3500 + (GetTickCount() % 4000), nullptr);
                    bool robot = kind_ == K_Robot || kind_ == K_Attention || (kind_ == K_Peek && !mi_.has) || st_ == St::Expanded;
                    if (robot && visible_) { blinkStart_ = Now(); Kick(); }
                    break;
                }
                case TM_SNIP:
                    KillTimer(hwnd_, TM_SNIP);
                    ShellExecuteW(nullptr, L"open", L"ms-screenclip:", nullptr, nullptr, SW_SHOWNORMAL);
                    break;
                case TM_DONE: KillTimer(hwnd_, TM_DONE); Invalidate(); break;
                case TM_SERVERS: ScanServers(); break;
                case TM_RMENU:
                    KillTimer(hwnd_, TM_RMENU);
                    if (rPending_) { rPending_ = false; OnRight(rPendingPt_.x, rPendingPt_.y); }
                    break;
                case TM_TOOLS: ToolsRefresh(); break;
#ifdef WINISLAND_DEV
                case TM_GITHUB: {
                    bool running = std::any_of(ci_.begin(), ci_.end(), [](auto& kv) { return kv.second.running; });
                    SetTimer(hwnd_, TM_GITHUB, running ? 45000 : (tools::HasGh() ? 90000 : 180000), nullptr);
                    GitHubPoll();
                    break;
                }
#endif
                case TM_SNIP + 1000: KillTimer(hwnd_, TM_SNIP + 1000); tools::StartScreenRecording(); break;
                case 99: KillTimer(hwnd_, 99); PerfStep(); break;
                case TM_DEV: {
                    static int n = 0;
                    DevRefresh(++n % 10 == 0);  // servers every 4 s, repositories every 40 s
                    break;
                }
                case TM_REFOCUS:
                    KillTimer(hwnd_, TM_REFOCUS);
                    if (refocus_ && IsWindow(refocus_)) SetForegroundWindow(refocus_);
                    refocus_ = nullptr;
                    break;
                case TM_BACKDROP:
                    KillTimer(hwnd_, TM_BACKDROP);
                    if (animMode_ != 1) Render();
                    break;
            }
            return 0;

        case WM_APP_RENDER:
            if (wp == 1) { iconsLoading_ = false; EnsureIcons(); }
            renderPending_ = false;
            if (animMode_ != 1) Render();
            return 0;
        case WM_APP_BACKDROP: {
            // The screen behind the island changed: refresh the glass (at most ~40 times a second when idle)
            if (animMode_ == 1 || !cfg_.s.glass) return 0;
            double gap = st_ == St::Collapsed ? 0.2 : 0.066;  // 5 fps when small, 15 fps when open
            double since = Now() - lastRender_;
            if (since >= gap) Render();
            else SetTimer(hwnd_, TM_BACKDROP, (UINT)((gap - since) * 1000) + 1, nullptr);
            return 0;
        }
        case WM_APP_MEDIA: OnMedia(); return 0;
        case WM_APP_DOWNLOAD: {
            std::unique_ptr<std::wstring> path((std::wstring*)lp);
            if (path && cfg_.s.downloadAlerts) {
                nPath_ = *path;
                std::wstring name = PathFindFileNameW(path->c_str());
                Notify(N_Download, L"Download finished", name);
            }
            return 0;
        }
        case WM_APP_DEV:
            if (st_ == St::Expanded && page_ == PDev) Retarget();
            else Invalidate();
            return 0;
#ifdef WINISLAND_DEV
        case WM_APP_SERVERS: {
            std::unique_ptr<std::vector<DevServer>> list((std::vector<DevServer>*)lp);
            std::set<int> ports;
            for (auto& s : *list) ports.insert(s.port);
            if (portsInit_ && cfg_.s.serverAlerts) {
                for (auto& s : *list) {
                    if (knownPorts_.count(s.port)) continue;
                    nUrl_ = L"http://localhost:" + std::to_wstring(s.port);
                    Notify(N_Server, L"localhost:" + std::to_wstring(s.port) + L" is running", s.proc + L" · click to open in your browser");
                    break;
                }
            }
            knownPorts_ = std::move(ports);
            portsInit_ = true;
            {
                std::lock_guard lk(devMx_);
                servers_ = *list;
            }
            if (st_ == St::Expanded && page_ == PDev) Retarget();
            return 0;
        }
        case WM_APP_STATUS: {
            std::unique_ptr<std::wstring> msg((std::wstring*)lp);
            if (msg) Status(*msg);
            ScanServers();
            DevRefresh(false);
            return 0;
        }
        case WM_APP_GITHUB: {
            std::unique_ptr<GhResult> res((GhResult*)lp);
            for (auto& [repo, run] : res->runs) {
                auto it = ci_.find(repo);
                if (it != ci_.end() && run.ok && run.id && !run.running && cfg_.s.githubAlerts) {
                    auto& prev = it->second;
                    bool finished = (prev.id == run.id && prev.running) || (prev.ok && prev.id && prev.id != run.id);
                    if (finished) {
                        bool pass = run.conclusion == L"success";
                        nUrl_ = run.url;
                        std::wstring name = repo.substr(repo.find(L'/') + 1);
                        Notify(N_Ci, (pass ? L"CI passed \u00B7 " : L"CI failed \u00B7 ") + name, run.name + L" \u00B7 " + run.branch);
                    }
                }
                ci_[repo] = run;
            }
            for (auto& n : res->notes) {
                if (ghSeen_.insert(n.id).second && ghInit_ && cfg_.s.githubAlerts) {
                    nUrl_ = n.url;
                    Notify(N_GitHub, L"GitHub \u00B7 " + n.repo, n.title);
                }
            }
            ghInit_ = true;
            Invalidate();
            return 0;
        }
#endif
        case WM_APP_NOTICE: {
            AppNotice n;
            bool any = false;
            while (notices_.Pop(n)) any = true;  // if several arrive together, show the newest
            if (any && cfg_.s.messageAlerts) {
                noticeIcon_.Reset();
                if (!n.icon.empty()) noticeIcon_ = g_.MakeBitmap(n.icon.data(), n.iconSize, n.iconSize);
                nApp_ = n.app;
                nAumid_ = n.aumid;
                if (st_ == St::Expanded) SetState(St::Collapsed);
                Notify(N_Message, n.title, n.body.empty() ? n.app : n.body);
                SetTimer(hwnd_, TM_NOTIFY, 6500, nullptr);
            }
            Invalidate();
            return 0;
        }
        case WM_CLIPBOARDUPDATE:
            if (kDev && st_ == St::Expanded && page_ == PTools) { clip_ = tools::AnalyzeClipboard(); Invalidate(); }
            if (ocrPending_ && GetTickCount64() - ocrPending_ < 120000 && ocr::HasImageOnClipboard()) {
                ocrPending_ = 0;
                auto* px = new std::vector<uint32_t>();
                int w = 0, h = 0;
                if (ocr::GrabClipboardImage(*px, w, h)) {
                    HWND hw = hwnd_;
                    std::thread([px, w, h, hw] {
                        winrt::init_apartment(winrt::apartment_type::multi_threaded);
                        std::wstring text, lang;
                        bool ok = ocr::Recognize(*px, w, h, text, lang);
                        delete px;
                        PostMessageW(hw, WM_APP_OCR, ok ? 1 : 0, (LPARAM) new std::wstring(text));
                        winrt::uninit_apartment();
                    }).detach();
                } else {
                    delete px;
                }
            }
            return 0;
        case WM_APP_OCR: {
            std::unique_ptr<std::wstring> text((std::wstring*)lp);
            if (wp && text && !text->empty()) {
                dev::CopyText(hwnd_, *text);
                std::wstring first = text->substr(0, text->find(L'\r'));
                Notify(N_Ocr, L"Text copied · " + std::to_wstring(text->size()) + L" characters", first);
            } else {
                Notify(N_Ocr, L"No text found", L"Try a larger or sharper area");
            }
            return 0;
        }
        case WM_APP_VOLUME: {
            bool self = audio_.OnNotify(wp, lp);
            if (!self) {
                if (lp) ShowOsd(2, 0, audio_.MicMuted());
                else ShowOsd(0, audio_.Volume(), audio_.Muted());
            }
            Invalidate();
            return 0;
        }
        case WM_APP_VOLKEY:
            if (wp == VK_VOLUME_MUTE) audio_.SetMute(!audio_.Muted());
            else audio_.Step(wp == VK_VOLUME_UP ? 0.02f : -0.02f);
            if (st_ == St::Expanded) Invalidate();
            else ShowOsd(0, audio_.Volume(), audio_.Muted());
            return 0;
        case WM_APP_AUDIODEV: audio_.Rebind(); Invalidate(); return 0;
        case WM_APP_RADIO:
            if (st_ == St::Expanded) Invalidate();
            return 0;
        case WM_APP_CLAUDE: {
            int rowsBefore = (int)claudeView_.sessions.size();
            claudeView_ = claude_.View();
            if (st_ == St::Expanded && page_ == PClaude && rowsBefore != (int)claudeView_.sessions.size()) Retarget();
            Invalidate();
            return 0;
        }
        case WM_APP_FOREGROUND: {
            HWND fg = GetForegroundWindow();
            if (fg && fg != hwnd_ && MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY) != mon_) {
                Place();
                Render();
            }
            return 0;
        }
        case WM_APP_APPBAR:
            if (wp == ABN_FULLSCREENAPP) {
                bool fs = lp != 0;
                if (fs) {
                    HWND fg = GetForegroundWindow();
                    RECT r{};
                    MONITORINFO mi{sizeof(mi)};
                    if (!fg || !GetWindowRect(fg, &r) || MonitorFromWindow(fg, MONITOR_DEFAULTTONULL) != mon_ ||
                        !GetMonitorInfoW(mon_, &mi) || r.left > mi.rcMonitor.left || r.top > mi.rcMonitor.top ||
                        r.right < mi.rcMonitor.right || r.bottom < mi.rcMonitor.bottom)
                        fs = false;
                }
                fullscreen_ = fs;
                ApplyVisibility();
            }
            return 0;
        case WM_COPYDATA: {
            auto* cds = (COPYDATASTRUCT*)lp;
            // Claude Code may still be connected from the dev edition; this edition ignores its events
            if (!kDev && (cds->dwData == kCopyDataHook || cds->dwData == kCopyDataStatus)) return TRUE;
            if (kDev && cds->dwData == kCopyDataHook && cds->lpData) {
                std::string payload((const char*)cds->lpData, cds->cbData);
                ClaudeAlert a = claude_.OnHook(payload);
                claudeView_ = claude_.View();
                if (a.kind == 1) Notify(N_Claude, a.title, a.sub);
                else if (a.kind == 2 && cfg_.s.claudeDoneAlerts) Notify(N_ClaudeDone, a.title, a.sub);
                else Retarget();
                SetTimer(hwnd_, TM_DONE, 21000, nullptr);
                Invalidate();
                return TRUE;
            }
            if (cds->dwData == kCopyDataAction && cds->cbData == sizeof(int)) {
                int a = *(const int*)cds->lpData;
                if (a == 1) StartCopyText();
                else if (a == 2) { ocrPending_ = GetTickCount64(); PostMessageW(hwnd_, WM_CLIPBOARDUPDATE, 0, 0); }
                else if (a == 3) ToggleMini();
                else if ((a == 5 || a == 6) && st_ == St::Expanded && page_ == PDev) {  // test: wheel over the repo list
                    POINT pt{(LONG)(winX_ + (devList_.left + devList_.right) / 2 * scale_), (LONG)(winY_ + (devList_.top + 20) * scale_)};
                    OnWheel(a == 5 ? -120 : 120, pt);
                }
                else if (a >= 100) {  // dock: edge * 1000 + position (0..999)
                    a -= 100;
                    cfg_.s.dockEdge = std::clamp(a / 1000, 0, 3);
                    cfg_.s.dockPos = (a % 1000) / 999.0;
                    cfg_.s.dockMonitor.clear();
                    cfg_.Save();
                    if (st_ != St::Collapsed) SetState(St::Collapsed);
                    Place();
                    Retarget();
                }
                return TRUE;
            }
            if (cds->dwData == kCopyDataClick && cds->cbData == sizeof(float) * 2) {
                auto* xy = (const float*)cds->lpData;
                float x = (box_.left + box_.right) / 2 + xy[0], y = box_.top + xy[1];
                OnDown(x, y);
                OnUp(x, y);
                return TRUE;
            }
            if (cds->dwData == kCopyDataState && cds->lpData) {
                WriteState(std::wstring((const wchar_t*)cds->lpData, cds->cbData / sizeof(wchar_t)));
                return TRUE;
            }
            if (cds->dwData == kCopyDataPerf && cds->lpData) {
                perfPath_.assign((const wchar_t*)cds->lpData, cds->cbData / sizeof(wchar_t));
                perf_ = Perf{};
                lastFrameEnd_ = 0;
                perfStep_ = 0;
                PerfStep();
                return TRUE;
            }
            if (cds->dwData == kCopyDataNotify && cds->lpData) {
                std::wstring t((const wchar_t*)cds->lpData, cds->cbData / sizeof(wchar_t));
                auto k = t.find(L'\x1f');
                std::wstring title = t.substr(0, k), sub = k == std::wstring::npos ? L"" : t.substr(k + 1);
                if (st_ == St::Expanded) SetState(St::Collapsed);
                Notify(N_Custom, title.empty() ? L"Done" : title, sub);
                MessageBeep(MB_ICONINFORMATION);
                return TRUE;
            }
            if (kDev && cds->dwData == kCopyDataStatus && cds->lpData) {
                claude_.OnStatus(std::string((const char*)cds->lpData, cds->cbData));
                Invalidate();
                return TRUE;
            }
            if (cds->dwData == kCopyDataDump && cds->lpData) {
                dumpPath_.assign((const wchar_t*)cds->lpData, cds->cbData / sizeof(wchar_t));
                if (animMode_ != 1) Render();
                return TRUE;
            }
            if (cds->dwData == kCopyDataMedia && cds->cbData == sizeof(int)) {
                int c = *(const int*)cds->lpData;
                if (c == 0) Activate(H_MediaPlay, 0);
                else if (c == 1) NextTrack();
                else if (c == 2) media_.Prev();
                return TRUE;
            }
            if (cds->dwData == kCopyDataShow) {
                if (cds->cbData == sizeof(int) && cds->lpData) {
                    int p = *(const int*)cds->lpData;
                    if (PageShown(p)) page_ = p;
                }
                if (st_ == St::Expanded) Activate(H_Tab, page_);
                SetState(St::Expanded);
                SetTimer(hwnd_, TM_LEAVE, 4000, nullptr);
                return TRUE;
            }
            return FALSE;
        }
        case WM_HOTKEY:
            if (wp == 2) { StartCopyText(); return 0; }
            if (st_ == St::Expanded) SetState(St::Collapsed);
            else {
                if (claude_.Attention()) page_ = PClaude;
                SetState(St::Expanded);
                if (!hovering_) SetTimer(hwnd_, TM_LEAVE, 5000, nullptr);
            }
            return 0;
        case WM_POWERBROADCAST:
            if (wp == PBT_POWERSETTINGCHANGE) OnPower((const POWERBROADCAST_SETTING*)lp);
            else if (wp == PBT_APMRESUMEAUTOMATIC) { Place(); Invalidate(); }
            return TRUE;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            Place();
            Render();
            return 0;
        case WM_SETTINGCHANGE:
            if (wp == SPI_SETWORKAREA) { Place(); Render(); }
            return 0;
        case WM_DESTROY: {
            RevokeDragDrop(hwnd_);
            APPBARDATA abd{sizeof(abd)};
            abd.hWnd = hwnd_;
            SHAppBarMessage(ABM_REMOVE, &abd);
            if (hookThread_.joinable()) { PostThreadMessageW(hookThreadId_, WM_QUIT, 0, 0); hookThread_.join(); }
            if (fgHook_) UnhookWinEvent(fgHook_);
            UnregisterHotKey(hwnd_, 1);
            UnregisterHotKey(hwnd_, 2);
            RemoveClipboardFormatListener(hwnd_);
            SaveItems();
            backdrop_.Stop();
            downloads_.Stop();
            worker_.Stop();
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd_, m, wp, lp);
}