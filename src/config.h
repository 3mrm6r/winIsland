// Persistent settings, app shortcuts and shelf items (%APPDATA%\WinIsland\config.json)
#pragma once
#include "common.h"

struct Settings {
    bool mediaCollapsed = true;    // show now playing in the collapsed island
    bool visualizer = true;        // animated bars next to the song
    bool replaceVolumeOsd = true;  // swallow volume keys and show our own popup
    bool showOsd = true;           // show volume / brightness changes in the island
    bool hideFullscreen = true;    // hide while a fullscreen app is running
    bool privacyDots = true;       // mic / camera in-use dots
    bool batteryAlerts = true;     // charging + low battery popups
    bool claudeDoneAlerts = true;  // popup when a Claude Code session finishes
    bool followActive = false;     // show on the monitor of the active window
    bool peekOnHover = true;       // grow a little on hover
    bool glass = true;             // liquid glass look (off = solid black island)
    bool downloadAlerts = true;    // popup when a browser download finishes
    bool messageAlerts = false;    // WhatsApp / Outlook / ... notifications (needs tools\register-identity.ps1)
    bool githubAlerts = true;      // CI finished / GitHub notifications
    bool serverAlerts = true;      // popup when a local dev server starts
    int dockEdge = 0;              // 0 top, 1 bottom, 2 left, 3 right
    double dockPos = 0.5;          // position along that edge (0..1)
    std::wstring dockMonitor;      // monitor device name ('' = primary)
    bool mini = false;             // minimized to the edge circle
    int perfMode = -1;             // 0 silent, 1 balanced, 2 performance, 3 turbo (-1 = follow Windows)
    int chargeLimit = 0;           // ASUS battery charge limit (0 = not set)
    int pomoWork = 25;
    int pomoBreak = 5;
    int timerMinutes = 25;
};

struct ShortcutDef {
    std::wstring name;
    std::wstring target;  // file path, or shell parsing name (shell:AppsFolder\...)
};

struct Config {
    Settings s;
    std::vector<ShortcutDef> apps;
    std::vector<std::wstring> shelf;
    bool seeded = false;  // first-run app list created

    void Load();
    void Save() const;
};
