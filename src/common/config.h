#pragma once
// 配置读写（注册表 HKCU 为主，便携 INI 回退）与日志。
#include <windows.h>
#include <string>

namespace ls {

namespace Config {

// 读/写配置值（注册表 HKCU\Software\LinkShell）。
std::wstring GetString(const std::wstring& name, const std::wstring& def);
void SetString(const std::wstring& name, const std::wstring& value);
DWORD GetDword(const std::wstring& name, DWORD def);
void SetDword(const std::wstring& name, DWORD value);
bool GetBool(const std::wstring& name, bool def);
void SetBool(const std::wstring& name, bool value);

// 程序安装目录（Shell 扩展释放位置）。默认 %LOCALAPPDATA%\LinkShell。
std::wstring GetInstallDir();

} // namespace Config

namespace Log {

// 追加一行日志到 %TEMP%\LinkShell.log（含时间戳）。enabled 为 false 时静默忽略。
void Write(const std::wstring& line);
bool IsEnabled();
void SetEnabled(bool on);

} // namespace Log

} // namespace ls
