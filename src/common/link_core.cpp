#include "link_core.h"
#include <winioctl.h>
#include <vector>
#include <algorithm>

// MinGW-w64 的 winnt.h 未提供旧版 REPARSE_DATA_BUFFER 结构，这里按微软定义补齐。
typedef struct _REPARSE_DATA_BUFFER {
    ULONG  ReparseTag;
    USHORT ReparseDataLength;
    USHORT Reserved;
    union {
        struct {
            USHORT SubstituteNameOffset;
            USHORT SubstituteNameLength;
            USHORT PrintNameOffset;
            USHORT PrintNameLength;
            ULONG  Flags;
            WCHAR  PathBuffer[1];
        } SymbolicLinkReparseBuffer;
        struct {
            USHORT SubstituteNameOffset;
            USHORT SubstituteNameLength;
            USHORT PrintNameOffset;
            USHORT PrintNameLength;
            WCHAR  PathBuffer[1];
        } MountPointReparseBuffer;
        struct {
            UCHAR DataBuffer[1];
        } GenericReparseBuffer;
    } DUMMYUNIONNAME;
} REPARSE_DATA_BUFFER, *PREPARSE_DATA_BUFFER;

namespace ls {

namespace {

// 在重解析点目标中加入 \??\ 前缀（Junction / 绝对符号链接需要）。
std::wstring ToNtPath(const std::wstring& displayPath) {
    std::wstring p = ToDisplayPath(displayPath);
    std::replace(p.begin(), p.end(), L'/', L'\\');
    if (p.compare(0, 4, L"\\??\\") == 0) return p;
    if (p.compare(0, 4, L"\\\\?\\") == 0) return L"\\??\\" + p.substr(4);
    if (p.compare(0, 2, L"\\\\") == 0) return L"\\??\\UNC\\" + p.substr(2);
    return L"\\??\\" + p;
}

// 去掉 \??\ 前缀还原显示路径。
std::wstring FromNtPath(const std::wstring& nt) {
    if (nt.compare(0, 4, L"\\??\\") == 0) {
        std::wstring rest = nt.substr(4);
        if (rest.compare(0, 4, L"UNC\\") == 0) return L"\\\\" + rest.substr(4);
        return rest;
    }
    return nt;
}

// 判断是否为绝对路径（盘符、UNC 或根相对路径）。
bool IsAbsoluteFsPath(const std::wstring& p) {
    if (p.size() >= 2 && p[1] == L':') {
        wchar_t c = p[0];
        if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z')) return true;
    }
    if (p.size() >= 1 && (p[0] == L'\\' || p[0] == L'/')) return true;
    return false;
}

// 尝试在当前进程中启用 SeCreateSymbolicLinkPrivilege（令牌具备该特权时）。
bool EnableSymbolicLinkPrivilege() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
        return false;
    LUID luid{};
    bool ok = false;
    if (LookupPrivilegeValueW(nullptr, L"SeCreateSymbolicLinkPrivilege", &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), nullptr, nullptr) &&
            GetLastError() == ERROR_SUCCESS) {
            ok = true;
        }
    }
    CloseHandle(tok);
    return ok;
}

// 通过 FSCTL_SET_REPARSE_POINT 设置一个挂载点/联接类重解析点。
OpResult SetMountPointReparse(const std::wstring& linkPath, const std::wstring& target,
                              bool isSymlink, bool relative) {
    std::wstring subName;
    std::wstring printName;
    if (relative) {
        subName = target;
        printName = target;
    } else {
        subName = ToNtPath(target);
        printName = ToDisplayPath(target);
    }

    std::wstring sub = subName;
    std::wstring print = printName;
    // 以字符计数（不含结尾空字符，Windows 内部为 UTF-16 字节）。
    USHORT subBytes = (USHORT)(sub.size() * sizeof(wchar_t));
    USHORT printBytes = (USHORT)(print.size() * sizeof(wchar_t));

    // 重解析数据缓冲区总长度 = 头部与路径字段偏移 + 两段路径（含各一个结尾空字符）。
    size_t pathBytes = (sub.size() + print.size() + 2) * sizeof(wchar_t);
    size_t bufSize = (isSymlink ? 20 : 16) + pathBytes;
    std::vector<BYTE> buf(bufSize, 0);
    auto* rdb = reinterpret_cast<PREPARSE_DATA_BUFFER>(buf.data());
    rdb->ReparseTag = isSymlink ? IO_REPARSE_TAG_SYMLINK : IO_REPARSE_TAG_MOUNT_POINT;
    rdb->ReparseDataLength = (USHORT)(subBytes + printBytes + (isSymlink ? 16 : 12));
    rdb->Reserved = 0;

    auto& mp = rdb->MountPointReparseBuffer;
    mp.SubstituteNameOffset = 0;
    mp.SubstituteNameLength = subBytes;
    mp.PrintNameOffset = subBytes + sizeof(wchar_t);
    mp.PrintNameLength = printBytes;
    if (isSymlink) {
        rdb->SymbolicLinkReparseBuffer.Flags = relative ? SYMLINK_FLAG_RELATIVE : 0;
    }
    wchar_t* p = isSymlink ? rdb->SymbolicLinkReparseBuffer.PathBuffer
                           : rdb->MountPointReparseBuffer.PathBuffer;
    memcpy(p, sub.c_str(), subBytes);
    p[subBytes / sizeof(wchar_t)] = L'\0';
    memcpy(p + subBytes / sizeof(wchar_t) + 1, print.c_str(), printBytes);

    // 资源管理器等进程可能正打开着该目录，必须完整共享，否则会因共享冲突无法修改。
    HANDLE h = CreateFileW(ToLongPath(linkPath).c_str(), GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        return OpResult::Fail(L"无法打开链接位置以写入重解析点", err);
    }

    DWORD returned = 0;
    BOOL ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf.data(),
                              (DWORD)bufSize, nullptr, 0, &returned, nullptr);
    DWORD err = GetLastError();
    CloseHandle(h);
    if (!ok)
        return OpResult::Fail(L"设置重解析点失败（需要目标卷为 NTFS 且具备相应权限）", err);
    return OpResult::Success();
}

// 直接覆盖重解析点失败时，先改名旧链接再在原位重建新链接，最后删除旧链接。
OpResult RecreateLinkWithTarget(const std::wstring& linkAbs, const ReparseInfo& info,
                                const std::wstring& resolvedTarget,
                                const std::wstring& linkTarget) {
    if (info.type != LinkType::Junction && info.type != LinkType::SymlinkFile &&
        info.type != LinkType::SymlinkDir)
        return OpResult::Fail(L"不支持的链接类型");

    std::wstring oldPath;
    for (int i = 0; i < 1000; ++i) {
        std::wstring suffix = i == 0 ? L".linkshell-old"
                                     : L".linkshell-old" + std::to_wstring(i + 1);
        std::wstring candidate = linkAbs + suffix;
        if (!PathExists(candidate)) {
            oldPath = candidate;
            break;
        }
    }
    if (oldPath.empty()) return OpResult::Fail(L"无法生成临时链接名");

    if (!MoveFileExW(ToLongPath(linkAbs).c_str(), ToLongPath(oldPath).c_str(), 0)) {
        DWORD err = GetLastError();
        return OpResult::Fail(L"无法重命名原链接", err);
    }

    auto restoreOld = [&]() {
        MoveFileExW(ToLongPath(oldPath).c_str(), ToLongPath(linkAbs).c_str(), 0);
    };

    OpResult createResult;
    if (info.type == LinkType::Junction) {
        if (!CreateDirectoryW(ToLongPath(linkAbs).c_str(), nullptr)) {
            DWORD err = GetLastError();
            restoreOld();
            return OpResult::Fail(L"创建新目录联接失败", err);
        }
        createResult = SetMountPointReparse(linkAbs, resolvedTarget, false, false);
        if (!createResult.ok) {
            RemoveDirectoryW(ToLongPath(linkAbs).c_str());
            restoreOld();
            return createResult;
        }
    } else {
        DWORD flags = (info.type == LinkType::SymlinkDir) ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
        flags |= SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
        if (!CreateSymbolicLinkW(ToLongPath(linkAbs).c_str(), ToLongPath(linkTarget).c_str(),
                                 flags)) {
            DWORD err = GetLastError();
            if (err == ERROR_PRIVILEGE_NOT_HELD && EnableSymbolicLinkPrivilege()) {
                if (CreateSymbolicLinkW(ToLongPath(linkAbs).c_str(),
                                        ToLongPath(linkTarget).c_str(), flags)) {
                    err = 0;
                } else {
                    err = GetLastError();
                }
            }
            if (err != 0) {
                restoreOld();
                return OpResult::Fail(L"创建新符号链接失败", err);
            }
        }
    }
    // 旧链接只删除链接本身，不会影响目标目录内容。
    if (!RemoveDirectoryW(ToLongPath(oldPath).c_str()))
        DeleteFileW(ToLongPath(oldPath).c_str());
    return OpResult::Success();
}

} // namespace

LinkType ProbeLinkType(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(ToLongPath(path).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return LinkType::None;
    if (!(attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        // 非重解析点：若是文件且引用计数 > 1 则为硬链接。
        if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            return GetHardlinkRefCount(path) > 1 ? LinkType::Hardlink : LinkType::None;
        }
        return LinkType::None;
    }

    // 打开重解析点读取 tag。
    HANDLE h = CreateFileW(ToLongPath(path).c_str(), 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return LinkType::None;

    BYTE buf[sizeof(REPARSE_DATA_BUFFER) + MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
    DWORD returned = 0;
    if (!DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0, buf, sizeof(buf),
                         &returned, nullptr)) {
        CloseHandle(h);
        return LinkType::None;
    }
    CloseHandle(h);

    auto* rdb = reinterpret_cast<PREPARSE_DATA_BUFFER>(buf);
    switch (rdb->ReparseTag) {
    case IO_REPARSE_TAG_MOUNT_POINT: {
        // 若目标是 \??\Volume{...} 则为卷挂载点，否则为 Junction。
        auto& m = rdb->MountPointReparseBuffer;
        std::wstring sub(m.PathBuffer + m.SubstituteNameOffset / sizeof(wchar_t),
                         m.SubstituteNameLength / sizeof(wchar_t));
        if (sub.compare(0, 11, L"\\??\\Volume{") == 0) return LinkType::MountPoint;
        return LinkType::Junction;
    }
    case IO_REPARSE_TAG_SYMLINK: {
        // 符号链接类型由链接本身的目录属性决定，目标缺失时也不能误判为文件链接。
        return (attr & FILE_ATTRIBUTE_DIRECTORY) ? LinkType::SymlinkDir
                                                 : LinkType::SymlinkFile;
    }
    default:
        return LinkType::None;
    }
    return LinkType::None;
}

OpResult GetReparseInfo(const std::wstring& path, ReparseInfo& out) {
    out = ReparseInfo{};
    DWORD attr = GetFileAttributesW(ToLongPath(path).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES)
        return OpResult::Fail(L"路径不存在");
    bool isDir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;

    if (!(attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        if (!isDir) {
            out.refCount = GetHardlinkRefCount(path);
            out.type = out.refCount > 1 ? LinkType::Hardlink : LinkType::None;
        } else {
            out.refCount = 1;
        }
        return OpResult::Success();
    }

    HANDLE h = CreateFileW(ToLongPath(path).c_str(), 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return OpResult::Fail(L"无法打开重解析点");

    BYTE buf[sizeof(REPARSE_DATA_BUFFER) + MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
    DWORD returned = 0;
    if (!DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0, buf, sizeof(buf),
                         &returned, nullptr)) {
        DWORD err = GetLastError();
        CloseHandle(h);
        return OpResult::Fail(L"读取重解析点失败", err);
    }
    CloseHandle(h);

    auto* rdb = reinterpret_cast<PREPARSE_DATA_BUFFER>(buf);
    if (rdb->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) {
        auto& m = rdb->MountPointReparseBuffer;
        std::wstring sub(m.PathBuffer + m.SubstituteNameOffset / sizeof(wchar_t),
                         m.SubstituteNameLength / sizeof(wchar_t));
        if (sub.compare(0, 11, L"\\??\\Volume{") == 0) {
            out.type = LinkType::MountPoint;
            out.target = sub.substr(4); // 去掉 \?? 前缀
        } else {
            out.type = LinkType::Junction;
            out.target = FromNtPath(sub);
        }
        std::wstring print(m.PathBuffer + m.PrintNameOffset / sizeof(wchar_t),
                           m.PrintNameLength / sizeof(wchar_t));
        out.printName = print;
        out.relative = false;
    } else if (rdb->ReparseTag == IO_REPARSE_TAG_SYMLINK) {
        auto& s = rdb->SymbolicLinkReparseBuffer;
        std::wstring sub(s.PathBuffer + s.SubstituteNameOffset / sizeof(wchar_t),
                         s.SubstituteNameLength / sizeof(wchar_t));
        out.relative = (s.Flags & SYMLINK_FLAG_RELATIVE) != 0;
        out.target = out.relative ? sub : FromNtPath(sub);
        // 符号链接类型由链接本身的目录属性决定，目标缺失时也保持类型正确。
        out.type = isDir ? LinkType::SymlinkDir : LinkType::SymlinkFile;
        std::wstring print(s.PathBuffer + s.PrintNameOffset / sizeof(wchar_t),
                           s.PrintNameLength / sizeof(wchar_t));
        out.printName = print;
    } else {
        return OpResult::Fail(L"未知的重解析点类型");
    }
    out.refCount = isDir ? 1 : GetHardlinkRefCount(path);
    return OpResult::Success();
}

OpResult CreateHardlink(const std::wstring& src, const std::wstring& dst,
                        const LinkOptions& opt) {
    if (!IsFile(src)) return OpResult::Fail(L"硬链接源必须是文件");
    std::wstring target = dst;
    if (PathExists(target) && opt.autoRename) target = AutoRename(dst, L"硬链接");

    if (!CreateHardLinkW(ToLongPath(target).c_str(), ToLongPath(src).c_str(), nullptr)) {
        DWORD err = GetLastError();
        return OpResult::Fail(L"创建硬链接失败（源与目标必须在同一 NTFS 卷）", err);
    }
    return OpResult::Success();
}

OpResult CreateJunction(const std::wstring& srcDir, const std::wstring& dstDir,
                        const LinkOptions& opt) {
    // 目录联接的重解析点目标必须是绝对路径，相对路径需先按当前目录解析。
    std::wstring srcAbs = TrimTrailingSlash(MakeAbsolute(srcDir));
    if (!IsDirectory(srcAbs)) return OpResult::Fail(L"目录联接源必须是目录");
    std::wstring dstAbs = TrimTrailingSlash(MakeAbsolute(dstDir));
    std::wstring target = dstAbs;
    if (PathExists(target) && opt.autoRename) target = AutoRename(dstAbs, L"目录链接");

    if (!CreateDirectoryW(ToLongPath(target).c_str(), nullptr)) {
        DWORD err = GetLastError();
        if (err != ERROR_ALREADY_EXISTS)
            return OpResult::Fail(L"创建联接目录失败", err);
    }
    return SetMountPointReparse(target, srcAbs, false, false);
}

OpResult CreateSymlink(const std::wstring& src, const std::wstring& dst,
                       bool relative, const LinkOptions& opt) {
    bool srcDir = IsDirectory(src);
    std::wstring target = dst;
    if (PathExists(target) && opt.autoRename) target = AutoRename(dst, L"符号链接");

    std::wstring linkTarget = src;
    if (relative) {
        linkTarget = MakeRelativePath(GetParentDir(target), src);
    }

    DWORD flags = 0;
    if (srcDir) flags |= SYMBOLIC_LINK_FLAG_DIRECTORY;
    flags |= SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;

    if (CreateSymbolicLinkW(ToLongPath(target).c_str(), ToLongPath(linkTarget).c_str(),
                            flags)) {
        return OpResult::Success();
    }
    DWORD err = GetLastError();
    if (err == ERROR_PRIVILEGE_NOT_HELD && EnableSymbolicLinkPrivilege()) {
        if (CreateSymbolicLinkW(ToLongPath(target).c_str(), ToLongPath(linkTarget).c_str(),
                                flags)) {
            return OpResult::Success();
        }
        err = GetLastError();
    }
    return OpResult::Fail(L"创建符号链接失败（可能需要以管理员身份运行）", err);
}

OpResult CreateMountPoint(const std::wstring& volumeName, const std::wstring& dstDir,
                          const LinkOptions& opt) {
    std::wstring target = dstDir;
    if (PathExists(target) && opt.autoRename) target = AutoRename(dstDir, L"挂载点");
    if (!CreateDirectoryW(ToLongPath(target).c_str(), nullptr)) {
        DWORD err = GetLastError();
        if (err != ERROR_ALREADY_EXISTS)
            return OpResult::Fail(L"创建挂载点目录失败", err);
    }
    std::wstring v = volumeName;
    if (v.empty() || v.back() != L'\\') v += L'\\';
    if (!SetVolumeMountPointW(ToLongPath(target).c_str(), v.c_str())) {
        DWORD err = GetLastError();
        return OpResult::Fail(L"挂载卷失败（需要管理员权限）", err);
    }
    return OpResult::Success();
}

OpResult ReplaceLinkTarget(const std::wstring& existingLink, const std::wstring& newTarget) {
    ReparseInfo info;
    OpResult r = GetReparseInfo(existingLink, info);
    if (!r.ok) return r;
    if (info.type == LinkType::None || info.type == LinkType::Hardlink)
        return OpResult::Fail(L"目标不是可编辑的链接");

    if (info.type == LinkType::MountPoint) {
        // 卷挂载点：删除后重新挂载。
        if (!DeleteVolumeMountPointW(ToLongPath(existingLink).c_str())) {
            DWORD err = GetLastError();
            return OpResult::Fail(L"删除原卷挂载点失败", err);
        }
        std::wstring v = newTarget;
        if (v.empty() || v.back() != L'\\') v += L'\\';
        if (!SetVolumeMountPointW(ToLongPath(existingLink).c_str(), v.c_str())) {
            DWORD err = GetLastError();
            return OpResult::Fail(L"重新挂载卷失败", err);
        }
        return OpResult::Success();
    }

    bool isSymlink = (info.type == LinkType::SymlinkFile || info.type == LinkType::SymlinkDir);
    if (newTarget.empty()) return OpResult::Fail(L"目标路径不能为空");
    std::wstring linkAbs = TrimTrailingSlash(MakeAbsolute(existingLink));
    std::wstring parent = GetParentDir(linkAbs);
    // 界面/命令行输入的相对目标按链接所在目录解析，而不是按进程当前目录解析。
    std::wstring resolved = newTarget;
    if (!IsAbsoluteFsPath(resolved)) resolved = JoinPath(parent, resolved);
    resolved = TrimTrailingSlash(MakeAbsolute(resolved));
    bool writeRelative = isSymlink && info.relative;
    std::wstring linkTarget = resolved;
    if (writeRelative) {
        linkTarget = MakeRelativePath(parent, resolved);
        // 跨卷无法生成相对路径时，改按绝对符号链接写入。
        if (IsAbsoluteFsPath(linkTarget)) writeRelative = false;
    }
    OpResult direct = SetMountPointReparse(linkAbs, linkTarget, isSymlink, writeRelative);
    if (direct.ok) return direct;
    // 个别环境不允许直接覆盖重解析点，改为改名重建。
    OpResult fallback = RecreateLinkWithTarget(linkAbs, info, resolved, linkTarget);
    return fallback.ok ? fallback : direct;
}

OpResult CopyReparsePoint(const std::wstring& srcLink, const std::wstring& dst,
                          const LinkOptions& opt) {
    ReparseInfo info;
    OpResult r = GetReparseInfo(srcLink, info);
    if (!r.ok) return r;
    if (info.type == LinkType::None || info.type == LinkType::Hardlink)
        return OpResult::Fail(L"源不是可复制的链接");

    std::wstring target = dst;
    if (PathExists(target) && opt.autoRename) target = AutoRename(dst, L"副本");

    switch (info.type) {
    case LinkType::Junction:
        return CreateJunction(info.target, target, opt);
    case LinkType::SymlinkFile:
    case LinkType::SymlinkDir: {
        // 相对链接保存的是相对源链接父目录的路径；复制后需按该目录解析出原目标。
        std::wstring linkTarget = info.target;
        if (info.relative) {
            std::wstring srcAbs = TrimTrailingSlash(MakeAbsolute(srcLink));
            linkTarget = MakeAbsolute(JoinPath(GetParentDir(srcAbs), info.target));
        }
        return CreateSymlink(linkTarget, target, info.relative, opt);
    }
    case LinkType::MountPoint:
        return CreateMountPoint(info.target, target, opt);
    default:
        return OpResult::Fail(L"不支持的链接类型");
    }
}

OpResult EnumHardlinks(const std::wstring& file, std::vector<std::wstring>& siblings) {
    siblings.clear();
    std::wstring lp = ToLongPath(file);
    wchar_t buf[MAX_PATH * 4];
    DWORD len = MAX_PATH * 4;
    HANDLE h = FindFirstFileNameW(lp.c_str(), 0, &len, buf);
    if (h == INVALID_HANDLE_VALUE)
        return OpResult::Fail(L"枚举硬链接失败");

    // FindFirstFileNameW 返回的是卷内相对路径（如 \1\linkshell\... 或 \Device\...），
    // 显示前需还原为带盘符的完整路径。
    std::wstring abs = TrimTrailingSlash(MakeAbsolute(file));
    auto displayLinkPath = [&](const wchar_t* raw) -> std::wstring {
        std::wstring p = ToDisplayPath(raw);
        if (abs.size() < 2 || abs[1] != L':') return p;
        std::wstring drive = abs.substr(0, 2);
        wchar_t dev[MAX_PATH + 1] = {0};
        if (QueryDosDeviceW(drive.c_str(), dev, MAX_PATH)) {
            std::wstring d = dev;
            if (!d.empty() && p.size() >= d.size() &&
                _wcsnicmp(p.c_str(), d.c_str(), d.size()) == 0)
                return drive + p.substr(d.size());
        }
        if (!p.empty() && p[0] == L'\\' && (p.size() < 2 || p[1] != L'\\') &&
            p.compare(0, 8, L"\\Device\\") != 0)
            return drive + p;
        return p;
    };

    siblings.push_back(displayLinkPath(buf));
    len = MAX_PATH * 4;
    while (FindNextFileNameW(h, &len, buf)) {
        siblings.push_back(displayLinkPath(buf));
        len = MAX_PATH * 4;
    }
    FindClose(h);
    return OpResult::Success();
}

OpResult DeleteLink(const std::wstring& path) {
    LinkType t = ProbeLinkType(path);
    if (t == LinkType::None) return OpResult::Fail(L"路径不存在或不是链接");
    BOOL ok;
    if (t == LinkType::Hardlink || t == LinkType::SymlinkFile) {
        ok = DeleteFileW(ToLongPath(path).c_str());
    } else {
        ok = RemoveDirectoryW(ToLongPath(path).c_str());
    }
    if (!ok) {
        DWORD err = GetLastError();
        return OpResult::Fail(L"删除链接失败", err);
    }
    return OpResult::Success();
}

std::wstring AutoRename(const std::wstring& dst, const std::wstring& kind) {
    if (!PathExists(dst)) return dst;
    std::wstring base = StripExtension(dst);
    std::wstring ext = GetExtension(dst);
    for (int i = 0; i < 10000; ++i) {
        std::wstring candidate;
        if (i == 0)
            candidate = base + L" - " + kind + ext;
        else
            candidate = base + L" - " + kind + L" (" + std::to_wstring(i + 1) + L")" + ext;
        if (!PathExists(candidate)) return candidate;
    }
    return dst;
}

bool SupportsHardlink(const std::wstring& path) {
    std::wstring fs = GetFileSystemName(path);
    if (_wcsicmp(fs.c_str(), L"NTFS") == 0) return true;
    if (_wcsicmp(fs.c_str(), L"ReFS") == 0) return true;
    return false;
}

DWORD GetHardlinkRefCount(const std::wstring& path) {
    HANDLE h = CreateFileW(ToLongPath(path).c_str(), 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 1;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD count = 1;
    if (GetFileInformationByHandle(h, &info)) count = info.nNumberOfLinks;
    CloseHandle(h);
    return count;
}

} // namespace ls
