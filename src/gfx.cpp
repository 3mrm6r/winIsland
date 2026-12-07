#include "gfx.h"
#include <algorithm>
#include <cmath>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "dcomp.lib")

static bool HasFamily(IDWriteFontCollection* c, const wchar_t* name) {
    UINT32 i;
    BOOL exists = FALSE;
    return SUCCEEDED(c->FindFamilyName(name, &i, &exists)) && exists;
}

// Pick the GPU that drives the island's monitor (needed for screen capture), else the low-power GPU.
static ComPtr<IDXGIAdapter1> PickAdapter(HMONITOR mon) {
    ComPtr<IDXGIFactory1> fac;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&fac)))) return nullptr;
    ComPtr<IDXGIAdapter1> a;
    for (UINT i = 0; fac->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
        ComPtr<IDXGIOutput> o;
        for (UINT k = 0; a->EnumOutputs(k, &o) != DXGI_ERROR_NOT_FOUND; ++k) {
            DXGI_OUTPUT_DESC d{};
            o->GetDesc(&d);
            if (d.Monitor == mon) return a;
            o.Reset();
        }
        a.Reset();
    }
    ComPtr<IDXGIFactory6> f6;
    if (SUCCEEDED(fac.As(&f6)) &&
        SUCCEEDED(f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_MINIMUM_POWER, IID_PPV_ARGS(&a))))
        return a;
    return nullptr;
}

bool Gfx::CreateDevice(HMONITOR mon) {
    d3d_.Reset(); dev_.Reset(); dc_.Reset(); br_.Reset(); rimBr_.Reset(); sheenBr_.Reset();
    swap_.Reset(); visual_.Reset(); dtarget_.Reset(); dcomp_.Reset();
    if (waitable_) { CloseHandle(waitable_); waitable_ = nullptr; }
    target_.Reset(); shadowCl_.Reset(); border_.Reset(); blur_.Reset(); sat_.Reset(); border2_.Reset(); blur2_.Reset(); shadow_.Reset();

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    ComPtr<IDXGIAdapter1> ad = PickAdapter(mon);
    HRESULT hr = D3D11CreateDevice(ad.Get(), ad ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, (UINT)std::size(levels), D3D11_SDK_VERSION, &d3d_,
                                   nullptr, nullptr);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                               (UINT)std::size(levels), D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr)) return false;
    ComPtr<ID3D11DeviceContext> ctx;
    d3d_->GetImmediateContext(&ctx);
    ComPtr<ID3D11Multithread> mtx;
    if (SUCCEEDED(ctx.As(&mtx))) mtx->SetMultithreadProtected(TRUE);

    ComPtr<IDXGIDevice> dxgi;
    d3d_.As(&dxgi);
    if (FAILED(f_->CreateDevice(dxgi.Get(), &dev_))) return false;
    dev_->SetMaximumTextureMemory(12ull << 20);  // keep Direct2D's effect cache small
    if (FAILED(dev_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (textParams_) dc_->SetTextRenderingParams(textParams_.Get());
    dc_->CreateSolidColorBrush(D2D1::ColorF(0), &br_);

    // Specular rim: bright top-left, faint middle, soft bottom-right
    D2D1_GRADIENT_STOP rim[] = {{0.f, D2D1::ColorF(1, 1, 1, 0.75f)}, {0.28f, D2D1::ColorF(1, 1, 1, 0.16f)},
                                {0.62f, D2D1::ColorF(1, 1, 1, 0.05f)}, {1.f, D2D1::ColorF(1, 1, 1, 0.38f)}};
    ComPtr<ID2D1GradientStopCollection> rimStops, sheenStops;
    dc_->CreateGradientStopCollection(rim, 4, &rimStops);
    dc_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {1, 1}), rimStops.Get(), &rimBr_);
    D2D1_GRADIENT_STOP sheen[] = {{0.f, D2D1::ColorF(1, 1, 1, 0.16f)}, {0.5f, D2D1::ColorF(1, 1, 1, 0.03f)}, {1.f, D2D1::ColorF(1, 1, 1, 0.f)}};
    dc_->CreateGradientStopCollection(sheen, 3, &sheenStops);
    dc_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {0, 1}), sheenStops.Get(), &sheenBr_);

    // Effect graph for the glass: clamp edges -> blur -> boost saturation
    dc_->CreateEffect(CLSID_D2D1Border, &border_);
    dc_->CreateEffect(CLSID_D2D1GaussianBlur, &blur_);
    dc_->CreateEffect(CLSID_D2D1Saturation, &sat_);
    dc_->CreateEffect(CLSID_D2D1Border, &border2_);
    dc_->CreateEffect(CLSID_D2D1GaussianBlur, &blur2_);
    dc_->CreateEffect(CLSID_D2D1Shadow, &shadow_);
    if (!border_ || !blur_ || !sat_ || !border2_ || !blur2_ || !shadow_) return false;
    for (auto* b : {border_.Get(), border2_.Get()}) {
        b->SetValue(D2D1_BORDER_PROP_EDGE_MODE_X, D2D1_BORDER_EDGE_MODE_CLAMP);
        b->SetValue(D2D1_BORDER_PROP_EDGE_MODE_Y, D2D1_BORDER_EDGE_MODE_CLAMP);
    }
    blur_->SetInputEffect(0, border_.Get());
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 14.f);
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED);
    sat_->SetInputEffect(0, blur_.Get());
    sat_->SetValue(D2D1_SATURATION_PROP_SATURATION, 1.7f);
    blur2_->SetInputEffect(0, border2_.Get());
    blur2_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 2.5f);
    blur2_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    shadow_->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 7.f);
    shadow_->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0, 0, 0, 0.55f));
    ++gen_;
    if (hwnd_ && swW_ && swH_) CreateSwapChain();
    return true;
}

bool Gfx::Init(HMONITOR mon) {
    mon_ = mon;
    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory1), &opts, (void**)f_.GetAddressOf())))
        return false;
    f_.As(&mt_);
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dw_.GetAddressOf())))
        return false;
    // Crisper grayscale text on a transparent surface
    dw_->CreateCustomRenderingParams(1.8f, 0.9f, 0.f, DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, &textParams_);

    ComPtr<IDWriteFontCollection> sys;
    dw_->GetSystemFontCollection(&sys);
    const wchar_t* text = HasFamily(sys.Get(), L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
    const wchar_t* disp = HasFamily(sys.Get(), L"Segoe UI Variable Display") ? L"Segoe UI Variable Display" : L"Segoe UI";
    const wchar_t* icon = HasFamily(sys.Get(), L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    struct Def { const wchar_t* fam; float size; DWRITE_FONT_WEIGHT w; };
    const Def defs[(int)Font::Count] = {
        {text, 11.f, DWRITE_FONT_WEIGHT_NORMAL},     {text, 12.5f, DWRITE_FONT_WEIGHT_NORMAL},
        {text, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD}, {text, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD},
        {disp, 15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD},  {disp, 22.f, DWRITE_FONT_WEIGHT_SEMI_BOLD},
        {disp, 46.f, DWRITE_FONT_WEIGHT_SEMI_BOLD},  {icon, 12.f, DWRITE_FONT_WEIGHT_NORMAL},
        {icon, 14.f, DWRITE_FONT_WEIGHT_NORMAL},     {icon, 16.f, DWRITE_FONT_WEIGHT_NORMAL},
        {icon, 20.f, DWRITE_FONT_WEIGHT_NORMAL},     {icon, 24.f, DWRITE_FONT_WEIGHT_NORMAL},
    };
    for (int i = 0; i < (int)Font::Count; ++i) {
        if (FAILED(dw_->CreateTextFormat(defs[i].fam, nullptr, defs[i].w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                         defs[i].size, L"", &fmt_[i])))
            return false;
        fmt_[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> sign;
        dw_->CreateEllipsisTrimmingSign(fmt_[i].Get(), &sign);
        fmt_[i]->SetTrimming(&trim, sign.Get());
    }
    f_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                      D2D1_LINE_JOIN_ROUND),
                          nullptr, 0, &round_);
    return CreateDevice(mon);
}

void Gfx::Lock() { if (mt_) mt_->Enter(); }
void Gfx::Unlock() { if (mt_) mt_->Leave(); }

void Gfx::PrepareShadow(D2D1_RECT_F box, float rad, float dpi) {
    shadowCl_.Reset();
    if (!dc_) return;
    ComPtr<ID2D1CommandList> cl;
    if (FAILED(dc_->CreateCommandList(&cl))) return;
    dc_->SetTarget(cl.Get());
    dc_->SetDpi(dpi, dpi);
    dc_->BeginDraw();
    br_->SetColor(D2D1::ColorF(0, 0, 0, 1));
    dc_->FillRoundedRectangle(D2D1::RoundedRect(box, rad, rad), br_.Get());
    dc_->EndDraw();
    if (SUCCEEDED(cl->Close())) shadowCl_ = cl;
    dc_->SetTarget(nullptr);
}

bool Gfx::CreateSwapChain() {
    target_.Reset();
    visual_.Reset();
    dtarget_.Reset();
    dcomp_.Reset();
    swap_.Reset();
    if (waitable_) { CloseHandle(waitable_); waitable_ = nullptr; }
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> ad;
    ComPtr<IDXGIFactory2> fac;
    if (FAILED(d3d_.As(&dxgi)) || FAILED(dxgi->GetAdapter(&ad)) || FAILED(ad->GetParent(IID_PPV_ARGS(&fac)))) return false;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = swW_;
    sd.Height = swH_;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    ComPtr<IDXGISwapChain1> sc1;
    if (FAILED(fac->CreateSwapChainForComposition(d3d_.Get(), &sd, nullptr, &sc1)) || FAILED(sc1.As(&swap_))) return false;
    swap_->SetMaximumFrameLatency(1);
    waitable_ = swap_->GetFrameLatencyWaitableObject();
    if (FAILED(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&dcomp_))) ||
        FAILED(dcomp_->CreateTargetForHwnd(hwnd_, TRUE, &dtarget_)) || FAILED(dcomp_->CreateVisual(&visual_)))
        return false;
    visual_->SetContent(swap_.Get());
    dtarget_->SetRoot(visual_.Get());
    dcomp_->Commit();
    ComPtr<IDXGISurface> surf;
    if (FAILED(swap_->GetBuffer(0, IID_PPV_ARGS(&surf)))) return false;
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    return SUCCEEDED(dc_->CreateBitmapFromDxgiSurface(surf.Get(), &bp, &target_));
}

bool Gfx::Attach(HWND hwnd, int w, int h) {
    w = std::max(w, 8);
    h = std::max(h, 8);
    if (hwnd == hwnd_ && w == swW_ && h == swH_ && swap_) return true;
    bool sameWindow = hwnd == hwnd_ && swap_;
    hwnd_ = hwnd;
    swW_ = w;
    swH_ = h;
    if (sameWindow) {  // resize in place
        target_.Reset();
        if (SUCCEEDED(swap_->ResizeBuffers(2, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))) {
            ComPtr<IDXGISurface> surf;
            swap_->GetBuffer(0, IID_PPV_ARGS(&surf));
            D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                                 D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            return SUCCEEDED(dc_->CreateBitmapFromDxgiSurface(surf.Get(), &bp, &target_));
        }
    }
    return CreateSwapChain();
}

void Gfx::WaitFrame() {
    if (waitable_) WaitForSingleObjectEx(waitable_, 40, TRUE);
}

bool Gfx::Begin(float dpi) {
    if (!dc_ && !CreateDevice(mon_)) return false;
    if (!target_ && !CreateSwapChain()) return false;
    dc_->SetTarget(target_.Get());
    dc_->SetDpi(dpi, dpi);
    dc_->BeginDraw();
    dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
    drawing_ = true;
    alpha = 1.f;
    return true;
}

void Gfx::End(const std::wstring& dumpPath, int x, int y) {
    if (!drawing_) return;
    drawing_ = false;
    HRESULT hr = dc_->EndDraw();
    dc_->SetTarget(nullptr);
    if (hr == D2DERR_RECREATE_TARGET) { CreateDevice(mon_); return; }
    if (!dumpPath.empty()) SavePng(x, y, dumpPath);
    hr = swap_->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) CreateDevice(mon_);
}

void Gfx::Trim() {
    if (drawing_) return;
    if (dev_) dev_->ClearResources(500);
    if (d3d_) {
        ComPtr<IDXGIDevice3> d3;
        if (SUCCEEDED(d3d_.As(&d3))) d3->Trim();  // let the driver release its own scratch memory
    }
}

// Test helper: copies the back buffer to the CPU and writes a PNG (straight alpha)
void Gfx::SavePng(int x, int y, const std::wstring& path) {
    ComPtr<ID3D11Texture2D> back, staging;
    if (FAILED(swap_->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
    D3D11_TEXTURE2D_DESC td{};
    back->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;
    if (FAILED(d3d_->CreateTexture2D(&td, nullptr, &staging))) return;
    ComPtr<ID3D11DeviceContext> ctx;
    d3d_->GetImmediateContext(&ctx);
    ctx->CopyResource(staging.Get(), back.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return;
    int w = td.Width, h = td.Height;
    std::vector<uint8_t> px((size_t)w * h * 4);
    for (int r = 0; r < h; ++r) memcpy(&px[(size_t)r * w * 4], (uint8_t*)map.pData + (size_t)r * map.RowPitch, (size_t)w * 4);
    ctx->Unmap(staging.Get(), 0);
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        uint8_t a = px[i * 4 + 3];
        if (a && a < 255)
            for (int c = 0; c < 3; ++c) px[i * 4 + c] = (uint8_t)std::min(255, px[i * 4 + c] * 255 / a);
    }
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> st;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> fr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
        SUCCEEDED(wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(st.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
        SUCCEEDED(fr->Initialize(nullptr))) {
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        fr->SetSize(w, h);
        fr->SetPixelFormat(&fmt);
        fr->WritePixels(h, w * 4, (UINT)px.size(), px.data());
        fr->Commit();
        enc->Commit();
    }
    WriteAllBytesAtomic(path + L".txt", std::to_string(x) + "," + std::to_string(y));
}
void Gfx::SetBrush(D2D1_COLOR_F c) {
    c.a *= alpha;
    br_->SetColor(c);
}

void Gfx::FillRRect(D2D1_RECT_F r, float rad, D2D1_COLOR_F c) {
    SetBrush(c);
    if (rad <= 0.01f) dc_->FillRectangle(r, br_.Get());
    else dc_->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), br_.Get());
}

void Gfx::StrokeRRect(D2D1_RECT_F r, float rad, D2D1_COLOR_F c, float w) {
    SetBrush(c);
    float h = w / 2;
    D2D1_RECT_F rr{r.left + h, r.top + h, r.right - h, r.bottom - h};
    dc_->DrawRoundedRectangle(D2D1::RoundedRect(rr, std::max(0.f, rad - h), std::max(0.f, rad - h)), br_.Get(), w);
}

void Gfx::FillCircle(float cx, float cy, float rad, D2D1_COLOR_F c) {
    SetBrush(c);
    dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), br_.Get());
}

void Gfx::StrokeCircle(float cx, float cy, float rad, D2D1_COLOR_F c, float w) {
    SetBrush(c);
    dc_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), br_.Get(), w);
}

void Gfx::Line(float x1, float y1, float x2, float y2, D2D1_COLOR_F c, float w) {
    SetBrush(c);
    dc_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), br_.Get(), w, round_.Get());
}

void Gfx::Text(std::wstring_view s, D2D1_RECT_F r, Font f, D2D1_COLOR_F c, Align a, bool vcenter) {
    if (s.empty() || r.right <= r.left) return;
    auto* fmt = fmt_[(int)f].Get();
    fmt->SetTextAlignment(a == Align::Left ? DWRITE_TEXT_ALIGNMENT_LEADING
                          : a == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
    fmt->SetParagraphAlignment(vcenter ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    SetBrush(c);
    dc_->DrawText(s.data(), (UINT32)s.size(), fmt, r, br_.Get(),
                  D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

float Gfx::TextWidth(std::wstring_view s, Font f) {
    ComPtr<IDWriteTextLayout> l;
    if (FAILED(dw_->CreateTextLayout(s.data(), (UINT32)s.size(), fmt_[(int)f].Get(), 4000.f, 100.f, &l))) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

void Gfx::Glyph(wchar_t g, float cx, float cy, Font f, D2D1_COLOR_F c) {
    wchar_t s[2] = {g, 0};
    Text(std::wstring_view(s, 1), R(cx - 20, cy - 20, cx + 20, cy + 20), f, c, Align::Center, true);
}

ComPtr<ID2D1Bitmap> Gfx::MakeBitmap(const uint32_t* px, int w, int h) {
    ComPtr<ID2D1Bitmap> b;
    if (!px || w <= 0 || h <= 0 || !dc_) return b;
    dc_->CreateBitmap(D2D1::SizeU(w, h), px, w * 4,
                      D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &b);
    return b;
}

void Gfx::Bitmap(ID2D1Bitmap* b, D2D1_RECT_F r, float rad) {
    if (!b) return;
    if (rad <= 0.5f) {
        dc_->DrawBitmap(b, r, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }
    PushClip(r, rad);
    dc_->DrawBitmap(b, r, alpha, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
    PopClip();
}

void Gfx::PushClip(D2D1_RECT_F r, float rad) {
    ComPtr<ID2D1RoundedRectangleGeometry> g;
    f_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(r, rad, rad), &g);
    dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), g.Get()), nullptr);
}

void Gfx::PopClip() { dc_->PopLayer(); }

void Gfx::DrawShadow(float dy, float opacity) {
    if (!shadowCl_ || opacity <= 0.01f) return;
    shadow_->SetInput(0, shadowCl_.Get());
    shadow_->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0, 0, 0, 0.5f * opacity * alpha));
    D2D1_POINT_2F off{0, dy};
    dc_->DrawImage(shadow_.Get(), &off);
}

void Gfx::GlassCard(D2D1_RECT_F r, float rad, float fill, bool hot) {
    FillRRect(r, rad, Rgb(0xffffff, hot ? fill + 0.06f : fill));
    StrokeRRect(r, rad, Rgb(0xffffff, 0.07f), 1.f);
}

ComPtr<ID2D1Geometry> Gfx::RRectGeometry(D2D1_RECT_F box, float rad) {
    ComPtr<ID2D1RoundedRectangleGeometry> g;
    f_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(box, rad, rad), &g);
    return g;
}

// A water drop filling `box`, its tip pointing to the screen edge (0 up, 1 down, 2 left, 3 right)
ComPtr<ID2D1Geometry> Gfx::TearGeometry(D2D1_RECT_F box, int tip) {
    const float cx = (box.left + box.right) / 2, cy = (box.top + box.bottom) / 2;
    const float hw = (box.right - box.left) / 2, hh = (box.bottom - box.top) / 2;
    const bool vertical = tip <= 1;
    const float across = (vertical ? hw : hh) / 0.77f, along = vertical ? hh : hw;  // 0.77 = widest point of the curve
    const float sign = (tip == 0 || tip == 2) ? -1.f : 1.f;
    ComPtr<ID2D1PathGeometry> g;
    f_->CreatePathGeometry(&g);
    ComPtr<ID2D1GeometrySink> s;
    g->Open(&s);
    const int n = 64;
    for (int i = 0; i <= n; ++i) {
        float t = 6.2831853f * i / n;
        float side = across * sinf(t) * sinf(t / 2);  // 0 at the tip, widest around the body
        float axis = sign * along * cosf(t);           // tip at t = 0
        D2D1_POINT_2F pt = vertical ? D2D1::Point2F(cx + side, cy + axis) : D2D1::Point2F(cx + axis, cy + side);
        if (i == 0) s->BeginFigure(pt, D2D1_FIGURE_BEGIN_FILLED);
        else s->AddLine(pt);
    }
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    return g;
}

// The island grown out of the screen edge (like a MacBook notch): flush with the edge, rounded corners away
// from it, and small inward curves where it meets the edge. edge: 0 top, 1 bottom, 2 left, 3 right.
// outline = open path without the side that touches the screen (for the rim).
ComPtr<ID2D1Geometry> Gfx::NotchGeometry(D2D1_RECT_F box, float rad, float flare, int edge, bool outline) {
    const bool horiz = edge <= 1;
    const float w = horiz ? box.right - box.left : box.bottom - box.top;  // along the edge
    const float h = horiz ? box.bottom - box.top : box.right - box.left;  // depth from the edge
    const float r = std::max(0.5f, std::min({rad, w / 2, h}));
    const float f = std::max(0.5f, std::min(flare, h * 0.5f));
    ComPtr<ID2D1PathGeometry> p;
    f_->CreatePathGeometry(&p);
    ComPtr<ID2D1GeometrySink> s;
    p->Open(&s);
    if (outline) s->BeginFigure({w + f, 0}, D2D1_FIGURE_BEGIN_HOLLOW);
    else {
        s->BeginFigure({-f, 0}, D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine({w + f, 0});
    }
    s->AddArc(D2D1::ArcSegment({w, f}, {f, f}, 0, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddLine({w, h - r});
    s->AddArc(D2D1::ArcSegment({w - r, h}, {r, r}, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddLine({r, h});
    s->AddArc(D2D1::ArcSegment({0, h - r}, {r, r}, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddLine({0, f});
    s->AddArc(D2D1::ArcSegment({-f, 0}, {f, f}, 0, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->EndFigure(outline ? D2D1_FIGURE_END_OPEN : D2D1_FIGURE_END_CLOSED);
    s->Close();
    // local frame (x along the edge, y away from it) -> window
    D2D1_MATRIX_3X2_F m;
    switch (edge) {
        case 1: m = D2D1::Matrix3x2F(1, 0, 0, -1, box.left, box.bottom); break;
        case 2: m = D2D1::Matrix3x2F(0, 1, 1, 0, box.left, box.top); break;
        case 3: m = D2D1::Matrix3x2F(0, 1, -1, 0, box.right, box.top); break;
        default: m = D2D1::Matrix3x2F(1, 0, 0, 1, box.left, box.top); break;
    }
    ComPtr<ID2D1TransformedGeometry> t;
    f_->CreateTransformedGeometry(p.Get(), m, &t);
    return t;
}

void Gfx::FillGeo(ID2D1Geometry* g, D2D1_COLOR_F c) {
    SetBrush(c);
    dc_->FillGeometry(g, br_.Get());
}

void Gfx::PushClipGeo(ID2D1Geometry* g) {
    dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), g), nullptr);
}

void Gfx::BitmapCover(ID2D1Bitmap* b, D2D1_RECT_F r) {
    if (!b) return;
    float w = r.right - r.left, h = r.bottom - r.top, side = std::max(w, h);
    float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    dc_->DrawBitmap(b, D2D1::RectF(cx - side / 2, cy - side / 2, cx + side / 2, cy + side / 2), alpha,
                    D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
}

void Gfx::Glass(D2D1_RECT_F box, float rad, ID2D1Bitmap1* backdrop, D2D1_POINT_2F origin, float tint) {
    GlassGeo(RRectGeometry(box, rad).Get(), box, backdrop, origin, tint);
}

void Gfx::GlassGeo(ID2D1Geometry* shape, D2D1_RECT_F box, ID2D1Bitmap1* backdrop, D2D1_POINT_2F origin, float tint) {
    const float cx = (box.left + box.right) / 2, cy = (box.top + box.bottom) / 2;
    const float w = box.right - box.left, h = box.bottom - box.top;
    D2D1_MATRIX_3X2_F old;
    dc_->GetTransform(&old);
    PushClipGeo(shape);
    if (backdrop) {
        // 1) blurred, saturated backdrop seen through a slightly magnifying lens
        border_->SetInput(0, backdrop);
        dc_->SetTransform(D2D1::Matrix3x2F::Scale(1.05f, 1.05f, {cx, cy}) * old);
        dc_->DrawImage(sat_.Get(), &origin);
        dc_->SetTransform(old);
        FillGeo(shape, Rgb(0x000000, tint));
        // 2) refraction band along the edge: sharper backdrop bent outward
        float inset = std::min(8.f, std::min(w, h) * 0.18f);
        ComPtr<ID2D1TransformedGeometry> inner;
        f_->CreateTransformedGeometry(shape, D2D1::Matrix3x2F::Scale((w - 2 * inset) / w, (h - 2 * inset) / h, {cx, cy}), &inner);
        ComPtr<ID2D1PathGeometry> ring;
        f_->CreatePathGeometry(&ring);
        ComPtr<ID2D1GeometrySink> sink;
        ring->Open(&sink);
        shape->CombineWithGeometry(inner.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get());
        sink->Close();
        dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), ring.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                              D2D1::IdentityMatrix(), 0.55f * alpha),
                       nullptr);
        border2_->SetInput(0, backdrop);
        dc_->SetTransform(D2D1::Matrix3x2F::Scale(1.12f, 1.12f, {cx, cy}) * old);
        dc_->DrawImage(blur2_.Get(), &origin);
        dc_->SetTransform(old);
        FillGeo(shape, Rgb(0x000000, tint * 0.8f));
        dc_->PopLayer();
    } else {
        FillGeo(shape, Rgb(0x0e0e10, 0.94f));
    }
    // 3) soft sheen on the upper half
    sheenBr_->SetStartPoint({cx, box.top});
    sheenBr_->SetEndPoint({cx, box.top + std::max(12.f, h * 0.55f)});
    sheenBr_->SetOpacity(alpha);
    dc_->FillGeometry(shape, sheenBr_.Get());
    PopClip();
}

void Gfx::GlassRim(D2D1_RECT_F box, float rad, float strength) {
    float w = box.right - box.left, h = box.bottom - box.top;
    rimBr_->SetStartPoint({box.left, box.top});
    rimBr_->SetEndPoint({box.left + std::min(w, h * 2.2f), box.top + h});
    rimBr_->SetOpacity(alpha * strength);
    D2D1_RECT_F rr{box.left + 0.6f, box.top + 0.6f, box.right - 0.6f, box.bottom - 0.6f};
    dc_->DrawRoundedRectangle(D2D1::RoundedRect(rr, std::max(0.f, rad - 0.6f), std::max(0.f, rad - 0.6f)), rimBr_.Get(), 1.2f);
    StrokeRRect(R(box.left + 1.5f, box.top + 1.5f, box.right - 1.5f, box.bottom - 1.5f), std::max(0.f, rad - 1.5f),
                Rgb(0xffffff, 0.05f * strength), 1.f);
}

void Gfx::GlassRimGeo(ID2D1Geometry* shape, D2D1_RECT_F box, float strength) {
    float w = box.right - box.left, h = box.bottom - box.top;
    rimBr_->SetStartPoint({box.left, box.top});
    rimBr_->SetEndPoint({box.left + std::min(w, h * 2.2f), box.top + h});
    rimBr_->SetOpacity(alpha * strength);
    dc_->DrawGeometry(shape, rimBr_.Get(), 1.2f);
}

void Gfx::StrokeGeo(ID2D1Geometry* g, D2D1_COLOR_F c, float w) {
    SetBrush(c);
    dc_->DrawGeometry(g, br_.Get(), w);
}

ComPtr<ID2D1Bitmap1> Gfx::WrapTexture(ID3D11Texture2D* tex, float dpi) {
    ComPtr<ID2D1Bitmap1> b;
    if (!tex || !dc_) return b;
    ComPtr<IDXGISurface> s;
    if (FAILED(tex->QueryInterface(IID_PPV_ARGS(&s)))) return b;
    dc_->CreateBitmapFromDxgiSurface(
        s.Get(), D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi),
        &b);
    return b;
}