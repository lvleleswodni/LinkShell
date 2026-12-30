#pragma once
// 高级目录树引擎：Smart Copy / Clone / Smart Mirror / DeLorean Copy / Smart Move。
#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include "link_core.h"

namespace ls {

// 外链（指向源锚点外部的 Junction/Symlink）处理策略。
enum class OuterPolicy {
    Unroll,   // 展开：递归进入并重建到目标（默认）
    Crop,     // 裁剪：跳过外链
    Splice,   // 拼接：保留指向原目标的重解析点
};

// 操作模式（用于克隆）。
enum class CloneMode {
    Hardlink,   // 硬链接克隆
    Symlink,    // 符号链接克隆
};

struct TreeOptions {
    OuterPolicy outerPolicy = OuterPolicy::Unroll;
    CloneMode cloneMode = CloneMode::Hardlink;
    bool backupMode = false;      // 备份模式（保留 ACL）
    bool copyAds = true;          // 复制 NTFS 备用数据流
    bool relativeSymlink = true;  // 新建符号链接使用相对路径
};

// 进度回调：msg 为当前操作描述，fraction 为 0~1 进度。
using ProgressFn = std::function<void(const std::wstring& msg, double fraction)>;
// 取消回调：返回 true 时中止操作。
using CancelFn = std::function<bool()>;

// Smart Copy：重建目录结构与内链/硬链接关系。
OpResult SmartCopy(const std::vector<std::wstring>& sources,
                   const std::wstring& destRoot, const TreeOptions& opt,
                   ProgressFn progress = {}, CancelFn cancel = {});

// Clone：目录树克隆（硬链接或符号链接）。
OpResult CloneTree(const std::vector<std::wstring>& sources,
                   const std::wstring& destRoot, const TreeOptions& opt,
                   ProgressFn progress = {}, CancelFn cancel = {});

// Smart Mirror：Smart Copy + 删除目标端多余项。
OpResult SmartMirror(const std::vector<std::wstring>& sources,
                     const std::wstring& destRoot, const TreeOptions& opt,
                     ProgressFn progress = {}, CancelFn cancel = {});

// DeLorean Copy：增量快照备份（三阶段）。
OpResult DeLoreanCopy(const std::wstring& source, const std::wstring& destRoot,
                      const TreeOptions& opt, ProgressFn progress = {},
                      CancelFn cancel = {});

// Smart Move：移动/重命名目录并修正内部链接。
OpResult SmartMove(const std::wstring& source, const std::wstring& dest,
                   const TreeOptions& opt, ProgressFn progress = {},
                   CancelFn cancel = {});

} // namespace ls
