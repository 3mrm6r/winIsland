// Live backdrop for the liquid glass: copies the screen area behind the island (Desktop Duplication).
// The island window itself is excluded from capture, so it never sees its own pixels.
#pragma once
#include "common.h"
#include "gfx.h"

class Backdrop {
public:
    void Start(Gfx* g, HWND notify);
    void Stop();
    // Screen-pixel area to keep copied (fixed, covers the largest island) on the given monitor.
    void Configure(HMONITOR mon, RECT region);
    // Current island rectangle; redraws are only requested when this area changes on screen.
    void SetInterest(RECT r);
    void Pause(bool paused);
    // Minimum time between screen checks (lower = livelier glass, higher = less CPU)
    void SetInterval(int ms) { interval_ = ms; }
    // The render device was recreated: drop resources tied to the old one.
    void DeviceChanged() {
        std::lock_guard lk(m_);
        tex_.Reset();
        dirtyConfig_ = true;
        SetEvent(wake_);
    }
    // UI thread: the texture holding the copied area (null when unavailable), and its screen rect.
    ComPtr<ID3D11Texture2D> Texture(RECT* region, uint64_t* version);
    bool Failed() const { return failed_; }

private:
    void Loop();
    bool Open();

    Gfx* g_ = nullptr;
    HWND hwnd_ = nullptr;
    std::thread t_;
    HANDLE wake_ = nullptr;
    std::atomic<bool> stop_{false}, paused_{true}, failed_{false}, dirtyConfig_{false};
    std::atomic<int> interval_{70};
    std::mutex m_;
    HMONITOR mon_ = nullptr;
    RECT region_{}, interest_{};
    ComPtr<ID3D11Texture2D> tex_;
    RECT texRegion_{};
    uint64_t version_ = 0;
    // capture thread only
    ComPtr<IDXGIOutputDuplication> dup_;
    RECT outRect_{};
    int fails_ = 0;
};
