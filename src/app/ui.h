#pragma once
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include <functional>
#include <atomic>
#include "resource.h"

// —— 后台任务完成消息 ——
#define WM_APP_DONE (WM_APP + 1)

// 全局 UI 状态。
struct UiState {
    HWND hMain = nullptr;
    HWND hPages[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
    HWND hTab = nullptr;
    HWND hProgress = nullptr;
    HWND hStatus = nullptr;
    HWND hLog = nullptr;
    int curPage = 0;
    std::atomic_bool cancel{false};
    std::atomic_bool busy{false};
};
extern UiState g_ui;

// —— 公共 UI 辅助 ——
void UiLog(const std::wstring& line);
void UiStatus(const std::wstring& text);
void UiSetProgress(double fraction);
void UiSetBusy(bool busy);

// 启动后台任务：fn 返回空串表示成功，否则为错误信息。
// successMsg 非空时，任务成功后以信息框提示。
void StartWorker(std::function<std::wstring()> fn, const std::wstring& successMsg = L"");

// —— 页面辅助 ——
// 初始化各页面的组合框、列表列等。
void InitPageControls(HWND hMain);

// ListView 辅助。
void LvClear(HWND lv);
void LvAdd(HWND lv, const std::wstring& col1, const std::wstring& col2);
void LvAddCol(HWND lv, const wchar_t* text, int width, int index);
std::vector<std::wstring> LvGetSelected(HWND lv);

// —— 页面业务 ——
// 根据已添加源与目标目录，自动显示/隐藏可创建的链接类型按钮。
void UpdateLinkButtons(HWND hMain);
// 根据模式、源与目标目录，启用/禁用“开始执行”并提示不可用原因。
void UpdateCloneButtons(HWND hMain);
// 创建链接：type 0=硬链接，1=目录联接，2=符号链接。
void PgLinkRun(HWND hMain, int type);
void PgCloneRun(HWND hMain);
void PgInspectLoad(HWND hMain);
void PgInspectApply(HWND hMain);
void PgInspectOpen(HWND hMain);
void PgSettingsInstall(HWND hMain);
void PgSettingsUninstall(HWND hMain);
// 命令行静默安装/删除右键菜单：dir 为空时使用配置的安装目录。
std::wstring InstallShellExtSilent(const std::wstring& dir);
std::wstring UninstallShellExtSilent(const std::wstring& dir);
