#include "tools.h"
#include "json.h"
#include "dev.h"
#include <winhttp.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <setupapi.h>
#include <initguid.h>
#include <devguid.h>
#include <batclass.h>
#include <algorithm>
#include <cmath>
#include <set>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "crypt32.lib")

namespace tools {

static std::wstring Trim(std::wstring s) {
    auto ws = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; };
    while (!s.empty() && ws(s.back())) s.pop_back();
    size_t i = 0;
    while (i < s.size() && ws(s[i])) ++i;
    return s.substr(i);
}

static bool ValidUtf8(const std::string& b, std::wstring& out) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, b.data(), (int)b.size(), nullptr, 0);
    if (n <= 0 && !b.empty()) return false;
    out.resize(n);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, b.data(), (int)b.size(), out.data(), n);
    return true;
}

static bool B64Bytes(std::wstring s, std::string& out) {
    for (auto& c : s) {
        if (c == L'-') c = L'+';
        else if (c == L'_') c = L'/';
    }
    while (s.size() % 4) s += L'=';
    DWORD n = 0;
    if (!CryptStringToBinaryW(s.c_str(), (DWORD)s.size(), CRYPT_STRING_BASE64, nullptr, &n, nullptr, nullptr)) return false;
    out.resize(n);
    return CryptStringToBinaryW(s.c_str(), (DWORD)s.size(), CRYPT_STRING_BASE64, (BYTE*)out.data(), &n, nullptr, nullptr) != FALSE;
}

std::wstring Base64Encode(const std::wstring& in) {
    std::string u = Narrow(in);
    DWORD n = 0;
    CryptBinaryToStringW((const BYTE*)u.data(), (DWORD)u.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &n);
    std::wstring o(n, L'\0');
    CryptBinaryToStringW((const BYTE*)u.data(), (DWORD)u.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, o.data(), &n);
    o.resize(n);
    return o;
}

bool Base64Decode(const std::wstring& in, std::wstring& out) {
    std::string b;
    if (!B64Bytes(Trim(in), b)) return false;
    return ValidUtf8(b, out);
}

std::wstring UrlEncode(const std::wstring& in) {
    std::string u = Narrow(in), o;
    for (unsigned char c : u) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else {
            char b[4];
            sprintf_s(b, "%%%02X", c);
            o += b;
        }
    }
    return Widen(o);
}

bool JsonFormat(const std::wstring& in, bool pretty, std::wstring& out) {
    json::Value v;
    if (!json::Parse(Narrow(Trim(in)), v)) return false;
    std::string s = pretty ? json::Serialize(v) : json::SerializeCompact(v);
    while (!s.empty() && s.back() == '\n') s.pop_back();
    out = Widen(s);
    return true;
}

bool JwtDecode(const std::wstring& in, std::wstring& out, std::wstring& summary) {
    std::wstring t = Trim(in);
    if (StartsWithI(t, L"Bearer ")) t = t.substr(7);
    size_t a = t.find(L'.'), b = a == std::wstring::npos ? a : t.find(L'.', a + 1);
    if (b == std::wstring::npos) return false;
    std::string h, p;
    if (!B64Bytes(t.substr(0, a), h) || !B64Bytes(t.substr(a + 1, b - a - 1), p)) return false;
    json::Value hv, pv;
    if (!json::Parse(h, hv) || !json::Parse(p, pv) || !hv.Find("alg")) return false;
    out = L"// header\r\n" + Widen(json::Serialize(hv)) + L"// payload\r\n" + Widen(json::Serialize(pv));
    summary.clear();
    if (auto sub = pv.GetStr("sub"); !sub.empty()) summary = L"sub " + Widen(sub);
    if (double exp = pv.GetNum("exp", 0); exp > 0) {
        int64_t now = (int64_t)((NowTicks() - 116444736000000000ull) / kTicksPerSec), d = (int64_t)exp - now;
        wchar_t b2[64];
        int64_t ad = d < 0 ? -d : d;
        if (ad >= 86400) swprintf_s(b2, L"%lldd", ad / 86400);
        else if (ad >= 3600) swprintf_s(b2, L"%lldh", ad / 3600);
        else swprintf_s(b2, L"%lldm", std::max<int64_t>(1, ad / 60));
        summary += (summary.empty() ? L"" : L" · ") + (d < 0 ? L"expired " + std::wstring(b2) + L" ago" : L"expires in " + std::wstring(b2));
    }
    return true;
}

static bool ParseColor(const std::wstring& s0, uint32_t& rgb) {
    std::wstring s = ToLower(Trim(s0));
    auto hexv = [](wchar_t c) { return c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1; };
    if (!s.empty() && s[0] == L'#') {
        std::wstring h = s.substr(1);
        if (std::any_of(h.begin(), h.end(), [&](wchar_t c) { return hexv(c) < 0; })) return false;
        if (h.size() == 3) {
            rgb = (uint32_t)(hexv(h[0]) * 17) << 16 | (uint32_t)(hexv(h[1]) * 17) << 8 | (uint32_t)(hexv(h[2]) * 17);
            return true;
        }
        if (h.size() == 6 || h.size() == 8) {
            rgb = (uint32_t)wcstoul(h.substr(0, 6).c_str(), nullptr, 16);
            return true;
        }
        return false;
    }
    double a = 0, b = 0, c = 0;
    if (swscanf_s(s.c_str(), L"rgb(%lf ,%lf ,%lf", &a, &b, &c) == 3 || swscanf_s(s.c_str(), L"rgba(%lf ,%lf ,%lf", &a, &b, &c) == 3) {
        rgb = (uint32_t)std::clamp((int)a, 0, 255) << 16 | (uint32_t)std::clamp((int)b, 0, 255) << 8 | (uint32_t)std::clamp((int)c, 0, 255);
        return true;
    }
    if (swscanf_s(s.c_str(), L"hsl(%lf ,%lf%% ,%lf%%", &a, &b, &c) == 3 || swscanf_s(s.c_str(), L"hsla(%lf ,%lf%% ,%lf%%", &a, &b, &c) == 3) {
        double h = fmod(a, 360) / 360, sat = b / 100, l = c / 100;
        auto f = [&](double t) {
            double q = l < 0.5 ? l * (1 + sat) : l + sat - l * sat, p = 2 * l - q;
            if (t < 0) t += 1;
            if (t > 1) t -= 1;
            if (t < 1.0 / 6) return p + (q - p) * 6 * t;
            if (t < 0.5) return q;
            if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
            return p;
        };
        rgb = (uint32_t)lround(f(h + 1.0 / 3) * 255) << 16 | (uint32_t)lround(f(h) * 255) << 8 | (uint32_t)lround(f(h - 1.0 / 3) * 255);
        return true;
    }
    return false;
}

ClipInfo AnalyzeClipboard() {
    ClipInfo ci;
    if (!OpenClipboard(nullptr)) return ci;
    if (HANDLE hd = GetClipboardData(CF_UNICODETEXT)) {
        if (auto* p = (const wchar_t*)GlobalLock(hd)) {
            size_t n = wcsnlen(p, 200000);
            ci.text.assign(p, n);
            GlobalUnlock(hd);
        }
    }
    CloseClipboard();
    std::wstring t = Trim(ci.text);
    if (t.empty()) return ci;
    std::wstring dummy, sum;
    uint32_t rgb;
    if (t.size() < 40 && ParseColor(t, rgb)) {
        ci.kind = CK_Color;
        ci.color = rgb;
        int r = rgb >> 16 & 255, g = rgb >> 8 & 255, b = rgb & 255;
        wchar_t buf[64];
        swprintf_s(buf, L"#%02X%02X%02X", r, g, b);
        ci.hex = buf;
        swprintf_s(buf, L"rgb(%d, %d, %d)", r, g, b);
        ci.rgb = buf;
        double rf = r / 255.0, gf = g / 255.0, bf = b / 255.0, mx = std::max({rf, gf, bf}), mn = std::min({rf, gf, bf});
        double l = (mx + mn) / 2, s = 0, h = 0, dd = mx - mn;
        if (dd > 1e-9) {
            s = l > 0.5 ? dd / (2 - mx - mn) : dd / (mx + mn);
            h = mx == rf ? (gf - bf) / dd + (gf < bf ? 6 : 0) : mx == gf ? (bf - rf) / dd + 2 : (rf - gf) / dd + 4;
            h *= 60;
        }
        swprintf_s(buf, L"hsl(%.0f, %.0f%%, %.0f%%)", h, s * 100, l * 100);
        ci.hsl = buf;
        ci.preview = L"Color " + ci.hex;
        return ci;
    }
    if (std::count(t.begin(), t.end(), L'.') == 2 && t.find(L' ') == std::wstring::npos && JwtDecode(t, dummy, sum)) {
        ci.kind = CK_Jwt;
        ci.preview = L"JWT token" + (sum.empty() ? L"" : L" · " + sum);
        return ci;
    }
    if ((t[0] == L'{' || t[0] == L'[') && JsonFormat(t, false, dummy)) {
        ci.kind = CK_Json;
        ci.preview = L"JSON · " + std::to_wstring(t.size()) + L" characters";
        return ci;
    }
    bool b64chars = t.size() >= 12 && std::all_of(t.begin(), t.end(), [](wchar_t c) {
                        return iswalnum(c) || c == L'+' || c == L'/' || c == L'=' || c == L'-' || c == L'_';
                    });
    if (b64chars && Base64Decode(t, dummy)) {
        size_t printable = std::count_if(dummy.begin(), dummy.end(), [](wchar_t c) { return c >= 32 || c == L'\n' || c == L'\r' || c == L'\t'; });
        if (!dummy.empty() && printable * 10 >= dummy.size() * 9) {
            ci.kind = CK_Base64;
            ci.preview = L"Base64 → " + dummy.substr(0, 60);
            return ci;
        }
    }
    ci.kind = CK_Text;
    std::wstring first = t.substr(0, t.find_first_of(L"\r\n"));
    ci.preview = L"Text · " + first.substr(0, 60);
    return ci;
}

// ------------------------------------------------------------------ Flutter / Android
std::wstring AndroidSdk() {
    for (const wchar_t* v : {L"ANDROID_HOME", L"ANDROID_SDK_ROOT"}) {
        std::wstring p = EnvPath(v);
        if (!p.empty() && GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
    }
    std::wstring p = EnvPath(L"LOCALAPPDATA") + L"\\Android\\Sdk";
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES ? p : L"";
}

std::vector<AndroidDevice> AdbDevices() {
    std::vector<AndroidDevice> out;
    std::wstring sdk = AndroidSdk();
    if (sdk.empty()) return out;
    std::string text;
    if (!dev::Run(L"\"" + sdk + L"\\platform-tools\\adb.exe\" devices -l", sdk, text, 5000)) return out;
    size_t pos = text.find("attached");
    pos = pos == std::string::npos ? 0 : text.find('\n', pos) + 1;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        std::string line = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? text.size() : e + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '*') continue;
        AndroidDevice d;
        size_t sp = line.find_first_of(" \t");
        if (sp == std::string::npos) continue;
        d.id = Widen(line.substr(0, sp));
        size_t st = line.find_first_not_of(" \t", sp);
        d.state = Widen(line.substr(st, line.find(' ', st) - st));
        size_t m = line.find("model:");
        std::string model = m == std::string::npos ? "" : line.substr(m + 6, line.find(' ', m) - m - 6);
        for (auto& c : model) if (c == '_') c = ' ';
        d.name = model.empty() ? d.id : Widen(model);
        d.emulator = StartsWithI(d.id, L"emulator-");
        out.push_back(std::move(d));
    }
    return out;
}

std::vector<std::wstring> Avds() {
    static std::vector<std::wstring> cache;
    static bool done = false;
    if (done) return cache;
    std::wstring sdk = AndroidSdk();
    if (sdk.empty()) return cache;
    std::string text;
    dev::Run(L"\"" + sdk + L"\\emulator\\emulator.exe\" -list-avds", sdk, text, 8000);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        std::string line = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? text.size() : e + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line.find("INFO") == std::string::npos && line.find(' ') == std::string::npos) cache.push_back(Widen(line));
    }
    done = true;
    return cache;
}

void StartEmulator(const std::wstring& avd) {
    std::wstring sdk = AndroidSdk();
    if (sdk.empty() || avd.empty()) return;
    std::wstring cl = L"\"" + sdk + L"\\emulator\\emulator.exe\" -avd " + avd;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cl.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                       (sdk + L"\\emulator").c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

bool IsFlutterSdk(const std::wstring& dir) {
    return GetFileAttributesW((dir + L"\\bin\\flutter.bat").c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool IsFlutterProject(const std::wstring& dir) {
    return GetFileAttributesW((dir + L"\\pubspec.yaml").c_str()) != INVALID_FILE_ATTRIBUTES && !IsFlutterSdk(dir);
}

void FlutterRun(const std::wstring& dir) {
    AllowSetForegroundWindow(ASFW_ANY);
    std::wstring args = L"-d \"" + dir + L"\" powershell -NoExit -Command flutter run";
    if ((INT_PTR)ShellExecuteW(nullptr, L"open", L"wt.exe", args.c_str(), nullptr, SW_SHOWNORMAL) <= 32)
        ShellExecuteW(nullptr, L"open", L"powershell.exe", L"-NoExit -Command flutter run", dir.c_str(), SW_SHOWNORMAL);
}

// ------------------------------------------------------------------ battery health
BatteryHealth ReadBatteryHealth() {
    BatteryHealth bh;
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_BATTERY, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return bh;
    SP_DEVICE_INTERFACE_DATA did{sizeof(did)};
    if (SetupDiEnumDeviceInterfaces(set, nullptr, &GUID_DEVCLASS_BATTERY, 0, &did)) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &need, nullptr);
        std::vector<BYTE> buf(need + 16);
        auto* det = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)buf.data();
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(set, &did, det, need, nullptr, nullptr)) {
            HANDLE h = CreateFileW(det->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                BATTERY_QUERY_INFORMATION q{};
                DWORD wait = 0, got = 0;
                if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_TAG, &wait, sizeof(wait), &q.BatteryTag, sizeof(q.BatteryTag), &got, nullptr) &&
                    q.BatteryTag) {
                    q.InformationLevel = BatteryInformation;
                    BATTERY_INFORMATION bi{};
                    if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_INFORMATION, &q, sizeof(q), &bi, sizeof(bi), &got, nullptr) &&
                        bi.DesignedCapacity) {
                        bh.ok = true;
                        bh.designMWh = bi.DesignedCapacity;
                        bh.fullMWh = bi.FullChargedCapacity;
                        bh.cycles = bi.CycleCount;
                        bh.healthPct = (int)std::min<unsigned long long>(100, 100ull * bi.FullChargedCapacity / bi.DesignedCapacity);
                    }
                }
                CloseHandle(h);
            }
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return bh;
}

void OpenChargeLimitSettings() {
    AllowSetForegroundWindow(ASFW_ANY);
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHParseDisplayName(L"shell:AppsFolder\\B9ECED6F.ASUSPCAssistant_qmba6cd70vzyy!App", nullptr, &pidl, 0, nullptr))) {
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_IDLIST;
        sei.lpIDList = pidl;
        sei.nShow = SW_SHOWNORMAL;
        bool ok = ShellExecuteExW(&sei) != FALSE;
        CoTaskMemFree(pidl);
        if (ok) return;
    }
    ShellExecuteW(nullptr, L"open", L"ms-settings:batterysaver", nullptr, nullptr, SW_SHOWNORMAL);
}

// ------------------------------------------------------------------ GitHub
static std::wstring GhPath() {
    static std::wstring cached;
    static bool done = false;
    if (done) return cached;
    done = true;
    wchar_t buf[MAX_PATH];
    if (SearchPathW(nullptr, L"gh.exe", nullptr, MAX_PATH, buf, nullptr)) cached = buf;
    else {
        std::wstring p = EnvPath(L"ProgramFiles") + L"\\GitHub CLI\\gh.exe";
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) cached = p;
    }
    return cached;
}

bool HasGh() { return !GhPath().empty(); }

static bool HttpGet(const std::wstring& host, const std::wstring& path, std::string& body, DWORD& status) {
    HINTERNET s = WinHttpOpen(L"WinIsland", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 5000, 5000, 8000, 8000);
    bool ok = false;
    if (HINTERNET c = WinHttpConnect(s, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)) {
        if (HINTERNET r = WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)) {
            const wchar_t* hdr = L"Accept: application/vnd.github+json\r\n";
            if (WinHttpSendRequest(r, hdr, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
                DWORD sz = sizeof(status);
                WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz,
                                    WINHTTP_NO_HEADER_INDEX);
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(r, &avail) && avail && body.size() < (2 << 20)) {
                    std::string chunk(avail, '\0');
                    DWORD rd = 0;
                    if (!WinHttpReadData(r, chunk.data(), avail, &rd) || !rd) break;
                    body.append(chunk.data(), rd);
                }
                ok = true;
            }
            WinHttpCloseHandle(r);
        }
        WinHttpCloseHandle(c);
    }
    WinHttpCloseHandle(s);
    return ok;
}

CiRun LatestRun(const std::wstring& ownerRepo, const std::wstring& branch) {
    CiRun run;
    json::Value item;
    std::string body;
    if (HasGh()) {
        std::wstring cl = L"\"" + GhPath() + L"\" run list -R " + ownerRepo + (branch.empty() ? L"" : L" -b " + branch) +
                          L" -L 1 --json status,conclusion,name,url,databaseId,headBranch";
        if (!dev::Run(cl, EnvPath(L"USERPROFILE"), body, 10000)) { run.error = L"gh could not read this repo"; return run; }
        json::Value arr;
        if (!json::Parse(body, arr) || !arr.IsArray()) return run;
        run.ok = true;
        if (arr.arr.empty()) return run;
        item = arr.arr[0];
        run.url = Widen(item.GetStr("url"));
        run.id = (int64_t)item.GetNum("databaseId", 0);
        run.branch = Widen(item.GetStr("headBranch"));
    } else {
        DWORD status = 0;
        std::wstring path = L"/repos/" + ownerRepo + L"/actions/runs?per_page=1" + (branch.empty() ? L"" : L"&branch=" + UrlEncode(branch));
        if (!HttpGet(L"api.github.com", path, body, status)) { run.error = L"offline"; return run; }
        if (status == 404) { run.error = L"private repo · install GitHub CLI"; return run; }
        if (status == 403 || status == 429) { run.error = L"GitHub rate limit"; return run; }
        json::Value v;
        if (status != 200 || !json::Parse(body, v)) return run;
        run.ok = true;
        auto* runs = v.Find("workflow_runs");
        if (!runs || !runs->IsArray() || runs->arr.empty()) return run;
        item = runs->arr[0];
        run.url = Widen(item.GetStr("html_url"));
        run.id = (int64_t)item.GetNum("id", 0);
        run.branch = Widen(item.GetStr("head_branch"));
    }
    std::string st = item.GetStr("status");
    run.running = st == "queued" || st == "in_progress" || st == "waiting" || st == "pending" || st == "requested";
    run.conclusion = Widen(item.GetStr("conclusion"));
    run.name = Widen(item.GetStr("name"));
    return run;
}

std::vector<GhNote> GitHubNotifications() {
    std::vector<GhNote> out;
    if (!HasGh()) return out;
    std::string body;
    if (!dev::Run(L"\"" + GhPath() + L"\" api notifications", EnvPath(L"USERPROFILE"), body, 10000)) return out;
    json::Value arr;
    if (!json::Parse(body, arr) || !arr.IsArray()) return out;
    for (auto& n : arr.arr) {
        GhNote g;
        g.id = Widen(n.GetStr("id"));
        g.reason = Widen(n.GetStr("reason"));
        if (auto* s = n.Find("subject")) g.title = Widen(s->GetStr("title"));
        if (auto* r = n.Find("repository")) g.repo = Widen(r->GetStr("full_name"));
        g.url = L"https://github.com/notifications";
        out.push_back(std::move(g));
    }
    return out;
}

// ------------------------------------------------------------------ responsive preview
static std::wstring BrowserExe() {
    for (const wchar_t* exe : {L"brave.exe", L"chrome.exe", L"msedge.exe"}) {
        for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
            wchar_t buf[MAX_PATH * 2];
            DWORD sz = sizeof(buf);
            std::wstring key = std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + exe;
            if (RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS) return buf;
        }
    }
    return {};
}

void ResponsivePreview(const std::wstring& url) {
    std::wstring exe = BrowserExe();
    if (exe.empty()) { dev::OpenUrl(url); return; }
    std::set<HWND> before;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL { ((std::set<HWND>*)lp)->insert(h); return TRUE; }, (LPARAM)&before);
    AllowSetForegroundWindow(ASFW_ANY);
    for (int i = 0; i < 3; ++i) {
        ShellExecuteW(nullptr, L"open", exe.c_str(), (L"--new-window --app=" + url).c_str(), nullptr, SW_SHOWNORMAL);
        Sleep(350);
    }
    struct Ctx { std::set<HWND>* before; std::vector<HWND> found; } c{&before, {}};
    for (int t = 0; t < 30 && c.found.size() < 3; ++t) {
        Sleep(150);
        c.found.clear();
        EnumWindows(
            [](HWND h, LPARAM lp) -> BOOL {
                auto* c = (Ctx*)lp;
                wchar_t cls[64];
                if (c->before->count(h) || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
                GetClassNameW(h, cls, 64);
                if (wcscmp(cls, L"Chrome_WidgetWin_1") == 0) c->found.push_back(h);
                return TRUE;
            },
            (LPARAM)&c);
    }
    if (c.found.empty()) return;
    // phone, tablet and laptop widths (CSS pixels), side by side, scaled to fit the work area
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    UINT dpi = 96, dy;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dy);
    double k = dpi / 96.0;
    const int cw[3] = {390, 820, 1280}, ch[3] = {844, 1180, 800};
    int n = (int)std::min<size_t>(3, c.found.size());
    double sumW = 0, maxH = 0;
    for (int i = 0; i < n; ++i) { sumW += cw[i] * k + 16; maxH = std::max(maxH, ch[i] * k + 40); }
    int workW = mi.rcWork.right - mi.rcWork.left, workH = mi.rcWork.bottom - mi.rcWork.top;
    double f = std::min({1.0, (workW - 16) / sumW, (workH - 8) / maxH});
    int x = mi.rcWork.left + 8;
    for (int i = 0; i < n; ++i) {
        int w = (int)(cw[i] * k * f) + 16, h = (int)(ch[i] * k * f) + 40;
        ShowWindow(c.found[i], SW_RESTORE);
        SetWindowPos(c.found[i], HWND_TOP, x, mi.rcWork.top + 4, w, h, SWP_SHOWWINDOW);
        x += w;
    }
}

// ------------------------------------------------------------------ terminal alerts
static const char* kBegin = "# >>> WinIsland terminal alerts >>>";
static const char* kEnd = "# <<< WinIsland terminal alerts <<<";

static std::vector<std::wstring> ProfilePaths() {
    std::vector<std::wstring> out;
    PWSTR docs = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) {
        out.push_back(std::wstring(docs) + L"\\WindowsPowerShell\\profile.ps1");  // Windows PowerShell 5.1
        out.push_back(std::wstring(docs) + L"\\PowerShell\\profile.ps1");         // PowerShell 7
        CoTaskMemFree(docs);
    }
    return out;
}

bool TerminalAlertsInstalled() {
    for (auto& p : ProfilePaths()) {
        std::string t;
        if (ReadAllBytes(p, t) && t.find(kBegin) != std::string::npos) return true;
    }
    return false;
}

bool SetTerminalAlerts(bool on, std::wstring& err) {
    std::string exe = Narrow(ExePath());
    std::string block = std::string(kBegin) + "\r\n" +
        "# Shows a WinIsland alert when a command takes 20 seconds or more. Remove this block to turn it off.\r\n"
        "$global:WinIslandExe = '" + exe + "'\r\n"
        "if (-not $global:WinIslandPromptWrapped) {\r\n"
        "    $global:WinIslandPromptWrapped = $true\r\n"
        "    $global:WinIslandOrigPrompt = $function:prompt\r\n"
        "    function global:prompt {\r\n"
        "        $wiOk = $?\r\n"
        "        $wiLast = Get-History -Count 1\r\n"
        "        if ($wiLast -and $wiLast.Id -ne $global:WinIslandLastId) {\r\n"
        "            $global:WinIslandLastId = $wiLast.Id\r\n"
        "            $wiSecs = [int]($wiLast.EndExecutionTime - $wiLast.StartExecutionTime).TotalSeconds\r\n"
        "            if ($wiSecs -ge 20 -and (Test-Path $global:WinIslandExe)) {\r\n"
        "                $wiCmd = $wiLast.CommandLine\r\n"
        "                if ($wiCmd.Length -gt 60) { $wiCmd = $wiCmd.Substring(0, 57) + '...' }\r\n"
        "                $wiTitle = if ($wiOk) { 'Command finished' } else { 'Command failed' }\r\n"
        "                & $global:WinIslandExe --notify $wiTitle \"$wiCmd - ${wiSecs}s\"\r\n"
        "            }\r\n"
        "        }\r\n"
        "        if ($global:WinIslandOrigPrompt) { & $global:WinIslandOrigPrompt } else { \"PS $($executionContext.SessionState.Path.CurrentLocation)$('>' * ($nestedPromptLevel + 1)) \" }\r\n"
        "    }\r\n"
        "}\r\n" + kEnd + "\r\n";
    bool any = false;
    for (auto& p : ProfilePaths()) {
        std::string t;
        bool exists = ReadAllBytes(p, t);
        if (t.size() >= 3 && (unsigned char)t[0] == 0xEF) t = t.substr(3);  // drop BOM, re-added below
        size_t b = t.find(kBegin), e = t.find(kEnd);
        if (b != std::string::npos && e != std::string::npos) {
            e += strlen(kEnd);
            while (e < t.size() && (t[e] == '\r' || t[e] == '\n')) ++e;
            t.erase(b, e - b);
        }
        if (on) {
            if (!t.empty() && t.back() != '\n') t += "\r\n";
            t += block;
            std::wstring dir = p.substr(0, p.find_last_of(L'\\'));
            SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        } else if (!exists) {
            continue;
        }
        if (WriteAllBytesAtomic(p, "\xEF\xBB\xBF" + t)) any = true;
    }
    if (!any) err = L"Could not write your PowerShell profile";
    return any;
}

// ------------------------------------------------------------------ ASUS ACPI
static bool AtkCall(uint32_t method, uint32_t dev, uint32_t value, uint32_t* out) {
    HANDLE h = CreateFileW(L"\\\\.\\ATKACPI", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    uint32_t in[4] = {method, method == 0x53564544u ? 8u : 8u, dev, value};  // DEVS: id + value, DSTS: id (+ padding)
    uint32_t res[4] = {};
    DWORD got = 0;
    bool ok = DeviceIoControl(h, 0x0022240C, in, sizeof(in), res, sizeof(res), &got, nullptr) != FALSE;
    CloseHandle(h);
    if (out) *out = res[0];
    return ok;
}

bool AsusAvailable() {
    static int cached = -1;
    if (cached < 0) {
        uint32_t v = 0;
        cached = AtkCall(0x53545344u, 0x00120075, 0, &v) && (v & 0x10000) ? 1 : 0;  // DSTS: "present" bit
    }
    return cached == 1;
}

void AsusPerfMode(int mode) { if (AsusAvailable()) AtkCall(0x53564544u, 0x00120075, (uint32_t)mode, nullptr); }

void AsusChargeLimit(int pct) { if (AsusAvailable()) AtkCall(0x53564544u, 0x00120057, (uint32_t)std::clamp(pct, 20, 100), nullptr); }

// ------------------------------------------------------------------ GitHub repositories
std::vector<RemoteRepo> MyGitHubRepos(int limit) {
    std::vector<RemoteRepo> out;
    if (!HasGh()) return out;
    std::string body;
    if (!dev::Run(L"\"" + GhPath() + L"\" repo list --limit " + std::to_wstring(limit) + L" --json nameWithOwner,url,isPrivate,pushedAt",
                  EnvPath(L"USERPROFILE"), body, 15000))
        return out;
    json::Value arr;
    if (!json::Parse(body, arr) || !arr.IsArray()) return out;
    for (auto& r : arr.arr) {
        RemoteRepo rr;
        rr.nameWithOwner = Widen(r.GetStr("nameWithOwner"));
        rr.url = Widen(r.GetStr("url"));
        rr.isPrivate = r.GetBool("isPrivate", false);
        std::string p = r.GetStr("pushedAt");  // 2026-12-01T10:00:00Z
        SYSTEMTIME st{};
        int y, mo, dd, hh, mi, ss;
        if (sscanf_s(p.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &dd, &hh, &mi, &ss) == 6) {
            st.wYear = (WORD)y; st.wMonth = (WORD)mo; st.wDay = (WORD)dd; st.wHour = (WORD)hh; st.wMinute = (WORD)mi; st.wSecond = (WORD)ss;
            FILETIME ft;
            SystemTimeToFileTime(&st, &ft);
            rr.pushed = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        }
        if (!rr.nameWithOwner.empty()) out.push_back(std::move(rr));
    }
    return out;
}

// ------------------------------------------------------------------ screen recording
void StartScreenRecording() {
    // Snipping Tool's recorder: Win+Shift+R
    INPUT in[6]{};
    WORD keys[3] = {VK_LWIN, VK_SHIFT, 'R'};
    for (int i = 0; i < 3; ++i) { in[i].type = INPUT_KEYBOARD; in[i].ki.wVk = keys[i]; }
    for (int i = 0; i < 3; ++i) { in[3 + i].type = INPUT_KEYBOARD; in[3 + i].ki.wVk = keys[2 - i]; in[3 + i].ki.dwFlags = KEYEVENTF_KEYUP; }
    SendInput(6, in, sizeof(INPUT));
}

}  // namespace tools
