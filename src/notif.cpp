#include "notif.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <appmodel.h>
#include <shcore.h>
#include <wincodec.h>
#include <set>

using namespace winrt;
using namespace winrt::Windows::UI::Notifications;
using namespace winrt::Windows::UI::Notifications::Management;

bool HasPackageIdentity() {
    UINT32 len = 0;
    return GetCurrentPackageFullName(&len, nullptr) != APPMODEL_ERROR_NO_PACKAGE;
}

struct NotificationReader::Impl {
    NotificationReader* self;
    HWND hwnd;
    Worker* w;
    std::mutex m;
    std::deque<AppNotice> queue;
    std::set<uint32_t> seen;
    UserNotificationListener listener{nullptr};
    winrt::event_token token{};
    std::thread poller;
    std::atomic<bool> polling{false};
    ComPtr<IWICImagingFactory> wic;

    // Messaging and e-mail apps, plus browsers (WhatsApp Web, Gmail, Outlook on the web...)
    static bool Wanted(const std::wstring& app, const std::wstring& aumid) {
        std::wstring s = ToLower(app + L" " + aumid);
        for (const wchar_t* k : {L"whatsapp", L"outlook", L"mail", L"teams", L"telegram", L"discord", L"messenger", L"signal",
                                 L"slack", L"gmail", L"zoom", L"skype", L"instagram", L"brave", L"chrome", L"msedge", L"edge",
                                 L"firefox", L"opera"})
            if (s.find(k) != std::wstring::npos) return true;
        return false;
    }

    void DecodeIcon(winrt::Windows::Storage::Streams::RandomAccessStreamReference const& ref, AppNotice& n) {
        if (!ref) return;
        try {
            auto stream = ref.OpenReadAsync().get();
            ComPtr<IStream> is;
            if (FAILED(CreateStreamOverRandomAccessStream(winrt::get_unknown(stream), IID_PPV_ARGS(&is)))) return;
            if (!wic && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return;
            ComPtr<IWICBitmapDecoder> dec;
            ComPtr<IWICBitmapFrameDecode> fr;
            ComPtr<IWICBitmapScaler> sc;
            ComPtr<IWICFormatConverter> cv;
            if (FAILED(wic->CreateDecoderFromStream(is.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)) || FAILED(dec->GetFrame(0, &fr)))
                return;
            const UINT size = 64;
            wic->CreateBitmapScaler(&sc);
            wic->CreateFormatConverter(&cv);
            if (FAILED(sc->Initialize(fr.Get(), size, size, WICBitmapInterpolationModeFant)) ||
                FAILED(cv->Initialize(sc.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
                return;
            n.icon.resize(size * size);
            if (SUCCEEDED(cv->CopyPixels(nullptr, size * 4, size * size * 4, (BYTE*)n.icon.data()))) n.iconSize = size;
            else n.icon.clear();
        } catch (...) {}
    }

    void Handle(UserNotification const& un) {
        try {
            auto info = un.AppInfo();
            AppNotice n;
            n.app = info.DisplayInfo().DisplayName().c_str();
            n.aumid = info.AppUserModelId().c_str();
            if (!self->allApps_ && !Wanted(n.app, n.aumid)) return;
            auto binding = un.Notification().Visual().GetBinding(KnownNotificationBindings::ToastGeneric());
            if (!binding) return;
            auto texts = binding.GetTextElements();
            for (uint32_t i = 0; i < texts.Size(); ++i) {
                std::wstring t = texts.GetAt(i).Text().c_str();
                if (t.empty()) continue;
                if (n.title.empty()) n.title = t;
                else n.body += (n.body.empty() ? L"" : L" ") + t;
            }
            if (n.title.empty()) return;
            DecodeIcon(info.DisplayInfo().GetLogo(winrt::Windows::Foundation::Size{64, 64}), n);
            {
                std::lock_guard lk(m);
                queue.push_back(std::move(n));
                while (queue.size() > 10) queue.pop_front();
            }
            PostMessageW(hwnd, WM_APP_NOTICE, 0, 0);
        } catch (...) {}
    }

    void Poll(bool announce) {
        try {
            auto list = listener.GetNotificationsAsync(NotificationKinds::Toast).get();
            for (auto const& un : list) {
                uint32_t id = un.Id();
                if (seen.insert(id).second && announce) Handle(un);
            }
        } catch (...) {}
    }
};

void NotificationReader::Start(HWND notify, Worker* w) {
    if (!HasPackageIdentity()) { state_ = NoIdentity; return; }
    impl_ = new Impl{this, notify, w};
    Impl* im = impl_;
    w->Post([im] {
        try {
            im->listener = UserNotificationListener::Current();
            auto st = im->listener.GetAccessStatus();
            if (st != UserNotificationListenerAccessStatus::Allowed) st = im->listener.RequestAccessAsync().get();
            if (st != UserNotificationListenerAccessStatus::Allowed) {
                im->self->state_ = Denied;
                PostMessageW(im->hwnd, WM_APP_NOTICE, 0, 0);
                return;
            }
            im->self->state_ = Allowed;
            im->Poll(false);  // existing notifications: don't replay them
            try {
                // Push-based: Windows tells us about each new notification
                im->token = im->listener.NotificationChanged([im](auto&&, UserNotificationChangedEventArgs const& e) {
                    if (e.ChangeKind() != UserNotificationChangedKind::Added) return;
                    uint32_t id = e.UserNotificationId();
                    im->w->Post([im, id] {
                        if (!im->seen.insert(id).second) return;
                        try {
                            if (auto un = im->listener.GetNotification(id)) im->Handle(un);
                        } catch (...) {}
                    });
                });
            } catch (...) {
                // Some Windows builds only allow that event in background tasks: check every 3 seconds instead
                im->polling = true;
                im->poller = std::thread([im] {
                    for (;;) {
                        Sleep(3000);
                        im->w->Post([im] { im->Poll(true); });
                    }
                });
                im->poller.detach();
            }
        } catch (...) {
            im->self->state_ = Denied;
        }
        PostMessageW(im->hwnd, WM_APP_NOTICE, 0, 0);
    });
}

bool NotificationReader::Pop(AppNotice& out) {
    if (!impl_) return false;
    std::lock_guard lk(impl_->m);
    if (impl_->queue.empty()) return false;
    out = std::move(impl_->queue.front());
    impl_->queue.pop_front();
    return true;
}
