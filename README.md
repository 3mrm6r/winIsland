# WinIsland

**A Dynamic-Island-style control center for Windows 11**, written in C++ (Win32, Direct2D, Direct3D 11, DirectComposition).
It grows out of the top of your screen like a notch (or any edge you drag it to): a small bump with a robot. Hover and it grows. Click it and it opens into a liquid-glass panel with your music, controls, tools and alerts.

> ### 🤖 Vibe coded with Claude
> This project was built by **vibe coding with [Claude](https://claude.com/claude-code)** (Claude Code, by Anthropic). I described what I wanted, tried each build and gave feedback. Claude wrote the code, the tests and this README.
> Please keep that in mind: read the code before you rely on it, and expect some rough edges. It's a personal project and isn't made or endorsed by Anthropic.

- **Small:** a single `.exe` of about 620 KB (standard) or 810 KB (dev). No framework, no installer, no runtime.
- **Light:** about 6–10 MB of RAM when collapsed, around 0.1% CPU at rest. Animations run at your screen's full refresh rate (144 Hz on the test laptop).

---

## Two versions

| | **WinIsland** | **WinIsland-dev** |
|---|---|---|
| File | `WinIsland.exe` | `WinIsland-dev.exe` |
| For | Everyone | Developers |
| Music, Wi-Fi, Bluetooth, volume, brightness, stats, performance modes | ✅ | ✅ |
| Apps and shelf, timer and Pomodoro, Focus mode | ✅ | ✅ |
| Snip, copy text from a screenshot, screen recording | ✅ | ✅ |
| Battery health and charge limit | ✅ | ✅ |
| Battery, download and WhatsApp / Outlook alerts | ✅ | ✅ |
| **Dev page:** dev servers, git repos, GitHub CI | – | ✅ |
| **Claude page:** Claude Code sessions, tokens, plan limits, alerts | – | ✅ |
| **Developer tools:** Flutter / Android, clipboard converters, responsive preview | – | ✅ |
| **Developer alerts:** server started, terminal command finished, GitHub | – | ✅ |

- Both are built from the same source. The developer features are left out of `WinIsland.exe` when it is built, not just hidden.
- Only one can run at a time. Starting the other one opens the panel of the one that is running, so quit it first to switch (**Settings → Quit**).
- They share the same settings, apps and position.
- **Start with Windows** starts the version you turned it on in.

Features marked **(dev)** below are only in WinIsland-dev.

---

## Features

### The island
| | |
|---|---|
| **Attached to the edge** | Every state grows out of the screen edge like a MacBook notch: flush with the edge, rounded corners, and soft inward curves where it meets the screen. |
| **Collapsed** | A small black (or glass) bump with a robot that blinks. **(dev)** The robot's antenna shows Claude Code's state: orange = needs you, coral = working, green = finished. |
| **Now playing (collapsed)** | While music plays, the circle becomes a pill with the artwork, the title and a visualizer in the artwork's colour. Can be turned off in Settings. |
| **Hover** | The island peeks: song with ⏮ ⏯ ⏭, or the time, date and battery, plus Claude usage **(dev)**. |
| **Click** | Opens the full panel. Clicking the **artwork** opens the app that's playing (Spotify, the Brave tab…). Clicking **anywhere else** opens the island. |
| **Liquid glass** | A live, blurred and slightly refracted view of what's behind the island, with a light rim. It can be switched to solid black. |
| **Pop-ups** | Volume, brightness, mic mute, charging, low battery, timer done, downloads, messages. **(dev)** Dev servers, CI results, Claude alerts. |
| **Mic / camera dots** | Orange dot = microphone in use, green dot = camera in use. |
| **Hides in fullscreen** | Disappears while games, videos or presentations run fullscreen. |
| **Move it** | Hold the **right mouse button** on the island and drag. It sticks to the nearest edge of any monitor (top, bottom, left or right), and the panel opens away from that edge. The position is remembered. **Settings → Reset position** (or the right-click menu) puts it back at the top centre. |
| **Mini mode** | **Double right-click** shrinks the island to a small round bump on its edge with the song artwork (or the robot) inside. Alerts still pop out of it, and a left-click opens the panel. Double right-click again to restore. |

### Pages (tabs at the top of the panel)
1. **Home**
   - Now playing: artwork, progress bar (click to seek), previous / play / next.
   - Previous restarts the song when the site has none.
   - Next falls back to YouTube's own Shift+N, then to "skip to end", if the site doesn't expose Next.
   - Wi-Fi, Bluetooth (with connected headset / mouse battery), mic mute.
   - **Snip** (screenshot) and **Copy text** (screenshot → text).
   - Volume and brightness sliders.
   - **Performance mode:** Silent / Balanced / Performance / **Turbo**. On ASUS laptops (TUF, ROG, Zenbook…) this also switches the fan / thermal profile, like Armoury Crate's Fn+F5. Turbo only appears on ASUS laptops. Elsewhere it sets the Windows power mode.
   - **Dark / Light** switch for Windows apps and the system.
   - CPU, RAM, GPU, disk (click to switch drive) and network speed.
2. **Apps**
   - Shortcuts to your apps (first filled with your most-used apps). Add with **+** or by dropping an app on the island; right-click to remove.
   - **Shelf:** drop files on the island to park them, then drag them out later.
3. **Dev `{ }` (dev)**
   - **Running dev servers:** anything listening locally from node, Vite, Next, Flutter/Dart, dotnet, python, PHP, Ollama… Click opens it in the browser; **■ stops it** (if a launcher restarts it, like Ollama's tray app, the launcher is stopped too); right-click copies the URL.
   - **Repositories (scrollable):** every git repo on your PC (VS Code folders, Claude Code folders, and repos found in Documents, Desktop, `source\repos`, `Projects`, `dev`, `code`, `StudioProjects`…), most recently used first. Each shows branch, ahead/behind, changed files and **GitHub CI status**. Scroll with the mouse wheel. Click opens VS Code; right-click opens a terminal, the folder, GitHub, or copies the path.
   - With the **GitHub CLI** signed in, your GitHub repos that aren't on this PC are listed too ("on GitHub"). Click opens them on GitHub; right-click → **Clone** puts one in `source\repos`.
   - Only developer things live here. Performance mode and dark mode are on Home.
4. **Tools 🔧**
   - **Flutter & Android (dev):** connected phones and emulators (via adb), **Start emulator**, **flutter run** in your Flutter project.
   - **Clipboard converters (dev):** format or minify JSON, decode a JWT (shows expiry), Base64 decode/encode, URL encode, colour conversions (hex ↔ rgb ↔ hsl). The result is copied back.
   - **Responsive preview (dev):** opens your localhost site in phone, tablet and laptop sizes side by side.
   - **Laptop:** battery health (current vs design capacity), **charge limit** 60 / 80 / 100% on ASUS laptops (keeps the battery healthy when you're mostly plugged in; elsewhere it opens your maker's battery settings), **record screen** (Snipping Tool recorder), **Focus mode**.
5. **Claude 🤖 (dev)**
   - **Plan limits:** 5-hour and weekly usage with reset times. Claude Code reports these to its status line, so they come from terminal Claude Code sessions.
   - Tokens today / last 5 hours / cache reads, and active sessions with status.
   - Click anything to open the Claude app; the usage cards open claude.ai's usage page.
6. **Timer**
   - Timer with presets, and Pomodoro (25/5, 50/10, 15/3). Focus phases count as Focus mode.
7. **Settings**
   - Switches for the look, pop-ups and alerts (13, or 18 in dev), the app's own RAM use, Reset position, and Quit.

### Alerts
| Alert | Source | Default |
|---|---|---|
| **(dev)** Claude needs you / finished | Claude Code hooks | on (after *Connect Claude Code*) |
| WhatsApp, Outlook, Teams, Telegram, Discord, browser notifications | Windows notifications | **off** (needs one-time setup, see below) |
| **(dev)** Dev server started (`localhost:5173 is running`) | local TCP listeners | on |
| **(dev)** Terminal command finished / failed (≥ 20 s) | PowerShell profile hook | off |
| **(dev)** GitHub CI passed / failed, GitHub notifications | GitHub API / GitHub CLI | on |
| Download finished | Downloads folder | on |
| Charging, low battery | Windows power events | on |
| Timer / Pomodoro | built in | on |

**Focus mode** (Tools page, Pomodoro focus phases, fullscreen apps) holds back messages and downloads, then tells you how many arrived. In WinIsland-dev it also holds back server, CI and "Claude finished" alerts, but "Claude needs you" always gets through.

### Copy text from a screenshot
Use the **Aa Copy text** button, **Win+Shift+T**, or `WinIsland.exe --copy-text`. Select an area and its text lands in your clipboard. Recognition is offline (Windows OCR), tries your display language and English, and tidies code spacing (`process.env.PORT || 5173`).

### Keyboard
| Shortcut | Action |
|---|---|
| **Win+Alt+I** | Open / close the island |
| **Win+Shift+T** | Copy text from a screenshot (Win+Alt+T if taken) |
| Volume keys | Shown in the island instead of the Windows popup |
| Mouse wheel on the island | Volume (or brightness over its slider) |
| Right-drag the island | Move it to any screen edge |
| Double right-click | Mini mode on / off |
| Right-click | Menu (open, settings, mini mode, reset position, quit; also Open Claude in dev) |

---

## Getting started

### Requirements
- Windows 10 2004+ / Windows 11 (64-bit)
- Current version: **1.1.0**
- To build: Visual Studio 2022 or newer with **Desktop development with C++** (includes the Windows SDK)

### Download (no build needed)
Get `WinIsland.exe` (or `WinIsland-dev.exe` for the developer features) from the [latest release](https://github.com/3mrm6r/winIsland/releases/latest), put it in any folder and double-click it. To open it again later, pin it to Start (right-click → *Show more options* → *Pin to Start*) or turn on **Settings → Start with Windows**.

### Build & run
```powershell
git clone https://github.com/3mrm6r/winIsland.git WinIsland
cd WinIsland
.\build.ps1                # builds both: bin\WinIsland.exe and bin\WinIsland-dev.exe
.\bin\WinIsland.exe        # run the standard version
.\bin\WinIsland-dev.exe    # or the dev version
```
Build just one with `.\build.ps1 -Edition standard` or `.\build.ps1 -Edition dev`. Quit WinIsland before building. Only one copy runs at a time; running it again opens the panel.

Turn on **Settings → Start with Windows** to launch it at sign-in.

### Optional setup
- **Claude Code (dev):** Settings → *Connect Claude Code*. This adds hooks and a status line to `~/.claude/settings.json` (backed up first). Turning it off removes exactly those entries.
- **WhatsApp / Outlook alerts:** Settings → *Message alerts* runs `tools\register-identity.ps1`. Windows only lets apps with an identity read notifications, so the script:
  1. makes a small package that points at the `bin` folder (it works for both versions);
  2. signs it with a certificate created on your PC;
  3. trusts that certificate (one admin prompt);
  4. registers it for your user.

  Restart WinIsland and allow it under *Settings → Privacy & security → Notifications*. Undo with `tools\register-identity.ps1 -Remove`. You need the WhatsApp / Outlook desktop app, or the web versions with browser notifications on.
- **Terminal alerts (dev):** Settings → *Terminal command alerts* adds a clearly marked block to your PowerShell profile(s). Turning it off removes it.
- **GitHub CI (dev):** works for public repos out of the box. For private repos and PR/review notifications, install the GitHub CLI and run `gh auth login`.

### Command line
These work with both versions (use `WinIsland-dev.exe` for the dev one). The `dev` and `claude` pages only exist in WinIsland-dev.

| Command | What it does |
|---|---|
| `WinIsland.exe --open home\|apps\|dev\|tools\|claude\|timer\|settings` | Open a page |
| `WinIsland.exe --notify "Title" "text"` | Show an alert (great at the end of scripts) |
| `WinIsland.exe --media play\|next\|prev` | Control the current song |
| `WinIsland.exe --dock top\|bottom\|left\|right [0-1]` | Move the island to an edge (0–1 = position along it) |
| `WinIsland.exe --mini` | Toggle mini mode |
| `WinIsland.exe --copy-text` / `--copy-text-clipboard` | Screenshot → text / clipboard image → text |
| `WinIsland.exe --claude-hook`, `--claude-status` | Used by Claude Code (stdin JSON). WinIsland-dev shows the events; the standard version ignores them |
| `WinIsland.exe --dump file.png`, `--perf report.txt`, `--click dx dy`, `--scroll up\|down`, `--state file.json` | Testing helpers (frame snapshot, timing test, simulated click, wheel over the repo list, state + button positions) |

Example:
```powershell
npm run build; WinIsland.exe --notify "Build finished" "npm run build"
```

---

## How it works

| Part | Technology |
|---|---|
| Rendering | Direct2D on a Direct3D 11 device (the GPU that drives your screen, low-power GPU preferred), presented with **DirectComposition**. Frames are paced by the swap chain's frame-latency object, so animations run at the display refresh rate. A window region keeps clicks on the island only; everything else passes through. |
| Liquid glass | Desktop Duplication copies the screen area behind the island (only when it changes). Direct2D effects blur, saturate and magnify it, with a sharper refracted edge band and a specular rim. The island is excluded from screen capture so it never sees itself. |
| Animation | Springs with slight overshoot (Apple-like), cross-fading content. |
| Now playing | Windows Global System Media Transport Controls (any app that shows in the Windows media overlay). Artwork decoded with WIC, black YouTube bars trimmed, browser logos ignored. |
| System | Core Audio (volume / mic), power-plan brightness, Windows.Devices.Radios (Wi-Fi / Bluetooth), PDH (GPU), IP Helper (network, dev servers), SetupAPI + IOCTL (battery health, Bluetooth battery), registry (mic / camera in use). |
| Claude (dev) | Hooks forward events to the running island (WM_COPYDATA). The status line forwards plan limits. Transcripts in `~/.claude/projects` are read incrementally for token counts. |
| Messages | `UserNotificationListener` (needs package identity) → new toasts from messaging / mail apps. |
| OCR | `Windows.Media.Ocr`, offline. |
| Threads | UI thread + a media/radio worker + short-lived helpers for git, adb, GitHub, stats and OCR, so slow work never blocks the island. The volume-key hook runs on its own high-priority thread, so typing anywhere in Windows never waits for the island to draw. |
| ASUS modes | The same ACPI interface Armoury Crate and G-Helper use (`\\.\ATKACPI`), no admin and no extra service. |

### Resource use (measured on a Ryzen laptop, 1920×1080 @125%, 144 Hz)
| State | RAM (Task Manager) | GPU memory | CPU |
|---|---|---|---|
| Collapsed | ~6–10 MB | ~25–30 MB | ~0.1% (0.3% with music visualizer) |
| Panel open | ~20–27 MB | ~35–40 MB | ~1% |

Turning off *Liquid glass* or *Music visualizer* lowers CPU further.

### Two versions from one source
`build.ps1` compiles the code twice. The dev build defines `WINISLAND_DEV`, which turns on `kDev` in `src/common.h`. Anything developer-only sits behind `if (kDev)` or `#ifdef WINISLAND_DEV`, so a fix or a new feature reaches both versions.

### Files
| Path | |
|---|---|
| `src/` | All source code (`island.cpp` is the UI; `gfx`, `backdrop`, `media`, `sys`, `claude`, `apps`, `dev`, `tools`, `notif`, `ocr`) |
| `res/` | Icon, app manifest, package manifest for the identity |
| `tools/` | `make-icon.ps1`, `register-identity.ps1` |
| `%APPDATA%\WinIsland\` | `config.json` (settings, apps, shelf, position), `limits.json` (last Claude plan limits), `error.log` (only if something unexpected happens; the app keeps running) |

## Privacy
Everything stays on your PC, with one exception:
- **GitHub (dev):** CI status, notifications and your repo list are requested from GitHub (public API, or your GitHub CLI login).

Notification text is only shown, never stored. Claude usage **(dev)** is read from local files.

## License
[MIT](LICENSE). You can use, change and share it, as long as you keep the copyright notice.
