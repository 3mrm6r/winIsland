// System integrations: audio, brightness, radios, resource stats, battery, mic/camera usage
#pragma once
#include "common.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <pdh.h>

// ---------- Audio (Core Audio) ----------
class Audio {
public:
    void Init(HWND hwnd);
    void Rebind();  // call after the default device changed
    float Volume() const { return vol_; }
    bool Muted() const { return muted_; }
    bool HasMic() const { return in_ != nullptr; }
    bool MicMuted() const { return micMuted_; }
    void SetVolume(float v);  // 0..1, also unmutes
    void Step(float delta);
    void SetMute(bool m);
    void SetMicMute(bool m);
    // Updates cached values from a WM_APP_VOLUME message. Returns true when it was our own change.
    bool OnNotify(WPARAM wp, LPARAM lp);

private:
    HWND hwnd_ = nullptr;
    ComPtr<IMMDeviceEnumerator> en_;
    ComPtr<IAudioEndpointVolume> out_, in_;
    IAudioEndpointVolumeCallback* outCb_ = nullptr;
    IAudioEndpointVolumeCallback* inCb_ = nullptr;
    IMMNotificationClient* devCb_ = nullptr;
    float vol_ = 0;
    bool muted_ = false, micMuted_ = false;
};

// ---------- Brightness (power scheme API; works on laptop panels) ----------
namespace Brightness {
int Get();                 // -1 when unavailable
void Set(int percent);     // blocking; call from a worker thread
}

// ---------- Wi-Fi / Bluetooth radios + network name ----------
class Radios {
public:
    void Start(HWND hwnd, Worker* w);
    int WifiState() const { return wifi_; }  // -1 missing, 0 off, 1 on
    int BtState() const { return bt_; }
    std::wstring NetworkName();
    void ToggleWifi();
    void ToggleBt();

private:
    struct Impl;
    Impl* impl_ = nullptr;
    std::atomic<int> wifi_{-1}, bt_{-1};
    friend struct Impl;
};

// ---------- Resource usage ----------
struct DiskInfo {
    wchar_t letter;
    double totalGB, freeGB;
};

struct StatsSnap {
    float cpu = 0;           // 0..1
    float gpu = -1;          // 0..1, -1 unknown
    float ram = 0;           // 0..1
    double ramUsedGB = 0, ramTotalGB = 0;
    double netDown = 0, netUp = 0;  // bytes/sec
    std::vector<DiskInfo> disks;
};

// Sample() and Close() run on the worker thread; Snapshot() is safe from any thread.
class Stats {
public:
    void Sample(bool withGpu);
    void Close();  // release PDH (GPU) resources
    StatsSnap Snapshot();

private:
    std::mutex m_;
    StatsSnap s_;
    uint64_t lastIdle_ = 0, lastTotal_ = 0;
    uint64_t lastIn_ = 0, lastOut_ = 0;
    ULONGLONG lastNetTick_ = 0;
    PDH_HQUERY q_ = nullptr;
    PDH_HCOUNTER gpuC_ = nullptr;
    bool gpuTried_ = false;
};

struct Battery {
    bool present = false;
    bool charging = false;  // on AC power
    int percent = -1;
    static Battery Read();
};

// ---------- Microphone / camera in use (privacy indicator) ----------
class Privacy {
public:
    bool Init();
    HANDLE Event(int i) const { return ev_[i]; }
    void OnSignaled(int i);  // re-arms and rechecks
    bool mic = false, cam = false;

private:
    void Arm(int i);
    static bool InUse(HKEY k, int depth);
    HKEY key_[2]{};
    HANDLE ev_[2]{};
};

// Applies the Windows dark theme to native context menus.
void EnableDarkMenus();
