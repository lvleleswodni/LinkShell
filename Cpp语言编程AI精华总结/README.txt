Windows 桌面开发通用参考资产说明
============================================================
整理日期：2026-12-26

一、说明
------------------------------------------------------------
1. 本文件夹收集跨项目可复用的 Windows 开发脚本、规范、构建模板与模式说明，供以后制作新的 Windows 软件时交给 AI 或开发者直接参考、复制和借用。
2. 本文件夹只保留通用技术资产，不包含任何具体软件的业务代码、业务文档、控件 ID 对照表、专用素材或制作流程。
3. 本文件夹为独立副本，所有脚本都做了参数化或去项目化处理；其中的示例文件名、目录名、公司名和版本号均为占位示例，复用时按实际项目修改。
4. 不包含二进制素材（图标 app.ico、外部工具 exe/dll、模板文件等），需要时请用自己的素材按示例格式放置。
5. 所有 PowerShell 脚本均保存为 UTF-8（带 BOM）编码，Windows PowerShell 5.1 可直接执行。

二、目录总览
------------------------------------------------------------
reusable_assets\
├─ README.txt                                    本说明文件
├─ ui_auto\                                      Windows 桌面软件界面自动化与 Win32 开发规范
│   ├─ Win32UiAuto.ps1                           外部 Win32 界面自动化脚本库
│   ├─ Win32UiAuto使用说明.md                    脚本库函数说明、操作流程与限制
│   ├─ Win32界面开发踩坑与规范.md                原生 Win32 GUI 开发通用规范与踩坑总结
│   └─ Windows界面自动化测试.md                  给 AI 的界面自动化测试通用守则
├─ single_exe_pattern\                           单文件内嵌资源 EXE 通用模式与模板
│   ├─ pack_res_archive.ps1                      把若干目录打包为 RESPACK1 内嵌归档
│   ├─ publish.ps1                               把构建产物复制为最终发布文件名
│   ├─ Makefile.example                          MinGW-w64 原生 Win32 项目编译模板
│   ├─ app_resources.example.h                   资源 ID 示例
│   ├─ app_resources.example.rc                  资源脚本示例（图标、RCDATA、中文版本信息）
│   └─ 单文件内嵌资源与外部工具模式.md           整体方案、格式说明、C++ 实现要点与验证方法
└─ skills\
    └─ pecmd-pack-exe\                           把 PECMD 脚本打包成独立 EXE 的通用技能
        ├─ SKILL.md
        └─ scripts\pack-pecmd-exe.ps1

三、ui_auto\ —— 界面自动化与 Win32 开发规范
------------------------------------------------------------
1. Win32UiAuto.ps1
   纯 Win32 API 的外部进程界面自动化脚本库，不依赖 Selenium、Appium 等第三方框架，可操作任意使用标准 Win32 控件的 Windows 桌面软件。

   使用方式（PowerShell）：
     . "C:\路径\Win32UiAuto.ps1"

   主要函数：
     启动与查找：Start-UiApp、Get-UiMainWindow、Wait-UiWindow、Wait-UiDialog、
                 Wait-UiProcessExit、Stop-UiProcess
     控件操作：  Get-UiControls、Get-UiControl、Get-UiControlText、Set-UiControlText、
                 Invoke-UiButton、Send-UiCommand、Set-UiComboSelection
     弹窗与关闭：Get-UiDialogContent、Close-UiWindow

   使用前提：
   （1）脚本本身为 UTF-8 BOM，供 Windows PowerShell 5.1 正确解析中文。
   （2）执行自动化脚本的 PowerShell 与目标程序必须权限级别一致（同为普通用户或同为管理员）。
   （3）操作未知软件时先 Get-UiControls 枚举 Id/ClassName/Text/Visible，不要猜控件 ID。
   （4）需要截图或屏幕坐标点击时，自动化脚本进程需先声明 DPI 感知，否则高缩放下坐标会错位。
   （5）测试结束关闭主窗口并确认进程退出，清理测试产生的临时文件。

2. Win32UiAuto使用说明.md
   函数参数表、快速开始示例、操作未知软件的标准流程、常见问题与限制。

3. Win32界面开发踩坑与规范.md
   原生 Win32 GUI 开发通用规范与 14 个常见坑：高 DPI 感知与缩放、窗口尺寸为 0、windres 中文版本信息乱码、多尺寸图标、GUI 子系统不弹黑框、PowerShell 与 cmd 对 GUI 子系统的等待行为、批处理编码、外部工具无窗口调用与管道死锁、只读多行编辑框配色、多标签页控件管理、字体与等宽对齐、内嵌资源释放与启动白屏、发布脚本编码、耗时任务不冻结界面，以及新增/修改界面的标准步骤。

4. Windows界面自动化测试.md
   面向 AI 的测试守则：功能验证优先命令行、界面验证用 Win32UiAuto、图形子系统同步等待规则、权限与编码要求、弹窗处理、测试结束清理与测试产物存放要求。

四、single_exe_pattern\ —— 单文件内嵌资源 EXE 模式
------------------------------------------------------------
目标：把模板、外部工具、图标等全部编进一个 EXE，不附带任何外部文件，运行时按需释放到临时目录并在退出时清理。

1. pack_res_archive.ps1
   把 RootDir 下指定的相对子目录打包为归档文件，供 RCDATA 资源内嵌。
   用法：
     powershell -NoProfile -ExecutionPolicy Bypass -File pack_res_archive.ps1 `
         -RootDir . -IncludeDir assets,templates,tools -OutFile build\payload.pack
   归档格式：8 字节魔数 RESPACK1 + uint32 条目数 + 每条 [uint16 路径长度][UTF-8 相对路径][uint32 数据长度][原始数据]。

2. publish.ps1
   通用发布复制脚本，参数：-SourceExe 构建产物、-OutputExe 最终文件名、可选 -RemoveSource 删除中间产物。
   用法：
     powershell -NoProfile -ExecutionPolicy Bypass -File publish.ps1 `
         -SourceExe build\App.exe -OutputExe dist\MyTool.exe -RemoveSource

3. Makefile.example
   MinGW-w64 编译模板：-std=c++17、-municode、-mwindows -static；资源编译带 windres -c 65001；链接 comctl32/comdlg32/gdi32/shell32/shlwapi/ole32/uuid；all 目标调用 publish.ps1。复制为 Makefile 后按项目修改文件名与编译器路径。

4. app_resources.example.h / app_resources.example.rc
   资源脚本示例：多尺寸图标、RCDATA 归档与外部工具、中文 VERSIONINFO（080404b0 / Translation 0x804, 1200）。复制为 src\app_resources.h 与 src\app_resources.rc 后按实际资源文件名修改路径。

5. 单文件内嵌资源与外部工具模式.md
   完整模式说明：总体流程、RESPACK1 格式、C++ 侧读取资源与释放到 %TEMP%\<应用名>_<进程ID> 的要点、路径安全校验、递归清理与异常路径清理、避免启动时同步解压导致首帧白框、CreateProcessW 无窗口执行并捕获输出的关键步骤（含管道继承与关闭写端）、构建发布要点、自包含性验证方法。

五、skills\pecmd-pack-exe\ —— PECMD 脚本打包技能
------------------------------------------------------------
把 PECMD 脚本（.wcs/.wci/.wce）作为 SCRIPT\101\2052 资源嵌入一份 PECMD.EXE 副本，生成双击即可运行的独立 EXE；支持指定脚本、输出路径和替换图标。与任何具体业务无关，属于通用小工具打包方案。
   SKILL.md                    机制说明与使用步骤
   scripts\pack-pecmd-exe.ps1  实际打包脚本（PowerShell 5+，无需管理员）

六、快速复用建议
------------------------------------------------------------
1. 给新的 Windows 桌面软件编写界面自动化测试：
   复制 ui_auto\ 整个目录，dot-source Win32UiAuto.ps1，按使用说明枚举控件并操作；同时遵守 Windows界面自动化测试.md。
2. 新写原生 Win32 界面：
   先读 ui_auto\Win32界面开发踩坑与规范.md，按其中的 DPI、字体、Tab 页、资源、后台线程规范组织代码。
3. 做绿色单文件 EXE：
   复制 single_exe_pattern\ 的脚本与模板，参考 单文件内嵌资源与外部工具模式.md 实现资源归档、释放和清理。
4. 打包 PECMD 脚本：
   直接使用 skills\pecmd-pack-exe\scripts\pack-pecmd-exe.ps1。

七、注意事项
------------------------------------------------------------
1. 复用前把示例中的文件名、目录名、公司名、版本号、资源 ID 全部改成实际项目值。
2. 示例中的二进制文件（app.ico、payload.pack、tool.exe 等）并不存在，需要按项目准备；资源脚本中的路径按 .rc 所在目录解析。
3. 所有新建或修改的 PowerShell 脚本保持 UTF-8 BOM；含中文的 .rc 文件保持 UTF-8 且编译命令带 -c 65001。
4. 测试脚本与测试产物放在系统临时目录，测试结束清理，不要在目标项目目录中留下临时文件。
5. 涉及管理员权限、系统级资源（虚拟设备、受保护目录、服务等）的自动化测试，应从普通交互式终端运行；部分编辑器沙箱环境可能限制系统调用或看不到新挂载的设备。
