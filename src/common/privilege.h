#pragma once
// 权限检测与提权。
#include <windows.h>
#include <string>

namespace ls {

// 是否以管理员身份运行。
bool IsElevated();

// 是否具备创建符号链接的特权（SeCreateSymbolicLinkPrivilege）。
bool HasSymbolicLinkPrivilege();

// 是否具备备份/恢复特权（SE_BACKUP_NAME / SE_RESTORE_NAME）。
bool HasBackupPrivileges();

// 临时启用备份/恢复特权（用于 Backup Mode），返回是否成功。
bool EnableBackupPrivileges();

// 以管理员身份重新启动当前进程（等待用户确认 UAC）。成功返回 true 且当前进程应退出。
bool RelaunchAsAdmin(HWND hParent, const std::wstring& args);

// 刷新资源管理器（Shell 扩展注册后生效）。
void RestartExplorer();

} // namespace ls
