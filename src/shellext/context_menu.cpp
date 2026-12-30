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
    CMD_CANCEL = 4,
};

bool IsDriveRoot(const std::wstring& p) {
    if (p.size() == 2 && p[1] == L':') return true;
    if (p.size() == 3 && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')) return true;
    return false;
}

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

std::wstring ReadRegString(const std::wstring& name) {
    std::wstring out;
    HKEY h;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kPickedKey, 0, KEY_READ, &h) != ERROR_SUCCESS)
        return out;
    DWORD type = 0, size = 0;
    if (RegQueryValueExW(h, name.c_str(), nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
        type == REG_SZ && size > 0) {
        std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, 0);
        RegQueryValueExW(h, name.c_str(), nullptr, &type, (LPBYTE)buf.data(), &size);
        out = buf.data();
    }
    RegCloseKey(h);
    return out;
}

// 定位用于提权执行的 LinkShell.exe：优先扩展 DLL 同目录，其次注册表记录的路径。
std::wstring FindMainExe() {
    wchar_t mod[MAX_PATH] = {0};
    if (GetModuleFileNameW(g_hModule, mod, MAX_PATH)) {
        std::wstring dir = ls::GetParentDir(mod);
        std::wstring exe = ls::JoinPath(dir, L"LinkShell.exe");
        if (ls::IsFile(exe)) return exe;
    }
    std::wstring reg = ReadRegString(L"AppPath");
    if (!reg.empty() && ls::IsFile(reg)) return reg;
    return std::wstring();
}

std::wstring QuoteArg(const std::wstring& s) {
    std::wstring out = L"\"";
    size_t bs = 0;
    for (wchar_t c : s) {
        if (c == L'\\') {
            ++bs;
            continue;
        }
        if (c == L'"') {
            out.append(bs * 2 + 1, L'\\');
            out += L'"';
            bs = 0;
            continue;
        }
        out.append(bs, L'\\');
        bs = 0;
        out += c;
    }
    out.append(bs * 2, L'\\');
    out += L'"';
    return out;
}

bool NeedsElevation(DWORD code) {
    return code == ERROR_PRIVILEGE_NOT_HELD || code == ERROR_ACCESS_DENIED ||
           code == ERROR_ELEVATION_REQUIRED;
}

ls::OpResult CreateByCmd(UINT cmd, const std::wstring& src, const std::wstring& dst) {
    ls::LinkOptions opt;
    opt.autoRename = true;
    opt.relativeSymlink = true;
    switch (cmd) {
    case CMD_HARDLINK: return ls::CreateHardlink(src, dst, opt);
    case CMD_JUNCTION: return ls::CreateJunction(src, dst, opt);
    case CMD_SYMLINK: return ls::CreateSymlink(src, dst, true, opt);
    default: return ls::OpResult::Fail(L"未知命令");
    }
}

// 以管理员身份静默执行创建（无控制台窗口），用于符号链接等需要特权的场景。
bool RunElevatedCreate(UINT cmd, const std::wstring& destDir,
                       const std::vector<std::wstring>& sources, HWND hwnd) {
    if (sources.empty()) return false;
    std::wstring exe = FindMainExe();
    if (exe.empty()) return false;

    const wchar_t* type = cmd == CMD_HARDLINK ? L"hardlink"
                          : cmd == CMD_JUNCTION ? L"junction"
                                                : L"symlink";
    std::wstring params = L"--silent-create ";
    params += type;
    params += L' ';
    params += QuoteArg(destDir);
    for (auto& s : sources) {
        params += L' ';
        params += QuoteArg(s);
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    sei.hwnd = hwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    return ShellExecuteExW(&sei) != FALSE;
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
        if (r == 0) {
            --g_cObjCount;
            delete this;
        }
        return r;
    }

    // IShellExtInit
    STDMETHODIMP Initialize(LPCITEMIDLIST pidlFolder, LPDATAOBJECT pDataObj,
                            HKEY hkeyProgID) override {
        m_selected = GetPathsFromDataObject(pDataObj);
        m_targetDir.clear();

        if (!m_selected.empty()) {
            // 选中单个文件夹时，目标目录即该文件夹；选中文件或多个项目时不提供“在此创建”。
            if (m_selected.size() == 1 && ls::IsDirectory(m_selected[0]) &&
                !IsDriveRoot(m_selected[0])) {
                m_targetDir = m_selected[0];
            }
        } else if (pidlFolder) {
            // 仅文件夹空白处（背景）右键时提供目标目录，不视为可拾取的源。
            wchar_t buf[MAX_PATH];
            if (SHGetPathFromIDListW(pidlFolder, buf)) m_targetDir = buf;
        }
        return S_OK;
    }

    // IContextMenu
    STDMETHODIMP QueryContextMenu(HMENU hmenu, UINT indexMenu, UINT idCmdFirst,
                                  UINT idCmdLast, UINT uFlags) override {
        if (uFlags & CMF_DEFAULTONLY) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);

        auto picked = GetPickedSources();
        bool targetOk = !m_targetDir.empty() && ls::IsDirectory(m_targetDir);
        bool hasFile = false, hasDir = false, canHardlink = false, sameVolAny = false;
        for (auto& p : picked) {
            if (ls::IsFile(p)) {
                hasFile = true;
                if (targetOk && ls::IsSameVolume(p, m_targetDir)) {
                    sameVolAny = true;
                    if (ls::SupportsHardlink(p)) canHardlink = true;
                }
            } else if (ls::IsDirectory(p)) {
                hasDir = true;
            }
        }
        const wchar_t* hardlinkText = L"硬链接";
        if (hasFile && !canHardlink)
            hardlinkText = sameVolAny ? L"硬链接（需 NTFS/ReFS 分区）" : L"硬链接（需同一分区）";
        bool hasPicked = hasFile || hasDir;
        bool canPick = IsPickable();
        bool canCreate = hasPicked && targetOk;
        bool canCancel = hasPicked;

        UINT maxCmd = 0;
        if (canPick) {
            InsertMenuW(hmenu, indexMenu++, MF_BYPOSITION | MF_STRING,
                        idCmdFirst + CMD_PICK, L"拾取为链接源");
            if (CMD_PICK + 1 > maxCmd) maxCmd = CMD_PICK + 1;
        }
        if (canCreate) {
            HMENU sub = CreatePopupMenu();
            if (hasFile) {
                UINT flags = MF_BYPOSITION | MF_STRING | (canHardlink ? 0 : MF_GRAYED);
                InsertMenuW(sub, -1, flags, idCmdFirst + CMD_HARDLINK, hardlinkText);
            }
            if (hasDir)
                InsertMenuW(sub, -1, MF_BYPOSITION | MF_STRING, idCmdFirst + CMD_JUNCTION,
                            L"目录联接");
            InsertMenuW(sub, -1, MF_BYPOSITION | MF_STRING, idCmdFirst + CMD_SYMLINK,
                        L"符号链接");
            InsertMenuW(hmenu, indexMenu++, MF_BYPOSITION | MF_POPUP,
                        (UINT_PTR)sub, L"在此创建");
            if (CMD_SYMLINK + 1 > maxCmd) maxCmd = CMD_SYMLINK + 1;
        }
        if (canCancel) {
            InsertMenuW(hmenu, indexMenu++, MF_BYPOSITION | MF_STRING,
                        idCmdFirst + CMD_CANCEL, L"取消选定的项目");
            if (CMD_CANCEL + 1 > maxCmd) maxCmd = CMD_CANCEL + 1;
        }
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, (USHORT)maxCmd);
    }

    STDMETHODIMP InvokeCommand(LPCMINVOKECOMMANDINFO pici) override {
        if (!pici) return E_INVALIDARG;
        if (HIWORD((UINT_PTR)pici->lpVerb) != 0) return E_INVALIDARG;
        UINT cmd = LOWORD((UINT_PTR)pici->lpVerb);

        if (cmd == CMD_PICK) {
            if (!IsPickable()) return E_FAIL;
            SetPickedSources(m_selected);
            return S_OK;
        }
        if (cmd == CMD_CANCEL) {
            SetPickedSources({});
            return S_OK;
        }
        if (cmd != CMD_HARDLINK && cmd != CMD_JUNCTION && cmd != CMD_SYMLINK)
            return E_INVALIDARG;

        auto picked = GetPickedSources();
        if (picked.empty()) return E_FAIL;
        if (m_targetDir.empty() || !ls::IsDirectory(m_targetDir)) return E_FAIL;

        std::wstring absTarget = ls::TrimTrailingSlash(ls::MakeAbsolute(m_targetDir));
        bool created = false;
        std::vector<std::wstring> needElevation;
        for (auto& src : picked) {
            if (!ls::PathExists(src)) continue;
            bool srcDir = ls::IsDirectory(src);
            if (cmd == CMD_HARDLINK) {
                if (srcDir) continue;
                // 硬链接只能在同一 NTFS/ReFS 分区内创建。
                if (!ls::IsSameVolume(src, m_targetDir) || !ls::SupportsHardlink(src)) continue;
            }
            if (cmd == CMD_JUNCTION && !srcDir) continue;
            if (srcDir) {
                // 目录链接不能创建在源目录自身或其内部，避免形成循环链接。
                std::wstring absSrc = ls::TrimTrailingSlash(ls::MakeAbsolute(src));
                if (_wcsicmp(absSrc.c_str(), absTarget.c_str()) == 0) continue;
                if (absTarget.size() > absSrc.size() &&
                    _wcsnicmp(absTarget.c_str(), absSrc.c_str(), absSrc.size()) == 0 &&
                    absTarget[absSrc.size()] == L'\\')
                    continue;
            }
            std::wstring dst = ls::JoinPath(m_targetDir, ls::GetFileName(src));
            ls::OpResult r = CreateByCmd(cmd, src, dst);
            if (r.ok) created = true;
            else if (NeedsElevation(r.winCode)) needElevation.push_back(src);
        }
        // 静默处理：不弹出任何消息框；必要时仅通过系统提权完成需要特权的操作。
        if (RunElevatedCreate(cmd, m_targetDir, needElevation, pici->hwnd)) created = true;
        // 创建完成后自动释放拾取状态。
        if (created) SetPickedSources({});
        return created ? S_OK : S_FALSE;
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
            case CMD_CANCEL: help = L"取消已拾取的链接源"; break;
            }
            lstrcpynW((LPWSTR)pszName, help, cchMax);
            return S_OK;
        }
        if (uType == GCS_VALIDATEW) {
            return (idCmd <= CMD_CANCEL) ? S_OK : S_FALSE;
        }
        return E_NOTIMPL;
    }

private:
    bool IsPickable() const {
        if (m_selected.empty()) return false;
        for (auto& p : m_selected) {
            if (IsDriveRoot(p)) return false;
            if (!ls::PathExists(p)) return false;
            if (!ls::IsFile(p) && !ls::IsDirectory(p)) return false;
        }
        return true;
    }

    ULONG m_ref = 1;
    std::vector<std::wstring> m_selected; // 右键选中的真实文件/文件夹
    std::wstring m_targetDir;             // “在此创建”的目标目录
};

IUnknown* CreateLinkShellExt() {
    ++g_cObjCount;
    return static_cast<IShellExtInit*>(new CLinkShellExt());
}
