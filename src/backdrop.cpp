#include "backdrop.h"
#include <algorithm>

static bool Intersects(const RECT& a, const RECT& b) {
    return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

void Backdrop::Start(Gfx* g, HWND notify) {
    g_ = g;
    hwnd_ = notify;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    t_ = std::thread([this] { Loop(); });
}

void Backdrop::Stop() {
    stop_ = true;
    SetEvent(wake_);
    if (t_.joinable()) t_.join();
}

void Backdrop::Configure(HMONITOR mon, RECT region) {
    std::lock_guard lk(m_);
    if (mon == mon_ && EqualRect(&region, &region_)) return;
    mon_ = mon;
    region_ = region;
    dirtyConfig_ = true;
    SetEvent(wake_);
}

void Backdrop::SetInterest(RECT r) {
    std::lock_guard lk(m_);
    interest_ = r;
}

void Backdrop::Pause(bool p) {
    if (paused_.exchange(p) != p) SetEvent(wake_);
}

ComPtr<ID3D11Texture2D> Backdrop::Texture(RECT* region, uint64_t* version) {
    std::lock_guard lk(m_);
    if (region) *region = texRegion_;
    if (version) *version = version_;
    return tex_;
}

bool Backdrop::Open() {
    dup_.Reset();
    ID3D11Device* dev = g_->Device();
    if (!dev) return false;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> ad;
    if (FAILED(dev->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&ad))) return false;
    HMONITOR mon;
    {
        std::lock_guard lk(m_);
        mon = mon_;
    }
    ComPtr<IDXGIOutput> o;
    for (UINT i = 0; ad->EnumOutputs(i, &o) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_OUTPUT_DESC d{};
        o->GetDesc(&d);
        if (d.Monitor == mon) {
            ComPtr<IDXGIOutput1> o1;
            if (FAILED(o.As(&o1))) return false;
            outRect_ = d.DesktopCoordinates;
            return SUCCEEDED(o1->DuplicateOutput(dev, &dup_));
        }
        o.Reset();
    }
    return false;  // the monitor is driven by another GPU
}

void Backdrop::Loop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::vector<BYTE> meta;
    bool first = true;
    while (!stop_) {
        if (paused_) {
            dup_.Reset();
            WaitForSingleObject(wake_, INFINITE);
            first = true;
            continue;
        }
        if (dirtyConfig_.exchange(false)) { dup_.Reset(); first = true; }
        if (!dup_) {
            if (!Open()) {
                failed_ = ++fails_ > 3;
                WaitForSingleObject(wake_, std::min(8000, 500 * fails_));
                continue;
            }
            fails_ = 0;
            failed_ = false;
            first = true;
        }
        DXGI_OUTDUPL_FRAME_INFO fi{};
        ComPtr<IDXGIResource> res;
        HRESULT hr = dup_->AcquireNextFrame(250, &fi, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) {  // access lost (UAC, mode change, fullscreen game...)
            dup_.Reset();
            WaitForSingleObject(wake_, 400);
            continue;
        }
        RECT region, interest;
        {
            std::lock_guard lk(m_);
            region = region_;
            interest = interest_;
        }
        // to output-local coordinates
        OffsetRect(&region, -outRect_.left, -outRect_.top);
        OffsetRect(&interest, -outRect_.left, -outRect_.top);
        RECT outLocal{0, 0, outRect_.right - outRect_.left, outRect_.bottom - outRect_.top};
        IntersectRect(&region, &region, &outLocal);

        bool hitRegion = first, hitIsland = first;
        if (!first && fi.LastPresentTime.QuadPart != 0 && fi.TotalMetadataBufferSize) {
            meta.resize(fi.TotalMetadataBufferSize);
            UINT used = 0;
            if (SUCCEEDED(dup_->GetFrameMoveRects((UINT)meta.size(), (DXGI_OUTDUPL_MOVE_RECT*)meta.data(), &used))) {
                auto* mr = (DXGI_OUTDUPL_MOVE_RECT*)meta.data();
                for (UINT k = 0; k < used / sizeof(DXGI_OUTDUPL_MOVE_RECT); ++k) {
                    hitRegion |= Intersects(mr[k].DestinationRect, region);
                    hitIsland |= Intersects(mr[k].DestinationRect, interest);
                }
            }
            if (SUCCEEDED(dup_->GetFrameDirtyRects((UINT)meta.size(), (RECT*)meta.data(), &used))) {
                auto* dr = (RECT*)meta.data();
                for (UINT k = 0; k < used / sizeof(RECT); ++k) {
                    hitRegion |= Intersects(dr[k], region);
                    hitIsland |= Intersects(dr[k], interest);
                }
            }
        }
        if (hitRegion && !IsRectEmpty(&region)) {
            ComPtr<ID3D11Texture2D> frame;
            if (SUCCEEDED(res.As(&frame))) {
                int w = region.right - region.left, h = region.bottom - region.top;
                ComPtr<ID3D11Texture2D> tex;
                RECT texRegion;
                {
                    std::lock_guard lk(m_);
                    tex = tex_;
                    texRegion = texRegion_;
                }
                RECT screenRegion = region;
                OffsetRect(&screenRegion, outRect_.left, outRect_.top);
                D3D11_TEXTURE2D_DESC td{};
                if (tex) tex->GetDesc(&td);
                if (!tex || (int)td.Width != w || (int)td.Height != h) {
                    D3D11_TEXTURE2D_DESC nd{};
                    nd.Width = w;
                    nd.Height = h;
                    nd.MipLevels = 1;
                    nd.ArraySize = 1;
                    nd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    nd.SampleDesc.Count = 1;
                    nd.Usage = D3D11_USAGE_DEFAULT;
                    nd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    tex.Reset();
                    g_->Device()->CreateTexture2D(&nd, nullptr, &tex);
                }
                if (tex) {
                    D3D11_BOX box{(UINT)region.left, (UINT)region.top, 0, (UINT)region.right, (UINT)region.bottom, 1};
                    ComPtr<ID3D11DeviceContext> ctx;
                    g_->Device()->GetImmediateContext(&ctx);
                    g_->Lock();
                    ctx->CopySubresourceRegion(tex.Get(), 0, 0, 0, 0, frame.Get(), 0, &box);
                    ctx->Flush();
                    g_->Unlock();
                    std::lock_guard lk(m_);
                    tex_ = tex;
                    texRegion_ = screenRegion;
                    ++version_;
                }
            }
        }
        dup_->ReleaseFrame();
        if (hitIsland && hitRegion) PostMessageW(hwnd_, WM_APP_BACKDROP, 0, 0);
        first = false;
        // Updates accumulate in the meantime, so nothing is missed by waiting
        if (!dirtyConfig_) WaitForSingleObject(wake_, interval_);
    }
    dup_.Reset();
    CoUninitialize();
}
