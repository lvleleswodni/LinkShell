# LinkShell 原生 Win32 软件开发实施计划

## 一、 需求总结与架构决策

### 1.1 核心目标
构建名为 **LinkShell** 的原生 Win32 C++17 软件（纯 64 位，面向 Windows 10/11 及精简版 Win10/Win11 PE），完整实现 [Link Shell Extension (LSE)](https://schinagl.priv.at/nt/hardlinkshellext/linkshellextension.html) 的全部核心功能，并提供独立现代原生 Win32 GUI 界面、命令行接口（CLI）以及可按需安装的可选 Explorer Shell 扩展。

### 1.2 关键技术决策（基于环境与用户确认）
1. **目标平台与运行库独立性**：
   - 工具链：`D:\Dev_Env\mingw64\bin`（MinGW-w64 GCC 16.2.0 `x86_64-msvcrt-posix-seh`，Thread model: `posix`）。
   - 编译目标：纯 x64，`-D_WIN32_WINNT=0x0A00`，全静态链接 `-static -static-libgcc -static-libstdc++`，系统运行时仅依赖 Windows 内置 `msvcrt.dll` 及标准系统 DLL，**零 VC++ 运行库依赖、零 `libwinpthread`/`libstdc++` 外部 DLL**，可在精简版 PE 及新装原版系统开箱即用。
2. **极小体积控制策略**：
   - 编译与链接标志严格对齐工作区规范：`g++ -std=c++17 -Os -s -static -static-libgcc -static-libstdc++ -municode -mwindows -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 -ffunction-sections -fdata-sections -Wl,--gc-sections`。
   - **禁止引入重型标准库**：不使用 `<iostream>`、`<locale>`、`<regex>`、`<filesystem>`（`libstdc++` 的 `std::filesystem` 静态链接会膨胀数百 KB），所有路径处理、长路径 `\\?\` 拼接、目录遍历与属性读写直接使用 Win32 原生宽字符 API。
   - **LZMA 资源压缩架构**：主程序 `LinkShell.exe` 直接静态编译运行（无二次落盘释放延迟），内置的可选 Explorer Shell 扩展 `LinkShellExt.dll`（以及覆盖图标/扩展资源）在构建阶段使用 `D:\1\linkshell\Cpp语言编程AI精华总结\embedded_lzma_resources\lzma\lzma.exe` 压缩为 `.lzma`（LZMA_Alone 格式），以 `RT_RCDATA` 嵌入 `LinkShell.exe`；运行时通过 `LzmaResource::ExtractRcDataToFile` 按需解压。
3. **UI 架构铁律（完全遵循 `.trae/rules/win32ui.md`）**：
   - 全部界面在 `src/app.rc` 中采用 `DIALOGEX`（DLU 单位）定义，主窗口通过 `DialogBoxParamW` 启动。
   - 使用 `SysTabControl32` + 4 个子 `DIALOGEX` 页面模板（`WS_CHILD | DS_CONTROL`、`WS_EX_CONTROLPARENT`），严禁在 `.cpp` 中手写 `CreateWindowEx` 摆控件坐标。
   - `app.rc` 首行 `#pragma code_page(65001)`（UTF-8 无 BOM），内嵌 `app.manifest`（Common-Controls v6 + `System` DPI 感知），统一字体 `FONT 9, "Microsoft YaHei UI", 400, 0, 0x1`。
   - 所有耗时操作（目录遍历、Smart Copy/Mirror/Clone/DeLorean/Smart Move、硬链接枚举）放入 `std::thread` 后台线程，通过 `PostMessageW` 通知对话框更新进度条与日志，防止界面假死。
   - 界面文案采用微软 Windows 系统中文风格：简洁、大方、专业，不使用任何表情符号。

---

## 二、 当前工作区现状分析

通过探索工作区 `d:\1\linkshell` 确认：
- 已有文档与可复用资产：
  - `D:\1\linkshell\Link Shell Extension.html`：LSE v3.9.3.5 完整官方功能说明（覆盖 Hardlink, Junction, Symbolic Link, Volume Mountpoint, Smart Copy, Smart Mirror, DeLorean Copy, Clone, Smart Move, Outer Junction Crop/Unroll/Splice, Multiple Sources, Backup Mode, Replacement/Copy Reparse Point, Link Properties, Hardlink Enumeration, Very Long Path, Subst Handling, ReFS/Third-Party FS, Remote SMB, Auto Rename, Overlay Icons, LSEConfig）。
  - `D:\1\linkshell\.trae\rules\win32ui.md`：Win32 原生 GUI 与 `build.bat` 规范。
  - `D:\1\linkshell\Cpp语言编程AI精华总结\embedded_lzma_resources\`：包含 `lzma_resource.h`、`lzma_resource.cpp`、`lzma\LzmaDec.c`、`lzma\LzmaDec.h`、`lzma\7zTypes.h`、`lzma\Compiler.h`、`lzma\Precomp.h`、`lzma\lzma.exe`。
  - `D:\1\linkshell\Cpp语言编程AI精华总结\ui_auto\Win32UiAuto.ps1`：可用于界面控件枚举与自动化验证。
- 当前目录尚无项目源码，尚未初始化 Git 仓库（成品完成后需执行 `git init` 并提交一版）。
- 编译器已验证：`D:\Dev_Env\mingw64\bin\g++.exe`（16.2.0，posix 线程模型）与 `windres.exe` 均可用。

---

## 三、 功能映射与模块划分

### 3.1 目录结构设计
```text
d:\1\linkshell\
├── build.bat                        # 主构建脚本（按规范先编 DLL + LZMA 压缩，再编主 EXE）
├── dist\                            # 最终发布产物目录（LinkShell.exe）
├── build\                           # 中间编译产物与 .lzma 压缩缓存
├── third_party\
│   └── lzma\                        # 从 Cpp语言编程AI精华总结\embedded_lzma_resources 复制的 LZMA 文件
│       ├── 7zTypes.h, Compiler.h, LzmaDec.c, LzmaDec.h, Precomp.h, lzma.exe
│       ├── lzma_resource.h, lzma_resource.cpp
├── res\
│   ├── app.ico                      # 程序多尺寸图标（程序生成或资源脚本创建）
│   └── overlay_*.ico                # 覆盖图标资源（Hardlink/Junction/Symlink，供 Shell 扩展用）
└── src\
    ├── common\                      # 核心公共层（主 EXE 与 Shell 扩展共享，无重型依赖）
    │   ├── win_path.h / .cpp        # 超长路径 \\?\ 规范化、相对路径计算、Subst/网络盘解析、文件属性/卷查询
    │   ├── link_core.h / .cpp       # 底层链接引擎：硬链接、Junction(FSCTL)、符号链接、卷挂载点、重解析点解析/替换/复制、硬链接枚举(FindFirstFileNameW)
    │   ├── tree_ops.h / .cpp        # 高级目录引擎：Smart Copy / Clone / Smart Mirror / DeLorean Copy / Smart Move、Crop/Unroll/Splice、环路检测、ADS 与 Backup Mode(SE_BACKUP/RESTORE)
    │   ├── config.h / .cpp          # 配置读写（支持注册表 HKCU/HKLM 与 PE 便携 INI 双模式、日志写入）
    │   └── privilege.h / .cpp       # 权限检测与提权（管理员状态、SeCreateSymbolicLinkPrivilege、SeBackup/RestorePrivilege、UAC ShellExecute 重启）
    ├── app\                         # 主程序 GUI + CLI
    │   ├── resource.h               # 控件与资源 ID 宏（包括 IDR_SHELL_EXT_DLL_LZMA）
    │   ├── app.manifest             # Common-Controls v6 + System DPI 感知
    │   ├── app.rc                   # UTF-8 无 BOM，#pragma code_page(65001)，所有 DIALOGEX 布局、VERSIONINFO、LZMA RCDATA
    │   ├── main.cpp                 # wWinMain 入口、CLI 分流、InitCommonControlsEx、主对话框与 4 个子页调度、后台线程与进度消息处理
    │   ├── page_handlers.cpp        # 4 个标签页业务逻辑（创建链接、克隆与智能同步、检查与属性、设置与 Shell 扩展安装/卸载）
    │   └── cli.cpp                  # 命令行模式（--help/--version/--selftest 及全部 ln 风格操作，供控制台/Shell 扩展/自动化调用）
    └── shellext\                    # 可选 Explorer Shell 扩展 DLL（编译后经 lzma.exe 压缩内嵌进主 EXE）
        ├── shellext.def             # DLL 导出表（DllGetClassObject, DllCanUnloadNow, DllRegisterServer, DllUnregisterServer）
        ├── shellext_res.h / .rc     # 属性页对话框 DIALOGEX 与覆盖图标资源
        ├── dllmain.cpp              # COM 类工厂、自注册逻辑（支持 HKCU 与 HKLM 注册）
        ├── context_menu.cpp         # IShellExtInit + IContextMenu（右键拾取/放置、拖放菜单），轻量链接直接执行，复杂目录任务拉起 LinkShell.exe CLI
        ├── prop_sheet.cpp           # IShellPropSheetExt（资源管理器文件/文件夹属性页“链接属性”标签，复用 link_core）
        └── icon_overlay.cpp         # IShellIconOverlayIdentifier（硬链接/Junction/符号链接覆盖图标）
```

### 3.2 LSE 全部功能实现清单
1. **底层链接能力（`link_core`）**：
   - **硬链接（Hardlink）**：`CreateHardLinkW`，同卷校验（包含 `QueryDosDeviceW` 解析 `subst` 虚拟盘符到真实设备路径/卷序列号），支持 ReFS 3.5+ 检测与第三方的文件系统列表配置。
   - **目录联接（Junction）**：直接构造 `REPARSE_DATA_BUFFER`（`IO_REPARSE_TAG_MOUNT_POINT`）调用 `DeviceIoControl(FSCTL_SET_REPARSE_POINT)`；支持映射网络驱动器与本地盘；自动创建目标空目录（需写权限时自动提示）。
   - **符号链接（Symbolic Link）**：调用 `CreateSymbolicLinkW`，自动尝试 `SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE`（0x2）；支持同盘自动生成**相对路径**或强制**绝对路径**两种模式；同时支持文件符号链接与目录符号链接。
   - **卷挂载点（Volume Mountpoint）**：枚举本地所有卷（`FindFirstVolumeW`/`FindNextVolumeW` + `GetVolumePathNamesForVolumeNameW` + `GetVolumeInformationW`）；通过 `SetVolumeMountPointW` / `DeleteVolumeMountPointW` 挂载与卸载。
   - **重解析点解析、替换与复制**：
     - `FSCTL_GET_REPARSE_POINT` 精确识别 `IO_REPARSE_TAG_MOUNT_POINT`（区分 Junction 与 `\\?\Volume{...}\` 挂载点）和 `IO_REPARSE_TAG_SYMLINK`（区分相对/绝对与文件/目录标志）；
     - **替换（Replacement）**：在现有 Junction/Symlink/Mountpoint 上原地更新目标（可选备份模式保留原 ACL）；
     - **复制（Copy Reparse Point）**：将现有链接复制到新位置（若为相对 Symlink 自动按配置处理路径）。
   - **自动重命名（Auto Rename）**：同目录下存在冲突时按 LSE 规则自动生成 `名称 - 硬链接.扩展名`、`名称 - 硬链接 (2).扩展名`（以及 `- 联接`、`- 符号链接`、`- 挂载点`、`- 克隆`、`- 副本`）。
   - **超长路径（Very Long Path）**：全引擎内部统一转为 `\\?\` / `\\?\UNC\` 路径格式，突破 260 字符限制，支持最高 32,767 字符。

2. **高级目录树引擎（`tree_ops`）**：
   - **多源公共锚点（Multiple Sources）**：多源输入作为统一逻辑根集合，源 A 内指向源 B 的 Junction/Symlink 自动判定为“内部链接”并在目标端同步建立关联。
   - **硬链接饱和度与关联重建**：遍历源时建立 `(VolumeSerialNumber, FileIndex64) -> 目标首次落地路径` 映射表（包含 `0xFFFFFFFF` FAT 盘特殊标记与多卷同 FileIndex 隔离），确保所有同卷硬链接（无论饱和或非饱和）在目标侧尽可能重建硬链接共享关系。
   - **外链三种策略（Crop / Unroll / Splice）**：
     - **Crop（裁剪）**：跳过指向源锚点外部的重解析点；
     - **Unroll（展开，默认）**：递归进入外部链接目标并重建到目标结构中；维护当前遍历路径栈的规范卷/文件 ID 集合以检测并打断循环引用；若外部目标中的子项包含内部链接则嵌套恢复；多次访问同一目标文件时自动建立硬链接；映射网络盘上的远端路径按 LSE 规则做盘符翻译；
     - **Splice（拼接）**：保留外部重解析点直接指向其原始外部目标（并支持挂载点复制）。
   - **Smart Copy**：拷贝结构 + 重建内链 + 重建硬链接 + 仅源较新时覆盖 + 保留空目录、文件属性、时间戳（创建/访问/写入）、备用数据流（ADS，通过 `FindFirstStreamW`/`FindNextStreamW` 或 `BackupRead`/`BackupWrite`）及稀疏属性。
   - **Clone（Hardlink Clone / Symlink Clone）**：重建目录树并将文件生成为硬链接或符号链接（混合选定文件与文件夹时同时落盘）；检查硬链接写权限前置提示。
   - **Smart Mirror**：Smart Copy + 双向对比删除目标端多余文件/目录。
   - **DeLorean Copy（三阶段增量快照）**：
     - 自动识别目标目录下已有的时间戳历史快照（如 `源名_YYYYMMDD_HHMMSS`）；
     - 无历史快照时执行 Phase 1（Smart Copy）；
     - 有历史快照时执行 Phase 2（从最新历史快照 Hardlink Clone 到新快照目录）+ Phase 3（从当前源 Smart Mirror 到新快照目录）；
     - 执行前/过程中检测硬链接计数上限（1023），接近或超限时报错中止以防备份链损坏。
   - **Smart Move**：扫描要移动/重命名的目录内所有重解析点，移动后自动修正所有内部 Junction/Symlink 指向新基址，保持外链不变；同卷使用 `MoveFileExW` 快速移动再批量修复内链，跨卷则 Smart Copy 后安全删除源。
   - **Backup Mode（备份模式）**：动态申请 `SE_BACKUP_NAME` 与 `SE_RESTORE_NAME` 特权，使用 `FILE_FLAG_BACKUP_SEMANTICS` 及 `BackupRead`/`BackupWrite` 或显式安全描述符复制（`GetFileSecurityW` / `SetFileSecurityW`）保留 ACL 与加密文件（EFS `OpenEncryptedFileRawW`）。

3. **GUI 界面设计（`app.rc` 全 `DIALOGEX` 定义）**：
   - **主对话框 `IDD_MAIN`**：尺寸约 `420 x 310` DLU，样式 `DS_SETFONT | DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX`，支持 `WS_EX_ACCEPTFILES` 拖放：
     - 顶部 `SysTabControl32`（4 个标签页：`创建链接`、`克隆与智能同步`、`链接检查与属性`、`设置与集成`）；
     - 中间标签页内容区由 4 个无边框子 `DIALOGEX` 精确对齐覆盖（置于 `HWND_TOP`，通过 `WM_CTLCOLORDLG` / `WM_CTLCOLORSTATIC` 保持原生白底一致性，按 `TCN_SELCHANGE` 切换显隐）；
     - 底部公共区：进度条（`msctls_progress32`，范围 0~1000，单入口缩放避免不满格）、当前状态文本、只读多行运行日志框（`Consolas` 或系统字体）、“取消任务”/“清空日志”/“退出”按钮。
   - **第 1 页 `IDD_PAGE_LINK`（创建链接）**：
     - 拾取源列表（`SysListView32` 展示路径与类型），支持“添加文件”、“添加文件夹”、“添加本地卷”、“移除”、“清空”，以及直接从资源管理器拖入；
     - 目标目录输入框 + “浏览”按钮 + 可选自定义链接名（单源时可用，多源时自动按原名或自动重命名）；
     - 链接类型单选组：硬链接 / 目录联接 / 符号链接 / 卷挂载点 / 替换已有链接目标 / 复制已有链接；
     - 选项复选框：同名冲突时自动重命名、符号链接优先使用相对路径；
     - 主操作按钮：“立即创建”。
   - **第 2 页 `IDD_PAGE_CLONE`（克隆与智能同步）**：
     - 源路径列表（支持多源目录/文件）与目标目录选择；
     - 操作模式单选组：硬链接克隆、符号链接克隆、智能复制 (Smart Copy)、智能镜像 (Smart Mirror)、德罗宁增量备份 (DeLorean Copy)、智能移动/重命名 (Smart Move)；
     - 外链处理组合框/单选：展开 (Unroll)、裁剪 (Crop)、拼接 (Splice)；
     - 高级选项：备份模式（保留 ACL/加密文件）、复制 NTFS 备用数据流 (ADS)、符号链接使用相对路径；
     - 主操作按钮：“开始执行”。
   - **第 3 页 `IDD_PAGE_INSPECT`（链接检查与属性）**：
     - 目标路径输入框 + “选择文件”/“选择目录”按钮（亦支持直接拖放文件或文件夹至此框）；
     - 基本属性面板：检测到的链接类型、文件系统与卷序列号、硬链接引用计数、当前状态（正常/目标缺失）；
     - 目标指向编辑框 + “浏览目标” + “修改目标” + “打开目标位置”；
     - 硬链接兄弟节点列表（`SysListView32`）：展示同卷所有硬链接路径，支持右键/按钮复制路径或删除指定硬链接副本。
   - **第 4 页 `IDD_PAGE_SETTINGS`（设置与系统集成）**：
     - 行为设置区：默认外链处理策略、默认符号链接路径模式、开启备份模式、开启操作日志（`%TEMP%\LinkShell.log`）、开启网络驱动器/SMB 支持、第三方文件系统白名单（如 `Btrfs`）、SmartMove/Shell 扩展开关；
     - 运行环境诊断区：当前权限（管理员/普通用户）、`SeCreateSymbolicLinkPrivilege` 状态、“以管理员身份重启”按钮；
     - **Explorer Shell 扩展集成区**（内嵌 LZMA 解压安装）：
       - 扩展安装路径（默认 `%LOCALAPPDATA%\LinkShell` 或自选目录）；
       - 注册作用域（当前用户 HKCU 无需管理员 / 所有用户 HKLM 需管理员）；
       - 启用组件勾选：右键上下文与拖放菜单、文件属性页“链接属性”、链接覆盖图标（硬链接/联接点/符号链接）；
       - 操作按钮：“安装 / 更新扩展”、“卸载扩展”、“重启资源管理器”（二次确认后刷新 Shell）。

4. **CLI 命令行接口（`cli.cpp`）**：
   - 无参数启动 GUI；带参数则在 `wWinMain` 最前端分流，挂接父控制台输出 UTF-8（无黑框闪现）：
   - 支持命令：
     - `--help` / `--version`
     - `--selftest`（全面自检，自动在 `%TEMP%` 创建隔离测试沙盒验证全部核心算法后清理并输出退出码 0/非 0）
     - `--hardlink <src> <dst>` / `--junction <src> <dst>` / `--symlink <src> <dst> [--abs]` / `--mount <vol> <dst>`
     - `--replace <new_target> <existing_link>` / `--copy-link <src_link> <dst>`
     - `--clone <src...> <dst> [--sym] [--crop|--unroll|--splice] [--backup]`
     - `--copy <src...> <dst> [--crop|--unroll|--splice] [--backup] [--ads]`
     - `--mirror <src...> <dst> [--crop|--unroll|--splice] [--backup]`
     - `--delorean <src> <dst> [--crop|--unroll|--splice] [--backup]`
     - `--move <src> <dst>`
     - `--enum <file>` / `--info <path>` / `--probefs <drive>`
     - `--install-ext [dir] [--hkcu|--hklm]` / `--uninstall-ext`

5. **可选 Shell 扩展 DLL（`shellext/`）**：
   - **纯静态编译无外部 DLL 依赖**：`g++ -shared -Os -s -static -static-libgcc -static-libstdc++ -Wl,--gc-sections ...`。
   - 为控制体积，Shell 扩展只包含轻量 COM 包装与 `link_core` 基础能力（直接拾取/放置单文件硬链接、目录联接、符号链接，以及属性页 `IShellPropSheetExt`、覆盖图标 `IShellIconOverlayIdentifier`）；而多选目录级长任务（Smart Copy/Clone/Mirror/DeLorean/Smart Move）直接记录/读取注册表（`HKCU\Software\LinkShell\PickedSources`）并静默拉起用户安装目录下的 `LinkShell.exe` 执行（带原生进度条）。
   - 编译后使用 `third_party\lzma\lzma.exe e build\LinkShellExt.dll build\lzma\LinkShellExt.dll.lzma`，通过 `IDR_SHELL_EXT_DLL_LZMA RCDATA "../build/lzma/LinkShellExt.dll.lzma"` 嵌入主程序。

---

## 四、 构建与验证计划

### 4.1 构建脚本（`build.bat`）
1. 第 1 步：编译 `src/common/*.cpp`、`src/shellext/*.cpp`、`src/shellext/shellext_res.rc` 链接生成 `build/LinkShellExt.dll`（`-shared -Os -s -static -static-libgcc -static-libstdc++ -Wl,--kill-at -Wl,--gc-sections`）。
2. 第 2 步：调用 `third_party\lzma\lzma.exe e build\LinkShellExt.dll build\lzma\LinkShellExt.dll.lzma` 压缩 DLL。
3. 第 3 步：用 `gcc` 编译 `third_party/lzma/LzmaDec.c`，用 `windres --codepage=65001 -O coff -i src/app.rc -o build/res.o` 编译主资源（内嵌 `app.manifest`、`app.ico`、`LinkShellExt.dll.lzma`）。
4. 第 4 步：严格按 `win32ui.md` 铁律参数编译链接 `src/app/*.cpp`、`src/common/*.cpp`、`third_party/lzma/lzma_resource.cpp`、`build/LzmaDec.o`、`build/res.o` 生成 `dist/LinkShell.exe`（并可在根目录或 `dist\` 保持唯一清晰成品）。

### 4.2 多阶段验证步骤
1. **依赖与体积检查**：
   - `objdump -p dist/LinkShell.exe | grep "DLL Name"` 及 `build/LinkShellExt.dll` 验证无 `libstdc++-6.dll`、`libgcc_s_seh-1.dll`、`libwinpthread-1.dll`、`vcruntime140.dll` 等任何外部运行库依赖，仅依赖 Windows 系统 DLL。
   - 检查 `dist/LinkShell.exe` 总体积（预期主程序 + 压缩后的完整 Shell 扩展合计约 350~600 KB 级单文件，极度精简）。
2. **核心算法自检（`--selftest`）**：
   - 在 `%TEMP%` 临时目录自动化测试：Hardlink 创建与同目录 AutoRename、硬链接枚举 `FindFirstFileNameW`（验证引用计数与兄弟路径）、Junction 创建/解析/替换/复制、File/Dir Symlink（相对与绝对）、Smart Copy（饱和/非饱和硬链接、Inner/Outer Junction 的 Crop/Unroll/Splice、环路防死锁、超长路径 `>300` 字符、ADS 备用数据流）、Hardlink Clone & Symlink Clone、Smart Mirror、DeLorean Copy（3 轮快照硬链接复用验证）、Smart Move 内链重定向、以及从 `RT_RCDATA` 解压 `LinkShellExt.dll` 并校验其 PE 头与导出函数。
3. **GUI 界面与交互自动化验证（`Win32UiAuto.ps1`）**：
   - 使用 `Cpp语言编程AI精华总结\ui_auto\Win32UiAuto.ps1` 启动 `LinkShell.exe`，检查 4 个标签页切换、控件可见性、文本读写、DPI 缩放下控件不重叠不截断、真实点击测试创建链接与检查属性，并验证退出清理与无残留进程。
   - 独立性验证：将 `dist/LinkShell.exe` 复制到一个全新空目录运行，确认脱离构建目录完全独立工作。
4. **Git 提交**：
   - 初始化仓库（`git init`），配置合理 `.gitignore`（忽略 `build/` 等中间产物，保留源代码、构建脚本、必要资产及最终发布策略），执行 `git add` 与规范中文提交 `feat: 实现兼容精简PE的原生Win32 LinkShell单文件软件`。
