#include "media.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <shcore.h>
#include <wincodec.h>
#include <algorithm>

#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "shcore.lib")

using namespace winrt;
using namespace winrt::Windows::Media::Control;
using Session = GlobalSystemMediaTransportControlsSession;
using Manager = GlobalSystemMediaTransportControlsSessionManager;

static std::wstring FriendlyApp(const std::wstring& aumid) {
    std::wstring l = ToLower(aumid);
    struct { const wchar_t* key; const wchar_t* name; } map[] = {
        {L"spotify", L"Spotify"}, {L"msedge", L"Edge"}, {L"chrome", L"Chrome"}, {L"firefox", L"Firefox"},
        {L"308046b0af4a39cb", L"Firefox"}, {L"brave", L"Brave"}, {L"opera", L"Opera"}, {L"vivaldi", L"Vivaldi"},
        {L"vlc", L"VLC"}, {L"zunemusic", L"Media Player"}, {L"applemusic", L"Apple Music"},
        {L"youtube", L"YouTube"}, {L"discord", L"Discord"}, {L"teams", L"Teams"},
    };
    for (auto& m : map)
        if (l.find(m.key) != std::wstring::npos) return m.name;
    std::wstring s = aumid;
    if (auto p = s.find_last_of(L"\\!"); p != std::wstring::npos) s = s.substr(p + 1);
    if (s.size() > 4 && _wcsicmp(s.c_str() + s.size() - 4, L".exe") == 0) s.resize(s.size() - 4);
    if (!s.empty()) s[0] = (wchar_t)towupper(s[0]);
    return s;
}

struct Media::Impl {
    HWND hwnd = nullptr;
    Worker* w = nullptr;
    std::mutex m;
    MediaInfo info;
    std::atomic<bool> pending{false}, propsDirty{true};

    // worker-thread only
    Manager mgr{nullptr};
    Session cur{nullptr};
    struct Sub {
        Session::MediaPropertiesChanged_revoker a;
        Session::PlaybackInfoChanged_revoker b;
        Session::TimelinePropertiesChanged_revoker c;
    };
    std::vector<Sub> subs;
    Manager::SessionsChanged_revoker r1;
    Manager::CurrentSessionChanged_revoker r2;
    std::wstring artKey;
    bool artOk = false;
    uint64_t artVersion = 0, artHash = 0;
    std::vector<uint32_t> art;
    int artSize = 0;
    uint32_t artColor = 0x30d158;
    ComPtr<IWICImagingFactory> wic;

    void RequestRefresh() {
        if (!pending.exchange(true)) w->Post([this] { Refresh(); });
    }

    // Browsers often publish the artwork a moment after the title; look again shortly.
    void RefreshLater(DWORD ms) {
        std::thread([this, ms] {
            Sleep(ms);
            propsDirty = true;
            RequestRefresh();
        }).detach();
    }

    void Resubscribe() {
        subs.clear();
        try {
            for (auto const& s : mgr.GetSessions()) {
                if (!s) continue;
                Sub sub;
                sub.a = s.MediaPropertiesChanged(auto_revoke, [this](auto&&, auto&&) { propsDirty = true; RequestRefresh(); });
                sub.b = s.PlaybackInfoChanged(auto_revoke, [this](auto&&, auto&&) { RequestRefresh(); });
                sub.c = s.TimelinePropertiesChanged(auto_revoke, [this](auto&&, auto&&) { RequestRefresh(); });
                subs.push_back(std::move(sub));
            }
        } catch (...) {}
    }

    bool Pixels(IWICBitmapSource* src, UINT w, UINT h, std::vector<uint32_t>& out) {
        ComPtr<IWICBitmapScaler> sc;
        ComPtr<IWICFormatConverter> cv;
        wic->CreateBitmapScaler(&sc);
        wic->CreateFormatConverter(&cv);
        if (FAILED(sc->Initialize(src, w, h, WICBitmapInterpolationModeFant))) return false;
        if (FAILED(cv->Initialize(sc.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
            return false;
        out.resize((size_t)w * h);
        return SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)out.size() * 4, (BYTE*)out.data()));
    }

    // Decodes the thumbnail into a 128px square. Returns false for logos/app icons (transparent images).
    bool DecodeArt(winrt::Windows::Storage::Streams::IRandomAccessStreamReference const& ref) {
        if (!ref) return false;
        try {
            auto open = ref.OpenReadAsync();
            auto stream = open ? open.get() : nullptr;
            if (!stream) return false;
            ComPtr<IStream> is;
            if (FAILED(CreateStreamOverRandomAccessStream(winrt::get_unknown(stream), IID_PPV_ARGS(&is)))) return false;
            if (!wic && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
                return false;
            ComPtr<IWICBitmapDecoder> dec;
            if (FAILED(wic->CreateDecoderFromStream(is.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec))) return false;
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(dec->GetFrame(0, &frame))) return false;
            UINT fw = 0, fh = 0;
            frame->GetSize(&fw, &fh);
            if (fw < 8 || fh < 8) return false;

            // Analysis pass at low resolution: transparency (icons) and black letterbox bars (YouTube)
            UINT aw = 80, ah = std::max<UINT>(1, fh * aw / fw);
            std::vector<uint32_t> a;
            if (!Pixels(frame.Get(), aw, ah, a)) return false;
            size_t clear = 0;
            for (uint32_t p : a) if ((p >> 24) < 200) ++clear;
            if (clear > a.size() / 12) return false;  // a logo with transparency, not artwork
            auto dark = [&](UINT x0, UINT y0, UINT x1, UINT y1) {
                uint64_t sum = 0, n = 0;
                for (UINT y = y0; y < y1; ++y)
                    for (UINT x = x0; x < x1; ++x) {
                        uint32_t p = a[y * aw + x];
                        sum += ((p >> 16) & 0xFF) + ((p >> 8) & 0xFF) + (p & 0xFF);
                        ++n;
                    }
                return n && sum / (n * 3) < 16;
            };
            UINT top = 0, bot = ah, left = 0, right = aw;
            while (top < ah / 3 && dark(0, top, aw, top + 1)) ++top;
            while (bot > ah * 2 / 3 && dark(0, bot - 1, aw, bot)) --bot;
            while (left < aw / 3 && dark(left, top, left + 1, bot)) ++left;
            while (right > aw * 2 / 3 && dark(right - 1, top, right, bot)) --right;
            // content rect in source pixels, then a centered square inside it
            double sx = (double)fw / aw, sy = (double)fh / ah;
            int cx0 = (int)(left * sx), cy0 = (int)(top * sy), cx1 = (int)(right * sx), cy1 = (int)(bot * sy);
            int cw = std::max(8, cx1 - cx0), ch = std::max(8, cy1 - cy0);
            int side = std::min(cw, ch);
            WICRect crop{cx0 + (cw - side) / 2, cy0 + (ch - side) / 2, side, side};
            ComPtr<IWICBitmapClipper> clip;
            wic->CreateBitmapClipper(&clip);
            if (FAILED(clip->Initialize(frame.Get(), &crop))) return false;
            const UINT size = 128;
            std::vector<uint32_t> px;
            if (!Pixels(clip.Get(), size, size, px)) return false;

            uint64_t r = 0, g = 0, b = 0, h = 1469598103934665603ull;
            for (uint32_t p : px) {
                r += (p >> 16) & 0xFF; g += (p >> 8) & 0xFF; b += p & 0xFF;
                h = (h ^ p) * 1099511628211ull;
            }
            r /= px.size(); g /= px.size(); b /= px.size();
            uint64_t mx = std::max({r, g, b});
            artColor = mx < 40 ? 0xf5f5f7 : (uint32_t)((uint64_t)(r * 235 / mx) << 16 | (uint64_t)(g * 235 / mx) << 8 | (uint64_t)(b * 235 / mx));
            if (h != artHash) {
                artHash = h;
                art = std::move(px);
                artSize = size;
                ++artVersion;
            }
            return true;
        } catch (...) {
            return false;
        }
    }

    void Refresh() {
        pending = false;
        bool propsChanged = propsDirty.exchange(false);
        MediaInfo mi;
        try {
            if (mgr) {
                Session pick{nullptr};
                auto sessions = mgr.GetSessions();
                for (auto const& s : sessions) {
                    if (!s) continue;
                    auto pi = s.GetPlaybackInfo();
                    if (pi && pi.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {
                        pick = s;
                        break;
                    }
                }
                if (!pick) pick = mgr.GetCurrentSession();
                if (!pick && sessions.Size() > 0) pick = sessions.GetAt(0);
                cur = pick;
                // Windows returns null objects while a player is closing, and using one is an access violation
                // that catch (...) does not stop. Check each before use.
                auto pi = pick ? pick.GetPlaybackInfo() : nullptr;
                auto op = pi ? pick.TryGetMediaPropertiesAsync() : nullptr;
                auto props = op ? op.get() : nullptr;
                if (props) {
                    mi.playing = pi.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
                    if (auto c = pi.Controls()) {
                        mi.canNext = c.IsNextEnabled();
                        mi.canPrev = c.IsPreviousEnabled();
                        mi.canSeek = c.IsPlaybackPositionEnabled();
                    }
                    mi.title = props.Title().c_str();
                    mi.artist = props.Artist().c_str();
                    if (mi.artist.empty()) mi.artist = props.AlbumArtist().c_str();
                    mi.aumid = pick.SourceAppUserModelId().c_str();
                    mi.app = FriendlyApp(mi.aumid);
                    mi.has = !mi.title.empty();
                    auto tl = pick.GetTimelineProperties();
                    double dur = tl ? std::chrono::duration<double>(tl.EndTime() - tl.StartTime()).count() : 0;
                    double pos = tl ? std::chrono::duration<double>(tl.Position() - tl.StartTime()).count() : 0;
                    if (mi.playing && tl) {
                        double since = std::chrono::duration<double>(winrt::clock::now() - tl.LastUpdatedTime()).count();
                        if (since > 0 && since < 3600) pos += since;
                    }
                    mi.durSec = dur > 0 ? dur : 0;
                    mi.posSec = std::clamp(pos, 0.0, mi.durSec > 0 ? mi.durSec : 1e9);
                    mi.sampleTick = GetTickCount64();

                    std::wstring key = mi.title + L"\x1f" + mi.artist + L"\x1f" + mi.app;
                    if (key != artKey) {  // new song: forget the old artwork
                        artKey = key;
                        art.clear();
                        artSize = 0;
                        artHash = 0;
                        artOk = false;
                        artColor = 0x30d158;
                        ++artVersion;
                        RefreshLater(1200);
                        RefreshLater(3500);
                    }
                    if (!artOk || propsChanged) {
                        bool ok = DecodeArt(props.Thumbnail());
                        artOk = artOk || ok;
                    }
                }
            }
        } catch (...) {
        }
        {
            std::lock_guard lk(m);
            mi.artVersion = artVersion;
            mi.artSize = artSize;
            mi.artColor = artColor;
            mi.art = art;
            info = std::move(mi);
        }
        PostMessageW(hwnd, WM_APP_MEDIA, 0, 0);
    }
};

void Media::Start(HWND notify, Worker* worker) {
    impl_ = new Impl();
    impl_->hwnd = notify;
    impl_->w = worker;
    Impl* im = impl_;
    worker->Post([im] {
        try {
            im->mgr = Manager::RequestAsync().get();
            im->r1 = im->mgr.SessionsChanged(auto_revoke, [im](auto&&, auto&&) {
                im->w->Post([im] { im->Resubscribe(); im->propsDirty = true; im->RequestRefresh(); });
            });
            im->r2 = im->mgr.CurrentSessionChanged(auto_revoke, [im](auto&&, auto&&) { im->propsDirty = true; im->RequestRefresh(); });
            im->Resubscribe();
        } catch (...) {}
        im->Refresh();
    });
}

MediaInfo Media::Snapshot(bool withArt) {
    std::lock_guard lk(impl_->m);
    if (withArt) return impl_->info;
    MediaInfo c = impl_->info;
    c.art.clear();
    c.art.shrink_to_fit();
    return c;
}

void Media::PlayPause() {
    Impl* im = impl_;
    im->w->Post([im] { try { if (im->cur) im->cur.TryTogglePlayPauseAsync().get(); } catch (...) {} });
}

void Media::Next() {
    Impl* im = impl_;
    im->w->Post([im] {
        try { if (im->cur) im->cur.TrySkipNextAsync().get(); } catch (...) {}
        im->RequestRefresh();
    });
}

void Media::Prev() {
    Impl* im = impl_;
    im->w->Post([im] {
        try {
            if (!im->cur) return;
            auto pi = im->cur.GetPlaybackInfo();
            auto c = pi ? pi.Controls() : nullptr;
            bool ok = false;
            if (c && c.IsPreviousEnabled()) ok = im->cur.TrySkipPreviousAsync().get();
            if (!ok && c && c.IsPlaybackPositionEnabled()) ok = im->cur.TryChangePlaybackPositionAsync(0).get();
            if (!ok) im->cur.TrySkipPreviousAsync().get();
        } catch (...) {}
        im->RequestRefresh();
    });
}

void Media::Seek(double seconds) {
    Impl* im = impl_;
    im->w->Post([im, seconds] {
        try {
            if (im->cur) im->cur.TryChangePlaybackPositionAsync((int64_t)(std::max(0.0, seconds) * 10000000.0)).get();
        } catch (...) {}
        im->RequestRefresh();
    });
}
