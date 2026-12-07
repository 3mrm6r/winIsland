#include "ocr.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include <wincodec.h>
#include <algorithm>

using namespace winrt;
using namespace winrt::Windows::Media::Ocr;
using namespace winrt::Windows::Graphics::Imaging;

namespace ocr {

bool HasImageOnClipboard() {
    return IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5);
}

bool GrabClipboardImage(std::vector<uint32_t>& out, int& w, int& h) {
    if (!OpenClipboard(nullptr)) return false;
    bool ok = false;
    HANDLE hd = GetClipboardData(IsClipboardFormatAvailable(CF_DIBV5) ? CF_DIBV5 : CF_DIB);
    if (auto* bih = hd ? (BITMAPINFOHEADER*)GlobalLock(hd) : nullptr) {
        int bpp = bih->biBitCount;
        w = bih->biWidth;
        h = abs(bih->biHeight);
        bool bottomUp = bih->biHeight > 0;
        if ((bpp == 32 || bpp == 24) && w > 0 && h > 0 && (int64_t)w * h < 40'000'000) {
            const BYTE* bits = (const BYTE*)bih + bih->biSize;
            if (bih->biCompression == BI_BITFIELDS && bih->biSize == sizeof(BITMAPINFOHEADER)) bits += 12;
            int stride = ((w * bpp + 31) / 32) * 4;
            out.resize((size_t)w * h);
            for (int y = 0; y < h; ++y) {
                const BYTE* row = bits + (size_t)(bottomUp ? h - 1 - y : y) * stride;
                for (int x = 0; x < w; ++x) {
                    const BYTE* p = row + x * (bpp / 8);
                    out[(size_t)y * w + x] = 0xFF000000u | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
                }
            }
            ok = true;
        }
        GlobalUnlock(hd);
    }
    CloseClipboard();
    return ok;
}

// Resizes with WIC (small text reads better at 2x; very large images must be shrunk to the OCR limit)
static bool Resize(const std::vector<uint32_t>& in, int w, int h, int nw, int nh, std::vector<uint32_t>& out) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IWICBitmap> bmp;
    if (FAILED(wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppBGRA, w * 4, (UINT)(in.size() * 4), (BYTE*)in.data(), &bmp)))
        return false;
    ComPtr<IWICBitmapScaler> sc;
    wic->CreateBitmapScaler(&sc);
    if (FAILED(sc->Initialize(bmp.Get(), nw, nh, WICBitmapInterpolationModeHighQualityCubic))) return false;
    out.resize((size_t)nw * nh);
    return SUCCEEDED(sc->CopyPixels(nullptr, nw * 4, (UINT)out.size() * 4, (BYTE*)out.data()));
}

// OCR inserts spaces inside code ("process.env. PORT", "log( 'x' )", "a I | b"). Tidy that up,
// but only when the text clearly looks like code.
static void TidyCode(std::wstring& t) {
    size_t sym = std::count_if(t.begin(), t.end(), [](wchar_t c) { return wcschr(L";{}()=<>[]", c) != nullptr; });
    if (t.size() < 8 || sym * 25 < t.size()) return;
    std::wstring o;
    o.reserve(t.size());
    for (size_t i = 0; i < t.size(); ++i) {
        wchar_t c = t[i];
        wchar_t prev = o.empty() ? 0 : o.back(), next = i + 1 < t.size() ? t[i + 1] : 0;
        if (c == L' ') {
            if (prev == L'.' && o.size() >= 2 && iswalnum(o[o.size() - 2]) && iswalpha(next)) continue;  // "env. PORT"
            if (prev == L'(' || next == L')' || (prev == L'(' && next == L')')) continue;                  // "( 'x' )"
            if (next == L'(' && iswalnum(prev)) continue;                                                // "log ("
        }
        o += c;
    }
    for (auto [from, to] : {std::pair<const wchar_t*, const wchar_t*>{L" I | ", L" || "}, {L" | | ", L" || "}, {L" l l ", L" || "},
                            {L"= >", L"=>"}, {L"= =", L"=="}, {L"! =", L"!="}, {L"& &", L"&&"}}) {
        for (size_t p; (p = o.find(from)) != std::wstring::npos;) o.replace(p, wcslen(from), to);
    }
    t.swap(o);
}

static size_t Score(const std::wstring& s) {
    return (size_t)std::count_if(s.begin(), s.end(), [](wchar_t c) { return iswalnum(c); });
}

bool Recognize(const std::vector<uint32_t>& px, int w, int h, std::wstring& text, std::wstring& lang) {
    try {
        std::vector<uint32_t> img = px;
        int maxDim = (int)OcrEngine::MaxImageDimension();
        double k = 1.0;
        if (std::max(w, h) < 900) k = std::min(2.0, (double)maxDim / std::max(w, h));
        if (std::max(w, h) * k > maxDim) k = (double)maxDim / std::max(w, h);
        if (k != 1.0) {
            int nw = std::max(1, (int)(w * k)), nh = std::max(1, (int)(h * k));
            std::vector<uint32_t> r;
            if (Resize(img, w, h, nw, nh, r)) { img.swap(r); w = nw; h = nh; }
        }
        winrt::Windows::Storage::Streams::Buffer buf((uint32_t)(img.size() * 4));
        memcpy(buf.data(), img.data(), img.size() * 4);
        buf.Length((uint32_t)(img.size() * 4));
        SoftwareBitmap sb = SoftwareBitmap::CreateCopyFromBuffer(buf, BitmapPixelFormat::Bgra8, w, h, BitmapAlphaMode::Premultiplied);

        // Your Windows language first, then English (code and UI text are usually English)
        std::vector<OcrEngine> engines;
        if (auto e = OcrEngine::TryCreateFromUserProfileLanguages()) engines.push_back(e);
        winrt::Windows::Globalization::Language en(L"en-US");
        if (OcrEngine::IsLanguageSupported(en)) {
            bool have = std::any_of(engines.begin(), engines.end(),
                                    [](auto& e) { return std::wstring(e.RecognizerLanguage().LanguageTag().c_str()).rfind(L"en", 0) == 0; });
            if (!have)
                if (auto e = OcrEngine::TryCreateFromLanguage(en)) engines.push_back(e);
        }
        if (engines.empty()) return false;
        size_t best = 0;
        for (auto& e : engines) {
            auto res = e.RecognizeAsync(sb).get();
            std::wstring t;
            for (auto const& line : res.Lines()) t += std::wstring(line.Text().c_str()) + L"\r\n";
            while (!t.empty() && (t.back() == L'\n' || t.back() == L'\r')) t.pop_back();
            if (Score(t) > best || text.empty()) {
                best = Score(t);
                text = t;
                lang = e.RecognizerLanguage().DisplayName().c_str();
            }
        }
        TidyCode(text);
        return !text.empty();
    } catch (...) {
        return false;
    }
}

}  // namespace ocr
