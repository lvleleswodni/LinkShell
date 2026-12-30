# 原生 Win32 界面开发踩坑与规范（通用参考）

本文档总结使用 C++17 与原生 Win32 API（无 MFC、无 Qt、无对话框资源）开发 Windows 桌面小工具时的通用经验与规范，供新项目或后续 AI 直接参考，避免重复踩坑。

## 一、推荐技术栈

| 项目 | 建议 |
| --- | --- |
| 语言与界面 | C++17 + 原生 Win32 API，界面全部由代码创建控件 |
| 编译器 | MinGW-w64（`g++`、`windres`、`mingw32-make`），也可换 MSVC |
| 子系统 | 图形子系统（`-mwindows`），双击启动无黑框；命令行输出由程序自行挂接父控制台 |
| 入口 | `wWinMain`：有命令行参数走命令行分支，无参数启动图形界面 |
| 界面代码组织 | 控件 ID 宏、`InitControls`、`SwitchTab`、各功能处理函数、`WndProc`、`GetCliHelpText` 集中管理 |
| 资源 | `app_resources.rc`、`app_resources.h`、`app.manifest`、多尺寸 `app.ico` |
| 构建发布 | `Makefile` 编译，`publish.ps1` 复制为最终发布文件名 |
| 分发形态 | 单文件 EXE：把模板、工具、图标等以 RCDATA 资源编入，运行时释放到按进程 ID 隔离的临时目录，退出时清理 |

## 二、必须遵守的通用规则（速查）

1. 所有坐标与尺寸都用 `ScaleDpi(数值, dpi)` 包裹，设计值按 96 DPI 书写。
2. 资源脚本（`.rc`）保持 UTF-8 编码，编译时必须带 `windres -c 65001`，版本信息保留中文块。
3. 链接保持 `-mwindows -municode`，不得改成控制台子系统；命令行功能在 `wWinMain` 最前面分流。
4. 界面文案参考微软 Windows 系统中文风格：简洁、大方、专业，不使用表情符号。
5. 原始素材/模板目录视为只读，运行时的修改只发生在临时释放目录中。
6. 所有 `.ps1` 脚本保存为 UTF-8 BOM；测试用临时脚本与测试产物放在系统临时目录，测试结束清理。
7. 增删或调整控件 ID 后，同步更新自动化测试说明中的控件 ID 对照表。
8. 内嵌资源的释放与清理必须成对出现，并保证程序异常退出后可通过下次启动或系统临时目录清理回收。
9. 需要管理员权限才能完成的操作，要在界面或说明中提前告知，并在失败时给出可读的错误信息。

## 三、踩坑记录与正确做法

### 坑 1：界面文字发虚、模糊

**现象**：高分屏上窗口和文字整体被系统拉伸，边缘发虚。

**原因**：程序未声明高 DPI 感知，Windows 对窗口做位图缩放。

**正确做法**：两处同时做，缺一不可。

- `app.manifest` 声明 DPI 感知，并随资源一起编译进 EXE：
  ```xml
  <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
  <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2, PerMonitor</dpiAwareness>
  ```
- `wWinMain` 启动图形界面前动态调用（兼容旧系统）：
  ```cpp
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  ```

### 坑 2：窗口被压成窄白条、控件尺寸为 0

**现象**：窗口极小或只剩一条白块，控件看不见。

**原因**：窗口句柄尚未创建时就调用 `GetDpiForWindow(NULL)`，返回 0；`MulDiv(值, 0, 96)` 把全部尺寸算成 0。

**正确做法**：统一封装 DPI 获取函数，只对有效句柄调用 `GetDpiForWindow`，否则回退屏幕 DC，再兜底 96：

```cpp
int GetDpiForHwndCompat(HWND hWnd) {
    if (hWnd != NULL) {
        int dpi = GetDpiForWindow(hWnd);
        if (dpi > 0) return dpi;
    }
    HDC hdc = GetDC(hWnd);   // hWnd 为空时取屏幕 DC
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(hWnd, hdc);
    return dpi > 0 ? dpi : 96;
}

inline int ScaleDpi(int value, int dpi) {
    return MulDiv(value, dpi, 96);
}
```

窗口外框尺寸与显示顺序也要注意：

- 用 `AdjustWindowRectEx`（不是 `AdjustWindowRect`）按客户区尺寸换算外框，再计算居中坐标；屏幕坐标为负时兜底 20。
- 创建窗口后用 `SetWindowPos(..., SWP_NOZORDER | SWP_FRAMECHANGED)` 再校准一次尺寸，然后 `ShowWindow(hMainWnd, SW_SHOWNORMAL)`，不要直接用 `nCmdShow` 透传。
- 混合 DPI 多显示器场景下，如需在窗口跨屏后重新布局，应处理 `WM_DPICHANGED`。

### 坑 3：文件属性里的版本信息中文乱码

**现象**：资源管理器“属性 → 详细信息”中公司名、描述等中文变成乱码。

**原因**：`windres` 未指定输入编码，默认按本地 ANSI 代码页解析 UTF-8 的 `.rc` 文件，多字节中文被拆坏。不要用改成英文语言块来绕过，那会丢失中文版本信息。

**正确做法**：

- `.rc` 文件保存为 UTF-8，版本信息保留中文块：
  ```rc
  BLOCK "080404b0"
  BEGIN
      VALUE "CompanyName", "示例公司"
      VALUE "FileDescription", "示例应用"
  END
  BLOCK "VarFileInfo"
  BEGIN
      VALUE "Translation", 0x804, 1200
  END
  ```
- `Makefile` 编译资源固定带编码参数，并先进入 `.rc` 所在目录（资源里的相对路径以该目录为基准）：
  ```make
  cd $(SRC_DIR) && $(WINDRES) -c 65001 -i app_resources.rc -o ../$(RES_OBJ) -O coff
  ```

### 坑 4：程序图标像素太低、发糊

**现象**：任务栏和桌面上的图标被拉伸，边缘模糊。

**原因**：`app.ico` 只有低分辨率单尺寸，系统放大显示。

**正确做法**：

- 图标内包含 256、64、48、40、32、24、20、16 多尺寸。
- 注册窗口类时大图标和小图标都要设置：
  ```cpp
  wcex.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
  wcex.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON),
                                   IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
  ```

### 坑 5：启动图形界面时弹出黑色 cmd 窗口

**现象**：双击 EXE 时先闪出或常驻一个黑色控制台窗口。

**原因**：为了让命令行模式能输出内容，把链接改成了控制台子系统，结果图形界面必然带控制台。

**正确做法**：保持 `-mwindows` 图形子系统，命令行输出由程序自己解决：

- `CliOutput::Init`：标准输出句柄有效时（重定向、管道、批处理）直接使用；无效时调用 `AttachConsole(ATTACH_PARENT_PROCESS)` 挂接父控制台；仍无效则用 `CreateFileW(L"CONOUT$", ...)` 打开控制台；只关闭自己打开的句柄。
- 写输出：字符设备用 `WriteConsoleW`（避免中文乱码）；文件、管道、重定向用 `WriteFile` 写 UTF-8。
- 命令行分支必须在 `wWinMain` 最前面判断，不创建任何窗口，执行完直接返回退出码。

### 坑 6：命令行执行后“不退出”、退出码不更新

**现象**：在 PowerShell 中 `& ".\app.exe" --help` 后马上返回，输出还没出来，`$LASTEXITCODE` 也不对；在 cmd 交互窗口调用后提示符不刷新、需要按一次回车。

**原因**：图形子系统程序的系统行为，不是程序没退出：交互式 cmd 和 PowerShell 命令行不会等待 GUI 子系统程序结束。

**正确做法**（调用与测试时必须遵守）：

- PowerShell 同步执行并看输出：
  ```powershell
  [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
  & ".\app.exe" --version | Out-Host
  $LASTEXITCODE
  ```
- PowerShell 只取退出码（输出同时写日志）：
  ```powershell
  Start-Process -FilePath ".\app.exe" -ArgumentList @("build", "--input", "D:\in.dat", "--log", "D:\run.log") -Wait -PassThru
  ```
- cmd 交互窗口在命令前加 `cmd /c`；批处理文件里直接调用会自动等待并设置 `ERRORLEVEL`。
- 调用前先 `cd /d` 进入软件目录，PowerShell 中相对路径必须加 `.\`，带引号的路径必须用 `&`。
- 管道输出中文前先设置 `[Console]::OutputEncoding = [System.Text.Encoding]::UTF8`，避免乱码。

### 坑 7：测试批处理中文乱码或解析失败

**现象**：临时 `.bat` 里的中文路径与提示变成乱码，命令解析出错。

**原因**：cmd 按本地代码页（GBK）读取批处理，UTF-8 + LF 的批处理会被错误解析。

**正确做法**：临时测试批处理使用 ASCII 内容 + CRLF 换行，放到系统临时目录，测试完删除；工作区中长期保留的 `.ps1` 脚本使用 UTF-8 BOM（Windows PowerShell 5.1 才能正确识别中文）。

### 坑 8：调用外部工具时闪黑框或读不到输出

**现象**：界面里执行外部命令行工具时弹出黑框，或者拿不到工具输出、进程结束不了。

**原因**：`CreateProcessW` 未隐藏窗口、未重定向标准句柄，或没有先关闭父进程的写端导致读管道卡住。

**正确做法**：封装统一的“无窗口执行并捕获输出”函数（如 `RunProcessWithOutput`）：

- `STARTUPINFOW` 设置 `STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES`，`wShowWindow = SW_HIDE`；
- `CreateProcessW` 标志带 `CREATE_NO_WINDOW`，`bInheritHandles = TRUE`；
- 创建管道后 `SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0)`，父进程立即 `CloseHandle(hWritePipe)`，再循环 `ReadFile` 到 EOF；
- 结束后 `WaitForSingleObject` + `GetExitCodeProcess` 取真实退出码；
- 外部工具的中文输出按 `CP_ACP` 解码，或显式设置工具输出编码；
- 给子进程传参时记得对路径加双引号并处理末尾反斜杠转义。

### 坑 9：多行只读文本框背景发灰、文字发灰

**现象**：只读多行 `EDIT` 默认用系统灰色背景，和界面不协调。

**正确做法**：

- 创建样式：`WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_LEFT`，配合 `WS_EX_CLIENTEDGE`。
- 在 `WndProc` 的 `WM_CTLCOLORSTATIC` 中单独处理该句柄，返回白色画刷：
  ```cpp
  if ((HWND)lParam == g_hHelpEdit) {
      HDC hdc = (HDC)wParam;
      SetBkColor(hdc, RGB(255, 255, 255));
      SetTextColor(hdc, RGB(30, 30, 30));
      return (LRESULT)GetStockObject(WHITE_BRUSH);
  }
  ```
- 多行文本使用 `\r\n` 换行；可编辑多行编辑框样式为 `WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN | ES_LEFT`，其中 `ES_WANTRETURN` 不能省，否则编辑框内回车无法换行。

### 坑 10：多标签页控件显示错乱

**现象**：切换选项卡后旧页控件残留、新页控件不显示，或控件被 Tab 标签头遮住。

**正确做法**：

- 所有页内控件都创建在主窗口 `hWnd` 上，不要创建在 Tab 控件上；创建时不带 `WS_VISIBLE`，由 `SwitchTab` 用 `ShowWindow` 统一控制显隐。
- 页内控件坐标是主窗口客户区绝对坐标，纵向从约 42～45 像素开始，给 Tab 标签头部留空间；每个坐标都用 `ScaleDpi` 包裹。
- 新页控件必须加入对应的页控件集合，并在 `SwitchTab` 的显示/隐藏列表中登记，否则切页后不会隐藏。
- 顶层 Tab 控件样式带 `WS_CLIPSIBLINGS`，尺寸要能包住所有页内容。
- 切页用 `WM_NOTIFY` 中的 `TCN_SELCHANGE` 通知，不要自己处理鼠标点击。
- 自动化测试时跨进程发送 `WM_NOTIFY` 不一定生效，可改用鼠标点击标签：先用 `TCM_GETITEMRECT`（消息号 `0x130A`）取标签屏幕矩形，再发送/模拟点击。

### 坑 11：字体字号与等宽对齐

**正确做法**：

```cpp
NONCLIENTMETRICSW ncm = { sizeof(NONCLIENTMETRICSW) };
SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
wcscpy_s(ncm.lfMessageFont.lfFaceName, L"Microsoft YaHei UI");
ncm.lfMessageFont.lfHeight = -ScaleDpi(12, dpi);
g_hFontUi = CreateFontIndirectW(&ncm.lfMessageFont);
g_hFontMono = CreateFontW(-ScaleDpi(12, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
```

- 界面统一字体 `Microsoft YaHei UI`，字号同样按 DPI 缩放。
- 配置/代码编辑框单独使用 `Consolas` 等宽字体，便于对齐。
- 控件创建完成后统一 `WM_SETFONT`，不要每个控件重复写；字体对象在 `WM_DESTROY` 里 `DeleteObject`。
- 读取文本文件时去掉 UTF-8 BOM、统一换行再放进编辑框；保存时再按目标格式换行和编码写回。

### 坑 12：内嵌资源释放、清理与启动白屏

**说明**：工具和模板都可编译进 EXE，运行时释放到 `%TEMP%\<应用名>_<进程ID>`，退出时清理。

**正确做法**：

- 每次启动使用按进程 ID 隔离的临时目录，避免多个实例互相覆盖。
- GUI 初始化时检查释放结果，失败时明确提示，后续功能按钮要检查“是否就绪”标志。
- 程序退出在 `WM_DESTROY` 中依次调用各管理器的 `Cleanup()` 清理临时目录；对清理失败容错，不要阻塞退出。
- 操作模板只能针对释放出的临时目录，绝不能写入程序目录或原始只读素材目录。
- 如果模板数量多、体积大，不要在 `WM_CREATE` 中同步解压完再显示窗口：冷启动、杀毒软件扫描或磁盘繁忙时首帧会非常慢，用户可能看到白框或控件残缺。可先创建并显示窗口，再通过定时器/投递消息执行初始化，或在界面显示“正在初始化…”状态；必要时退出时检查并清理上次残留的临时目录。
- 修改原始模板后，让构建过程自动重新生成内嵌归档，不要手工维护多份拷贝。

### 坑 13：发布脚本与文件编码

**正确做法**：

- 发布脚本保存为 UTF-8 BOM；最终 EXE 命名清晰，发布后可按需删除中间产物，避免根目录残留多个 exe 造成混淆。
- 发布目录中不要混入测试脚本、日志和临时文件。
- 若项目需要长期跟踪发布产物，可在 `.gitignore` 中忽略 `*.exe` 再对最终文件名加 `!` 例外。

### 坑 14：耗时任务冻结界面

**正确做法**：

- 耗时任务放入工作线程（如 `std::thread`），线程内只做业务逻辑与文件/进程操作。
- 工作线程不要直接操作窗口或弹 `MessageBoxW`；通过 `PostMessageW` 投递自定义消息，把进度和完成结果交回 UI 线程更新进度条、恢复按钮、弹提示框。
- 用全局“正在工作”标志防止重入，任务期间 `EnableWindow` 禁用触发按钮；进度条用 `SendMessageW(hProg, PBM_SETPOS, ...)` 更新。
- `WM_CLOSE` 中若任务正在进行，先弹确认框，用户取消则不关闭窗口；关闭窗口前先请求取消或等待线程安全收尾。

## 四、新增/修改界面的通用步骤

1. 先阅读现有界面代码：控件 ID 宏区、`InitControls`、`SwitchTab`、`WndProc`、相关功能处理函数，确认要改的位置。
2. 新增控件的写法模板（坐标一律用 `ScaleDpi`，不带 `WS_VISIBLE`）：
   ```cpp
   HWND hLabel = CreateWindowExW(0, L"STATIC", L"输入路径：", WS_CHILD | SS_LEFT,
       ScaleDpi(24, dpi), ScaleDpi(45, dpi), ScaleDpi(200, dpi), ScaleDpi(20, dpi),
       hWnd, NULL, g_hInstance, NULL);
   HWND hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
       ScaleDpi(24, dpi), ScaleDpi(68, dpi), ScaleDpi(600, dpi), ScaleDpi(24, dpi),
       hWnd, (HMENU)IDC_T1_EDIT_PATH, g_hInstance, NULL);
   g_tab1Controls = { hLabel, hEdit };   // 必须登记，SwitchTab 才会控制显隐
   ```
3. 新控件 ID 按页分组连续编号（第 N 页用 `1Nxx`），并同步更新自动化测试说明里的控件 ID 对照表。
4. 界面文案、帮助文本等中文内容直接写在源码字符串中（源文件为 UTF-8），不要在 `.rc` 里放界面文本。
5. 编译（以 MinGW-w64 为例）：
   ```bash
   /path/to/mingw64/bin/mingw32-make.exe
   ```
6. 验证：
   - 确认新 EXE 的修改时间晚于被修改的源文件；
   - 命令行冒烟测试（PowerShell）：
     ```powershell
     [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
     & ".\app.exe" --version | Out-Host
     & ".\app.exe" --help | Out-Host
     ```
   - 界面验证用 `Win32UiAuto.ps1`，按 `Win32UiAuto使用说明.md` 启动程序、枚举控件、读写文字，测完关闭主窗口、确认进程退出并清理临时文件。
   - 单文件程序验证自包含性时，把最终 EXE 单独复制到一个空的临时目录（可临时改名）运行一遍，确认不依赖原项目目录中的任何文件。
7. 测试通过后提交 Git，提交信息用中文并带 `feat(ui):`、`fix(gui):`、`docs(ui):` 等前缀。
