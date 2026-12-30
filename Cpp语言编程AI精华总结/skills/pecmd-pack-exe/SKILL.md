---
name: pecmd-pack-exe
description: Pack PECMD .wcs scripts into a standalone EXE by embedding them as the SCRIPT/101/2052 built-in resource inside a copy of PECMD.EXE. Use when asked to compile or pack a PECMD script into a runnable standalone exe, 把PECMD脚本打包编译成exe独立软件. Not for running scripts via LOAD.
---

# PECMD Script Packer（把 PECMD 脚本打包成独立 EXE）

将 PECMD 脚本（`.wcs`/`.wci`/`.wce`）与 PECMD.EXE 本体合并为一个双击即可运行的独立软件。

## 官方机制（依据 PECMD 帮助文档"内置与初始化脚本"节）

- 资源 `SCRIPT\101\2052` — EXE 启动时**自动执行该脚本并退出**，命令行参数作为脚本参数传入。这是"打包成独立软件"的标准位置。
- 资源 `SCRIPTINIT\100\2052` — 启动时先执行初始化脚本，再走正常流程（用于改 PECMD 全局行为，不用于打包单个工具）。
- 同一 EXE 可嵌多个脚本（`SCRIPT\102`、`SCRIPT\103`…），脚本内用 `LOAD #102` 调用。
- `2052` 是简体中文语言 ID，固定写死。
- Resource Hacker 非必需 — kernel32 的资源 API 三步即可完成，见 `scripts/pack-pecmd-exe.ps1`。

## 打包步骤

运行打包脚本（PowerShell 5+ 兼容，无需管理员）：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File <skill目录>\scripts\pack-pecmd-exe.ps1 `
    -PecmdExe <PECMD.EXE 路径> `
    -Script <脚本.wcs 路径> `
    [-Output <输出.exe 路径>] `
    [-Icon <图标.ico 路径>]
```

省略 `-Output` 时输出到脚本同目录、取脚本同名 `.exe`。脚本内部自动完成：复制本体 → 编码检测 → 嵌入资源 → `FindResource` 读回验证（校验字节数一致）→（若指定 `-Icon`）替换文件图标。

生成的 EXE 双击后：PECMD 启动 → 自动执行内置脚本 → 脚本 GUI（若有）弹出 → 窗口关闭后进程退出。

## 编码规则（最容易踩的坑）

| 脚本文件编码 | 处理 |
|---|---|
| UTF-8 带 BOM | 直接嵌入（PECMD 识别 BOM） |
| 首行已有 `#code=` 声明 | 直接嵌入 |
| UTF-8 无 BOM | 必须在嵌入数据前拼一行 `#code=65001\r\n`，否则 PECMD 按 ANSI(GBK) 解析，中文全部乱码 |
| ANSI/GBK | 直接嵌入 |

脚本会严格 UTF-8 解码探测自动处理上述分支，无需人工判断。

## 图标替换（-Icon 参数）

指定 `-Icon <文件.ico>` 时，脚本用纯 kernel32 API 替换生成 EXE 的文件图标（资源管理器里显示的那个），原理与 Resource Hacker 相同：

- PE 图标分两层：`RT_ICON`（类型 3，每帧位图数据）+ `RT_GROUP_ICON`（类型 14，目录，指明各帧 ID）。
- .ico 文件 = `ICONDIR`（6 字节，type 必须为 1）+ 每帧 16 字节 `ICONDIRENTRY`（宽/高/色数/保留各 1 + planes 2 + bitCount 2 + bytesInRes 4 + imageOffset 4）。
- EXE 里的组目录条目是 14 字节 `GRPICONDIRENTRY`：取 `ICONDIRENTRY` 前 12 字节 + 2 字节小端资源 ID（替换掉 4 字节 offset）。
- 脚本做法：枚举旧 `RT_GROUP_ICON`/`RT_ICON` 取得全部 ID 与语言 → 单一更新会话内先逐语言删除全部旧帧与旧组（防止资源管理器回退旧图标）→ 新帧写 `RT_ICON` ID `10000+i`、新组写旧组最小整数 ID（无旧组则 1），语言固定 2052。
- Explorer 图标有缓存：替换后若仍显示旧图标，把 EXE 改名、移动位置或重启 explorer 即可刷新——资源本身已换。
- `-Icon` 只改**文件**图标。若脚本自带 GUI，**窗口左上角**图标由 `_SUB` 行第 5 参数控制（如 `Shell32.DLL#43`，可改为 `path.ico` 或 `exe#index`），需改脚本本身。

## 验证与调试细节

- `FindResource` 查整数 ID 必须传字符串 `'#101'`——传 `'101'` 会被当作名为 "101" 的**字符串名**资源，返回 null（GET 编号资源的通用坑）。
- 读取验证用 `LoadLibraryEx(..., LOAD_LIBRARY_AS_DATAFILE=2)`，把 EXE 当数据文件加载，不执行它。
- `UpdateResource` 的 `lpName` 传 `ushort 101` 即整数 ID；`lpType` 传字符串 `'SCRIPT'`。

## 注意事项

- 修改资源后原 EXE 的数字签名失效；杀软可能误报，属正常现象。
- 更换图标用 `-Icon` 参数（见上文），无需 Resource Hacker。
- PECMD.EXE 本体直接双击只显示帮助，不执行任何脚本——必须走资源嵌入或 `LOAD` 参数。
- 打包不改变脚本行为本身（如脚本含 `KILL explorer`，运行时仍会重启桌面），打包前知会用户脚本副作用。
- 不要覆盖原始 PECMD.EXE 本体；脚本已强制输出到新文件。
