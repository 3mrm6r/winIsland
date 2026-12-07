// Claude Code integration: token usage from local transcripts + live status via hooks
#pragma once
#include "common.h"
#include <map>
#include <unordered_set>

enum ClaudeStatus { CS_Idle = 0, CS_Working, CS_Waiting, CS_Done };

struct ClaudeSessionView {
    std::wstring id, project, note, cwd;
    int status = CS_Idle;
    uint64_t last = 0;    // FILETIME ticks of last activity
    uint64_t tokens = 0;  // input + output + cache writes for the session
};

struct ClaudeView {
    bool found = false;  // ~/.claude exists
    std::vector<ClaudeSessionView> sessions;
    uint64_t todayIn = 0, todayOut = 0, todayCacheRead = 0, todayCacheWrite = 0;
    uint64_t win5h = 0;
    uint32_t msgsToday = 0, msgs5h = 0;
    std::wstring model;
};

// Plan usage limits, as reported by Claude Code to its status line
struct ClaudeLimits {
    double five = -1, week = -1;        // used percentage (0-100), -1 unknown
    int64_t fiveReset = 0, weekReset = 0;  // unix seconds
    int64_t updated = 0;                 // unix seconds
    double ctx = -1;                     // context window used percentage of the last session
    std::wstring model;
    bool Has() const { return five >= 0 || week >= 0; }
};

std::wstring ClaudeResetText(int64_t unixTime, bool week);  // "Resets in 2h 14m · 4:30 PM"
int64_t ClaudeNowUnix();
void ClaudeResetLines(int64_t unixTime, std::wstring& when, std::wstring& at);  // "Resets in 2h 14m" + "4:30 PM"

struct ClaudeAlert {
    int kind = 0;  // 0 none, 1 needs attention, 2 finished
    std::wstring title, sub;
};

class Claude {
public:
    void Init(HWND hwnd);
    void ScanAsync();  // incremental, runs on the thread pool, posts WM_APP_CLAUDE
    ClaudeView View();
    ClaudeAlert OnHook(const std::string& payload);  // UI thread
    int Aggregate();  // highest-priority status across live sessions (for the robot)
    bool Attention() const { return attention_; }
    void Ack() { attention_ = false; }
    std::wstring AttentionText() const { return attentionText_; }

    void OnStatus(const std::string& payload);  // UI thread
    ClaudeLimits Limits() const { return limits_; }

    // Hook mode: runs inside "WinIsland.exe --claude-hook" launched by Claude Code
    static int RunHookClient();
    // Status line mode: "WinIsland.exe --claude-status" (prints a short status, forwards plan limits)
    static int RunStatusClient();
    static bool HooksInstalled();
    static int StatusLineState();  // 0 none, 1 WinIsland's, 2 someone else's
    static bool SetHooks(bool install, std::wstring& err);
    static void OpenApp();

private:
    struct FileState {
        uint64_t offset = 0, lastWrite = 0, tokens = 0;
        std::wstring sessionId, project, cwd;
        bool top = false;
    };
    struct Rec { uint64_t t; uint64_t in, out, cr, cw; };
    struct Live { int status = CS_Idle; uint64_t time = 0; std::wstring project, note, cwd; };

    void Scan();
    void ProcessFile(const std::wstring& path, FileState& fs, uint64_t cutoff);

    HWND hwnd_ = nullptr;
    std::mutex m_;
    std::map<std::wstring, FileState> files_;
    std::deque<Rec> recs_;
    std::unordered_set<uint64_t> seen_;
    std::map<std::wstring, uint32_t> models_;
    uint64_t day_ = 0;
    ClaudeLimits limits_;
    ClaudeView cache_;  // built by Scan(), guarded by m_
    std::map<std::wstring, Live> live_;  // UI thread only
    std::atomic<bool> scanning_{false}, rescan_{false};
    bool attention_ = false;
    std::wstring attentionText_;
};
