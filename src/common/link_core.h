#pragma once
// 底层链接引擎：硬链接、目录联接(Junction)、符号链接、卷挂载点、重解析点解析/替换/复制、
// 硬链接兄弟枚举。全部基于 Win32 原生 API。
#include <windows.h>
#include <string>
#include <vector>
#include "win_path.h"

namespace ls {

// 链接类型。
enum class LinkType {
    None,          // 普通文件/目录
    Hardlink,      // 硬链接（有多个兄弟，引用计数 > 1）
    Junction,      // 目录联接
    SymlinkFile,   // 文件符号链接
    SymlinkDir,    // 目录符号链接
    MountPoint,    // 卷挂载点
};

// 操作结果：统一返回可读错误信息。
struct OpResult {
    bool ok = true;
    std::wstring error;         // 失败原因（用户可读）
    DWORD winCode = 0;          // 原始 Win32 错误码

    static OpResult Success() { return OpResult{}; }
    static OpResult Fail(const std::wstring& msg, DWORD code = GetLastError()) {
        OpResult r;
        r.ok = false;
        r.error = msg;
        r.winCode = code;
        return r;
    }
};

// 重解析点信息。
struct ReparseInfo {
    LinkType type = LinkType::None;
    std::wstring target;        // 链接目标（相对或绝对）
    std::wstring printName;     // 显示名称（可为空）
    bool relative = false;      // 符号链接是否为相对目标
    bool isDirTarget = false;   // 符号链接目标是否为目录
    DWORD refCount = 1;         // 硬链接引用计数
};

// 选项。
struct LinkOptions {
    bool autoRename = true;         // 同名冲突时自动重命名
    bool relativeSymlink = true;    // 符号链接优先使用相对路径
};

// —— 基础操作 ——
OpResult CreateHardlink(const std::wstring& src, const std::wstring& dst,
                        const LinkOptions& opt = {});
OpResult CreateJunction(const std::wstring& srcDir, const std::wstring& dstDir,
                        const LinkOptions& opt = {});
OpResult CreateSymlink(const std::wstring& src, const std::wstring& dst,
                       bool relative, const LinkOptions& opt = {});
OpResult CreateMountPoint(const std::wstring& volumeName, const std::wstring& dstDir,
                          const LinkOptions& opt = {});

// —— 重解析点解析 ——
// 判断路径是否为链接并返回类型；非链接返回 None。
LinkType ProbeLinkType(const std::wstring& path);
// 完整解析重解析点信息（含硬链接引用计数与兄弟枚举）。
OpResult GetReparseInfo(const std::wstring& path, ReparseInfo& out);

// 替换现有链接目标为 newTarget（保持链接类型）。
OpResult ReplaceLinkTarget(const std::wstring& existingLink, const std::wstring& newTarget);
// 复制现有重解析点到新位置 dst（相对符号链接按原样保留）。
OpResult CopyReparsePoint(const std::wstring& srcLink, const std::wstring& dst,
                          const LinkOptions& opt = {});

// 枚举硬链接兄弟路径（含自身）。
OpResult EnumHardlinks(const std::wstring& file, std::vector<std::wstring>& siblings);

// 删除链接（Junction/Symlink/Mountpoint 用 RemoveDirectory，硬链接用 DeleteFile 仅删该目录项）。
OpResult DeleteLink(const std::wstring& path);

// 自动重命名：若 dst 已存在，则生成 "名称 - 类型.扩展名"、"名称 - 类型 (2).扩展名"。
// kind 例如 L"硬链接" / L"目录链接" / L"符号链接" / L"克隆" / L"副本"。
std::wstring AutoRename(const std::wstring& dst, const std::wstring& kind);

// 检测文件系统是否支持硬链接（NTFS 或配置的第三方 FS）。
bool SupportsHardlink(const std::wstring& path);

// 获取某个文件/目录的硬链接引用计数（非硬链接文件为 1）。
DWORD GetHardlinkRefCount(const std::wstring& path);

} // namespace ls
