#include "claude.h"
#include "json.h"
#include <algorithm>
#include <shlobj.h>
#include <shellapi.h>

static std::wstring ClaudeDir() { return EnvPath(L"USERPROFILE") + L"\\.claude"; }

static uint64_t FtU64(const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }

static uint64_t LocalMidnightTicks() {
    SYSTEMTIME st, utc;
    GetLocalTime(&st);
    st.wHour = st.wMinute = st.wSecond = st.wMilliseconds = 0;
    if (!TzSpecificLocalTimeToSystemTime(nullptr, &st, &utc)) return 0;
    FILETIME ft;
    SystemTimeToFileTime(&utc, &ft);
    return FtU64(ft);
}

// "2026-12-07T10:20:30.123Z" -> FILETIME ticks
static uint64_t ParseIso(const std::string& s) {
    SYSTEMTIME st{};
    int y, mo, d, h, mi;
    double sec;
    if (sscanf_s(s.c_str(), "%d-%d-%dT%d:%d:%lf", &y, &mo, &d, &h, &mi, &sec) != 6) return 0;
    st.wYear = (WORD)y; st.wMonth = (WORD)mo; st.wDay = (WORD)d; st.wHour = (WORD)h; st.wMinute = (WORD)mi;
    st.wSecond = (WORD)sec;
    st.wMilliseconds = (WORD)((sec - (int)sec) * 1000);
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return 0;
    return FtU64(ft);
}

static std::wstring LastComponent(std::wstring p) {
    while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    auto k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? p : p.substr(k + 1);
}

static std::wstring ShortModel(std::wstring m) {
    if (StartsWithI(m, L"claude-")) m = m.substr(7);
    // drop a trailing date like -20250514
    if (m.size() > 9 && m[m.size() - 9] == L'-' && std::all_of(m.end() - 8, m.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) m.resize(m.size() - 9);
    return m;
}

static void ReadLimits(const json::Value& v, ClaudeLimits& l);
static std::wstring LimitsPath();

void Claude::Init(HWND hwnd) {
    hwnd_ = hwnd;
    std::string text;
    json::Value v;
    if (ReadAllBytes(LimitsPath(), text) && json::Parse(text, v)) ReadLimits(v, limits_);
}

void Claude::ScanAsync() {
    if (scanning_.exchange(true)) { rescan_ = true; return; }
    TrySubmitThreadpoolCallback(
        [](PTP_CALLBACK_INSTANCE, void* ctx) {
            auto* self = (Claude*)ctx;
            do {
                self->rescan_ = false;
                try { self->Scan(); } catch (...) {}
            } while (self->rescan_.exchange(false));
            self->scanning_ = false;
            PostMessageW(self->hwnd_, WM_APP_CLAUDE, 0, 0);
        },
        this, nullptr);
}

void Claude::ProcessFile(const std::wstring& path, FileState& fs, uint64_t cutoff) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    if ((uint64_t)size.QuadPart < fs.offset) { fs.offset = 0; fs.tokens = 0; }  // rewritten
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)fs.offset;
    SetFilePointerEx(h, pos, nullptr, FILE_BEGIN);

    std::string carry;
    std::vector<char> buf(1 << 20);
    for (;;) {
        DWORD rd = 0;
        if (!ReadFile(h, buf.data(), (DWORD)buf.size(), &rd, nullptr) || rd == 0) break;
        carry.append(buf.data(), rd);
        size_t start = 0;
        for (;;) {
            size_t nl = carry.find('\n', start);
            if (nl == std::string::npos) break;
            std::string_view ln(carry.data() + start, nl - start);
            fs.offset += (nl - start) + 1;
            start = nl + 1;

            if (fs.project.empty()) {
                size_t p = ln.find("\"cwd\":\"");
                if (p != std::string_view::npos) {
                    std::string cwd;
                    for (size_t k = p + 7; k < ln.size() && ln[k] != '"'; ++k) {
                        if (ln[k] == '\\' && k + 1 < ln.size()) ++k;
                        cwd += ln[k];
                    }
                    fs.cwd = Widen(cwd);
                    fs.project = LastComponent(fs.cwd);
                }
            }
            if (ln.find("\"type\":\"assistant\"") == std::string_view::npos || ln.find("\"usage\"") == std::string_view::npos)
                continue;
            json::Value v;
            if (!json::Parse(ln, v) || v.GetStr("type") != "assistant") continue;
            const json::Value* msg = v.Find("message");
            const json::Value* u = msg ? msg->Find("usage") : nullptr;
            if (!u) continue;
            std::string model = msg->GetStr("model");
            if (model == "<synthetic>") continue;
            std::string id = msg->GetStr("id");
            if (id.empty()) id = v.GetStr("uuid");
            uint64_t hash = std::hash<std::string>{}(id);
            if (!seen_.insert(hash).second) continue;
            Rec r;
            r.t = ParseIso(v.GetStr("timestamp"));
            r.in = (uint64_t)u->GetNum("input_tokens");
            r.out = (uint64_t)u->GetNum("output_tokens");
            r.cr = (uint64_t)u->GetNum("cache_read_input_tokens");
            r.cw = (uint64_t)u->GetNum("cache_creation_input_tokens");
            fs.tokens += r.in + r.out + r.cw;
            if (r.t >= cutoff) {
                recs_.push_back(r);
                if (!model.empty()) models_[Widen(model)]++;
            }
        }
        carry.erase(0, start);
    }
    CloseHandle(h);
}

void Claude::Scan() {
    const uint64_t now = NowTicks();
    const uint64_t dayStart = LocalMidnightTicks();
    const uint64_t fiveH = now - 5ull * 3600 * kTicksPerSec;
    const uint64_t cutoff = std::min(dayStart, fiveH);
    if (dayStart != day_) {
        day_ = dayStart;
        models_.clear();
    }
    if (seen_.size() > 400000) seen_.clear();

    std::wstring root = ClaudeDir() + L"\\projects";
    bool found = GetFileAttributesW(root.c_str()) != INVALID_FILE_ATTRIBUTES;

    // Walk projects/<project>/*.jsonl (sessions) and deeper *.jsonl (subagents)
    std::function<void(const std::wstring&, int)> walk = [&](const std::wstring& dir, int depth) {
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                    FIND_FIRST_EX_LARGE_FETCH);
        if (f == INVALID_HANDLE_VALUE) return;
        do {
            if (fd.cFileName[0] == L'.') continue;
            std::wstring p = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (depth < 3) walk(p, depth + 1);
                continue;
            }
            size_t n = wcslen(fd.cFileName);
            if (n < 7 || _wcsicmp(fd.cFileName + n - 6, L".jsonl") != 0) continue;
            uint64_t lw = FtU64(fd.ftLastWriteTime);
            if (lw < cutoff) continue;
            FileState& fs = files_[p];
            if (fs.lastWrite == lw && fs.offset > 0) continue;  // unchanged
            fs.lastWrite = lw;
            fs.top = depth == 1;
            if (fs.sessionId.empty()) fs.sessionId = std::wstring(fd.cFileName, n - 6);
            ProcessFile(p, fs, cutoff);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    };
    if (found) {
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileExW((root + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                if (fd.cFileName[0] == L'.' || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                walk(root + L"\\" + fd.cFileName, 1);
            } while (FindNextFileW(f, &fd));
            FindClose(f);
        }
    }

    while (!recs_.empty() && recs_.front().t < cutoff) recs_.pop_front();
    for (auto it = files_.begin(); it != files_.end();)
        it = it->second.lastWrite < cutoff ? files_.erase(it) : std::next(it);

    ClaudeView cv;
    cv.found = found;
    for (auto& r : recs_) {
        if (r.t >= dayStart) {
            cv.todayIn += r.in;
            cv.todayOut += r.out;
            cv.todayCacheRead += r.cr;
            cv.todayCacheWrite += r.cw;
            cv.msgsToday++;
        }
        if (r.t >= fiveH) {
            cv.win5h += r.in + r.out + r.cw;
            cv.msgs5h++;
        }
    }
    uint32_t best = 0;
    for (auto& [m, c] : models_)
        if (c > best) { best = c; cv.model = ShortModel(m); }
    const uint64_t recent = now - 3ull * 3600 * kTicksPerSec;
    for (auto& [p, fs] : files_) {
        if (!fs.top || fs.lastWrite < recent) continue;
        ClaudeSessionView s;
        s.id = fs.sessionId;
        s.project = fs.project.empty() ? LastComponent(p.substr(0, p.find_last_of(L'\\'))) : fs.project;
        s.last = fs.lastWrite;
        s.tokens = fs.tokens;
        s.cwd = fs.cwd;
        s.status = now - fs.lastWrite < 90 * kTicksPerSec ? CS_Working : CS_Idle;
        cv.sessions.push_back(std::move(s));
    }
    std::sort(cv.sessions.begin(), cv.sessions.end(), [](auto& a, auto& b) { return a.last > b.last; });
    std::lock_guard lk(m_);
    cache_ = std::move(cv);
}

ClaudeView Claude::View() {
    ClaudeView v;
    {
        std::lock_guard lk(m_);
        v = cache_;
    }
    const uint64_t now = NowTicks();
    for (auto& s : v.sessions) {
        auto it = live_.find(s.id);
        if (it == live_.end()) continue;
        if (it->second.status != CS_Working || now - it->second.time < 600 * kTicksPerSec) s.status = it->second.status;
        s.note = it->second.note;
        s.last = std::max(s.last, it->second.time);
    }
    for (auto& [id, l] : live_) {
        bool listed = std::any_of(v.sessions.begin(), v.sessions.end(), [&](auto& s) { return s.id == id; });
        if (!listed && now - l.time < 3ull * 3600 * kTicksPerSec) {
            ClaudeSessionView s;
            s.id = id;
            s.project = l.project;
            s.status = l.status;
            s.note = l.note;
            s.cwd = l.cwd;
            s.last = l.time;
            v.sessions.push_back(std::move(s));
        }
    }
    std::stable_sort(v.sessions.begin(), v.sessions.end(), [](auto& a, auto& b) {
        auto pri = [](int st) { return st == CS_Waiting ? 0 : st == CS_Working ? 1 : 2; };
        return pri(a.status) < pri(b.status);
    });
    return v;
}

int Claude::Aggregate() {
    const uint64_t now = NowTicks();
    int best = CS_Idle;
    for (auto& [id, l] : live_) {
        if (l.status == CS_Waiting) return CS_Waiting;
        if (l.status == CS_Working && now - l.time < 600 * kTicksPerSec) best = CS_Working;
        else if (l.status == CS_Done && best == CS_Idle && now - l.time < 20 * kTicksPerSec) best = CS_Done;
    }
    return best;
}

ClaudeAlert Claude::OnHook(const std::string& payload) {
    ClaudeAlert a;
    json::Value v;
    if (!json::Parse(payload, v) || !v.IsObject()) return a;
    std::string ev = v.GetStr("hook_event_name");
    std::wstring sid = Widen(v.GetStr("session_id"));
    std::wstring project = LastComponent(Widen(v.GetStr("cwd")));
    std::wstring msg = Widen(v.GetStr("message"));
    if (sid.empty()) return a;

    if (ev == "SessionEnd") {
        live_.erase(sid);
    } else {
        Live& l = live_[sid];
        l.time = NowTicks();
        if (!project.empty()) l.project = project;
        if (auto c = Widen(v.GetStr("cwd")); !c.empty()) l.cwd = c;
        if (ev == "SessionStart") {
            l.status = CS_Idle;
        } else if (ev == "UserPromptSubmit" || ev == "PreToolUse" || ev == "PostToolUse" || ev == "SubagentStop") {
            l.status = CS_Working;
            l.note.clear();
        } else if (ev == "Notification") {
            if (ContainsI(msg, L"waiting for your input")) {
                if (l.status != CS_Working) l.status = CS_Done;
            } else {
                l.status = CS_Waiting;
                l.note = msg;
                a.kind = 1;
                a.title = L"Claude needs you";
                a.sub = (l.project.empty() ? L"" : l.project + L" · ") + (msg.empty() ? L"Waiting for permission" : msg);
                attention_ = true;
                attentionText_ = l.project.empty() ? L"Claude needs you" : l.project + L" needs you";
            }
        } else if (ev == "Stop") {
            l.status = CS_Done;
            l.note.clear();
            a.kind = 2;
            a.title = L"Claude finished";
            a.sub = l.project.empty() ? L"Your session is ready" : l.project + L" is ready for you";
        }
    }
    bool anyWaiting = std::any_of(live_.begin(), live_.end(), [](auto& kv) { return kv.second.status == CS_Waiting; });
    if (!anyWaiting) attention_ = false;
    ScanAsync();
    return a;
}

// ------------------------------------------------------------------ hooks
static const char* kHookEvents[] = {"SessionStart", "SessionEnd", "UserPromptSubmit", "PostToolUse", "Notification", "Stop"};

static bool IsOurCommand(const json::Value& h) {
    std::string c = h.GetStr("command");
    return c.find("--claude-hook") != std::string::npos && c.find("WinIsland") != std::string::npos;
}

static std::string HookCommand() {
    std::wstring exe = ExePath();
    for (auto& c : exe) if (c == L'\\') c = L'/';
    return "\"" + Narrow(exe) + "\" --claude-hook";
}

static std::string StatusCommand() {
    std::wstring exe = ExePath();
    for (auto& c : exe) if (c == L'\\') c = L'/';
    return "\"" + Narrow(exe) + "\" --claude-status";
}

int Claude::StatusLineState() {
    std::string text;
    if (!ReadAllBytes(ClaudeDir() + L"\\settings.json", text)) return 0;
    json::Value root;
    if (!json::Parse(text, root)) return 0;
    const json::Value* sl = root.Find("statusLine");
    if (!sl) return 0;
    return sl->GetStr("command").find("--claude-status") != std::string::npos ? 1 : 2;
}

bool Claude::HooksInstalled() {
    std::string text;
    if (!ReadAllBytes(ClaudeDir() + L"\\settings.json", text)) return false;
    json::Value root;
    if (!json::Parse(text, root)) return false;
    const json::Value* hooks = root.Find("hooks");
    if (!hooks) return false;
    for (auto& [ev, groups] : hooks->obj)
        for (auto& g : groups.arr)
            if (auto* hs = g.Find("hooks"))
                for (auto& h : hs->arr)
                    if (IsOurCommand(h)) return true;
    return false;
}

bool Claude::SetHooks(bool install, std::wstring& err) {
    std::wstring dir = ClaudeDir();
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring path = dir + L"\\settings.json";
    std::string text;
    json::Value root = json::Value::MakeObject();
    if (ReadAllBytes(path, text) && text.find_first_not_of(" \t\r\n") != std::string::npos) {
        if (!json::Parse(text, root) || !root.IsObject()) {
            err = L"~/.claude/settings.json is not valid JSON, so it was left unchanged.";
            return false;
        }
        std::wstring backup = path + L".winisland-backup";
        if (GetFileAttributesW(backup.c_str()) == INVALID_FILE_ATTRIBUTES) WriteAllBytesAtomic(backup, text);
    }
    if (auto* existing = root.Find("hooks"); existing && !existing->IsObject()) {
        err = L"\"hooks\" in ~/.claude/settings.json has an unexpected format, so it was left unchanged.";
        return false;
    }
    json::Value& hooks = root["hooks"];
    const std::string cmd = HookCommand();
    for (const char* ev : kHookEvents) {
        json::Value* groups = hooks.Find(ev);
        if (groups && groups->IsArray()) {
            for (size_t gi = 0; gi < groups->arr.size();) {
                json::Value& g = groups->arr[gi];
                json::Value* hs = g.Find("hooks");
                bool removed = false;
                if (hs && hs->IsArray()) {
                    for (size_t k = 0; k < hs->arr.size();) {
                        if (IsOurCommand(hs->arr[k])) { hs->arr.erase(hs->arr.begin() + k); removed = true; }
                        else ++k;
                    }
                }
                if (removed && hs->arr.empty()) groups->arr.erase(groups->arr.begin() + gi);
                else ++gi;
            }
        }
        if (install) {
            if (!groups || !groups->IsArray()) {
                hooks[ev] = json::Value::MakeArray();
                groups = hooks.Find(ev);
            }
            json::Value g = json::Value::MakeObject();
            if (strcmp(ev, "PostToolUse") == 0) g["matcher"] = json::Value::MakeString("*");
            json::Value h = json::Value::MakeObject();
            h["type"] = json::Value::MakeString("command");
            h["command"] = json::Value::MakeString(cmd);
            h["timeout"] = json::Value::MakeNumber(5);
            g["hooks"] = json::Value::MakeArray();
            g["hooks"].arr.push_back(std::move(h));
            groups->arr.push_back(std::move(g));
        }
        if (groups && groups->IsArray() && groups->arr.empty()) hooks.Erase(ev);
    }
    if (hooks.obj.empty()) root.Erase("hooks");

    // Status line: the only place Claude Code reports plan limits. Never replace someone else's.
    json::Value* sl = root.Find("statusLine");
    bool ours = sl && sl->GetStr("command").find("--claude-status") != std::string::npos;
    if (install && (!sl || ours)) {
        json::Value s = json::Value::MakeObject();
        s["type"] = json::Value::MakeString("command");
        s["command"] = json::Value::MakeString(StatusCommand());
        s["padding"] = json::Value::MakeNumber(0);
        root["statusLine"] = std::move(s);
    } else if (!install && ours) {
        root.Erase("statusLine");
    }
    if (!WriteAllBytesAtomic(path, json::Serialize(root))) {
        err = L"Could not write ~/.claude/settings.json.";
        return false;
    }
    return true;
}

int Claude::RunHookClient() {
    std::string in;
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE) {
        char buf[16384];
        DWORD rd;
        while (in.size() < (8u << 20) && ReadFile(h, buf, sizeof(buf), &rd, nullptr) && rd) in.append(buf, rd);
    }
    HWND w = FindWindowW(kWindowClass, nullptr);
    if (!w || in.empty()) return 0;
    // Forward only the fields the island uses (tool payloads can be large)
    json::Value v, out = json::Value::MakeObject();
    if (!json::Parse(in, v)) return 0;
    for (const char* k : {"hook_event_name", "session_id", "cwd", "message", "transcript_path"})
        if (auto* f = v.Find(k); f && f->IsString()) out[k] = *f;
    std::string payload = json::Serialize(out);
    COPYDATASTRUCT cds{kCopyDataHook, (DWORD)payload.size(), payload.data()};
    SendMessageTimeoutW(w, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 1000, nullptr);
    return 0;
}

// ------------------------------------------------------------------ plan limits (status line)
static std::wstring LimitsPath() { return DataDir() + L"\\limits.json"; }

static int64_t NowUnix() { return (int64_t)((NowTicks() - 116444736000000000ull) / kTicksPerSec); }

static void ReadLimits(const json::Value& v, ClaudeLimits& l) {
    if (auto* f = v.Find("five_hour"); f && f->IsObject()) {
        l.five = f->GetNum("used_percentage", -1);
        l.fiveReset = (int64_t)f->GetNum("resets_at", 0);
    }
    if (auto* s = v.Find("seven_day"); s && s->IsObject()) {
        l.week = s->GetNum("used_percentage", -1);
        l.weekReset = (int64_t)s->GetNum("resets_at", 0);
    }
    l.updated = (int64_t)v.GetNum("updated", (double)l.updated);
    l.ctx = v.GetNum("ctx", l.ctx);
    if (auto m = v.GetStr("model"); !m.empty()) l.model = Widen(m);
}

void Claude::OnStatus(const std::string& payload) {
    json::Value v;
    if (json::Parse(payload, v)) ReadLimits(v, limits_);
}

// Local clock time for a unix timestamp, e.g. "4:30 PM" or "Fri 9:00 AM" when not today
static std::wstring LocalTime(int64_t unix, bool withDay) {
    uint64_t t = (uint64_t)unix * kTicksPerSec + 116444736000000000ull;
    FILETIME ft{(DWORD)t, (DWORD)(t >> 32)};
    SYSTEMTIME st, lt;
    FileTimeToSystemTime(&ft, &st);
    SystemTimeToTzSpecificLocalTime(nullptr, &st, &lt);
    wchar_t tb[32] = {}, db[32] = {};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &lt, nullptr, tb, 32);
    if (!withDay) return tb;
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &lt, L"ddd", db, 32, nullptr);
    return std::wstring(db) + L" " + tb;
}

int Claude::RunStatusClient() {
    std::string in;
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE) {
        char buf[16384];
        DWORD rd;
        while (in.size() < (4u << 20) && ReadFile(h, buf, sizeof(buf), &rd, nullptr) && rd) in.append(buf, rd);
    }
    json::Value v;
    if (!json::Parse(in, v)) return 0;
    json::Value out = json::Value::MakeObject();
    bool hasLimits = false;
    if (auto* rl = v.Find("rate_limits"); rl && rl->IsObject()) {
        for (const char* k : {"five_hour", "seven_day"})
            if (auto* f = rl->Find(k); f && f->IsObject()) { out[k] = *f; hasLimits = true; }
    }
    out["updated"] = json::Value::MakeNumber((double)NowUnix());
    if (auto* m = v.Find("model")) out["model"] = json::Value::MakeString(m->GetStr("display_name"));
    if (auto* c = v.Find("context_window")) out["ctx"] = json::Value::MakeNumber(c->GetNum("used_percentage", -1));
    std::string payload = json::Serialize(out);
    if (hasLimits) WriteAllBytesAtomic(LimitsPath(), payload);
    if (HWND w = FindWindowW(kWindowClass, nullptr)) {
        COPYDATASTRUCT cds{kCopyDataStatus, (DWORD)payload.size(), payload.data()};
        SendMessageTimeoutW(w, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 500, nullptr);
    }
    // Text shown in the terminal status line
    ClaudeLimits l;
    ReadLimits(out, l);
    std::wstring line = l.model;
    wchar_t b[96];
    if (l.five >= 0) {
        swprintf_s(b, L"5h %.0f%%", l.five);
        line += (line.empty() ? L"" : L" · ") + std::wstring(b);
        if (l.fiveReset) line += L" (resets " + LocalTime(l.fiveReset, false) + L")";
    }
    if (l.week >= 0) {
        swprintf_s(b, L"week %.0f%%", l.week);
        line += L" · " + std::wstring(b);
    }
    if (l.ctx >= 0) {
        swprintf_s(b, L"context %.0f%%", l.ctx);
        line += L" · " + std::wstring(b);
    }
    std::string s = Narrow(line);
    HANDLE o = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD wr;
    if (o && o != INVALID_HANDLE_VALUE) WriteFile(o, s.data(), (DWORD)s.size(), &wr, nullptr);
    return 0;
}

void Claude::OpenApp() {
    AllowSetForegroundWindow(ASFW_ANY);
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHParseDisplayName(L"shell:AppsFolder\\Claude_pzs8sxrjxfjjc!Claude", nullptr, &pidl, 0, nullptr))) {
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_IDLIST | SEE_MASK_FLAG_NO_UI;
        sei.lpIDList = pidl;
        sei.nShow = SW_SHOWNORMAL;
        bool ok = ShellExecuteExW(&sei) != FALSE;
        CoTaskMemFree(pidl);
        if (ok) return;
    }
    std::wstring exe = EnvPath(L"LOCALAPPDATA") + L"\\AnthropicClaude\\claude.exe";
    if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES)
        ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    else
        ShellExecuteW(nullptr, L"open", L"https://claude.ai", nullptr, nullptr, SW_SHOWNORMAL);
}

std::wstring ClaudeResetText(int64_t unix, bool week) {
    if (unix <= 0) return L"";
    int64_t left = unix - NowUnix();
    if (left <= 0) return L"Reset now";
    wchar_t b[64];
    if (!week || left < 20 * 3600) {
        if (left >= 3600) swprintf_s(b, L"Resets in %lldh %02lldm", left / 3600, (left / 60) % 60);
        else swprintf_s(b, L"Resets in %lldm", std::max<int64_t>(1, left / 60));
        return std::wstring(b) + L" · " + LocalTime(unix, false);
    }
    return L"Resets " + LocalTime(unix, true);
}

int64_t ClaudeNowUnix() { return NowUnix(); }

void ClaudeResetLines(int64_t unix, std::wstring& when, std::wstring& at) {
    when.clear();
    at.clear();
    if (unix <= 0) return;
    int64_t left = unix - NowUnix();
    wchar_t b[64];
    if (left <= 0) { when = L"Reset now"; return; }
    if (left < 20 * 3600) {
        if (left >= 3600) swprintf_s(b, L"Resets in %lldh %02lldm", left / 3600, (left / 60) % 60);
        else swprintf_s(b, L"Resets in %lldm", std::max<int64_t>(1, left / 60));
        when = b;
        at = LocalTime(unix, false);
    } else {
        when = L"Resets " + LocalTime(unix, true).substr(0, LocalTime(unix, true).find(L' '));
        at = LocalTime(unix, false);
    }
}
