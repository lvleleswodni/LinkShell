#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <thread>
#include <string>
#include <vector>
#include "resource.h"
#include "ui.h"
#include "cli.h"
#include "../common/win_path.h"
#include "../common/link_core.h"
#include "../common/privilege.h"

UiState g_ui;

// —— 公共 UI 辅助 ——

void UiLog(const std::wstring& line) {
    HWND lv = GetDlgItem(g_ui.hMain, IDC_LOG);
    if (!lv) return;
    int len = GetWindowTextLengthW(lv);
    SendMessageW(lv, EM_SETSEL, len, len);
    std::wstring text = line + L"\r\n";
    SendMessageW(lv, EM_REPLACESEL, FALSE, (LPARAM)text.c_str());
}

void UiStatus(const std::wstring& text) {
    (void)text;
}

void UiSetProgress(double fraction) {
    if (!g_ui.hProgress) return;
    int pos = (int)(fraction * 1000.0);
    if (pos < 0) pos = 0;
    if (pos > 1000) pos = 1000;
    SendMessageW(g_ui.hProgress, PBM_SETPOS, (WPARAM)pos, 0);
}

void UiSetBusy(bool busy) {
    // 禁用各页执行按钮。
    UpdateLinkButtons(g_ui.hMain);
    UpdateCloneButtons(g_ui.hMain);
    EnableWindow(GetDlgItem(g_ui.hPages[3], IDC_SET_INSTALL), !busy);
    EnableWindow(GetDlgItem(g_ui.hPages[3], IDC_SET_UNINSTALL), !busy);
}

// 后台任务完成后投递给主线程的结果。
struct WorkerDone {
    std::wstring error;
    std::wstring success;
};

void StartWorker(std::function<std::wstring()> fn, const std::wstring& successMsg) {
    g_ui.busy = true;
    g_ui.cancel = false;
    UiSetBusy(true);
    UiSetProgress(0.0);
    std::thread([fn, successMsg]() {
        WorkerDone* done = new WorkerDone;
        done->error = fn();
        done->success = successMsg;
        PostMessageW(g_ui.hMain, WM_APP_DONE, 0, (LPARAM)done);
    }).detach();
}

// —— ListView 辅助 ——

void LvAddCol(HWND lv, const wchar_t* text, int width, int index) {
    LVCOLUMNW col;
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    col.pszText = (LPWSTR)text;
    col.cx = width;
    col.iSubItem = index;
    ListView_InsertColumn(lv, index, &col);
}

void LvClear(HWND lv) {
    ListView_DeleteAllItems(lv);
}

void LvAdd(HWND lv, const std::wstring& col1, const std::wstring& col2) {
    // 两列列表：第 1 列显示类型（col2），第 2 列显示路径（col1）；单列列表只显示路径。
    bool twoCols = Header_GetItemCount(ListView_GetHeader(lv)) > 1;
    int pathCol = twoCols ? 1 : 0;
    // 同一路径只添加一次，重复添加时合并（忽略大小写与结尾反斜杠）。
    std::wstring norm = ls::TrimTrailingSlash(col1);
    int count = ListView_GetItemCount(lv);
    for (int i = 0; i < count; ++i) {
        wchar_t buf[4096] = {0};
        ListView_GetItemText(lv, i, pathCol, buf, 4096);
        if (_wcsicmp(ls::TrimTrailingSlash(buf).c_str(), norm.c_str()) == 0) return;
    }
    LVITEMW item;
    item.mask = LVIF_TEXT;
    item.iItem = ListView_GetItemCount(lv);
    item.iSubItem = 0;
    item.pszText = (LPWSTR)(twoCols ? col2.c_str() : col1.c_str());
    int idx = ListView_InsertItem(lv, &item);
    if (idx >= 0 && twoCols) {
        item.mask = LVIF_TEXT;
        item.iItem = idx;
        item.iSubItem = 1;
        item.pszText = (LPWSTR)col1.c_str();
        ListView_SetItem(lv, &item);
    }
}

std::vector<std::wstring> LvGetSelected(HWND lv) {
    std::vector<std::wstring> out;
    int pathCol = Header_GetItemCount(ListView_GetHeader(lv)) > 1 ? 1 : 0;
    int i = -1;
    while ((i = ListView_GetNextItem(lv, i, LVNI_SELECTED)) != -1) {
        wchar_t buf[4096] = {0};
        ListView_GetItemText(lv, i, pathCol, buf, 4096);
        out.push_back(buf);
    }
    return out;
}

// 程序以管理员身份运行，需放行低完整性进程（普通权限的资源管理器）发来的拖放消息，
// 否则 UIPI 会拦截 WM_DROPFILES，导致拖入文件无任何反应。
static void AllowDropMessage(HWND hwnd) {
    if (!hwnd) return;
    ChangeWindowMessageFilterEx(hwnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(hwnd, 0x0049 /* WM_COPYGLOBALDATA */, MSGFLT_ALLOW, nullptr);
}

static BOOL CALLBACK AllowDropChildProc(HWND hwnd, LPARAM) {
    AllowDropMessage(hwnd);
    return TRUE;
}

static void AllowDropForTree(HWND root) {
    AllowDropMessage(root);
    EnumChildWindows(root, AllowDropChildProc, 0);
}

// —— 子页面对话框过程（转发消息给主对话框 + 白底） ——

static std::wstring PickFolder(HWND owner, const wchar_t* title) {
    std::wstring out;
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg))) ||
        !dlg)
        return out;
    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts)))
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (title) dlg->SetTitle(title);
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                out = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

static std::wstring PickFile(HWND owner, const wchar_t* title) {
    std::wstring out;
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg))) ||
        !dlg)
        return out;
    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts)))
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    if (title) dlg->SetTitle(title);
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                out = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

static std::vector<std::wstring> PickFiles(HWND owner) {
    std::vector<std::wstring> out;
    std::vector<wchar_t> buf(MAX_PATH * 16, 0);
    OPENFILENAMEW ofn = {sizeof(ofn)};
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"所有文件\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = (DWORD)buf.size();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) {
        // 多选时缓冲区格式为“目录\0文件名1\0文件名2\0\0”，单选时为完整路径。
        std::wstring first = buf.data();
        const wchar_t* p = buf.data() + first.size() + 1;
        if (first.size() + 1 < buf.size() && *p != L'\0') {
            while (*p) {
                out.push_back(ls::JoinPath(first, p));
                p += wcslen(p) + 1;
            }
        } else {
            out.push_back(first);
        }
    }
    return out;
}

static bool g_dropFromPage = false;
static POINT g_dropScreenPt = {0, 0};

static INT_PTR CALLBACK PageDlgProc(HWND hDlg, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND:
    case WM_NOTIFY:
        return SendMessageW(GetParent(hDlg), msg, wp, lp);
    case WM_DROPFILES: {
        // 拖放点是相对接收窗口的坐标，先在子页面内换算为屏幕坐标再转发。
        POINT pt;
        DragQueryPoint((HDROP)wp, &pt);
        ClientToScreen(hDlg, &pt);
        g_dropScreenPt = pt;
        g_dropFromPage = true;
        return SendMessageW(GetParent(hDlg), msg, wp, lp);
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORBTN: {
        HDC dc = (HDC)wp;
        SetBkColor(dc, RGB(255, 255, 255));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    }
    return DefWindowProcW(hDlg, msg, wp, lp);
}

// —— 主对话框过程 ——

static void SwitchPage(HWND hDlg, int page) {
    g_ui.curPage = page;
    for (int i = 0; i < 5; ++i) {
        ShowWindow(g_ui.hPages[i], i == page ? SW_SHOW : SW_HIDE);
    }
}

static INT_PTR CALLBACK DlgProc(HWND hDlg, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_INITDIALOG: {
        g_ui.hMain = hDlg;
        g_ui.hTab = GetDlgItem(hDlg, IDC_TAB);
        g_ui.hLog = GetDlgItem(hDlg, IDC_LOG);

        // 设置窗口图标，按系统 DPI 选择合适尺寸。
        HINSTANCE inst = (HINSTANCE)GetWindowLongPtrW(hDlg, GWLP_HINSTANCE);
        HICON icoSmall = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                           GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
        HICON icoBig = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                         GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
        if (icoSmall) SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)icoSmall);
        if (icoBig) SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)icoBig);

        // 插入标签。
        const wchar_t* titles[] = {L"创建链接", L"克隆与智能同步", L"链接检查与属性",
                                   L"外壳集成", L"使用说明"};
        for (int i = 0; i < 5; ++i) {
            TCITEMW ti;
            ti.mask = TCIF_TEXT;
            ti.pszText = (LPWSTR)titles[i];
            TabCtrl_InsertItem(g_ui.hTab, i, &ti);
        }

        // 创建 5 个子页面。
        int pageIds[5] = {IDD_PAGE_LINK, IDD_PAGE_CLONE, IDD_PAGE_INSPECT, IDD_PAGE_SETTINGS,
                          IDD_PAGE_HELP};
        for (int i = 0; i < 5; ++i) {
            g_ui.hPages[i] = CreateDialogParamW(inst, MAKEINTRESOURCEW(pageIds[i]), hDlg,
                                                PageDlgProc, 0);
        }

        // 定位页面到 Tab 内容区。
        RECT rc;
        GetClientRect(g_ui.hTab, &rc);
        TabCtrl_AdjustRect(g_ui.hTab, FALSE, &rc);
        MapWindowPoints(g_ui.hTab, hDlg, (LPPOINT)&rc, 2);
        for (int i = 0; i < 5; ++i) {
            SetWindowPos(g_ui.hPages[i], HWND_TOP, rc.left, rc.top,
                         rc.right - rc.left, rc.bottom - rc.top,
                         SWP_HIDEWINDOW);
        }

        // 放行低完整性进程的拖放消息，并允许主窗口及子页面接收拖放。
        AllowDropForTree(hDlg);
        DragAcceptFiles(hDlg, TRUE);
        for (int i = 0; i < 4; ++i)
            if (g_ui.hPages[i]) DragAcceptFiles(g_ui.hPages[i], TRUE);
        InitPageControls(hDlg);
        SwitchPage(hDlg, 0);
        // 启动时不把焦点放到任何按钮上。
        SetFocus(hDlg);
        return FALSE;
    }

    case WM_CLOSE:
        if (g_ui.busy) g_ui.cancel = true;
        EndDialog(hDlg, 0);
        return TRUE;

    case WM_NOTIFY: {
        NMHDR* nm = (NMHDR*)lp;
        if (nm->idFrom == IDC_TAB && nm->code == TCN_SELCHANGE) {
            SwitchPage(hDlg, TabCtrl_GetCurSel(g_ui.hTab));
            return TRUE;
        }
        if (nm->code == NM_CLICK || nm->code == NM_RETURN) {
            const wchar_t* url = nullptr;
            if (nm->idFrom == IDC_SET_LINK_GITHUB)
                url = L"https://github.com/lvleleswodni/LinkShell";
            else if (nm->idFrom == IDC_SET_LINK_SITE)
                url = L"https://lvlele.top";
            if (url) {
                ShellExecuteW(hDlg, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
                return TRUE;
            }
        }
        break;
    }

    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        // 第 1、2 页按落点区分源列表与目标目录；第 3 页取首个拖入项直接检查。
        if (g_ui.curPage == 2) {
            g_dropFromPage = false;
            if (n > 0) {
                wchar_t buf[MAX_PATH * 4];
                DragQueryFileW(drop, 0, buf, MAX_PATH * 4);
                SetDlgItemTextW(g_ui.hPages[2], IDC_INSPECT_PATH, buf);
                PgInspectLoad(hDlg);
            }
        } else if (g_ui.curPage == 0 || g_ui.curPage == 1) {
            HWND page = g_ui.hPages[g_ui.curPage];
            // 判断拖放落点是否在目标目录输入框内。
            POINT screenPt;
            if (g_dropFromPage) {
                screenPt = g_dropScreenPt;
                g_dropFromPage = false;
            } else {
                DragQueryPoint(drop, &screenPt);
                ClientToScreen(hDlg, &screenPt);
            }
            HWND destEdit = GetDlgItem(page, g_ui.curPage == 0 ? IDC_LINK_DEST : IDC_CLONE_DEST);
            RECT rcEdit;
            GetWindowRect(destEdit, &rcEdit);
            bool onDest = PtInRect(&rcEdit, screenPt) != FALSE;

            if (onDest) {
                // 拖到目标目录框：取第一个拖入项，若是文件夹则填入目标目录。
                if (n > 0) {
                    wchar_t buf[MAX_PATH * 4];
                    DragQueryFileW(drop, 0, buf, MAX_PATH * 4);
                    if (ls::IsDirectory(buf))
                        SetDlgItemTextW(page, g_ui.curPage == 0 ? IDC_LINK_DEST : IDC_CLONE_DEST,
                                        ls::TrimTrailingSlash(buf).c_str());
                }
            } else {
                HWND lv = GetDlgItem(page, g_ui.curPage == 0 ? IDC_LINK_LIST : IDC_CLONE_LIST);
                for (UINT i = 0; i < n; ++i) {
                    wchar_t buf[MAX_PATH * 4];
                    DragQueryFileW(drop, i, buf, MAX_PATH * 4);
                    LvAdd(lv, buf, ls::IsDirectory(buf) ? L"目录" : L"文件");
                }
            }
            if (g_ui.curPage == 0) UpdateLinkButtons(hDlg);
            else if (g_ui.curPage == 1) UpdateCloneButtons(hDlg);
        }
        DragFinish(drop);
        return TRUE;
    }

    case WM_COMMAND: {
        WORD id = LOWORD(wp);
        HWND linkLv = GetDlgItem(g_ui.hPages[0], IDC_LINK_LIST);
        HWND cloneLv = GetDlgItem(g_ui.hPages[1], IDC_CLONE_LIST);
        switch (id) {
        case IDCANCEL:
            if (g_ui.busy) g_ui.cancel = true;
            EndDialog(hDlg, 0);
            return TRUE;

        // —— 第 1 页：创建链接 ——
        case IDC_LINK_ADD_FILE: {
            for (auto& f : PickFiles(hDlg)) LvAdd(linkLv, f, L"文件");
            UpdateLinkButtons(hDlg);
            return TRUE;
        }
        case IDC_LINK_ADD_DIR: {
            std::wstring d = PickFolder(hDlg, L"选择要链接的文件夹");
            if (!d.empty()) LvAdd(linkLv, d, L"目录");
            UpdateLinkButtons(hDlg);
            return TRUE;
        }
        case IDC_LINK_REMOVE: {
            int i = -1;
            while ((i = ListView_GetNextItem(linkLv, -1, LVNI_SELECTED)) != -1)
                ListView_DeleteItem(linkLv, i);
            UpdateLinkButtons(hDlg);
            return TRUE;
        }
        case IDC_LINK_CLEAR:
            LvClear(linkLv);
            UpdateLinkButtons(hDlg);
            return TRUE;
        case IDC_LINK_BROWSE: {
            std::wstring d = PickFolder(hDlg, L"选择目标目录");
            if (!d.empty()) SetDlgItemTextW(g_ui.hPages[0], IDC_LINK_DEST, d.c_str());
            UpdateLinkButtons(hDlg);
            return TRUE;
        }
        case IDC_LINK_DEST:
            if (HIWORD(wp) == EN_CHANGE) {
                UpdateLinkButtons(hDlg);
                return TRUE;
            }
            return FALSE;
        case IDC_LINK_BTN_HARD:
            PgLinkRun(hDlg, 0);
            return TRUE;
        case IDC_LINK_BTN_JUNC:
            PgLinkRun(hDlg, 1);
            return TRUE;
        case IDC_LINK_BTN_SYM:
            PgLinkRun(hDlg, 2);
            return TRUE;

        // —— 第 2 页：克隆与智能同步 ——
        case IDC_CLONE_ADD: {
            std::wstring d = PickFolder(hDlg, L"选择源目录");
            if (!d.empty()) LvAdd(cloneLv, d, L"目录");
            UpdateCloneButtons(hDlg);
            return TRUE;
        }
        case IDC_CLONE_REMOVE: {
            int i = -1;
            while ((i = ListView_GetNextItem(cloneLv, -1, LVNI_SELECTED)) != -1)
                ListView_DeleteItem(cloneLv, i);
            UpdateCloneButtons(hDlg);
            return TRUE;
        }
        case IDC_CLONE_CLEAR:
            LvClear(cloneLv);
            UpdateCloneButtons(hDlg);
            return TRUE;
        case IDC_CLONE_BROWSE: {
            std::wstring d = PickFolder(hDlg, L"选择目标目录");
            if (!d.empty()) SetDlgItemTextW(g_ui.hPages[1], IDC_CLONE_DEST, d.c_str());
            UpdateCloneButtons(hDlg);
            return TRUE;
        }
        case IDC_CLONE_DEST:
            if (HIWORD(wp) == EN_CHANGE) {
                UpdateCloneButtons(hDlg);
                return TRUE;
            }
            return FALSE;
        case IDC_CLONE_MODE:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                UpdateCloneButtons(hDlg);
                return TRUE;
            }
            return FALSE;
        case IDC_CLONE_RUN:
            PgCloneRun(hDlg);
            return TRUE;

        // —— 第 3 页：检查与属性 ——
        case IDC_INSPECT_PATH:
            if (HIWORD(wp) == EN_CHANGE) {
                PgInspectLoad(hDlg);
                return TRUE;
            }
            return FALSE;
        case IDC_INSPECT_BROWSE_FILE: {
            auto files = PickFiles(hDlg);
            if (!files.empty()) {
                SetDlgItemTextW(g_ui.hPages[2], IDC_INSPECT_PATH, files[0].c_str());
                PgInspectLoad(hDlg);
            }
            return TRUE;
        }
        case IDC_INSPECT_BROWSE_DIR: {
            std::wstring d = PickFolder(hDlg, L"选择要检查的目录");
            if (!d.empty()) {
                SetDlgItemTextW(g_ui.hPages[2], IDC_INSPECT_PATH, d.c_str());
                PgInspectLoad(hDlg);
            }
            return TRUE;
        }
        case IDC_INSPECT_APPLY: {
            HWND p2 = g_ui.hPages[2];
            wchar_t pathBuf[MAX_PATH * 4] = {0};
            GetDlgItemTextW(p2, IDC_INSPECT_PATH, pathBuf, MAX_PATH * 4);
            ls::ReparseInfo info;
            if (pathBuf[0] && ls::GetReparseInfo(pathBuf, info).ok) {
                // 按链接类型直接弹出选择窗口，选定后立即写入新目标。
                std::wstring picked;
                if (info.type == ls::LinkType::SymlinkFile)
                    picked = PickFile(hDlg, L"选择新的链接目标");
                else if (info.type == ls::LinkType::Junction ||
                         info.type == ls::LinkType::SymlinkDir)
                    picked = PickFolder(hDlg, L"选择新的链接目标");
                if (!picked.empty()) {
                    SetDlgItemTextW(p2, IDC_INSPECT_TARGET, picked.c_str());
                    PgInspectApply(hDlg);
                }
            }
            return TRUE;
        }
        case IDC_INSPECT_OPEN:
            PgInspectOpen(hDlg);
            return TRUE;

        // —— 第 4 页：外壳集成 ——
        case IDC_SET_BROWSE: {
            std::wstring d = PickFolder(hDlg, L"选择安装目录");
            if (!d.empty()) SetDlgItemTextW(g_ui.hPages[3], IDC_SET_INSTALLDIR, d.c_str());
            return TRUE;
        }
        case IDC_SET_INSTALL:
            PgSettingsInstall(hDlg);
            return TRUE;
        case IDC_SET_UNINSTALL:
            PgSettingsUninstall(hDlg);
            return TRUE;
        case IDC_SET_RESTART:
            ls::RestartExplorer();
            UiLog(L"已请求重启资源管理器。");
            return TRUE;

        default:
            return FALSE;
        }
    }

    case WM_APP_DONE: {
        WorkerDone* done = (WorkerDone*)lp;
        bool failed = done && !done->error.empty();
        if (failed) {
            UiStatus(L"失败");
            UiLog(L"错误: " + done->error);
            MessageBoxW(hDlg, done->error.c_str(), L"LinkShell", MB_OK | MB_ICONERROR);
        } else {
            UiStatus(L"完成");
            UiLog(L"操作完成。");
        }
        std::wstring success = done ? done->success : std::wstring();
        delete done;
        g_ui.busy = false;
        UiSetBusy(false);
        UpdateLinkButtons(hDlg);
        UpdateCloneButtons(hDlg);
        UiSetProgress(1.0);
        if (!failed && !success.empty())
            MessageBoxW(hDlg, success.c_str(), L"LinkShell", MB_OK | MB_ICONINFORMATION);
        return TRUE;
    }
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    (void)nCmdShow;

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES | ICC_LISTVIEW_CLASSES |
                ICC_PROGRESS_CLASS | ICC_TAB_CLASSES | ICC_LINK_CLASS;
    InitCommonControlsEx(&icc);

    // 命令行分流。
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc > 1) {
        int code = RunCli(argc, argv);
        LocalFree(argv);
        return code;
    }
    if (argv) LocalFree(argv);

    DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_MAIN), nullptr, DlgProc, 0);
    return 0;
}
