#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include "sys.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <powrprof.h>
#include <pdhmsg.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <algorithm>

#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "pdh.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ole32.lib")

// ============================================================ Worker
void Worker::Start(std::function<void()> init) {
    t_ = std::thread([this, init] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        if (init) init();
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lk(m_);
                cv_.wait(lk, [this] { return stop_ || !q_.empty(); });
                if (stop_) return;
                job = std::move(q_.front());
                q_.pop_front();
            }
            try { job(); } catch (...) {}
        }
    });
}

void Worker::Post(std::function<void()> job) {
    {
        std::lock_guard lk(m_);
        q_.push_back(std::move(job));
    }
    cv_.notify_one();
}

void Worker::Stop() {
    {
        std::lock_guard lk(m_);
        stop_ = true;
    }
    cv_.notify_one();
    if (t_.joinable()) t_.detach();  // process is exiting; do not wait on WinRT calls
}

// ============================================================ Audio
// {5C1B7E2E-8A35-4C1F-9C1B-0D1E57A1B2C3} - marks volume changes made by WinIsland itself
static const GUID kSelfCtx = {0x5c1b7e2e, 0x8a35, 0x4c1f, {0x9c, 0x1b, 0x0d, 0x1e, 0x57, 0xa1, 0xb2, 0xc3}};

namespace {
class VolCb : public IAudioEndpointVolumeCallback {
    LONG ref_ = 1;
    HWND hwnd_;
    LPARAM capture_;
public:
    VolCb(HWND h, bool capture) : hwnd_(h), capture_(capture ? 1 : 0) {}
    STDMETHODIMP QueryInterface(REFIID iid, void** pp) override {
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IAudioEndpointVolumeCallback)) {
            *pp = this;
            AddRef();
            return S_OK;
        }
        *pp = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return r;
    }
    STDMETHODIMP OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA d) override {
        WPARAM wp = (WPARAM)(UINT)(d->fMasterVolume * 1000 + 0.5f) | (d->bMuted ? 0x10000 : 0) |
                    (IsEqualGUID(d->guidEventContext, kSelfCtx) ? 0x20000 : 0);
        PostMessageW(hwnd_, WM_APP_VOLUME, wp, capture_);
        return S_OK;
    }
};

class DevCb : public IMMNotificationClient {
    LONG ref_ = 1;
    HWND hwnd_;
public:
    explicit DevCb(HWND h) : hwnd_(h) {}
    STDMETHODIMP QueryInterface(REFIID iid, void** pp) override {
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IMMNotificationClient)) {
            *pp = this;
            AddRef();
            return S_OK;
        }
        *pp = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return r;
    }
    STDMETHODIMP OnDefaultDeviceChanged(EDataFlow, ERole role, LPCWSTR) override {
        if (role == eConsole) PostMessageW(hwnd_, WM_APP_AUDIODEV, 0, 0);
        return S_OK;
    }
    STDMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};
}  // namespace

void Audio::Init(HWND hwnd) {
    hwnd_ = hwnd;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en_)))) return;
    devCb_ = new DevCb(hwnd);
    en_->RegisterEndpointNotificationCallback(devCb_);
    Rebind();
}

void Audio::Rebind() {
    if (!en_) return;
    if (out_ && outCb_) out_->UnregisterControlChangeNotify(outCb_);
    if (in_ && inCb_) in_->UnregisterControlChangeNotify(inCb_);
    out_.Reset();
    in_.Reset();
    if (!outCb_) outCb_ = new VolCb(hwnd_, false);
    if (!inCb_) inCb_ = new VolCb(hwnd_, true);

    ComPtr<IMMDevice> dev;
    if (SUCCEEDED(en_->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) &&
        SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)out_.GetAddressOf()))) {
        out_->RegisterControlChangeNotify(outCb_);
        out_->GetMasterVolumeLevelScalar(&vol_);
        BOOL m = FALSE;
        out_->GetMute(&m);
        muted_ = m != FALSE;
    }
    dev.Reset();
    if (SUCCEEDED(en_->GetDefaultAudioEndpoint(eCapture, eConsole, &dev)) &&
        SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)in_.GetAddressOf()))) {
        in_->RegisterControlChangeNotify(inCb_);
        BOOL m = FALSE;
        in_->GetMute(&m);
        micMuted_ = m != FALSE;
    }
}

void Audio::SetVolume(float v) {
    v = std::clamp(v, 0.f, 1.f);
    vol_ = v;
    if (!out_) return;
    out_->SetMasterVolumeLevelScalar(v, &kSelfCtx);
    if (muted_ && v > 0) { out_->SetMute(FALSE, &kSelfCtx); muted_ = false; }
}

void Audio::Step(float d) { SetVolume(vol_ + d); }

void Audio::SetMute(bool m) {
    muted_ = m;
    if (out_) out_->SetMute(m, &kSelfCtx);
}

void Audio::SetMicMute(bool m) {
    micMuted_ = m;
    if (in_) in_->SetMute(m, &kSelfCtx);
}

bool Audio::OnNotify(WPARAM wp, LPARAM lp) {
    bool muted = (wp & 0x10000) != 0;
    if (lp) micMuted_ = muted;
    else {
        vol_ = (wp & 0xFFFF) / 1000.f;
        muted_ = muted;
    }
    return (wp & 0x20000) != 0;
}

// ============================================================ Brightness
// Display brightness setting of the active power scheme (applies to the built-in panel).
static const GUID kVideoSubgroup = {0x7516b95f, 0xf776, 0x4464, {0x8c, 0x53, 0x06, 0x16, 0x7f, 0x40, 0xcc, 0x99}};
static const GUID kVideoBrightness = {0xaded5e82, 0xb909, 0x4619, {0x99, 0x49, 0xf5, 0xd7, 0x1d, 0xac, 0x0b, 0xcb}};

int Brightness::Get() {
    GUID* scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) != ERROR_SUCCESS) return -1;
    SYSTEM_POWER_STATUS ps{};
    GetSystemPowerStatus(&ps);
    DWORD v = 0;
    DWORD r = ps.ACLineStatus == 1 ? PowerReadACValueIndex(nullptr, scheme, &kVideoSubgroup, &kVideoBrightness, &v)
                                   : PowerReadDCValueIndex(nullptr, scheme, &kVideoSubgroup, &kVideoBrightness, &v);
    LocalFree(scheme);
    return r == ERROR_SUCCESS ? (int)v : -1;
}

void Brightness::Set(int pct) {
    pct = std::clamp(pct, 0, 100);
    GUID* scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) != ERROR_SUCCESS) return;
    PowerWriteACValueIndex(nullptr, scheme, &kVideoSubgroup, &kVideoBrightness, pct);
    PowerWriteDCValueIndex(nullptr, scheme, &kVideoSubgroup, &kVideoBrightness, pct);
    PowerSetActiveScheme(nullptr, scheme);
    LocalFree(scheme);
}

// ============================================================ Radios
using namespace winrt::Windows::Devices::Radios;
using namespace winrt::Windows::Networking::Connectivity;

struct Radios::Impl {
    Radios* self;
    HWND hwnd;
    Worker* w;
    Radio wifi{nullptr}, bt{nullptr};
    Radio::StateChanged_revoker r1, r2;
    std::mutex m;
    std::wstring netName;

    void Update() {
        try { self->wifi_ = wifi ? (wifi.State() == RadioState::On ? 1 : 0) : -1; } catch (...) {}
        try { self->bt_ = bt ? (bt.State() == RadioState::On ? 1 : 0) : -1; } catch (...) {}
        PostMessageW(hwnd, WM_APP_RADIO, 0, 0);
    }

    void UpdateNet() {
        std::wstring name;
        try {
            auto p = NetworkInformation::GetInternetConnectionProfile();
            if (p) {
                if (p.IsWlanConnectionProfile()) name = p.ProfileName().c_str();
                else if (p.IsWwanConnectionProfile()) name = L"Cellular";
                else name = L"Ethernet";
            }
        } catch (...) {}
        {
            std::lock_guard lk(m);
            netName = name;
        }
        PostMessageW(hwnd, WM_APP_RADIO, 0, 0);
    }

    void Toggle(Radio r) {
        if (!r) return;
        try {
            auto target = r.State() == RadioState::On ? RadioState::Off : RadioState::On;
            auto st = r.SetStateAsync(target).get();
            if (st != RadioAccessStatus::Allowed)
                ShellExecuteW(nullptr, L"open", r.Kind() == RadioKind::Bluetooth ? L"ms-settings:bluetooth" : L"ms-settings:network-wifi",
                              nullptr, nullptr, SW_SHOWNORMAL);
        } catch (...) {}
        Update();
    }
};

void Radios::Start(HWND hwnd, Worker* w) {
    impl_ = new Impl{this, hwnd, w};
    Impl* im = impl_;
    w->Post([im] {
        try {
            Radio::RequestAccessAsync().get();
            for (auto const& r : Radio::GetRadiosAsync().get()) {
                if (r.Kind() == RadioKind::WiFi && !im->wifi) {
                    im->wifi = r;
                    im->r1 = r.StateChanged(winrt::auto_revoke, [im](auto&&, auto&&) { im->w->Post([im] { im->Update(); }); });
                } else if (r.Kind() == RadioKind::Bluetooth && !im->bt) {
                    im->bt = r;
                    im->r2 = r.StateChanged(winrt::auto_revoke, [im](auto&&, auto&&) { im->w->Post([im] { im->Update(); }); });
                }
            }
        } catch (...) {}
        im->Update();
        try {
            NetworkInformation::NetworkStatusChanged([im](auto&&) { im->w->Post([im] { im->UpdateNet(); }); });
        } catch (...) {}
        im->UpdateNet();
    });
}

std::wstring Radios::NetworkName() {
    if (!impl_) return {};
    std::lock_guard lk(impl_->m);
    return impl_->netName;
}

void Radios::ToggleWifi() {
    Impl* im = impl_;
    if (im) im->w->Post([im] { im->Toggle(im->wifi); });
}

void Radios::ToggleBt() {
    Impl* im = impl_;
    if (im) im->w->Post([im] { im->Toggle(im->bt); });
}

// ============================================================ Stats
static uint64_t FtToU64(const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }

StatsSnap Stats::Snapshot() {
    std::lock_guard lk(m_);
    return s_;
}

void Stats::Sample(bool withGpu) {
    StatsSnap n = s_;  // only this (worker) thread writes s_
    float& cpu = n.cpu;
    float& gpu = n.gpu;
    double& netDown = n.netDown;
    double& netUp = n.netUp;
    std::vector<DiskInfo>& disks = n.disks;
    // CPU
    FILETIME idle, kern, user;
    if (GetSystemTimes(&idle, &kern, &user)) {
        uint64_t i = FtToU64(idle), t = FtToU64(kern) + FtToU64(user);
        if (lastTotal_ && t > lastTotal_) cpu = 1.f - (float)(i - lastIdle_) / (float)(t - lastTotal_);
        cpu = std::clamp(cpu, 0.f, 1.f);
        lastIdle_ = i;
        lastTotal_ = t;
    }
    // RAM
    MEMORYSTATUSEX ms{sizeof(ms)};
    if (GlobalMemoryStatusEx(&ms)) {
        n.ramTotalGB = ms.ullTotalPhys / 1073741824.0;
        n.ramUsedGB = (ms.ullTotalPhys - ms.ullAvailPhys) / 1073741824.0;
        n.ram = (float)(n.ramUsedGB / n.ramTotalGB);
    }
    // Disks (fixed drives only)
    disks.clear();
    DWORD mask = GetLogicalDrives();
    for (int d = 2; d < 26; ++d) {
        if (!(mask & (1u << d))) continue;
        wchar_t root[] = {(wchar_t)(L'A' + d), L':', L'\\', 0};
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        ULARGE_INTEGER freeB, total, totalFree;
        if (GetDiskFreeSpaceExW(root, &freeB, &total, &totalFree) && total.QuadPart)
            disks.push_back({root[0], total.QuadPart / 1073741824.0, totalFree.QuadPart / 1073741824.0});
    }
    // Network throughput (physical adapters)
    PMIB_IF_TABLE2 tbl = nullptr;
    if (GetIfTable2(&tbl) == NO_ERROR) {
        uint64_t in = 0, out = 0;
        for (ULONG k = 0; k < tbl->NumEntries; ++k) {
            auto& r = tbl->Table[k];
            if (!r.InterfaceAndOperStatusFlags.HardwareInterface || r.InterfaceAndOperStatusFlags.FilterInterface) continue;
            if (r.OperStatus != IfOperStatusUp || r.Type == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            in += r.InOctets;
            out += r.OutOctets;
        }
        FreeMibTable(tbl);
        ULONGLONG now = GetTickCount64();
        if (lastNetTick_ && now > lastNetTick_ && in >= lastIn_ && out >= lastOut_) {
            double dt = (now - lastNetTick_) / 1000.0;
            netDown = (in - lastIn_) / dt;
            netUp = (out - lastOut_) / dt;
        }
        lastIn_ = in;
        lastOut_ = out;
        lastNetTick_ = now;
    }
    // GPU (3D engine utilization) via PDH, opened lazily
    if (!withGpu) {
    } else if (!q_ && !gpuTried_) {
        gpuTried_ = true;
        if (PdhOpenQueryW(nullptr, 0, &q_) == ERROR_SUCCESS) {
            if (PdhAddEnglishCounterW(q_, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &gpuC_) != ERROR_SUCCESS) {
                PdhCloseQuery(q_);
                q_ = nullptr;
            } else {
                PdhCollectQueryData(q_);
            }
        }
    } else if (q_) {
        if (PdhCollectQueryData(q_) == ERROR_SUCCESS) {
            DWORD bytes = 0, count = 0;
            PDH_STATUS s = PdhGetFormattedCounterArrayW(gpuC_, PDH_FMT_DOUBLE, &bytes, &count, nullptr);
            if (s == PDH_MORE_DATA && bytes) {
                std::vector<BYTE> buf(bytes);
                auto* items = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data();
                if (PdhGetFormattedCounterArrayW(gpuC_, PDH_FMT_DOUBLE, &bytes, &count, items) == ERROR_SUCCESS) {
                    double sum = 0;
                    for (DWORD k = 0; k < count; ++k)
                        if (items[k].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[k].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                            sum += items[k].FmtValue.doubleValue;
                    gpu = (float)std::clamp(sum / 100.0, 0.0, 1.0);
                }
            }
        }
    }
    std::lock_guard lk(m_);
    s_ = std::move(n);
}

void Stats::Close() {
    if (q_) PdhCloseQuery(q_);
    q_ = nullptr;
    gpuC_ = nullptr;
    gpuTried_ = false;
}

Battery Battery::Read() {
    Battery b;
    SYSTEM_POWER_STATUS ps{};
    if (!GetSystemPowerStatus(&ps)) return b;
    b.present = !(ps.BatteryFlag & 128) && ps.BatteryFlag != 255;
    b.charging = ps.ACLineStatus == 1;
    b.percent = ps.BatteryLifePercent <= 100 ? ps.BatteryLifePercent : -1;
    return b;
}

// ============================================================ Privacy (mic / camera in use)
static const wchar_t* kConsentKeys[2] = {
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone",
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\webcam",
};

bool Privacy::Init() {
    for (int i = 0; i < 2; ++i) {
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kConsentKeys[i], 0, KEY_READ | KEY_NOTIFY, &key_[i]) != ERROR_SUCCESS) continue;
        ev_[i] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Arm(i);
    }
    mic = key_[0] && InUse(key_[0], 0);
    cam = key_[1] && InUse(key_[1], 0);
    return key_[0] || key_[1];
}

void Privacy::Arm(int i) {
    if (key_[i] && ev_[i])
        RegNotifyChangeKeyValue(key_[i], TRUE, REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_CHANGE_NAME, ev_[i], TRUE);
}

bool Privacy::InUse(HKEY k, int depth) {
    ULONGLONG start = 0, stop = 0;
    DWORD sz = sizeof(start);
    bool hasStart = RegQueryValueExW(k, L"LastUsedTimeStart", nullptr, nullptr, (BYTE*)&start, &sz) == ERROR_SUCCESS;
    sz = sizeof(stop);
    bool hasStop = RegQueryValueExW(k, L"LastUsedTimeStop", nullptr, nullptr, (BYTE*)&stop, &sz) == ERROR_SUCCESS;
    if (hasStart && hasStop && start != 0 && stop == 0) return true;
    if (depth >= 2) return false;
    wchar_t name[512];
    for (DWORD i = 0;; ++i) {
        DWORD n = (DWORD)std::size(name);
        if (RegEnumKeyExW(k, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY sub;
        if (RegOpenKeyExW(k, name, 0, KEY_READ, &sub) == ERROR_SUCCESS) {
            bool u = InUse(sub, depth + 1);
            RegCloseKey(sub);
            if (u) return true;
        }
    }
    return false;
}

void Privacy::OnSignaled(int i) {
    Arm(i);
    if (i == 0) mic = InUse(key_[0], 0);
    else cam = InUse(key_[1], 0);
}

// ============================================================ Dark context menus
void EnableDarkMenus() {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setMode = (SetPreferredAppModeFn)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto flush = (FlushMenuThemesFn)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (setMode) setMode(2);  // ForceDark
    if (flush) flush();
}
