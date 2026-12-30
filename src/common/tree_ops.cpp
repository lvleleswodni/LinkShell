#include "tree_ops.h"
#include "win_path.h"
#include "privilege.h"
#include <map>
#include <algorithm>
#include <cwchar>
#include <cstdint>

namespace ls {

namespace {

struct FileKey {
    DWORD serial = 0;
    ULONGLONG index = 0;
    bool operator<(const FileKey& o) const {
        if (serial != o.serial) return serial < o.serial;
        return index < o.index;
    }
};

bool GetFileKey(const std::wstring& path, FileKey& key) {
    HANDLE h = CreateFileW(ToLongPath(path).c_str(), 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info;
    bool ok = GetFileInformationByHandle(h, &info) != FALSE;
    if (ok) {
        key.serial = info.dwVolumeSerialNumber;
        key.index = ((ULONGLONG)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    }
    CloseHandle(h);
    return ok;
}

// 判断 t 是否以 dir 为前缀（目录边界安全）。
bool IsUnderDir(const std::wstring& t, const std::wstring& dir) {
    if (dir.empty()) return false;
    if (t.size() < dir.size()) return false;
    if (_wcsnicmp(t.c_str(), dir.c_str(), dir.size()) != 0) return false;
    if (t.size() == dir.size()) return true;
    return t[dir.size()] == L'\\';
}

// 复制文件时间戳与属性。
void CopyTimes(const std::wstring& src, const std::wstring& dst) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(ToLongPath(src).c_str(), GetFileExInfoStandard, &a)) return;
    HANDLE h = CreateFileW(ToLongPath(dst).c_str(), FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        SetFileTime(h, &a.ftCreationTime, &a.ftLastAccessTime, &a.ftLastWriteTime);
        CloseHandle(h);
    }
    SetFileAttributesW(ToLongPath(dst).c_str(),
                       a.dwFileAttributes & ~FILE_ATTRIBUTE_DIRECTORY);
}

// 复制文件安全描述符（备份模式）。
void CopySecurity(const std::wstring& src, const std::wstring& dst) {
    DWORD needed = 0;
    GetFileSecurityW(ToLongPath(src).c_str(), DACL_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                       OWNER_SECURITY_INFORMATION, nullptr, 0, &needed);
    if (needed == 0) return;
    std::vector<BYTE> sd(needed);
    if (!GetFileSecurityW(ToLongPath(src).c_str(),
                          DACL_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                              OWNER_SECURITY_INFORMATION,
                          sd.data(), needed, &needed))
        return;
    SetFileSecurityW(ToLongPath(dst).c_str(),
                     DACL_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                         OWNER_SECURITY_INFORMATION,
                     sd.data());
}

// 复制备用数据流（ADS）。
void CopyAds(const std::wstring& src, const std::wstring& dst) {
    WIN32_FIND_STREAM_DATA fsd;
    HANDLE h = FindFirstStreamW(ToLongPath(src).c_str(), FindStreamInfoStandard, &fsd, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring stream = fsd.cStreamName; // 形如 ":stream:$DATA"
        if (stream == L"::$DATA") continue;    // 主数据流
        // 去掉末尾 :$DATA。
        if (stream.size() > 6 && _wcsicmp(stream.substr(stream.size() - 6).c_str(), L":$DATA") == 0)
            stream = stream.substr(0, stream.size() - 6);
        std::wstring srcStream = ToLongPath(src) + stream;
        std::wstring dstStream = ToLongPath(dst) + stream;

        HANDLE in = CreateFileW(srcStream.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (in == INVALID_HANDLE_VALUE) continue;
        HANDLE out = CreateFileW(dstStream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out != INVALID_HANDLE_VALUE) {
            char buf[64 * 1024];
            DWORD r = 0, w = 0;
            while (ReadFile(in, buf, sizeof(buf), &r, nullptr) && r > 0)
                WriteFile(out, buf, r, &w, nullptr);
            CloseHandle(out);
        }
        CloseHandle(in);
    } while (FindNextStreamW(h, &fsd));
    FindClose(h);
}

} // namespace

// 树引擎实现。
struct TreeEngine {
    std::vector<std::wstring> anchors;          // 规范化源锚点
    std::vector<std::wstring> destForAnchor;    // 每个锚点对应的目标根
    std::map<FileKey, std::wstring> hardlinkMap; // 已复制文件 -> 目标路径
    TreeOptions opt;
    ProgressFn progress;
    CancelFn cancel;
    uint64_t done = 0;
    uint64_t total = 1;
    bool cancelled = false;
    bool doClone = false;
    CloneMode cloneMode = CloneMode::Hardlink;

    void Report(const std::wstring& msg) {
        if (progress) progress(msg, (double)done / (double)total);
    }

    bool Canceled() {
        if (cancelled) return true;
        if (cancel && cancel()) {
            cancelled = true;
            return true;
        }
        return false;
    }

    // 判断 target 是否为内部链接并重定位。
    bool RelocateInner(const std::wstring& target, std::wstring& newTarget) {
        std::wstring t = MakeAbsolute(target);
        for (size_t i = 0; i < anchors.size(); ++i) {
            if (IsUnderDir(t, anchors[i])) {
                std::wstring rel;
                if (t.size() > anchors[i].size())
                    rel = t.substr(anchors[i].size() + 1);
                newTarget = rel.empty() ? destForAnchor[i] : JoinPath(destForAnchor[i], rel);
                return true;
            }
        }
        return false;
    }

    OpResult CopyFile(const std::wstring& src, const std::wstring& dst) {
        if (Canceled()) return OpResult::Fail(L"已取消", ERROR_CANCELLED);
        if (!CopyFileExW(ToLongPath(src).c_str(), ToLongPath(dst).c_str(), nullptr, nullptr,
                         nullptr, 0)) {
            DWORD err = GetLastError();
            return OpResult::Fail(L"复制文件失败: " + GetFileName(src), err);
        }
        CopyTimes(src, dst);
        if (opt.backupMode) CopySecurity(src, dst);
        if (opt.copyAds) CopyAds(src, dst);
        ++done;
        Report(L"复制 " + GetFileName(src));
        return OpResult::Success();
    }

    OpResult CopyEntry(const std::wstring& src, const std::wstring& dst, int depth);

    OpResult CopyDir(const std::wstring& src, const std::wstring& dst, int depth) {
        if (Canceled()) return OpResult::Fail(L"已取消", ERROR_CANCELLED);
        if (!CreateDirectoryRecursive(dst))
            return OpResult::Fail(L"创建目录失败: " + GetFileName(dst));

        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(ToLongPath(JoinPath(src, L"*")).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) {
            CopyTimes(src, dst);
            return OpResult::Success();
        }
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                continue;
            std::wstring s = JoinPath(src, fd.cFileName);
            std::wstring d = JoinPath(dst, fd.cFileName);
            OpResult r = CopyEntry(s, d, depth + 1);
            if (!r.ok) {
                FindClose(h);
                return r;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        CopyTimes(src, dst);
        return OpResult::Success();
    }

    // 重建重解析点（内链或外链拼接）。
    OpResult RecreateLink(const std::wstring& src, const std::wstring& dst,
                          const ReparseInfo& info, const std::wstring& newTarget) {
        if (info.type == LinkType::Junction) {
            if (!CreateDirectoryRecursive(dst))
                return OpResult::Fail(L"创建联接目录失败");
            return CreateJunction(newTarget, dst, LinkOptions{false, opt.relativeSymlink});
        }
        if (info.type == LinkType::SymlinkFile || info.type == LinkType::SymlinkDir) {
            return CreateSymlink(newTarget, dst, opt.relativeSymlink,
                                 LinkOptions{false, opt.relativeSymlink});
        }
        if (info.type == LinkType::MountPoint) {
            if (!CreateDirectoryRecursive(dst))
                return OpResult::Fail(L"创建挂载点目录失败");
            return CreateMountPoint(newTarget, dst, LinkOptions{false, opt.relativeSymlink});
        }
        return OpResult::Fail(L"未知链接类型");
    }
};

OpResult TreeEngine::CopyEntry(const std::wstring& src, const std::wstring& dst, int depth) {
    if (Canceled()) return OpResult::Fail(L"已取消", ERROR_CANCELLED);
    if (depth > 256) return OpResult::Fail(L"目录层级过深，可能存在循环链接");

    DWORD attr = GetFileAttributesW(ToLongPath(src).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES)
        return OpResult::Fail(L"无法访问: " + GetFileName(src));

    // 重解析点：链接处理。
    if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
        ReparseInfo info;
        OpResult r = GetReparseInfo(src, info);
        if (!r.ok) return r;

        if (info.type == LinkType::SymlinkFile || info.type == LinkType::SymlinkDir ||
            info.type == LinkType::Junction || info.type == LinkType::MountPoint) {
            std::wstring absTarget = info.target;
            if (info.relative)
                absTarget = MakeAbsolute(JoinPath(GetParentDir(src), info.target));

            std::wstring newTarget;
            if (RelocateInner(absTarget, newTarget)) {
                // 内部链接：重建到目标端对应位置。
                // 目录联接要求目标目录已存在；若它尚未被遍历创建，先预建空目录，
                // 后续复制到该目录时可直接复用。
                if (info.type == LinkType::Junction)
                    CreateDirectoryRecursive(newTarget);
                return RecreateLink(src, dst, info, newTarget);
            }
            // 外部链接。
            switch (opt.outerPolicy) {
            case OuterPolicy::Crop:
                return OpResult::Success(); // 跳过
            case OuterPolicy::Splice:
                return RecreateLink(src, dst, info, absTarget);
            case OuterPolicy::Unroll:
            default:
                if (info.type == LinkType::SymlinkFile) {
                    // 展开文件符号链接：复制其目标文件内容。
                    return CopyFile(absTarget, dst);
                }
                // 展开目录链接：递归复制目标内容。
                return CopyDir(absTarget, dst, depth + 1);
            }
        }
        return OpResult::Success();
    }

    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        return CopyDir(src, dst, depth);
    }

    // 克隆模式：普通文件改为硬链接或符号链接指向源。
    if (doClone) {
        if (cloneMode == CloneMode::Hardlink) {
            if (CreateHardLinkW(ToLongPath(dst).c_str(), ToLongPath(src).c_str(), nullptr)) {
                ++done;
                Report(L"硬链接 " + GetFileName(src));
                return OpResult::Success();
            }
            // 跨卷等无法创建硬链接时回退为复制。
        } else {
            OpResult sr = CreateSymlink(src, dst, opt.relativeSymlink,
                                        LinkOptions{false, opt.relativeSymlink});
            if (sr.ok) {
                ++done;
                Report(L"符号链接 " + GetFileName(src));
                return OpResult::Success();
            }
        }
    }

    // 普通文件：硬链接去重。
    FileKey key;
    if (GetFileKey(src, key)) {
        auto it = hardlinkMap.find(key);
        if (it != hardlinkMap.end()) {
            // 已有副本：创建硬链接共享。
            if (CreateHardLinkW(ToLongPath(dst).c_str(), ToLongPath(it->second).c_str(),
                                nullptr))
                return OpResult::Success();
            // 硬链接失败则回退为完整复制。
        }
    }

    OpResult r = CopyFile(src, dst);
    if (r.ok && GetFileKey(src, key)) {
        hardlinkMap[key] = dst;
    }
    return r;
}

namespace {

OpResult RunTree(const std::vector<std::wstring>& sources, const std::wstring& destRoot,
                 const TreeOptions& opt, ProgressFn progress, CancelFn cancel,
                 bool cloneMode) {
    if (sources.empty()) return OpResult::Fail(L"未指定源");
    if (!CreateDirectoryRecursive(destRoot))
        return OpResult::Fail(L"无法创建目标目录");

    TreeEngine engine;
    engine.opt = opt;
    engine.progress = progress;
    engine.cancel = cancel;
    engine.total = 1;
    engine.doClone = cloneMode;
    engine.cloneMode = opt.cloneMode;

    for (auto& s : sources) {
        if (!PathExists(s)) return OpResult::Fail(L"源不存在: " + s);
        std::wstring anchor = MakeAbsolute(s);
        engine.anchors.push_back(anchor);
        engine.destForAnchor.push_back(JoinPath(destRoot, GetFileName(anchor)));
    }

    for (size_t i = 0; i < sources.size(); ++i) {
        std::wstring src = sources[i];
        std::wstring dst = engine.destForAnchor[i];

        if (IsDirectory(src)) {
            OpResult r;
            if (cloneMode && opt.cloneMode == CloneMode::Symlink) {
                // 符号链接克隆：顶层目录直接创建为符号链接。
                if (!CreateDirectoryRecursive(dst))
                    return OpResult::Fail(L"创建目录失败");
                r = engine.CopyDir(src, dst, 0);
            } else {
                r = engine.CopyDir(src, dst, 0);
            }
            if (!r.ok) return r;
        } else if (IsFile(src)) {
            OpResult r;
            if (cloneMode && opt.cloneMode == CloneMode::Symlink) {
                r = CreateSymlink(src, dst, opt.relativeSymlink, LinkOptions{false, opt.relativeSymlink});
            } else if (cloneMode && opt.cloneMode == CloneMode::Hardlink) {
                r = CreateHardlink(src, dst, LinkOptions{false, opt.relativeSymlink});
            } else {
                r = engine.CopyEntry(src, dst, 0);
            }
            if (!r.ok) return r;
        }
    }
    return OpResult::Success();
}

// 递归删除多余项（Smart Mirror 用）。
void PruneExtras(const std::wstring& srcRoot, const std::wstring& dstRoot,
                 CancelFn cancel, bool& cancelled) {
    if (cancel && cancel()) { cancelled = true; return; }
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(ToLongPath(JoinPath(dstRoot, L"*")).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring d = JoinPath(dstRoot, fd.cFileName);
        std::wstring s = JoinPath(srcRoot, fd.cFileName);
        if (!PathExists(s)) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                RemoveDirectoryW(ToLongPath(d).c_str());
                DeleteFileW(ToLongPath(d).c_str());
            } else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                PruneExtras(s, d, cancel, cancelled);
                RemoveDirectoryW(ToLongPath(d).c_str());
            } else {
                DeleteFileW(ToLongPath(d).c_str());
            }
        } else if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                   !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsDirectory(s)) {
            PruneExtras(s, d, cancel, cancelled);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

} // namespace

OpResult SmartCopy(const std::vector<std::wstring>& sources, const std::wstring& destRoot,
                   const TreeOptions& opt, ProgressFn progress, CancelFn cancel) {
    if (opt.backupMode) EnableBackupPrivileges();
    return RunTree(sources, destRoot, opt, progress, cancel, false);
}

OpResult CloneTree(const std::vector<std::wstring>& sources, const std::wstring& destRoot,
                   const TreeOptions& opt, ProgressFn progress, CancelFn cancel) {
    return RunTree(sources, destRoot, opt, progress, cancel, true);
}

OpResult SmartMirror(const std::vector<std::wstring>& sources, const std::wstring& destRoot,
                     const TreeOptions& opt, ProgressFn progress, CancelFn cancel) {
    OpResult r = SmartCopy(sources, destRoot, opt, progress, cancel);
    if (!r.ok) return r;
    bool cancelled = false;
    for (auto& s : sources) {
        if (IsDirectory(s)) {
            PruneExtras(s, JoinPath(destRoot, GetFileName(s)), cancel, cancelled);
            if (cancelled) return OpResult::Fail(L"已取消", ERROR_CANCELLED);
        }
    }
    return OpResult::Success();
}

} // namespace ls
