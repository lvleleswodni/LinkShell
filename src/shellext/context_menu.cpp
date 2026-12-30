#include "shellext.h"
#include "../common/win_path.h"
#include "../common/link_core.h"
#include <shellapi.h>
#include <cwchar>

namespace {

const wchar_t* kPickedKey = L"Software\\LinkShell";
const wchar_t* kPickedVal = L"PickedSources";

enum {
    CMD_PICK = 0,
    CMD_HARDLINK = 1,
    CMD_JUNCTION = 2,
    CMD_SYMLINK = 3,
};

// —— 已拾取源 ——
std::vector<std::wstring> ReadPicked() {
    std::vector<std::wstring> out;
    HKEY h;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kPickedKey, 0, KEY_READ, &h) != ERROR_SUCCESS)
        return out;
    DWORD size = 0, type = 0;
    if (RegQueryValueExW(h, kPickedVal, nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
        type == REG_MULTI_SZ && size > 0) {
        std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1);
        RegQueryValueExW(h, kPickedVal, nullptr, &type, (LPBYTE)buf.data(), &size);
        const wchar_t* p = buf.data();
        while (*p) {
            out.push_back(p);
            p += wcslen(p) + 1;
        }
    }
    RegCloseKey(h);
    return out;
}

void WritePicked(const std::vector<std::wstring>& paths) {
    HKEY h;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kPickedKey, 0, nullptr, 0, KEY_WRITE, nullptr,
                        &h, nullptr) != ERROR_SUCCESS)
        return;
    if (paths.empty()) {
        RegDeleteValueW(h, kPickedVal);
        RegCloseKey(h);
        return;
    }
    size_t total = 1;
    for (auto& p : paths) total += p.size() + 1;
    std::vector<wchar_t> buf(total, 0);
    wchar_t* q = buf.data();
    for (auto& p : paths) {
        memcpy(q, p.c_str(), p.size() * sizeof(wchar_t));
        q += p.size() + 1;
    }
    RegSetValueExW(h, kPickedVal, 0, REG_MULTI_SZ, (const BYTE*)buf.data(),
                   (DWORD)(total * sizeof(wchar_t)));
    RegCloseKey(h);
}

} // namespace

std::vector<std::wstring> GetPickedSources() { return ReadPicked(); }
void SetPickedSources(const std::vector<std::wstring>& paths) { WritePicked(paths); }

std::vector<std::wstring> GetPathsFromDataObject(IDataObject* pDataObj) {
    std::vector<std::wstring> out;
    if (!pDataObj) return out;

    FORMATETC fmt = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM med;
    if (FAILED(pDataObj->GetData(&fmt, &med))) return out;

    HDROP drop = (HDROP)GlobalLock(med.hGlobal);
    if (drop) {
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; ++i) {
            wchar_t buf[MAX_PATH * 2];
            if (DragQueryFileW(drop, i, buf, MAX_PATH * 2))
                out.push_back(buf);
        }
        GlobalUnlock(med.hGlobal);
    }
    ReleaseStgMedium(&med);
    return out;
}

// —— 右键菜单扩展 ——
class CLinkShellExt : public IShellExtInit, public IContextMenu {
public:
    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IShellExtInit) {
            *ppv = static_cast<IShellExtInit*>(this);
        } else if (riid == IID_IContextMenu) {
            *ppv = static_cast<IContextMenu*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++m_ref; }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    // IShellExtInit
    STDMETHODIMP Initialize(LPCITEMIDLIST pidlFolder, LPDATAOBJECT pDataObj,
                            HKEY hkeyProgID) override {
        m_paths = GetPathsFromDataObject(pDataObj);
        if (m_paths.empty() && pidlFolder) {
            wchar_t buf[MAX_PATH];
            if (SHGetPathFromIDListW(pidlFolder, buf)) m_paths.push_back(buf);
        }
        return S_OK;
    }

    // IContextMenu
    STDMETHODIMP QueryContextMenu(HMENU hmenu, UINT indexMenu, UINT idCmdFirst,
                                  UINT idCmdLast, UINT uFlags) override {
        if (uFlags & CMF_DEFAULTONLY) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);

        bool hasPicked = !GetPickedSources().empty();
        UINT id = idCmdFirst;

        if (!m_paths.empty()) {
            InsertMenuW(hmenu, indexMenu++, MF_BYPOSITION | MF_STRING, id++,
                        L"拾取为链接源");
            if (hasPicked) {
                HMENU sub = CreatePopupMenu();
                InsertMenuW(sub, 0, MF_BYPOSITION | MF_STRING, id + CMD_HARDLINK,
                            L"硬链接");
                InsertMenuW(sub, 1, MF_BYPOSITION | MF_STRING, id + CMD_JUNCTION,
                            L"目录联接");
                InsertMenuW(sub, 2, MF_BYPOSITION | MF_STRING, id + CMD_SYMLINK,
                            L"符号链接");
                InsertMenuW(hmenu, indexMenu++, MF_BYPOSITION | MF_POPUP,
                            (UINT_PTR)sub, L"在此创建");
            }
        }
        // 返回最后一个命令 ID 偏移 +1。
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, (USHORT)(id - idCmdFirst));
    }

    STDMETHODIMP InvokeCommand(LPCMINVOKECOMMANDINFO pici) override {
        if (HIWORD(pici->lpVerb)) return E_INVALIDARG;
        UINT cmd = LOWORD((UINT_PTR)pici->lpVerb);

        if (cmd == CMD_PICK) {
            SetPickedSources(m_paths);
            return S_OK;
        }

        auto picked = GetPickedSources();
        if (picked.empty()) return E_FAIL;
        if (m_paths.empty()) return E_FAIL;

        std::wstring destDir = m_paths[0];
        if (ls::IsFile(destDir)) destDir = ls::GetParentDir(destDir);

        for (auto& src : picked) {
            std::wstring dst = ls::JoinPath(destDir, ls::GetFileName(src));
            ls::OpResult r;
            switch (cmd) {
            case CMD_HARDLINK: r = ls::CreateHardlink(src, dst, {}); break;
            case CMD_JUNCTION: r = ls::CreateJunction(src, dst, {}); break;
            case CMD_SYMLINK: r = ls::CreateSymlink(src, dst, true, {}); break;
            default: return E_FAIL;
            }
            if (!r.ok) {
                MessageBoxW(pici->hwnd, r.error.c_str(), L"LinkShell",
                            MB_OK | MB_ICONERROR);
                return E_FAIL;
            }
        }
        return S_OK;
    }

    STDMETHODIMP GetCommandString(UINT_PTR idCmd, UINT uType, UINT* pReserved,
                                  CHAR* pszName, UINT cchMax) override {
        if (uType == GCS_HELPTEXTW) {
            const wchar_t* help = L"";
            switch (idCmd) {
            case CMD_PICK: help = L"拾取选中的文件或文件夹作为链接源"; break;
            case CMD_HARDLINK: help = L"在此创建指向拾取源的硬链接"; break;
            case CMD_JUNCTION: help = L"在此创建指向拾取源的目录联接"; break;
            case CMD_SYMLINK: help = L"在此创建指向拾取源的符号链接"; break;
            }
            lstrcpynW((LPWSTR)pszName, help, cchMax);
            return S_OK;
        }
        return E_NOTIMPL;
    }

private:
    ULONG m_ref = 1;
    std::vector<std::wstring> m_paths;
};

IUnknown* CreateLinkShellExt() {
    return static_cast<IShellExtInit*>(new CLinkShellExt());
}
