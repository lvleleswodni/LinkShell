#pragma once
#include <windows.h>
#include <string>

// 命令行模式入口，返回退出码。
int RunCli(int argc, wchar_t** argv);

// CLI 输出辅助。
void CliPrint(const std::wstring& s);
void CliPrintLine(const std::wstring& s);
