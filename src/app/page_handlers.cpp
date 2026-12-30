#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <cwchar>
#include "resource.h"
#include "ui.h"
#include "../common/win_path.h"
#include "../common/link_core.h"
#include "../common/tree_ops.h"
#include "../common/config.h"
#include "../../third_party/lzma/lzma_resource.h"

namespace {

void FillCombo(HWND combo, const wchar_t* const* items, int count, int sel) {
    for (int i = 0; i < count; ++i)
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)items[i]);
    SendMessageW(combo, CB_SETCURSEL, sel, 0);
}

// 从 ListView 读取全部路径（两列时路径在第 2 列，单列时为第 1 列）。
std::vector<std::wstring> LvGetAll(HWND lv) {
    std::vector<std::wstring> out;
    int pathCol = Header_GetItemCount(ListView_GetHeader(lv)) > 1 ? 1 : 0;
    int n = ListView_GetItemCount(lv);
    for (int i = 0; i < n; ++i) {
        wchar_t buf[4096] = {0};
        ListView_GetItemText(lv, i, pathCol, buf, 4096);
        out.push_back(buf);
    }
    return out;
}

std::wstring GetEditText(HWND page, int id) {
    wchar_t buf[4096] = {0};
    GetDlgItemTextW(page, id, buf, 4096);
    return buf;
}

// 获取 Win32 错误码对应的系统说明，用于失败提示。
std::wstring WinErrorText(DWORD code) {
    wchar_t* msg = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, code, 0, (LPWSTR)&msg, 0, nullptr);
    std::wstring s;
    if (n && msg) {
        s.assign(msg, n);
        LocalFree(msg);
        while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' '))
            s.pop_back();
    }
    return s;
}

// 后台进度回调（跨线程 SendMessage 是安全的）。
ls::ProgressFn MakeProgress(HWND hMain) {
    (void)hMain;
    return [](const std::wstring& msg, double frac) {
        (void)msg;
        (void)frac;
    };
}

ls::CancelFn MakeCancel() {
    return []() { return g_ui.cancel.load(); };
}

bool IsPathUnder(const std::wstring& t, const std::wstring& dir) {
    if (dir.empty() || t.size() < dir.size()) return false;
    if (_wcsnicmp(t.c_str(), dir.c_str(), dir.size()) != 0) return false;
    if (t.size() == dir.size()) return true;
    return t[dir.size()] == L'\\';
}

// 第 1 页：目标目录不得位于源目录内部（含相等），避免创建指向自身的循环链接。
// 返回空串表示可以执行。
std::wstring CheckLinkPlan(const std::vector<std::wstring>& sources,
                           const std::wstring& dest) {
    if (dest.empty() || sources.empty()) return std::wstring();
    if (ls::PathExists(dest) && !ls::IsDirectory(dest))
        return L"目标位置不是文件夹。";
    std::wstring destAbs = ls::TrimTrailingSlash(ls::MakeAbsolute(dest));
    for (auto& s : sources) {
        if (s.empty() || !ls::PathExists(s) || !ls::IsDirectory(s)) continue;
        std::wstring anchor = ls::TrimTrailingSlash(ls::MakeAbsolute(s));
        if (IsPathUnder(destAbs, anchor)) return L"目标目录不能位于源目录内部。";
    }
    return std::wstring();
}

// 检查源与目标是否重叠、源名称是否重复；返回空串表示可以执行。
std::wstring CheckTreePlan(const std::vector<std::wstring>& sources,
                           const std::wstring& dest) {
    if (dest.empty() || sources.empty()) return std::wstring();
    if (ls::PathExists(dest) && !ls::IsDirectory(dest))
        return L"目标位置不是文件夹。";
    std::wstring destAbs = ls::TrimTrailingSlash(ls::MakeAbsolute(dest));
    std::vector<std::wstring> names;
    for (auto& s : sources) {
        if (s.empty()) continue;
        if (!ls::PathExists(s)) return L"源不存在: " + ls::GetFileName(s);
        std::wstring anchor = ls::TrimTrailingSlash(ls::MakeAbsolute(s));
        std::wstring name = ls::GetFileName(anchor);
        if (name.empty()) return L"不能将分区根目录作为源。";
        for (auto& n : names) {
            if (_wcsicmp(n.c_str(), name.c_str()) == 0)
                return L"源名称重复，无法同时复制到同一目标目录。";
        }
        names.push_back(name);
        std::wstring dst = ls::JoinPath(destAbs, name);
        if (IsPathUnder(dst, anchor) || IsPathUnder(anchor, dst))
            return L"目标目录不能与源目录重叠。";
    }
    return std::wstring();
}

// 硬链接克隆前提：所有源与目标位于同一分区，且源所在分区支持硬链接。
// 返回空串表示满足条件，否则返回不可用原因。
std::wstring CheckHardlinkClone(const std::vector<std::wstring>& sources,
                                const std::wstring& dest) {
    bool sameVolume = true;
    bool fsSupported = true;
    for (auto& s : sources) {
        if (!ls::IsSameVolume(s, dest)) sameVolume = false;
        if (!ls::SupportsHardlink(s)) fsSupported = false;
    }
    if (!sameVolume) return L"硬链接克隆要求源和目标位于同一分区。";
    if (!fsSupported) return L"硬链接克隆仅支持 NTFS 或 ReFS 分区。";
    return std::wstring();
}

} // namespace

void InitPageControls(HWND hMain) {
    HWND p0 = g_ui.hPages[0];
    HWND p1 = g_ui.hPages[1];
    HWND p2 = g_ui.hPages[2];
    HWND p3 = g_ui.hPages[3];

    // 列表列：类型在前，路径在后，路径列铺满剩余宽度。
    HWND lv0 = GetDlgItem(p0, IDC_LINK_LIST);
    ListView_SetExtendedListViewStyle(lv0, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    LvAddCol(lv0, L"类型", 48, 0);
    LvAddCol(lv0, L"路径", 240, 1);

    HWND lv1 = GetDlgItem(p1, IDC_CLONE_LIST);
    ListView_SetExtendedListViewStyle(lv1, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    LvAddCol(lv1, L"类型", 48, 0);
    LvAddCol(lv1, L"路径", 240, 1);

    HWND lv2 = GetDlgItem(p2, IDC_INSPECT_LIST);
    ListView_SetExtendedListViewStyle(lv2, LVS_EX_FULLROWSELECT);
    LvAddCol(lv2, L"硬链接路径", 300, 0);

    // 路径列按列表实际宽度铺满，避免默认宽度截断路径。
    HWND lists[3] = {lv0, lv1, lv2};
    for (int i = 0; i < 3; ++i) {
        RECT rc;
        GetClientRect(lists[i], &rc);
        int w = rc.right - rc.left;
        int fixed = (i < 2) ? 48 : 0;
        int pathCol = (i < 2) ? 1 : 0;
        int fill = w - fixed - 4;
        if (fill < 80) fill = 80;
        ListView_SetColumnWidth(lists[i], pathCol, fill);
    }

    // 第 2 页模式组合框。
    static const wchar_t* modes[] = {
        L"硬链接克隆", L"符号链接克隆", L"智能复制", L"智能镜像"};
    FillCombo(GetDlgItem(p1, IDC_CLONE_MODE), modes, 4, 0);
    static const wchar_t* outers[] = {L"展开 (Unroll)", L"裁剪 (Crop)", L"拼接 (Splice)"};
    FillCombo(GetDlgItem(p1, IDC_CLONE_OUTER), outers, 3, 0);
    CheckDlgButton(p1, IDC_CLONE_ADS, BST_CHECKED);

    // 第 4 页。
    SetDlgItemTextW(p3, IDC_SET_INSTALLDIR, ls::Config::GetInstallDir().c_str());

    // 初始化第 1 页创建按钮与第 2 页执行按钮状态。
    UpdateLinkButtons(hMain);
    UpdateCloneButtons(hMain);
}

// —— 第 1 页：创建链接 ——

// 根据已添加源与目标目录，自动启用/置灰可创建的链接类型按钮。
void UpdateLinkButtons(HWND hMain) {
    HWND p0 = g_ui.hPages[0];
    if (!p0) return;
    HWND lv = GetDlgItem(p0, IDC_LINK_LIST);
    std::vector<std::wstring> sources = LvGetAll(lv);
    std::wstring dest = GetEditText(p0, IDC_LINK_DEST);

    bool hasFile = false, hasDir = false, allHardOk = true;
    for (auto& s : sources) {
        if (ls::IsFile(s)) {
            hasFile = true;
            if (dest.empty() || !ls::IsSameVolume(s, dest) || !ls::SupportsHardlink(s))
                allHardOk = false;
        } else if (ls::IsDirectory(s)) {
            hasDir = true;
        }
    }
    bool hasSource = hasFile || hasDir;
    bool hasDest = !dest.empty();

    bool symOk = hasSource && hasDest;
    bool junOk = hasDir && !hasFile && hasDest;
    bool hardOk = hasFile && !hasDir && hasDest && allHardOk;

    std::wstring plan = CheckLinkPlan(sources, dest);
    if (!plan.empty()) {
        symOk = junOk = hardOk = false;
    }
    SetDlgItemTextW(p0, IDC_LINK_HINT,
                    plan.empty() ? L"添加源并选择目标目录后，对应按钮将自动启用。"
                                 : plan.c_str());

    bool enabled = !g_ui.busy;
    EnableWindow(GetDlgItem(p0, IDC_LINK_BTN_HARD), (hardOk && enabled) ? TRUE : FALSE);
    EnableWindow(GetDlgItem(p0, IDC_LINK_BTN_JUNC), (junOk && enabled) ? TRUE : FALSE);
    EnableWindow(GetDlgItem(p0, IDC_LINK_BTN_SYM), (symOk && enabled) ? TRUE : FALSE);
}

// 根据模式、已添加源与目标目录，启用/禁用“开始执行”并提示不可用原因。
void UpdateCloneButtons(HWND hMain) {
    (void)hMain;
    HWND p1 = g_ui.hPages[1];
    if (!p1) return;
    std::vector<std::wstring> sources = LvGetAll(GetDlgItem(p1, IDC_CLONE_LIST));
    std::wstring dest = GetEditText(p1, IDC_CLONE_DEST);
    int mode = (int)SendMessageW(GetDlgItem(p1, IDC_CLONE_MODE), CB_GETCURSEL, 0, 0);
    if (mode < 0) mode = 0;

    bool ready = !g_ui.busy && !sources.empty() && !dest.empty();
    std::wstring hint;
    if (ready) {
        hint = CheckTreePlan(sources, dest);
        if (hint.empty() && mode == 0) hint = CheckHardlinkClone(sources, dest);
        if (!hint.empty()) ready = false;
    } else if (!g_ui.busy && (sources.empty() || dest.empty())) {
        hint = L"添加源目录并指定目标目录后可开始执行。";
    }

    EnableWindow(GetDlgItem(p1, IDC_CLONE_RUN), ready ? TRUE : FALSE);
    SetDlgItemTextW(p1, IDC_CLONE_HINT, hint.c_str());
}

void PgLinkRun(HWND hMain, int type) {
    if (g_ui.busy) return;
    HWND p0 = g_ui.hPages[0];
    HWND lv = GetDlgItem(p0, IDC_LINK_LIST);
    std::vector<std::wstring> sources = LvGetAll(lv);
    if (sources.empty()) {
        MessageBoxW(hMain, L"请先添加要链接的源。", L"LinkShell", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring dest = GetEditText(p0, IDC_LINK_DEST);
    if (dest.empty()) {
        MessageBoxW(hMain, L"请指定目标目录。", L"LinkShell", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (ls::PathExists(dest) && !ls::IsDirectory(dest)) {
        MessageBoxW(hMain, L"目标位置不是文件夹。", L"LinkShell", MB_OK | MB_ICONINFORMATION);
        return;
    }
    for (auto& s : sources) {
        if (!ls::PathExists(s)) {
            MessageBoxW(hMain, (L"源不存在: " + ls::GetFileName(s)).c_str(), L"LinkShell",
                        MB_OK | MB_ICONINFORMATION);
            return;
        }
    }
    std::wstring plan = CheckLinkPlan(sources, dest);
    if (!plan.empty()) {
        MessageBoxW(hMain, plan.c_str(), L"LinkShell", MB_OK | MB_ICONINFORMATION);
        return;
    }
    // 强制自动重命名，避免覆盖或破坏同名文件/文件夹；符号链接优先使用相对路径。
    ls::LinkOptions opt;
    opt.autoRename = true;
    opt.relativeSymlink = true;

    const wchar_t* typeName = (type == 0) ? L"硬链接" : (type == 1 ? L"目录联接" : L"符号链接");
    std::wstring msg = L"已创建 " + std::to_wstring(sources.size()) + L" 个" + typeName + L"。";

    UiLog(L"开始创建链接...");
    StartWorker([sources, dest, type, opt]() -> std::wstring {
        if (!ls::CreateDirectoryRecursive(dest))
            return L"无法创建目标目录: " + dest;
        for (auto& src : sources) {
            if (g_ui.cancel.load()) return L"已取消";
            std::wstring dst = ls::JoinPath(dest, ls::GetFileName(src));
            ls::OpResult r;
            switch (type) {
            case 0: r = ls::CreateHardlink(src, dst, opt); break;
            case 1: r = ls::CreateJunction(src, dst, opt); break;
            case 2: r = ls::CreateSymlink(src, dst, opt.relativeSymlink, opt); break;
            default: return L"未知链接类型";
            }
            if (!r.ok) return r.error;
        }
        return std::wstring();
    }, msg);
}

// —— 第 2 页：克隆与智能同步 ——

void PgCloneRun(HWND hMain) {
    if (g_ui.busy) return;
    HWND p1 = g_ui.hPages[1];
    std::vector<std::wstring> sources = LvGetAll(GetDlgItem(p1, IDC_CLONE_LIST));
    if (sources.empty()) {
        MessageBoxW(hMain, L"请先添加源目录。", L"LinkShell", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring dest = GetEditText(p1, IDC_CLONE_DEST);
    if (dest.empty()) {
        MessageBoxW(hMain, L"请指定目标目录。", L"LinkShell", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring plan = CheckTreePlan(sources, dest);
    if (!plan.empty()) {
        MessageBoxW(hMain, plan.c_str(), L"LinkShell", MB_OK | MB_ICONINFORMATION);
        return;
    }
    static const wchar_t* modeNames[] = {
        L"硬链接克隆", L"符号链接克隆", L"智能复制", L"智能镜像"};
    int mode = (int)SendMessageW(GetDlgItem(p1, IDC_CLONE_MODE), CB_GETCURSEL, 0, 0);
    if (mode < 0 || mode >= 4) mode = 0;

    // 硬链接克隆要求同分区且支持硬链接；不满足时界面已禁用按钮，这里再兜底校验。
    if (mode == 0) {
        std::wstring reason = CheckHardlinkClone(sources, dest);
        if (!reason.empty()) {
            MessageBoxW(hMain, reason.c_str(), L"LinkShell", MB_OK | MB_ICONINFORMATION);
            return;
        }
    }

    int outer = (int)SendMessageW(GetDlgItem(p1, IDC_CLONE_OUTER), CB_GETCURSEL, 0, 0);

    ls::TreeOptions opt;
    opt.outerPolicy = (outer == 1) ? ls::OuterPolicy::Crop
                                    : (outer == 2 ? ls::OuterPolicy::Splice
                                                  : ls::OuterPolicy::Unroll);
    opt.backupMode = IsDlgButtonChecked(p1, IDC_CLONE_BACKUP) == BST_CHECKED;
    opt.copyAds = IsDlgButtonChecked(p1, IDC_CLONE_ADS) == BST_CHECKED;
    opt.relativeSymlink = true;

    std::wstring msg = std::wstring(modeNames[mode]) + L"已完成。";
    UiLog(L"开始执行...");
    StartWorker([sources, dest, mode, opt, hMain]() mutable -> std::wstring {
        auto progress = MakeProgress(hMain);
        auto cancel = MakeCancel();
        ls::OpResult r;
        switch (mode) {
        case 0: opt.cloneMode = ls::CloneMode::Hardlink; r = ls::CloneTree(sources, dest, opt, progress, cancel); break;
        case 1: opt.cloneMode = ls::CloneMode::Symlink; r = ls::CloneTree(sources, dest, opt, progress, cancel); break;
        case 2: r = ls::SmartCopy(sources, dest, opt, progress, cancel); break;
        default: r = ls::SmartMirror(sources, dest, opt, progress, cancel); break;
        }
        return r.ok ? std::wstring() : r.error;
    }, msg);
}

// —— 第 3 页：检查与属性 ——

void PgInspectLoad(HWND hMain) {
    HWND p2 = g_ui.hPages[2];
    std::wstring path = GetEditText(p2, IDC_INSPECT_PATH);
    HWND list = GetDlgItem(p2, IDC_INSPECT_LIST);
    HWND hint = GetDlgItem(p2, IDC_INSPECT_HINT);

    SetDlgItemTextW(p2, IDC_INSPECT_TYPE, L"-");
    SetDlgItemTextW(p2, IDC_INSPECT_FS, L"-");
    SetDlgItemTextW(p2, IDC_INSPECT_REFCOUNT, L"-");
    SetDlgItemTextW(p2, IDC_INSPECT_STATUS, L"-");
    SetDlgItemTextW(p2, IDC_INSPECT_TARGET, L"");
    SetDlgItemTextW(p2, IDC_INSPECT_HINT, L"");
    LvClear(list);
    ShowWindow(list, SW_HIDE);
    EnableWindow(GetDlgItem(p2, IDC_INSPECT_TARGET), FALSE);
    EnableWindow(GetDlgItem(p2, IDC_INSPECT_APPLY), FALSE);
    EnableWindow(GetDlgItem(p2, IDC_INSPECT_OPEN), FALSE);
    if (path.empty()) return;

    if (!ls::PathExists(path)) {
        SetDlgItemTextW(p2, IDC_INSPECT_STATUS, L"路径不存在");
        return;
    }

    const wchar_t* typeNames[] = {L"普通文件/目录", L"硬链接", L"目录联接",
                                  L"文件符号链接", L"目录符号链接", L"卷挂载点"};
    ls::ReparseInfo info;
    if (ls::GetReparseInfo(path, info).ok) {
        SetDlgItemTextW(p2, IDC_INSPECT_TYPE, typeNames[(int)info.type]);
        // 相对符号链接按链接所在目录解析为绝对路径后显示，便于直接看懂指向。
        std::wstring target = info.target;
        if (info.relative) {
            std::wstring linkAbs = ls::TrimTrailingSlash(ls::MakeAbsolute(path));
            target = ls::MakeAbsolute(ls::JoinPath(ls::GetParentDir(linkAbs), info.target));
        }
        if (info.type != ls::LinkType::None)
            SetDlgItemTextW(p2, IDC_INSPECT_TARGET, target.c_str());
        wchar_t ref[32];
        swprintf(ref, 32, L"%lu", info.refCount);
        SetDlgItemTextW(p2, IDC_INSPECT_REFCOUNT, ref);

        // 状态：目标是否存在。
        if (info.type == ls::LinkType::Junction || info.type == ls::LinkType::SymlinkFile ||
            info.type == ls::LinkType::SymlinkDir) {
            SetDlgItemTextW(p2, IDC_INSPECT_STATUS,
                            ls::PathExists(target) ? L"正常" : L"目标缺失");
        } else {
            SetDlgItemTextW(p2, IDC_INSPECT_STATUS, L"正常");
        }
        bool editable = (info.type == ls::LinkType::Junction ||
                         info.type == ls::LinkType::SymlinkFile ||
                         info.type == ls::LinkType::SymlinkDir);
        bool hasTarget = editable || info.type == ls::LinkType::MountPoint;
        EnableWindow(GetDlgItem(p2, IDC_INSPECT_TARGET), hasTarget ? TRUE : FALSE);
        EnableWindow(GetDlgItem(p2, IDC_INSPECT_APPLY), editable ? TRUE : FALSE);
        EnableWindow(GetDlgItem(p2, IDC_INSPECT_OPEN), hasTarget ? TRUE : FALSE);

        // 硬链接路径只对硬链接显示，其他类型给出明确说明。
        if (info.type == ls::LinkType::Hardlink) {
            ShowWindow(list, SW_SHOW);
            std::vector<std::wstring> sibs;
            if (ls::EnumHardlinks(path, sibs).ok) {
                for (auto& s : sibs) LvAdd(list, s, L"");
            }
        } else {
            ShowWindow(hint, SW_SHOW);
            SetDlgItemTextW(p2, IDC_INSPECT_HINT, L"该路径不是硬链接，无兄弟路径。");
        }
    }
    SetDlgItemTextW(p2, IDC_INSPECT_FS, ls::GetFileSystemName(path).c_str());
}

void PgInspectApply(HWND hMain) {
    HWND p2 = g_ui.hPages[2];
    std::wstring path = GetEditText(p2, IDC_INSPECT_PATH);
    std::wstring target = GetEditText(p2, IDC_INSPECT_TARGET);
    if (path.empty()) return;
    ls::OpResult r = ls::ReplaceLinkTarget(path, target);
    if (r.ok) {
        UiLog(L"已修改链接目标。");
        PgInspectLoad(hMain);
    } else {
        std::wstring msg = r.error;
        if (r.winCode) {
            std::wstring sys = WinErrorText(r.winCode);
            msg += L"\r\n\r\n";
            if (!sys.empty()) msg += sys + L"\r\n";
            msg += L"错误代码：" + std::to_wstring(r.winCode);
        }
        MessageBoxW(hMain, msg.c_str(), L"LinkShell", MB_OK | MB_ICONERROR);
    }
}

void PgInspectOpen(HWND hMain) {
    HWND p2 = g_ui.hPages[2];
    std::wstring path = GetEditText(p2, IDC_INSPECT_PATH);
    if (path.empty()) return;
    ls::ReparseInfo info;
    if (!ls::GetReparseInfo(path, info).ok) return;
    if (info.type != ls::LinkType::Junction && info.type != ls::LinkType::SymlinkFile &&
        info.type != ls::LinkType::SymlinkDir && info.type != ls::LinkType::MountPoint)
        return;
    std::wstring target = info.target;
    if (info.relative) {
        std::wstring linkAbs = ls::TrimTrailingSlash(ls::MakeAbsolute(path));
        target = ls::MakeAbsolute(ls::JoinPath(ls::GetParentDir(linkAbs), info.target));
    }
    if (!ls::PathExists(target)) {
        MessageBoxW(hMain, L"链接目标不存在。", L"LinkShell", MB_OK | MB_ICONINFORMATION);
        return;
    }
    ShellExecuteW(hMain, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// —— 第 4 页：设置与集成 ——

namespace {

// 直接清理 Shell 扩展注册项（不依赖扩展 DLL，避免 DLL 被资源管理器占用时卸载失败）。
void UnregisterShellExtRegistry() {
    const wchar_t* keys[] = {
        L"Software\\Classes\\CLSID\\{2B4A7C1E-5D3F-4E8B-9A2C-1F6E8D4B7A90}",
        L"Software\\Classes\\*\\shellex\\ContextMenuHandlers\\LinkShell",
        L"Software\\Classes\\Directory\\shellex\\ContextMenuHandlers\\LinkShell",
        L"Software\\Classes\\Directory\\Background\\shellex\\ContextMenuHandlers\\LinkShell",
        L"Software\\Classes\\Drive\\shellex\\ContextMenuHandlers\\LinkShell"};
    // 清理所有用户的注册项，并清理旧版当前用户注册。
    for (auto k : keys) {
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, k);
        RegDeleteTreeW(HKEY_CURRENT_USER, k);
    }
    HKEY h;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\LinkShell", 0, KEY_SET_VALUE, &h) == ERROR_SUCCESS) {
        RegDeleteValueW(h, L"PickedSources");
        RegCloseKey(h);
    }
}

// 安装/卸载 Shell 扩展。
std::wstring DoShellExt(HWND hMain, bool install) {
    HWND p3 = g_ui.hPages[3];
    std::wstring dir = GetEditText(p3, IDC_SET_INSTALLDIR);
    if (dir.empty()) dir = ls::Config::GetInstallDir();

    if (!install) {
        // 卸载只需清理注册项，不读取或覆盖已安装的 DLL。
        UnregisterShellExtRegistry();
        ls::Config::SetString(L"InstallDir", dir);
        return std::wstring();
    }

    ls::CreateDirectoryRecursive(dir);

    // 安装时记录主程序路径，并复制一份到扩展目录，供右键菜单按需静默提权调用。
    wchar_t selfPath[MAX_PATH] = {0};
    if (GetModuleFileNameW(nullptr, selfPath, MAX_PATH)) {
        ls::Config::SetString(L"AppPath", selfPath);
        std::wstring dstExe = ls::JoinPath(dir, L"LinkShell.exe");
        if (_wcsicmp(selfPath, dstExe.c_str()) != 0)
            CopyFileW(selfPath, dstExe.c_str(), FALSE);
    }

    // 若默认 DLL 被资源管理器占用，则换用备用文件名写入并注册，无需先重启资源管理器。
    std::wstring dll;
    bool extracted = false;
    for (int i = 1; i <= 8; ++i) {
        std::wstring name = (i == 1) ? L"LinkShellExt.dll"
                                     : (L"LinkShellExt_" + std::to_wstring(i) + L".dll");
        std::wstring cand = ls::JoinPath(dir, name);
        if (LzmaResource::ExtractRcDataToFile(nullptr, IDR_SHELL_EXT_DLL_LZMA, cand)) {
            dll = cand;
            extracted = true;
            break;
        }
    }
    if (!extracted) return L"无法写入 Shell 扩展组件，请重启资源管理器后重试";

    HMODULE mod = LoadLibraryW(dll.c_str());
    if (!mod) return L"无法加载 Shell 扩展 DLL";
    using RegFn = HRESULT(WINAPI*)();
    FARPROC proc = GetProcAddress(mod, "DllRegisterServer");
    if (!proc) {
        FreeLibrary(mod);
        return L"DLL 缺少自注册导出";
    }
    HRESULT hr = ((RegFn)proc)();
    FreeLibrary(mod);
    if (FAILED(hr)) return L"注册 Shell 扩展失败";

    // 尽量清理未使用的备用 DLL。
    for (int i = 2; i <= 8; ++i) {
        std::wstring old = ls::JoinPath(dir, L"LinkShellExt_" + std::to_wstring(i) + L".dll");
        if (_wcsicmp(old.c_str(), dll.c_str()) != 0) DeleteFileW(old.c_str());
    }

    // 保存设置。
    ls::Config::SetString(L"InstallDir", dir);
    return std::wstring();
}

} // namespace

void PgSettingsInstall(HWND hMain) {
    if (g_ui.busy) return;
    UiLog(L"正在安装 Shell 扩展...");
    StartWorker([hMain]() { return DoShellExt(hMain, true); });
}

void PgSettingsUninstall(HWND hMain) {
    if (g_ui.busy) return;
    UiLog(L"正在卸载 Shell 扩展...");
    StartWorker([hMain]() { return DoShellExt(hMain, false); });
}
