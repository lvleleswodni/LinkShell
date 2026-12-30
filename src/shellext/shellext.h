#pragma once
#include <windows.h>
#include <shlobj.h>
#include <objbase.h>
#include <string>
#include <vector>

// LinkShell Shell 扩展 CLSID。
// {2B4A7C1E-5D3F-4E8B-9A2C-1F6E8D4B7A90}
static const CLSID CLSID_LinkShellExt = {
    0x2B4A7C1E, 0x5D3F, 0x4E8B, {0x9A, 0x2C, 0x1F, 0x6E, 0x8D, 0x4B, 0x7A, 0x90}};

extern HMODULE g_hModule;
extern long g_cObjCount;

// 从 IDataObject 提取选中文件路径。
std::vector<std::wstring> GetPathsFromDataObject(IDataObject* pDataObj);

// 已拾取的源（存于注册表 HKCU\Software\LinkShell\PickedSources）。
std::vector<std::wstring> GetPickedSources();
void SetPickedSources(const std::vector<std::wstring>& paths);

// 创建右键菜单扩展实例。
IUnknown* CreateLinkShellExt();
