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

// 取盘符根对应的卷设备名（\\?\Volume{GUID} 形式）
std::wstring GetVolumeDeviceName(const std::wstring& path) {
    std::wstring disp = ls::ToDisplayPath(path);
    std::wstring root;
    if (disp.size() >= 2 && disp[1] == L':')
        root = disp.substr(0, 3);
    else
        return disp;
    wchar_t vol[MAX_PATH] = {0};
    if (GetVolumeNameForVolumeMountPointW(root.c_str(), vol, MAX_PATH))
        return vol;
    return root;
}

// 从 ListView 读取全部路径。
std::vector<std::wstring> LvGetAll(HWND lv) {
    std::vector<std::wstring> out;
    int n = ListView_GetItemCount(lv);
    for (int i = 0; i < n; ++i) {
        wchar_t buf[4096] = {0};
        ListView_GetItemText(lv, i, 0, buf, 4096);
        out.push_back(buf);
    }
    return out;
}

std::wstring GetEditText(HWND page, int id) {
    wchar_t buf[4096] = {0};
    GetDlgItemTextW(page, id, buf, 4096);
    return buf;
}

// 后台进度回调（跨线程 SendMessage 是安全的）。
ls::ProgressFn MakeProgress(HWND hMain) {
    return [hMain](const std::wstring& msg, double frac) {
        HWND bar = GetDlgItem(hMain, IDC_PROGRESS);
        HWND st = GetDlgItem(hMain, IDC_STATUS);
        SendMessageW(bar, PBM_SETPOS, (WPARAM)(int)(frac * 1000.0), 0);
        SendMessageW(st, WM_SETTEXT, 0, (LPARAM)msg.c_str());
    };
}

ls::CancelFn MakeCancel() {
    return []() { return g_ui.cancel.load(); };
}

} // namespace

void InitPageControls(HWND hMain) {
    HWND p0 = g_ui.hPages[0];
    HWND p1 = g_ui.hPages[1];
    HWND p2 = g_ui.hPages[2];
    HWND p3 = g_ui.hPages[3];

    // 列表列。
    HWND lv0 = GetDlgItem(p0, IDC_LINK_LIST);
    ListView_SetExtendedListViewStyle(lv0, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    LvAddCol(lv0, L"路径", 340, 0);
    LvAddCol(lv0, L"类型", 80, 1);

    HWND lv1 = GetDlgItem(p1, IDC_CLONE_LIST);
    ListView_SetExtendedListViewStyle(lv1, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    LvAddCol(lv1, L"路径", 340, 0);
    LvAddCol(lv1, L"类型", 80, 1);

    HWND lv2 = GetDlgItem(p2, IDC_INSPECT_LIST);
    ListView_SetExtendedListViewStyle(lv2, LVS_EX_FULLROWSELECT);
    LvAddCol(lv2, L"硬链接兄弟路径", 410, 0);

    // 第 1 页类型组合框。
    static const wchar_t* linkTypes[] = {
        L"硬链接", L"目录联接", L"符号链接", L"卷挂载点", L"替换已有链接目标", L"复制已有链接"};
    FillCombo(GetDlgItem(p0, IDC_LINK_TYPE), linkTypes, 6, 0);
    CheckDlgButton(p0, IDC_LINK_AUTORENAME, BST_CHECKED);
    CheckDlgButton(p0, IDC_LINK_RELATIVE, BST_CHECKED);

    // 第 2 页模式组合框。
    static const wchar_t* modes[] = {
        L"硬链接克隆", L"符号链接克隆", L"智能复制 (Smart Copy)", L"智能镜像 (Smart Mirror)",
        L"DeLorean 增量备份", L"智能移动 (Smart Move)"};
    FillCombo(GetDlgItem(p1, IDC_CLONE_MODE), modes, 6, 0);
    static const wchar_t* outers[] = {L"展开 (Unroll)", L"裁剪 (Crop)", L"拼接 (Splice)"};
    FillCombo(GetDlgItem(p1, IDC_CLONE_OUTER), outers, 3, 0);
    CheckDlgButton(p1, IDC_CLONE_ADS, BST_CHECKED);
    CheckDlgButton(p1, IDC_CLONE_RELATIVE, BST_CHECKED);

    // 第 4 页。
    FillCombo(GetDlgItem(p3, IDC_SET_OUTER), outers, 3, 0);
    CheckDlgButton(p3, IDC_SET_RELATIVE, BST_CHECKED);
    CheckDlgButton(p3, IDC_SET_SCOPE_HKCU, BST_CHECKED);
    CheckDlgButton(p3, IDC_SET_CTX, BST_CHECKED);
    CheckDlgButton(p3, IDC_SET_PROPSHEET, BST_CHECKED);
    CheckDlgButton(p3, IDC_SET_OVERLAY, BST_CHECKED);
    SetDlgItemTextW(p3, IDC_SET_INSTALLDIR, ls::Config::GetInstallDir().c_str());
    SetDlgItemTextW(p3, IDC_SET_THIRDFS, L"Btrfs");
    if (ls::Config::GetBool(L"Logging", false))
        CheckDlgButton(p3, IDC_SET_LOGGING, BST_CHECKED);
}

// —— 第 1 页：创建链接 ——

void PgLinkRun(HWND hMain) {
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
    int type = (int)SendMessageW(GetDlgItem(p0, IDC_LINK_TYPE), CB_GETCURSEL, 0, 0);
    if (type < 0) type = 0;
    std::wstring name = GetEditText(p0, IDC_LINK_NAME);
    bool autoRename = IsDlgButtonChecked(p0, IDC_LINK_AUTORENAME) == BST_CHECKED;
    bool relative = IsDlgButtonChecked(p0, IDC_LINK_RELATIVE) == BST_CHECKED;
    ls::LinkOptions opt;
    opt.autoRename = autoRename;
    opt.relativeSymlink = relative;

    UiLog(L"开始创建链接...");
    StartWorker([sources, dest, name, type, opt]() -> std::wstring {
        for (auto& src : sources) {
            if (g_ui.cancel.load()) return L"已取消";
            std::wstring linkName = name.empty() ? ls::GetFileName(src) : name;
            std::wstring dst = ls::JoinPath(dest, linkName);
            ls::OpResult r;
            switch (type) {
            case 0: r = ls::CreateHardlink(src, dst, opt); break;
            case 1: r = ls::CreateJunction(src, dst, opt); break;
            case 2: r = ls::CreateSymlink(src, dst, opt.relativeSymlink, opt); break;
            case 3: r = ls::CreateMountPoint(GetVolumeDeviceName(src), dst, opt); break;
            case 4: r = ls::ReplaceLinkTarget(src, dst); break;
            case 5: r = ls::CopyReparsePoint(src, dst, opt); break;
            default: return L"未知链接类型";
            }
            if (!r.ok) return r.error;
        }
        return std::wstring();
    });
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
    int mode = (int)SendMessageW(GetDlgItem(p1, IDC_CLONE_MODE), CB_GETCURSEL, 0, 0);
    if (mode < 0) mode = 0;
    int outer = (int)SendMessageW(GetDlgItem(p1, IDC_CLONE_OUTER), CB_GETCURSEL, 0, 0);

    ls::TreeOptions opt;
    opt.outerPolicy = (outer == 1) ? ls::OuterPolicy::Crop
                                    : (outer == 2 ? ls::OuterPolicy::Splice
                                                  : ls::OuterPolicy::Unroll);
    opt.backupMode = IsDlgButtonChecked(p1, IDC_CLONE_BACKUP) == BST_CHECKED;
    opt.copyAds = IsDlgButtonChecked(p1, IDC_CLONE_ADS) == BST_CHECKED;
    opt.relativeSymlink = IsDlgButtonChecked(p1, IDC_CLONE_RELATIVE) == BST_CHECKED;

    UiLog(L"开始执行...");
    StartWorker([sources, dest, mode, opt, hMain]() mutable -> std::wstring {
        auto progress = MakeProgress(hMain);
        auto cancel = MakeCancel();
        ls::OpResult r;
        switch (mode) {
        case 0: opt.cloneMode = ls::CloneMode::Hardlink; r = ls::CloneTree(sources, dest, opt, progress, cancel); break;
        case 1: opt.cloneMode = ls::CloneMode::Symlink; r = ls::CloneTree(sources, dest, opt, progress, cancel); break;
        case 2: r = ls::SmartCopy(sources, dest, opt, progress, cancel); break;
        case 3: r = ls::SmartMirror(sources, dest, opt, progress, cancel); break;
        case 4: r = ls::DeLoreanCopy(sources[0], dest, opt, progress, cancel); break;
        case 5: r = ls::SmartMove(sources[0], dest, opt, progress, cancel); break;
        default: return L"未知模式";
        }
        return r.ok ? std::wstring() : r.error;
    });
}

// —— 第 3 页：检查与属性 ——

void PgInspectLoad(HWND hMain) {
    HWND p2 = g_ui.hPages[2];
    std::wstring path = GetEditText(p2, IDC_INSPECT_PATH);
    if (path.empty()) return;

    SetDlgItemTextW(p2, IDC_INSPECT_TYPE, L"-");
    SetDlgItemTextW(p2, IDC_INSPECT_FS, L"-");
    SetDlgItemTextW(p2, IDC_INSPECT_REFCOUNT, L"-");
    SetDlgItemTextW(p2, IDC_INSPECT_STATUS, L"-");
    SetDlgItemTextW(p2, IDC_INSPECT_TARGET, L"");
    LvClear(GetDlgItem(p2, IDC_INSPECT_LIST));

    if (!ls::PathExists(path)) {
        SetDlgItemTextW(p2, IDC_INSPECT_STATUS, L"路径不存在");
        return;
    }

    const wchar_t* typeNames[] = {L"普通文件/目录", L"硬链接", L"目录联接",
                                  L"文件符号链接", L"目录符号链接", L"卷挂载点"};
    ls::ReparseInfo info;
    if (ls::GetReparseInfo(path, info).ok) {
        SetDlgItemTextW(p2, IDC_INSPECT_TYPE, typeNames[(int)info.type]);
        if (info.type != ls::LinkType::None)
            SetDlgItemTextW(p2, IDC_INSPECT_TARGET, info.target.c_str());
        wchar_t ref[32];
        swprintf(ref, 32, L"%lu", info.refCount);
        SetDlgItemTextW(p2, IDC_INSPECT_REFCOUNT, ref);

        // 状态：目标是否存在。
        if (info.type == ls::LinkType::Junction || info.type == ls::LinkType::SymlinkFile ||
            info.type == ls::LinkType::SymlinkDir) {
            std::wstring target = info.target;
            if (info.relative)
                target = ls::JoinPath(ls::GetParentDir(path), info.target);
            SetDlgItemTextW(p2, IDC_INSPECT_STATUS,
                            ls::PathExists(target) ? L"正常" : L"目标缺失");
        } else {
            SetDlgItemTextW(p2, IDC_INSPECT_STATUS, L"正常");
        }
    }
    SetDlgItemTextW(p2, IDC_INSPECT_FS, ls::GetFileSystemName(path).c_str());

    // 硬链接兄弟。
    std::vector<std::wstring> sibs;
    if (ls::EnumHardlinks(path, sibs).ok) {
        for (auto& s : sibs) LvAdd(GetDlgItem(p2, IDC_INSPECT_LIST), s, L"");
    }
}

void PgInspectApply(HWND hMain) {
    HWND p2 = g_ui.hPages[2];
    std::wstring path = GetEditText(p2, IDC_INSPECT_PATH);
    std::wstring target = GetEditText(p2, IDC_INSPECT_TARGET);
    if (path.empty() || target.empty()) return;
    ls::OpResult r = ls::ReplaceLinkTarget(path, target);
    if (r.ok) {
        UiLog(L"已修改链接目标。");
        PgInspectLoad(hMain);
    } else {
        MessageBoxW(hMain, r.error.c_str(), L"LinkShell", MB_OK | MB_ICONERROR);
    }
}

void PgInspectOpen(HWND hMain) {
    HWND p2 = g_ui.hPages[2];
    std::wstring path = GetEditText(p2, IDC_INSPECT_PATH);
    if (path.empty()) return;
    ls::ReparseInfo info;
    if (!ls::GetReparseInfo(path, info).ok || info.type == ls::LinkType::None) return;
    std::wstring target = info.target;
    if (info.relative) target = ls::JoinPath(ls::GetParentDir(path), info.target);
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
    for (auto k : keys) RegDeleteTreeW(HKEY_CURRENT_USER, k);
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
    ls::CreateDirectoryRecursive(dir);

    if (!install) {
        // 卸载只需清理注册项，不读取或覆盖已安装的 DLL。
        UnregisterShellExtRegistry();
        ls::Config::SetString(L"InstallDir", dir);
        ls::Config::SetBool(L"Logging", IsDlgButtonChecked(p3, IDC_SET_LOGGING) == BST_CHECKED);
        ls::Log::SetEnabled(ls::Config::GetBool(L"Logging", false));
        return std::wstring();
    }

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
    ls::Config::SetBool(L"Logging", IsDlgButtonChecked(p3, IDC_SET_LOGGING) == BST_CHECKED);
    ls::Log::SetEnabled(ls::Config::GetBool(L"Logging", false));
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
