// App shortcuts, file shelf, icons, drag & drop
#pragma once
#include "common.h"
#include <oleidl.h>
#include <shlobj.h>

namespace apps {
// Loads the shell icon for a file / shell item as premultiplied BGRA pixels.
bool GetIconPixels(const std::wstring& target, int size, std::vector<uint32_t>& px);
std::wstring DisplayName(const std::wstring& target);
bool Launch(const std::wstring& target);
void ShowInFolder(const std::wstring& target);
bool Exists(const std::wstring& target);
// First-run list: your most used apps (from Windows' own usage data), else sensible defaults.
std::vector<std::pair<std::wstring, std::wstring>> InitialApps(int n);
bool PickApp(HWND owner, std::wstring& target);
void DragOut(HWND owner, const std::wstring& path);
}  // namespace apps

// Receives drag & drop events from the island window.
struct DropHandler {
    virtual DWORD OnDragEnter(POINT pt) = 0;
    virtual DWORD OnDragOver(POINT pt) = 0;
    virtual void OnDragLeave() = 0;
    virtual void OnDrop(const std::vector<std::wstring>& items, POINT pt) = 0;
};

class DropTarget : public IDropTarget {
public:
    DropTarget(HWND hwnd, DropHandler* h);
    STDMETHODIMP QueryInterface(REFIID iid, void** pp) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP DragEnter(IDataObject* d, DWORD keys, POINTL pt, DWORD* eff) override;
    STDMETHODIMP DragOver(DWORD keys, POINTL pt, DWORD* eff) override;
    STDMETHODIMP DragLeave() override;
    STDMETHODIMP Drop(IDataObject* d, DWORD keys, POINTL pt, DWORD* eff) override;

private:
    LONG ref_ = 1;
    HWND hwnd_;
    DropHandler* h_;
    bool accept_ = false;
    ComPtr<IDropTargetHelper> helper_;
};
