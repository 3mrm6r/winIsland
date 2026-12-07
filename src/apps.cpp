#include "apps.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <initguid.h>
#include <propkey.h>
#include <wincodec.h>
#include <algorithm>
#include <map>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")

namespace apps {

static bool IsUri(const std::wstring& t) {
    return StartsWithI(t, L"ms-settings:") || t.find(L"://") != std::wstring::npos;
}

bool GetIconPixels(const std::wstring& target, int size, std::vector<uint32_t>& px) {
    if (IsUri(target)) return false;
    ComPtr<IShellItemImageFactory> f;
    if (FAILED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&f)))) return false;
    HBITMAP hb = nullptr;
    if (FAILED(f->GetImage(SIZE{size, size}, SIIGBF_ICONONLY | SIIGBF_RESIZETOFIT, &hb)) || !hb) return false;
    bool ok = false;
    ComPtr<IWICImagingFactory> wic;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        ComPtr<IWICBitmap> b;
        if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(hb, nullptr, WICBitmapUsePremultipliedAlpha, &b))) {
            UINT w = 0, h = 0;
            b->GetSize(&w, &h);
            ComPtr<IWICFormatConverter> cv;
            wic->CreateFormatConverter(&cv);
            if (w == (UINT)size && h == (UINT)size &&
                SUCCEEDED(cv->Initialize(b.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                         WICBitmapPaletteTypeCustom))) {
                px.resize((size_t)size * size);
                ok = SUCCEEDED(cv->CopyPixels(nullptr, size * 4, (UINT)px.size() * 4, (BYTE*)px.data()));
            }
        }
    }
    DeleteObject(hb);
    return ok;
}

std::wstring DisplayName(const std::wstring& target) {
    if (StartsWithI(target, L"ms-settings:")) return L"Settings";
    ComPtr<IShellItem2> si;
    std::wstring name;
    if (SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&si)))) {
        PWSTR s = nullptr;
        std::wstring ext = ToLower(PathFindExtensionW(target.c_str()));
        if (ext == L".exe" && SUCCEEDED(si->GetString(PKEY_FileDescription, &s)) && s && *s) {
            name = s;
        }
        if (s) CoTaskMemFree(s);
        s = nullptr;
        if (name.empty() && SUCCEEDED(si->GetDisplayName(SIGDN_NORMALDISPLAY, &s)) && s) name = s;
        if (s) CoTaskMemFree(s);
    }
    if (name.empty()) name = PathFindFileNameW(target.c_str());
    for (const wchar_t* e : {L".exe", L".lnk", L".url"})
        if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, e) == 0) name.resize(name.size() - 4);
    return name;
}

bool Exists(const std::wstring& target) {
    if (IsUri(target)) return true;
    ComPtr<IShellItem> si;
    return SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&si)));
}

bool Launch(const std::wstring& target) {
    AllowSetForegroundWindow(ASFW_ANY);
    if (IsUri(target)) return (INT_PTR)ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHParseDisplayName(target.c_str(), nullptr, &pidl, 0, nullptr))) return false;
    std::wstring dir;
    if (target.size() > 2 && target[1] == L':') {
        dir = target;
        PathRemoveFileSpecW(dir.data());
        dir.resize(wcslen(dir.c_str()));
    }
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_IDLIST | SEE_MASK_FLAG_NO_UI | SEE_MASK_ASYNCOK;
    sei.lpIDList = pidl;
    sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    bool ok = ShellExecuteExW(&sei) != FALSE;
    CoTaskMemFree(pidl);
    return ok;
}

void ShowInFolder(const std::wstring& target) {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHParseDisplayName(target.c_str(), nullptr, &pidl, 0, nullptr))) {
        AllowSetForegroundWindow(ASFW_ANY);
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        CoTaskMemFree(pidl);
    }
}

static std::wstring Rot13(std::wstring s) {
    for (auto& c : s) {
        if (c >= L'a' && c <= L'z') c = L'a' + (c - L'a' + 13) % 26;
        else if (c >= L'A' && c <= L'Z') c = L'A' + (c - L'A' + 13) % 26;
    }
    return s;
}

static std::wstring ResolveUserAssist(const std::wstring& name) {
    if (!name.empty() && name[0] == L'{') {
        auto close = name.find(L'}');
        if (close == std::wstring::npos) return {};
        GUID g;
        if (FAILED(CLSIDFromString(name.substr(0, close + 1).c_str(), &g))) return {};
        PWSTR base = nullptr;
        if (FAILED(SHGetKnownFolderPath(g, 0, nullptr, &base))) return {};
        std::wstring p = std::wstring(base) + name.substr(close + 1);
        CoTaskMemFree(base);
        return p;
    }
    if (name.size() > 2 && name[1] == L':') return name;
    if (name.find(L'\\') == std::wstring::npos && name.find(L'.') != std::wstring::npos)
        return L"shell:AppsFolder\\" + name;  // packaged app / AUMID
    return {};
}

std::vector<std::pair<std::wstring, std::wstring>> InitialApps(int n) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    std::wstring self = ToLower(ExePath());
    std::wstring winDir = ToLower(EnvPath(L"WINDIR"));

    // Windows' own launch statistics (UserAssist, ROT13-encoded)
    struct Cand { std::wstring target; uint32_t score; };
    std::vector<Cand> cands;
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\UserAssist\\"
                      L"{CEBFF5CD-ACE2-4F4F-9178-9926F41749EA}\\Count",
                      0, KEY_READ, &k) == ERROR_SUCCESS) {
        wchar_t name[1024];
        BYTE data[128];
        for (DWORD i = 0;; ++i) {
            DWORD nl = (DWORD)std::size(name), dl = sizeof(data), type = 0;
            LONG r = RegEnumValueW(k, i, name, &nl, nullptr, &type, data, &dl);
            if (r == ERROR_NO_MORE_ITEMS) break;
            if (r != ERROR_SUCCESS || dl < 16) continue;
            std::wstring dec = Rot13(name);
            if (StartsWithI(dec, L"UEME_")) continue;
            uint32_t count = *(uint32_t*)(data + 4), focus = *(uint32_t*)(data + 12);
            std::wstring t = ResolveUserAssist(dec);
            if (t.empty()) continue;
            std::wstring lt = ToLower(t);
            if (lt == self) continue;
            bool bad = false;
            for (const wchar_t* w : {L"setup", L"install", L"unins", L"update", L"\\temp\\", L"rundll32", L"msiexec",
                                     L"consent", L"openwith", L"applicationframehost", L"dllhost", L"cmd.exe", L"conhost"})
                if (lt.find(w) != std::wstring::npos) bad = true;
            if (!winDir.empty() && StartsWithI(lt, winDir)) {
                bool allowed = false;
                for (const wchar_t* w : {L"notepad.exe", L"taskmgr.exe", L"mspaint.exe", L"explorer.exe"})
                    if (lt.size() >= wcslen(w) && lt.compare(lt.size() - wcslen(w), wcslen(w), w) == 0) allowed = true;
                bad = bad || !allowed;
            }
            if (bad) continue;
            cands.push_back({t, focus / 1000 + count * 30});
        }
        RegCloseKey(k);
    }
    std::sort(cands.begin(), cands.end(), [](auto& a, auto& b) { return a.score > b.score; });
    std::map<std::wstring, bool> seenNames;
    for (auto& c : cands) {
        if ((int)out.size() >= n) break;
        if (c.score < 60 || !Exists(c.target)) continue;
        std::wstring nm = DisplayName(c.target);
        if (nm.empty() || seenNames[ToLower(nm)]) continue;
        seenNames[ToLower(nm)] = true;
        out.push_back({nm, c.target});
    }

    // Fill up with common Windows apps
    const wchar_t* defaults[] = {
        L"shell:AppsFolder\\Microsoft.Windows.Explorer",
        L"shell:AppsFolder\\Microsoft.WindowsTerminal_8wekyb3d8bbwe!App",
        L"shell:AppsFolder\\windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel",
        L"shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App",
        L"C:\\Windows\\System32\\Taskmgr.exe",
        L"shell:AppsFolder\\Microsoft.WindowsNotepad_8wekyb3d8bbwe!App",
    };
    for (const wchar_t* d : defaults) {
        if ((int)out.size() >= n) break;
        if (!Exists(d)) continue;
        std::wstring nm = DisplayName(d);
        if (seenNames[ToLower(nm)]) continue;
        seenNames[ToLower(nm)] = true;
        out.push_back({nm, d});
    }
    return out;
}

bool PickApp(HWND owner, std::wstring& target) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return false;
    COMDLG_FILTERSPEC spec[] = {{L"Apps and shortcuts", L"*.exe;*.lnk;*.url;*.bat;*.cmd;*.appref-ms"}, {L"All files", L"*.*"}};
    dlg->SetFileTypes(2, spec);
    dlg->SetTitle(L"Add an app to WinIsland");
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_NODEREFERENCELINKS | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
    PWSTR start = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_CommonPrograms, 0, nullptr, &start))) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(start, nullptr, IID_PPV_ARGS(&folder)))) dlg->SetFolder(folder.Get());
        CoTaskMemFree(start);
    }
    if (dlg->Show(owner) != S_OK) return false;
    ComPtr<IShellItem> res;
    if (FAILED(dlg->GetResult(&res))) return false;
    PWSTR p = nullptr;
    if (FAILED(res->GetDisplayName(SIGDN_FILESYSPATH, &p))) return false;
    target = p;
    CoTaskMemFree(p);
    return true;
}

void DragOut(HWND owner, const std::wstring& path) {
    ComPtr<IShellItem> si;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&si)))) return;
    ComPtr<IDataObject> d;
    if (FAILED(si->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&d)))) return;
    DWORD eff = 0;
    SHDoDragDrop(owner, d.Get(), nullptr, DROPEFFECT_COPY | DROPEFFECT_LINK | DROPEFFECT_MOVE, &eff);
}

}  // namespace apps

// ------------------------------------------------------------------ DropTarget
DropTarget::DropTarget(HWND hwnd, DropHandler* h) : hwnd_(hwnd), h_(h) {
    CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&helper_));
}

STDMETHODIMP DropTarget::QueryInterface(REFIID iid, void** pp) {
    if (iid == IID_IUnknown || iid == IID_IDropTarget) {
        *pp = this;
        AddRef();
        return S_OK;
    }
    *pp = nullptr;
    return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) DropTarget::AddRef() { return InterlockedIncrement(&ref_); }
STDMETHODIMP_(ULONG) DropTarget::Release() {
    ULONG r = InterlockedDecrement(&ref_);
    if (!r) delete this;
    return r;
}

STDMETHODIMP DropTarget::DragEnter(IDataObject* d, DWORD, POINTL pt, DWORD* eff) {
    ComPtr<IShellItemArray> arr;
    accept_ = SUCCEEDED(SHCreateShellItemArrayFromDataObject(d, IID_PPV_ARGS(&arr)));
    POINT p{pt.x, pt.y};
    *eff = accept_ ? h_->OnDragEnter(p) : DROPEFFECT_NONE;
    if (helper_) helper_->DragEnter(hwnd_, d, &p, *eff);
    return S_OK;
}

STDMETHODIMP DropTarget::DragOver(DWORD, POINTL pt, DWORD* eff) {
    POINT p{pt.x, pt.y};
    *eff = accept_ ? h_->OnDragOver(p) : DROPEFFECT_NONE;
    if (helper_) helper_->DragOver(&p, *eff);
    return S_OK;
}

STDMETHODIMP DropTarget::DragLeave() {
    if (helper_) helper_->DragLeave();
    if (accept_) h_->OnDragLeave();
    accept_ = false;
    return S_OK;
}

STDMETHODIMP DropTarget::Drop(IDataObject* d, DWORD, POINTL pt, DWORD* eff) {
    POINT p{pt.x, pt.y};
    if (helper_) helper_->Drop(d, &p, *eff);
    std::vector<std::wstring> items;
    ComPtr<IShellItemArray> arr;
    if (accept_ && SUCCEEDED(SHCreateShellItemArrayFromDataObject(d, IID_PPV_ARGS(&arr)))) {
        DWORD n = 0;
        arr->GetCount(&n);
        for (DWORD i = 0; i < n && i < 32; ++i) {
            ComPtr<IShellItem> si;
            if (FAILED(arr->GetItemAt(i, &si))) continue;
            PWSTR s = nullptr;
            if (SUCCEEDED(si->GetDisplayName(SIGDN_FILESYSPATH, &s)) ||
                SUCCEEDED(si->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &s))) {
                items.push_back(s);
                CoTaskMemFree(s);
            }
        }
    }
    *eff = items.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;
    if (accept_) h_->OnDrop(items, p);
    accept_ = false;
    return S_OK;
}
