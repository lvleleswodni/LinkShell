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

// 替换已有文件/链接前先移除旧目标；真实目录不在此处处理，视为冲突。
// 返回空串表示可以继续写入，否则返回错误说明。
std::wstring RemoveTargetForReplace(const std::wstring& dst) {
    DWORD a = GetFileAttributesW(ToLongPath(dst).c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return std::wstring();
    if (a & FILE_ATTRIBUTE_DIRECTORY) {
        if (a & FILE_ATTRIBUTE_REPARSE_POINT) {
            if (!RemoveDirectoryW(ToLongPath(dst).c_str()))
                return L"无法替换目标链接: " + GetFileName(dst);
            return std::wstring();
        }
        return L"目标位置存在同名目录: " + GetFileName(dst);
    }
    if (a & FILE_ATTRIBUTE_READONLY)
        SetFileAttributesW(ToLongPath(dst).c_str(), a & ~FILE_ATTRIBUTE_READONLY);
    if (!DeleteFileW(ToLongPath(dst).c_str()))
        return L"无法替换目标文件: " + GetFileName(dst);
    return std::wstring();
}

// 递归删除目标端任意项（Smart Mirror 清理多余项或解决类型冲突用）。
// 删除目录联接/符号链接时只移除链接本身，不进入其指向的位置。
std::wstring DeleteTargetTree(const std::wstring& path, ls::CancelFn cancel, bool& cancelled) {
    if (cancel && cancel()) {
        cancelled = true;
        return std::wstring();
    }
    DWORD a = GetFileAttributesW(ToLongPath(path).c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return std::wstring();
    if (a & FILE_ATTRIBUTE_DIRECTORY) {
        if (a & FILE_ATTRIBUTE_REPARSE_POINT) {
            if (!RemoveDirectoryW(ToLongPath(path).c_str()))
                return L"删除链接失败: " + path;
            return std::wstring();
        }
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(ToLongPath(JoinPath(path, L"*")).c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                std::wstring e = DeleteTargetTree(JoinPath(path, fd.cFileName), cancel, cancelled);
                if (!e.empty() || cancelled) {
                    FindClose(h);
                    return e;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        if (cancelled) return std::wstring();
        if (!RemoveDirectoryW(ToLongPath(path).c_str())) {
            SetFileAttributesW(ToLongPath(path).c_str(), FILE_ATTRIBUTE_DIRECTORY);
            if (!RemoveDirectoryW(ToLongPath(path).c_str()))
                return L"删除目录失败: " + path;
        }
        return std::wstring();
    }
    if (a & FILE_ATTRIBUTE_READONLY)
        SetFileAttributesW(ToLongPath(path).c_str(), a & ~FILE_ATTRIBUTE_READONLY);
    if (!DeleteFileW(ToLongPath(path).c_str()))
        return L"删除文件失败: " + path;
    return std::wstring();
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
    std::vector<std::wstring> anchors;          // 规范化源锚点（前 primaryCount 个为真实源）
    std::vector<std::wstring> destForAnchor;    // 每个锚点对应的目标根
    size_t primaryCount = 0;                    // 顶层源数量；其后为顶层链接解析目标别名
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
    // depth==0 为顶层源本身，不应用顶层链接别名，避免把源链接自身误判为内部链接。
    bool RelocateInner(const std::wstring& target, int depth, std::wstring& newTarget) {
        std::wstring t = TrimTrailingSlash(MakeAbsolute(target));
        for (size_t i = 0; i < anchors.size(); ++i) {
            if (i >= primaryCount && depth == 0) continue;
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
        std::wstring rm = RemoveTargetForReplace(dst);
        if (!rm.empty()) return OpResult::Fail(rm);
        if (!CopyFileExW(ToLongPath(src).c_str(), ToLongPath(dst).c_str(), nullptr, nullptr,
                         nullptr, 0)) {
            DWORD err = GetLastError();
            return OpResult::Fail(L"复制文件失败: " + GetFileName(src), err);
        }
        if (opt.backupMode) CopySecurity(src, dst);
        if (opt.copyAds) CopyAds(src, dst);
        // 放在最后：设置只读属性后不能再写入备用流或覆盖目标。
        CopyTimes(src, dst);
        ++done;
        Report(L"复制 " + GetFileName(src));
        return OpResult::Success();
    }

    OpResult CopyEntry(const std::wstring& src, const std::wstring& dst, int depth);

    OpResult CopyDir(const std::wstring& src, const std::wstring& dst, int depth) {
        if (Canceled()) return OpResult::Fail(L"已取消", ERROR_CANCELLED);
        // 目标位置若是同名文件或链接，先移除，避免写入目录联接指向的外部位置。
        DWORD da = GetFileAttributesW(ToLongPath(dst).c_str());
        if (da != INVALID_FILE_ATTRIBUTES &&
            (!(da & FILE_ATTRIBUTE_DIRECTORY) || (da & FILE_ATTRIBUTE_REPARSE_POINT))) {
            std::wstring rm = RemoveTargetForReplace(dst);
            if (!rm.empty()) return OpResult::Fail(rm);
        }
        if (!CreateDirectoryRecursive(dst))
            return OpResult::Fail(L"创建目录失败: " + GetFileName(dst));

        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(ToLongPath(JoinPath(src, L"*")).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            return OpResult::Fail(L"无法读取源目录: " + GetFileName(src), err);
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
        (void)src;
        if (info.type == LinkType::Junction || info.type == LinkType::MountPoint) {
            DWORD da = GetFileAttributesW(ToLongPath(dst).c_str());
            if (da != INVALID_FILE_ATTRIBUTES) {
                if (!(da & FILE_ATTRIBUTE_DIRECTORY) || (da & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    std::wstring rm = RemoveTargetForReplace(dst);
                    if (!rm.empty()) return OpResult::Fail(rm);
                } else {
                    return OpResult::Fail(L"目标位置存在同名目录: " + GetFileName(dst));
                }
            }
            if (!CreateDirectoryRecursive(dst))
                return OpResult::Fail(info.type == LinkType::Junction
                                          ? L"创建联接目录失败: " + GetFileName(dst)
                                          : L"创建挂载点目录失败: " + GetFileName(dst));
            if (info.type == LinkType::Junction)
                return CreateJunction(newTarget, dst, LinkOptions{false, opt.relativeSymlink});
            return CreateMountPoint(newTarget, dst, LinkOptions{false, opt.relativeSymlink});
        }
        if (info.type == LinkType::SymlinkFile || info.type == LinkType::SymlinkDir) {
            OpResult r = CreateSymlink(newTarget, dst, opt.relativeSymlink,
                                       LinkOptions{false, opt.relativeSymlink});
            if (!r.ok &&
                GetFileAttributesW(ToLongPath(dst).c_str()) != INVALID_FILE_ATTRIBUTES) {
                std::wstring rm = RemoveTargetForReplace(dst);
                if (!rm.empty()) return OpResult::Fail(rm);
                r = CreateSymlink(newTarget, dst, opt.relativeSymlink,
                                  LinkOptions{false, opt.relativeSymlink});
            }
            return r;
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
            if (RelocateInner(absTarget, depth, newTarget)) {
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
            FileKey sk, dk;
            if (GetFileKey(src, sk) && GetFileKey(dst, dk) &&
                sk.serial == dk.serial && sk.index == dk.index) {
                // 目标已经是同一文件的硬链接（重复执行），视为成功。
                ++done;
                Report(L"硬链接 " + GetFileName(src));
                return OpResult::Success();
            }
            if (GetFileAttributesW(ToLongPath(dst).c_str()) != INVALID_FILE_ATTRIBUTES) {
                std::wstring rm = RemoveTargetForReplace(dst);
                if (!rm.empty()) return OpResult::Fail(rm);
                if (CreateHardLinkW(ToLongPath(dst).c_str(), ToLongPath(src).c_str(), nullptr)) {
                    ++done;
                    Report(L"硬链接 " + GetFileName(src));
                    return OpResult::Success();
                }
            }
            // 跨卷等无法创建硬链接时回退为复制。
        } else {
            OpResult sr = CreateSymlink(src, dst, opt.relativeSymlink,
                                        LinkOptions{false, opt.relativeSymlink});
            if (!sr.ok && GetFileAttributesW(ToLongPath(dst).c_str()) != INVALID_FILE_ATTRIBUTES) {
                ReparseInfo di;
                bool same = false;
                if (GetReparseInfo(dst, di).ok &&
                    (di.type == LinkType::SymlinkFile || di.type == LinkType::SymlinkDir)) {
                    std::wstring cur = di.target;
                    if (di.relative)
                        cur = MakeAbsolute(JoinPath(GetParentDir(dst), di.target));
                    same = _wcsicmp(cur.c_str(), MakeAbsolute(src).c_str()) == 0;
                }
                if (same) {
                    ++done;
                    Report(L"符号链接 " + GetFileName(src));
                    return OpResult::Success();
                }
                std::wstring rm = RemoveTargetForReplace(dst);
                if (!rm.empty()) return OpResult::Fail(rm);
                sr = CreateSymlink(src, dst, opt.relativeSymlink,
                                   LinkOptions{false, opt.relativeSymlink});
            }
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
            std::wstring rm = RemoveTargetForReplace(dst);
            if (!rm.empty()) return OpResult::Fail(rm);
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

bool IsRealDirectoryAttr(DWORD a) {
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) &&
           !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool IsRealDirectory(const std::wstring& path) {
    return IsRealDirectoryAttr(GetFileAttributesW(ToLongPath(path).c_str()));
}

struct TreeJob {
    std::wstring destAbs;
    std::vector<std::wstring> anchors;
    std::vector<std::wstring> dests;
};

// 在任何写操作之前完成参数校验与路径规范化，避免无效请求产生副作用。
OpResult PrepareTreeJob(const std::vector<std::wstring>& sources,
                        const std::wstring& destRoot, TreeJob& job) {
    if (sources.empty()) return OpResult::Fail(L"未指定源");
    if (destRoot.empty()) return OpResult::Fail(L"未指定目标目录");
    job.destAbs = TrimTrailingSlash(MakeAbsolute(destRoot));
    for (const auto& s : sources) {
        if (s.empty()) return OpResult::Fail(L"源路径为空");
        if (!PathExists(s)) return OpResult::Fail(L"源不存在: " + s);
        std::wstring anchor = TrimTrailingSlash(MakeAbsolute(s));
        std::wstring name = GetFileName(anchor);
        if (name.empty()) return OpResult::Fail(L"不能将分区根目录作为源: " + s);
        for (const auto& a : job.anchors) {
            if (_wcsicmp(GetFileName(a).c_str(), name.c_str()) == 0)
                return OpResult::Fail(L"源名称重复，无法同时复制到同一目标目录: " + name);
        }
        std::wstring dst = JoinPath(job.destAbs, name);
        if (IsUnderDir(dst, anchor) || IsUnderDir(anchor, dst))
            return OpResult::Fail(L"目标目录不能与源目录重叠: " + anchor);
        job.anchors.push_back(anchor);
        job.dests.push_back(dst);
    }
    return OpResult::Success();
}

OpResult RunTreeJob(const TreeJob& job, const TreeOptions& opt, ProgressFn progress,
                    CancelFn cancel, bool cloneMode) {
    if (!CreateDirectoryRecursive(job.destAbs))
        return OpResult::Fail(L"无法创建目标目录: " + job.destAbs);

    TreeEngine engine;
    engine.opt = opt;
    engine.progress = progress;
    engine.cancel = cancel;
    engine.total = 1;
    engine.doClone = cloneMode;
    engine.cloneMode = opt.cloneMode;
    engine.anchors = job.anchors;
    engine.destForAnchor = job.dests;
    engine.primaryCount = job.anchors.size();
    // 顶层源若为目录链接，展开其内容时内部链接应相对该源的解析目标重定位。
    for (size_t i = 0; i < job.anchors.size(); ++i) {
        DWORD a = GetFileAttributesW(ToLongPath(job.anchors[i]).c_str());
        if (!(a & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        ReparseInfo info;
        if (!GetReparseInfo(job.anchors[i], info).ok) continue;
        if (info.type != LinkType::SymlinkDir && info.type != LinkType::Junction &&
            info.type != LinkType::MountPoint)
            continue;
        std::wstring t = info.target;
        if (info.relative)
            t = MakeAbsolute(JoinPath(GetParentDir(job.anchors[i]), info.target));
        t = TrimTrailingSlash(MakeAbsolute(t));
        if (t.empty() || !IsDirectory(t)) continue;
        bool exists = false;
        for (auto& an : engine.anchors) {
            if (_wcsicmp(an.c_str(), t.c_str()) == 0) { exists = true; break; }
        }
        if (!exists) {
            engine.anchors.push_back(t);
            engine.destForAnchor.push_back(job.dests[i]);
        }
    }

    for (size_t i = 0; i < job.anchors.size(); ++i) {
        OpResult r = engine.CopyEntry(job.anchors[i], job.dests[i], 0);
        if (!r.ok) return r;
    }
    return OpResult::Success();
}

// 递归删除目标端多余项（Smart Mirror 用）。返回空串表示成功，否则返回错误说明。
std::wstring PruneExtras(const std::wstring& srcRoot, const std::wstring& dstRoot,
                         CancelFn cancel, bool& cancelled) {
    if (cancel && cancel()) { cancelled = true; return std::wstring(); }
    if (!IsRealDirectory(dstRoot)) return std::wstring();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(ToLongPath(JoinPath(dstRoot, L"*")).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return std::wstring();
        return L"无法枚举目录: " + dstRoot;
    }
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring d = JoinPath(dstRoot, fd.cFileName);
        std::wstring s = JoinPath(srcRoot, fd.cFileName);
        if (!PathExists(s)) {
            std::wstring e = DeleteTargetTree(d, cancel, cancelled);
            if (cancelled) { FindClose(h); return std::wstring(); }
            if (!e.empty()) { FindClose(h); return e; }
        } else if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                   !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsDirectory(s)) {
            std::wstring e = PruneExtras(s, d, cancel, cancelled);
            if (cancelled) { FindClose(h); return std::wstring(); }
            if (!e.empty()) { FindClose(h); return e; }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return std::wstring();
}

// 镜像前解决源与目标的类型冲突：源为真实目录而目标不是、或源为非真实目录而目标是真实目录时，
// 先移除目标项的旧内容，避免复制阶段遇到同名目录冲突或写入目录联接指向的外部位置。
std::wstring ResolveMirrorConflicts(const std::wstring& srcRoot, const std::wstring& dstRoot,
                                    CancelFn cancel, bool& cancelled) {
    if (cancel && cancel()) { cancelled = true; return std::wstring(); }
    DWORD sa = GetFileAttributesW(ToLongPath(srcRoot).c_str());
    if (sa == INVALID_FILE_ATTRIBUTES) return std::wstring();
    DWORD da = GetFileAttributesW(ToLongPath(dstRoot).c_str());
    if (!IsRealDirectoryAttr(sa)) {
        if (IsRealDirectoryAttr(da))
            return DeleteTargetTree(dstRoot, cancel, cancelled);
        return std::wstring();
    }
    if (da != INVALID_FILE_ATTRIBUTES && !IsRealDirectoryAttr(da)) {
        std::wstring e = DeleteTargetTree(dstRoot, cancel, cancelled);
        if (!e.empty() || cancelled) return e;
        return std::wstring();
    }
    if (da == INVALID_FILE_ATTRIBUTES) return std::wstring();

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(ToLongPath(JoinPath(srcRoot, L"*")).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return std::wstring();
        return L"无法读取源目录: " + srcRoot;
    }
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring e = ResolveMirrorConflicts(JoinPath(srcRoot, fd.cFileName),
                                                JoinPath(dstRoot, fd.cFileName), cancel,
                                                cancelled);
        if (!e.empty() || cancelled) { FindClose(h); return e; }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return std::wstring();
}

} // namespace

OpResult SmartCopy(const std::vector<std::wstring>& sources, const std::wstring& destRoot,
                   const TreeOptions& opt, ProgressFn progress, CancelFn cancel) {
    if (opt.backupMode) EnableBackupPrivileges();
    TreeJob job;
    OpResult pr = PrepareTreeJob(sources, destRoot, job);
    if (!pr.ok) return pr;
    return RunTreeJob(job, opt, progress, cancel, false);
}

OpResult CloneTree(const std::vector<std::wstring>& sources, const std::wstring& destRoot,
                   const TreeOptions& opt, ProgressFn progress, CancelFn cancel) {
    TreeJob job;
    OpResult pr = PrepareTreeJob(sources, destRoot, job);
    if (!pr.ok) return pr;
    return RunTreeJob(job, opt, progress, cancel, true);
}

OpResult SmartMirror(const std::vector<std::wstring>& sources, const std::wstring& destRoot,
                     const TreeOptions& opt, ProgressFn progress, CancelFn cancel) {
    if (opt.backupMode) EnableBackupPrivileges();
    TreeJob job;
    OpResult pr = PrepareTreeJob(sources, destRoot, job);
    if (!pr.ok) return pr;

    bool cancelled = false;
    for (size_t i = 0; i < job.anchors.size(); ++i) {
        if (!IsRealDirectory(job.anchors[i])) continue;
        std::wstring e = ResolveMirrorConflicts(job.anchors[i], job.dests[i], cancel, cancelled);
        if (cancelled) return OpResult::Fail(L"已取消", ERROR_CANCELLED);
        if (!e.empty()) return OpResult::Fail(e);
    }

    OpResult r = RunTreeJob(job, opt, progress, cancel, false);
    if (!r.ok) return r;

    for (size_t i = 0; i < job.anchors.size(); ++i) {
        if (!IsRealDirectory(job.anchors[i])) continue;
        std::wstring e = PruneExtras(job.anchors[i], job.dests[i], cancel, cancelled);
        if (cancelled) return OpResult::Fail(L"已取消", ERROR_CANCELLED);
        if (!e.empty()) return OpResult::Fail(e);
    }
    return OpResult::Success();
}

} // namespace ls
