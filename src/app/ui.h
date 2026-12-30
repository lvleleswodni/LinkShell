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
    HWND hPages[4] = {nullptr, nullptr, nullptr, nullptr};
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
void StartWorker(std::function<std::wstring()> fn);

// —— 页面辅助 ——
// 初始化各页面的组合框、列表列等。
void InitPageControls(HWND hMain);

// ListView 辅助。
void LvClear(HWND lv);
void LvAdd(HWND lv, const std::wstring& col1, const std::wstring& col2);
void LvAddCol(HWND lv, const wchar_t* text, int width, int index);
std::vector<std::wstring> LvGetSelected(HWND lv);

// —— 页面业务 ——
void PgLinkRun(HWND hMain);
void PgCloneRun(HWND hMain);
void PgInspectLoad(HWND hMain);
void PgInspectApply(HWND hMain);
void PgInspectOpen(HWND hMain);
void PgSettingsInstall(HWND hMain);
void PgSettingsUninstall(HWND hMain);
void PgSettingsRefreshPriv(HWND hMain);
