// The island window: state machine, spring animations (vsync-paced), drawing and input
#pragma once
#include "common.h"
#include "config.h"
#include "gfx.h"
#include "backdrop.h"
#include "media.h"
#include "sys.h"
#include "claude.h"
#include "apps.h"
#include "dev.h"
#include "notif.h"
#include "ocr.h"
#include "tools.h"
#include <set>
#include <map>
#include <cmath>

class Island : public DropHandler {
public:
    bool Create(HINSTANCE hi);
    int Run();

    // DropHandler
    DWORD OnDragEnter(POINT pt) override;
    DWORD OnDragOver(POINT pt) override;
    void OnDragLeave() override;
    void OnDrop(const std::vector<std::wstring>& items, POINT pt) override;

private:
    enum class St { Collapsed, Peek, Expanded, Osd, Notify, Drop };
    enum Page { PHome, PApps, PDev, PTools, PClaude, PTimer, PSettings, PageCount };
    enum Kind { K_None = 0, K_Tear, K_Robot, K_Media, K_MediaTimer, K_Timer, K_Attention, K_Peek, K_Osd, K_Notify, K_Drop, K_Exp = 100 };
    enum HitId {
        H_None = 0, H_Tab, H_MediaPrev, H_MediaPlay, H_MediaNext, H_Seek, H_MediaFocus, H_Wifi, H_Bt, H_Mic, H_Shot,
        H_VolIcon, H_VolSlider, H_BriSlider, H_StatDisk, H_App, H_AppAdd, H_Shelf, H_ShelfClear, H_ClaudeConnect,
        H_OpenClaude, H_TimerMode, H_TimerPreset, H_TimerAdj, H_TimerStart, H_TimerReset, H_Toggle, H_Quit, H_DropApps,
        H_DropShelf, H_NotifyBody, H_Server, H_Project, H_PowerMode, H_DarkMode, H_CopyText,
        H_ServerStop, H_Preview, H_Emulator, H_FlutterRun, H_ClipAction, H_ChargeLimit, H_Record, H_Focus, H_CiOpen, H_ResetPos, H_ChargeSet
    };
    enum Toggle {
        TG_Glass, TG_MediaCollapsed, TG_Viz, TG_ReplaceVol, TG_Osd, TG_HideFull, TG_Privacy, TG_Battery, TG_Downloads, TG_Messages, TG_ServerAlerts, TG_Terminal, TG_GitHub, TG_ClaudeDone,
        TG_ClaudeHooks, TG_Startup, TG_Follow, TG_Peek, TG_Count
    };
    enum Notice { N_Claude, N_ClaudeDone, N_Charging, N_LowBattery, N_Timer, N_Info, N_Download, N_Custom, N_Message, N_Ocr, N_Server, N_Ci, N_GitHub };

    struct Spring {
        float x = 0, v = 0, t = 0;
        void Snap(float val) { x = t = val; v = 0; }
        bool Settled() const { return fabsf(x - t) < 0.25f && fabsf(v) < 2.5f; }
        void Step(float dt) {
            const float k = 560.f, d = 38.f;  // quick, with a small Apple-like overshoot
            v += (k * (t - x) - d * v) * dt;
            x += v * dt;
        }
    };
    struct Shape { float w, h, r; int kind; };
    struct Hit { D2D1_RECT_F r; int id; int arg; };
    struct HitRef { int id = 0, arg = 0; bool operator==(const HitRef& o) const { return id == o.id && arg == o.arg; } };
    struct Item {
        std::wstring name, target;
        ComPtr<ID2D1Bitmap> bmp;
    };
    struct Palette { D2D1_COLOR_F card, card2, card3, sub, dim; };

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK KeyHook(int code, WPARAM wp, LPARAM lp);
    static void CALLBACK WinEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    LRESULT Proc(UINT m, WPARAM wp, LPARAM lp);

    // state & animation
    void SetState(St s);
    void Retarget();
    Shape TargetShape();
    void Kick();
    void OnAnim();
    void Invalidate();
    void Render();
    void Place();
    void ApplyVisibility();
    void ApplyGlass();
    void UpdateTimers();
    void SetTimerOn(UINT id, bool on, UINT ms);
    bool NeedsContinuous() const;
    double Now() const;

    // drawing
    float KindWidth(int kind) const;
    float PageHeight(int page);
    void DrawKind(int kind, float cx, float top, float alpha, bool interactive);
    void DrawRobot(float cx, float cy, float s);
    void DrawMediaPill(float ox, float oy, float w, bool withTimer);
    void DrawTimerPill(float ox, float oy);
    void DrawAttention(float ox, float oy);
    void DrawPeek(float ox, float oy);
    void DrawExpanded(int page, float ox, float oy);
    void DrawHome(float ox, float oy);
    void DrawApps(float ox, float oy);
    void DrawClaude(float ox, float oy);
    void DrawDev(float ox, float oy);
    void DrawTools(float ox, float oy);
    void DrawTimer(float ox, float oy);
    void DrawSettings(float ox, float oy);
    void DrawOsd(float ox, float oy);
    void DrawNotify(float ox, float oy);
    void DrawDrop(float ox, float oy);
    void DrawBattery(float right, float cy);
    void DrawViz(float x, float cy, float scale, D2D1_COLOR_F c);
    void DrawArt(D2D1_RECT_F r, float rad);
    void DrawItemIcon(Item& it, D2D1_RECT_F r);
    void Card(D2D1_RECT_F r, float rad, bool hot = false);
    void RoundButton(int id, int arg, float cx, float cy, float rad, wchar_t glyph, Font f, bool enabled, bool filled);
    void AddHit(D2D1_RECT_F r, int id, int arg = 0);
    bool Hot(int id, int arg = 0) const;

    // input
    const Hit* HitAt(float x, float y) const;
    void OnMouseMove(float x, float y, WPARAM keys);
    void OnDown(float x, float y);
    void OnUp(float x, float y);
    void OnRight(float x, float y);
    void OnWheel(int delta, POINT screen);
    void Activate(int id, int arg);
    void BackgroundClick();
    void SliderTo(int id, float x);
    int Menu(std::initializer_list<std::pair<int, const wchar_t*>> items);

    // features
    void ShowOsd(int kind, float val, bool muted);
    void Notify(int kind, const std::wstring& title, const std::wstring& sub);
    void SetBrightness(int v);
    void OnMedia();
    void FocusMediaApp();
    HWND FindMediaWindow();
    void NextTrack();
    void DevRefresh(bool git);
    void BtRefresh();
    void StartCopyText();
    void ToolsOpen();
    void ToolsRefresh();
    void ReadModes();
    static bool PageShown(int p);          // the standard edition has no Dev and Claude pages
    static const std::vector<int>& Toggles();  // settings shown in this edition
    void ClipAction(int a);
    void GitHubPoll();
    bool Focusing() const;
    void SetFocus(bool on);
    void ScanServers();
    void OnPower(const POWERBROADCAST_SETTING* ps);
    void LoadItems();
    void EnsureIcons();
    void AddApps(const std::vector<std::wstring>& targets);
    void AddShelf(const std::vector<std::wstring>& files);
    void SaveItems();
    bool GetToggle(int t);
    void SetToggle(int t, bool v);
    void UpdateKeyHook();
    void Status(const std::wstring& s);
    bool InterceptVolume() const;
    void Trim();
    void SampleStats(bool gpu);

    // timer
    int TimerRemain() const;
    void TimerStartPause();
    void TimerReset();
    void TimerFinished();

    HWND hwnd_ = nullptr;
    Config cfg_;
    Gfx g_;
    Backdrop backdrop_;
    Worker worker_;
    Media media_;
    Audio audio_;
    Radios radios_;
    Stats stats_;
    Privacy privacy_;
    Claude claude_;
    ClaudeView claudeView_;
    MediaInfo mi_;
    ComPtr<ID2D1Bitmap> artBmp_;
    uint64_t artVer_ = ~0ull;
    int bmpGen_ = 0;
    ComPtr<ID2D1Bitmap1> backBmp_;
    ID3D11Texture2D* backTex_ = nullptr;
    RECT backRegion_{};
    Palette pal_{};

    St st_ = St::Collapsed;
    int page_ = PHome;
    Spring w_, h_, r_;
    int kind_ = K_Robot, prevKind_ = K_None;
    float kindT_ = 1.f;
    int animMode_ = 0;  // 0 idle, 1 vsync-paced, 2 slow timer (visualizer / pulses)
    double lastFrame_ = 0, blinkStart_ = -1, lastRender_ = 0;
    float vizPhase_ = 0;
    LARGE_INTEGER qpcFreq_{};
    std::map<UINT, bool> timerOn_;
    bool renderPending_ = false;
    std::wstring dumpPath_;

    // placement
    HMONITOR mon_ = nullptr;
    float dpi_ = 96, scale_ = 1;
    int centerX_ = 0, topY_ = 0, winX_ = 0, winY_ = 0, winW_ = 0, winH_ = 0;
    RECT lastRgn_{};
    float anchorX_ = 0, anchorY_ = 0;  // DIPs inside the window: where the island sits along its edge
    D2D1_RECT_F BoxFor(float W, float H) const;
    void DockAt(POINT screen);       // snap to the nearest edge under the cursor
    void ResetPosition();
    void ToggleMini();
    bool rDown_ = false, rDragging_ = false, rPending_ = false;
    POINT rStart_{};
    D2D1_POINT_2F rPendingPt_{};
    ULONGLONG rLastUp_ = 0;
    int lastRgnR_ = -1;
    bool lastRgnDots_ = false;
    bool fullscreen_ = false, visible_ = true;
    D2D1_RECT_F box_{};

    // input
    std::vector<Hit> hits_;
    bool interactive_ = false;
    HitRef hot_, press_;
    POINT pressPt_{};
    int dragSlider_ = 0;
    bool tracking_ = false, hovering_ = false, modal_ = false, dragOut_ = false, pressConsumed_ = false;
    D2D1_RECT_F slider_[2]{}, seekBar_{};
    int dropZone_ = -1;

    // features
    int osdKind_ = 0;
    float osdVal_ = 0;
    bool osdMuted_ = false;
    int nKind_ = N_Info;
    std::wstring nTitle_, nSub_, nPath_;
    HWND refocus_ = nullptr;
    // dev page
    std::mutex devMx_;
    std::vector<DevServer> servers_;
    std::vector<DevProject> projects_;
    std::atomic<bool> devBusy_{false};
    int powerMode_ = -1;   // Windows power mode
    int perfMode_ = -1;    // what the Home row shows: 0 silent, 1 balanced, 2 performance, 3 turbo
    bool asus_ = false;
    float devScroll_ = 0;
    D2D1_RECT_F devList_{};
    void SetPerfMode(int m);
    bool darkMode_ = true;
    std::vector<BtBattery> btBatt_;
    std::atomic<bool> btBusy_{false};
    DownloadWatcher downloads_;
    NotificationReader notices_;
    ComPtr<ID2D1Bitmap> noticeIcon_;
    std::wstring nAumid_, nApp_, nUrl_;
    ULONGLONG ocrPending_ = 0;
    std::wstring ocrHotkey_;
    std::set<int> knownPorts_;
    struct Perf {
        int frames = 0, renders = 0;
        double renderSum = 0, renderMax = 0, endSum = 0, endMax = 0, waitSum = 0, waitMax = 0, gapMax = 0;
        double statsSum = 0, statsMax = 0;
        int statsN = 0;
    } perf_;
    std::wstring perfPath_;
    int perfStep_ = 0;
    double lastFrameEnd_ = 0;
    void PerfStep();
    void WriteState(const std::wstring& path);
    bool portsInit_ = false;
    std::atomic<bool> scanBusy_{false}, statsBusy_{false}, toolsBusy_{false}, ghBusy_{false};
    // tools page
    tools::ClipInfo clip_;
    std::vector<tools::AndroidDevice> devices_;
    std::vector<std::wstring> avds_;
    std::wstring flutterDir_;
    tools::BatteryHealth health_;
    bool focus_ = false, terminalAlerts_ = false;
    int focusMissed_ = 0;
    // GitHub CI
    std::map<std::wstring, tools::CiRun> ci_;
    std::set<std::wstring> ghSeen_;
    bool ghInit_ = false;
    int statsCount_ = 0;
    int brightness_ = -1;
    std::atomic<int> brightWant_{-1};
    std::atomic<bool> brightBusy_{false};
    int lastAc_ = -1, lastBattery_ = -1;
    bool warned20_ = false, warned10_ = false;
    bool hooks_ = false;
    int statusLine_ = 0;
    int diskIdx_ = 0;
    std::wstring status_;
    ULONGLONG statusUntil_ = 0;
    std::wstring hotkeyText_;
    HHOOK keyHook_ = nullptr;
    std::thread hookThread_;
    DWORD hookThreadId_ = 0;
    std::atomic<bool> interceptVol_{false};
    HWINEVENTHOOK fgHook_ = nullptr;
    UINT taskbarMsg_ = 0;
    ULONGLONG lastTrim_ = 0, startTick_ = 0;

    std::vector<Item> apps_, shelf_;
    std::mutex iconMx_;
    std::map<std::wstring, std::vector<uint32_t>> iconCache_;
    bool iconsLoading_ = false;
    int iconPx_ = 0;

    // timer / pomodoro
    int tMode_ = 0;
    int tTotal_ = 25 * 60, tRemain_ = 25 * 60;
    bool tRunning_ = false, tPaused_ = false;
    ULONGLONG tEnd_ = 0;
    int pomoPhase_ = 0, pomoRound_ = 1;
};
