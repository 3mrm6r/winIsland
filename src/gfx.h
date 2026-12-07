// GPU renderer: Direct2D on Direct3D 11, presented with DirectComposition (no CPU copy of frames).
// Also draws the liquid-glass material.
#pragma once
#include "common.h"
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <d2d1effects.h>
#include <dwrite.h>
#include <wincodec.h>

enum class Font { Small, Body, BodyBold, Title, Clock, Big, Huge, Icon12, Icon14, Icon16, Icon20, Icon24, Count };
enum class Align { Left, Center, Right };

constexpr D2D1_COLOR_F Rgb(uint32_t rgb, float a = 1.f) {
    return D2D1_COLOR_F{((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, a};
}
inline D2D1_COLOR_F WithA(D2D1_COLOR_F c, float a) { c.a *= a; return c; }
inline D2D1_RECT_F R(float l, float t, float r, float b) { return D2D1_RECT_F{l, t, r, b}; }
inline bool InRect(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

class Gfx {
public:
    bool Init(HMONITOR mon);
    // Optional, before Begin: prepares the soft shadow for the island shape.
    void PrepareShadow(D2D1_RECT_F box, float rad, float dpi);
    // Creates / resizes the composition swap chain that fills the window (pixels).
    bool Attach(HWND hwnd, int pxW, int pxH);
    bool Begin(float dpi);
    // Presents the frame (vsync). dumpPath (optional) also saves it as PNG; x,y = window position for the sidecar.
    void End(const std::wstring& dumpPath = {}, int x = 0, int y = 0);
    // Blocks until the compositor can take a new frame (paces animations to the display refresh).
    void WaitFrame();
    void Trim();
    int Generation() const { return gen_; }  // bumps when the device was recreated
    ID3D11Device* Device() { return d3d_.Get(); }
    ID2D1Factory1* Factory() { return f_.Get(); }

    float alpha = 1.f;  // global opacity multiplier for all helpers

    void FillRRect(D2D1_RECT_F r, float rad, D2D1_COLOR_F c);
    void StrokeRRect(D2D1_RECT_F r, float rad, D2D1_COLOR_F c, float w);
    void FillCircle(float cx, float cy, float rad, D2D1_COLOR_F c);
    void StrokeCircle(float cx, float cy, float rad, D2D1_COLOR_F c, float w);
    void Line(float x1, float y1, float x2, float y2, D2D1_COLOR_F c, float w);
    void Text(std::wstring_view s, D2D1_RECT_F r, Font f, D2D1_COLOR_F c, Align a = Align::Left, bool vcenter = true);
    float TextWidth(std::wstring_view s, Font f);
    void Glyph(wchar_t g, float cx, float cy, Font f, D2D1_COLOR_F c);
    ComPtr<ID2D1Bitmap> MakeBitmap(const uint32_t* px, int w, int h);
    void Bitmap(ID2D1Bitmap* b, D2D1_RECT_F r, float rad);
    void PushClip(D2D1_RECT_F r, float rad);
    void PopClip();
    void DrawShadow(float dy, float opacity);
    // Glass "card": translucent fill with a light rim (used for tiles inside the island)
    void GlassCard(D2D1_RECT_F r, float rad, float fill, bool hot);
    // Liquid glass island body. backdrop may be null (then a frosted fallback is drawn).
    void Glass(D2D1_RECT_F box, float rad, ID2D1Bitmap1* backdrop, D2D1_POINT_2F backdropOrigin, float tint);
    void GlassRim(D2D1_RECT_F box, float rad, float strength);
    // Same material on any shape (used for the teardrop)
    ComPtr<ID2D1Geometry> RRectGeometry(D2D1_RECT_F box, float rad);
    ComPtr<ID2D1Geometry> TearGeometry(D2D1_RECT_F box, int tip);  // tip: 0 up, 1 down, 2 left, 3 right
    // Island attached to a screen edge (0 top, 1 bottom, 2 left, 3 right) with notch-style curves at the edge
    ComPtr<ID2D1Geometry> NotchGeometry(D2D1_RECT_F box, float rad, float flare, int edge, bool outline);
    void GlassGeo(ID2D1Geometry* shape, D2D1_RECT_F box, ID2D1Bitmap1* backdrop, D2D1_POINT_2F origin, float tint);
    void GlassRimGeo(ID2D1Geometry* shape, D2D1_RECT_F box, float strength);
    void FillGeo(ID2D1Geometry* g, D2D1_COLOR_F c);
    void StrokeGeo(ID2D1Geometry* g, D2D1_COLOR_F c, float w);
    void PushClipGeo(ID2D1Geometry* g);
    void BitmapCover(ID2D1Bitmap* b, D2D1_RECT_F r);  // fills r, cropping to keep the aspect
    ComPtr<ID2D1Bitmap1> WrapTexture(ID3D11Texture2D* tex, float dpi);
    void Lock();    // guards the D3D context against the capture thread
    void Unlock();

private:
    bool CreateDevice(HMONITOR mon);
    void SetBrush(D2D1_COLOR_F c);
    bool CreateSwapChain();
    void SavePng(int x, int y, const std::wstring& path);

    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID2D1Factory1> f_;
    ComPtr<ID2D1Device> dev_;
    ComPtr<ID2D1DeviceContext> dc_;
    ComPtr<IDXGISwapChain2> swap_;
    ComPtr<IDCompositionDevice> dcomp_;
    ComPtr<IDCompositionTarget> dtarget_;
    ComPtr<IDCompositionVisual> visual_;
    HANDLE waitable_ = nullptr;
    HWND hwnd_ = nullptr;
    int swW_ = 0, swH_ = 0;
    ComPtr<ID2D1Multithread> mt_;
    ComPtr<IDWriteFactory> dw_;
    ComPtr<IDWriteRenderingParams> textParams_;
    ComPtr<ID2D1SolidColorBrush> br_;
    ComPtr<ID2D1LinearGradientBrush> rimBr_, sheenBr_;
    ComPtr<ID2D1StrokeStyle> round_;
    ComPtr<IDWriteTextFormat> fmt_[(int)Font::Count];
    ComPtr<ID2D1Bitmap1> target_;
    ComPtr<ID2D1CommandList> shadowCl_;
    ComPtr<ID2D1Effect> border_, blur_, sat_, border2_, blur2_, shadow_;
    HMONITOR mon_ = nullptr;

    int gen_ = 0;
    bool drawing_ = false;
};
