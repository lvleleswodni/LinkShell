#pragma once
// 超长路径与路径工具：统一转为 \\?\ 前缀，突破 260 字符限制。
// 全部使用 Win32 原生宽字符 API，不引入 <filesystem>。
#include <windows.h>
#include <string>
#include <vector>

namespace ls {

// 将普通路径转换为 \\?\ 长路径（目录与文件均可）。已带前缀或为 UNC 时正确处理。
std::wstring ToLongPath(const std::wstring& path);
// 将 \\?\ 长路径还原为可显示路径。
std::wstring ToDisplayPath(const std::wstring& path);

// 去掉结尾反斜杠（保留盘符根目录的单个反斜杠）。
std::wstring TrimTrailingSlash(const std::wstring& path);
// 取父目录（返回不带结尾反斜杠）。根目录返回空。
std::wstring GetParentDir(const std::wstring& path);
// 取文件名（不含目录）。
std::wstring GetFileName(const std::wstring& path);
// 合并目录与文件名/子路径。
std::wstring JoinPath(const std::wstring& dir, const std::wstring& name);
// 取扩展名（含点，小写），无扩展名返回空。
std::wstring GetExtension(const std::wstring& path);
// 去掉扩展名。
std::wstring StripExtension(const std::wstring& path);

// 判断路径是否存在。
bool PathExists(const std::wstring& path);
// 判断是否为目录（不跟随最终符号链接，使用 GetFileAttributes）。
bool IsDirectory(const std::wstring& path);
// 判断是否为文件。
bool IsFile(const std::wstring& path);

// 取该路径所在卷的序列号（NTFS/FAT 通用）。失败返回 false。
bool GetVolumeSerial(const std::wstring& path, DWORD* serial);
// 取卷文件系统名（NTFS/ReFS/FAT32 等）。
std::wstring GetFileSystemName(const std::wstring& path);
// 判断两个路径是否位于同一逻辑卷（解析 subst 与挂载点后再比较卷序列号）。
bool IsSameVolume(const std::wstring& a, const std::wstring& b);

// 解析 subst 虚拟盘符到真实路径（例如 X: -> D:\dir）。非 subst 返回原路径。
std::wstring ResolveSubst(const std::wstring& path);
// 将路径规范化为绝对路径（含盘符）。失败返回原值。
std::wstring MakeAbsolute(const std::wstring& path);

// 生成 fromDir 到 targetPath 的相对路径（用于相对符号链接）。跨卷返回绝对路径。
std::wstring MakeRelativePath(const std::wstring& fromDir, const std::wstring& targetPath);

// 枚举本地卷的卷设备名（\\?\Volume{GUID}\）。
std::vector<std::wstring> EnumVolumes();
// 取卷设备名对应的挂载点（盘符或目录挂载点），取不到返回空。
std::wstring GetVolumeMountPoint(const std::wstring& volumeName);

// 创建目录（含多级），返回是否成功（已存在也视为成功）。
bool CreateDirectoryRecursive(const std::wstring& path);

} // namespace ls
