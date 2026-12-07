// Reads notifications Windows receives (WhatsApp, Outlook, Teams, browser notifications...) and
// forwards new ones to the island. Requires WinIsland to have an app identity (see tools\register-identity.ps1)
// and the user's permission ("Allow apps to access your notifications").
#pragma once
#include "common.h"

struct AppNotice {
    std::wstring app, aumid, title, body;
    std::vector<uint32_t> icon;  // premultiplied BGRA, iconSize x iconSize
    int iconSize = 0;
};

class NotificationReader {
public:
    enum State { NoIdentity, Denied, Allowed, Unknown };
    void Start(HWND notify, Worker* w);
    State GetState() const { return state_; }
    bool Pop(AppNotice& out);  // UI thread: next queued notice
    void SetAllApps(bool all) { allApps_ = all; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    std::atomic<State> state_{Unknown};
    std::atomic<bool> allApps_{false};
    friend struct Impl;
};

bool HasPackageIdentity();
