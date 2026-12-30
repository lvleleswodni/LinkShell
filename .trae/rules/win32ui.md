# Win32 极简原生 GUI 开发

你正在为一个需要**纯正 Windows 原生界面、绿色单文件、体积几百 KB、兼容精简版 Windows PE** 的项目编写 C++ 代码。
**严禁使用**：Dear ImGui、Qt、MFC、WTL、Electron、WebView2、.NET。
**严禁使用**：在 `.cpp` 中调用 `CreateWindowEx` 手搓按钮/输入框/标签等子控件并手算像素坐标。

---

## 一、 架构与布局铁律（防错位、防空白）

1. **必须使用 `.rc` 资源文件 + `DIALOGEX` 对话框模板**：
   - 全部界面布局必须在 `app.rc` 中用 `DIALOGEX` 定义（使用 DLU 对话框单位，自动跟随系统 DPI 缩放）。
   - 主窗口必须通过 `DialogBoxParamW` 启动（非必要不自建 `WNDCLASSEX` 主循环）。
   - 默认使用固定大小对话框（`DS_MODALFRAME | WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX`），不要随意加 `WS_THICKFRAME` 允许用户拖拽缩放，除非用户明确要求。如果必须支持缩放，必须在 `WM_SIZE` 中使用 `BeginDeferWindowPos` / `DeferWindowPos` / `EndDeferWindowPos` 统一重排，严禁靠感觉估算。

2. **防乱码与编码铁律**：
   - 所有源码（`.cpp`、`.h`、`.rc`、`.manifest`）必须保存为 **UTF-8（无 BOM 或带 BOM 均可，但 `.rc` 必须配 code_page）**。
   - `app.rc` 第一行必须写：`#pragma code_page(65001)`。
   - 所有 Win32 API 一律使用宽字符版本（`W` 后缀，如 `SetDlgItemTextW`、`GetDlgItemTextW`、`MessageBoxW`、`wWinMain`），字符串字面量一律加 `L"..."`。

3. **防 Win95 丑陋外观与防高分屏糊/错位铁律**：
   - 必须提供 `app.manifest` 并在 `app.rc` 中通过 `1 24 "app.manifest"` 内嵌。
   - `app.manifest` 中必须声明 `Microsoft.Windows.Common-Controls` v6.0.0.0（开启现代 Win10/Win11 控件样式）。
   - `app.manifest` 中必须声明 `<dpiAwareness>System</dpiAwareness>` 和 `<dpiAware>true</dpiAware>`，由系统按主屏 DPI 一次性自动缩放 DLU，彻底杜绝控件错位。
   - 对话框字体统一使用：`FONT 9, "Microsoft YaHei UI", 400, 0, 0x1`。
   - 控件 DLU 尺寸留足余量：普通按钮高度固定 `14`~`16`，单行输入框高度固定 `14`，复选框/静态文本高度至少 `10`~`12`，水平间距至少 `6`~`8`，上下间距至少 `6`，防止中文字符被截断或重叠。

4. **防界面空白与假死铁律**：
   - 入口 `wWinMain` 第一步必须调用 `InitCommonControlsEx`，并包含用到的类（如 `ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES`，用到列表/进度条时补 `ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS`）。
   - `WM_INITDIALOG` 必须 `return TRUE;`。
   - 任何耗时操作（文件扫描、注册表遍历、命令执行、网络请求、Sleep）**绝对禁止**在 `WM_INITDIALOG` 或 `WM_COMMAND` 中同步执行，必须放入 `std::thread` 后台线程，完成后通过 `PostMessageW(hDlg, WM_APP + 1, ...)` 通知主线程更新 UI。

---

2. ## 二、 编译与单文件体积铁律（MinGW-w64）

   1. **工具链固定为 MinGW-w64（g++ + windres）**，禁止混用 MSVC 参数。
   2. **必须提供 `build.bat`，内容照抄下面这份，不要自行改写参数**：

   ```bat
   @echo off
   setlocal
   
   rem 1) 编译资源（.rc -> .o），代码页必须与源码一致
   windres --codepage=65001 -O coff -i app.rc -o res.o
   if errorlevel 1 goto :err
   
   rem 2) 编译链接，静态链接、去符号、按需裁剪
   g++ -std=c++17 -Os -s -static -static-libgcc -static-libstdc++ ^
       -municode -mwindows ^
       -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 ^
       -ffunction-sections -fdata-sections -Wl,--gc-sections ^
       main.cpp res.o -o app.exe ^
       -lcomctl32 -lcomdlg32 -lgdi32 -luser32 -lshell32 -ladvapi32 -lole32 -luuid
   if errorlevel 1 goto :err
   
   echo [OK] app.exe
   exit /b 0
   
   :err
   echo [FAIL] 编译或链接失败，把以上完整报错原文贴给用户，禁止猜测修改
   exit /b 1
   ```

   1. 关键参数解释（改动前必须理解，禁止随意增删）：
      - `-s`：strip 调试符号，体积直接减半。
      - `-static -static-libgcc -static-libstdc++`：静态链接运行时，保证单文件、无 DLL 依赖，可在 PE 下运行。
      - `-municode -mwindows`：支持 `wWinMain` 宽字符入口，并链接为 GUI 子系统（不弹控制台窗口）。
      - `-D_WIN32_WINNT=0x0A00`：声明目标系统为 Win10，才能用 `GetDpiForWindow` 等新 API。 若用户要求兼容 Win7 PE，改为 `0x0601`，且禁止直接用 `GetDpiForWindow`（需 `GetProcAddress` 动态加载）。
      - `-ffunction-sections -fdata-sections -Wl,--gc-sections`：裁掉未用代码，体积可再小 30%。
      - `-Os`：体积优先优化。禁止改成 `-O3`。
   2. 产物验收标准：`app.exe` 应为单文件、无外部依赖、体积在 80~200 KB 之间。 若明显超出（例如 > 1 MB），检查是否误引了 `-lstdc++` 动态库、是否漏了 `-s`、是否引入了 `iostream` / `locale` 等重型标准库头文件（应改用 `<cstdio>`、Win32 API）。
   3. std::thread 前置检查：编译前执行 `g++ -v 2>&1 | findstr "Thread model"`， 结果必须是 `posix`。若输出 `win32` 线程模型，`std::thread` 会链接失败或直接抛异常， 此时必须改用 `CreateThread` / `_beginthreadex`，并在 `build.bat` 里加 `-lpthread`（posix 模型）。
   4. 修改代码后必须在终端真实执行 `build.bat`，确认输出 `[OK] app.exe` 后才算完成； 只要出现错误，先原样读错误信息定位，禁止连续多次盲改试探。
   5. `app.rc` 编码要求：保存为 UTF-8（不要 BOM），首行保留 `#pragma code_page(65001)`。 若 `windres` 报语法错误，优先检查中文是否被存成了 GBK。

   

---

## 三、 标准骨架模板（新建项目必须直接以此为基础扩展）

### 1. `resource.h`

```c
#pragma once
#define IDD_MAIN        101
#define IDC_STATIC      -1
#define IDC_BTN_RUN     1001
#define IDC_EDIT_LOG    1002
```

### 2. `app.manifest`

```xml
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity version="1.0.0.0" processorArchitecture="*" name="Win32Tool" type="win32"/>
  <dependency>
    <dependentAssembly>
      <assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls"
        version="6.0.0.0" processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
    </dependentAssembly>
  </dependency>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true</dpiAware>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">System</dpiAwareness>
    </windowsSettings>
  </application>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
    </application>
  </compatibility>
</assembly>
```

### 3. `app.rc`

```rc
#pragma code_page(65001)
#include <windows.h>
#include "resource.h"

1 24 "app.manifest"

IDD_MAIN DIALOGEX 0, 0, 260, 160
STYLE DS_SETFONT | DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX
CAPTION "工具标题"
FONT 9, "Microsoft YaHei UI", 400, 0, 0x1
BEGIN
    EDITTEXT        IDC_EDIT_LOG, 10, 10, 240, 118, ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL | WS_TABSTOP
    DEFPUSHBUTTON   "执行(&R)", IDC_BTN_RUN, 142, 136, 52, 14, WS_TABSTOP
    PUSHBUTTON      "退出(&Q)", IDCANCEL, 198, 136, 52, 14, WS_TABSTOP
END
```

### 4. `main.cpp`

```cpp
#include <windows.h>
#include <commctrl.h>
#include <string>
#include "resource.h"

#define WM_APP_DONE (WM_APP + 1)

static INT_PTR CALLBACK DlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_INITDIALOG:
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BTN_RUN:
            return TRUE;
        case IDCANCEL:
            EndDialog(hDlg, 0);
            return TRUE;
        }
        break;

    case WM_APP_DONE:
        return TRUE;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);
    return (int)DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_MAIN), nullptr, DlgProc, 0);
}
```

---

## 四、 排错铁律（禁止瞎猜死循环）

1. **禁止漫无目的地修改逻辑来赌运气**。遇到异常先按以下顺序排查：
   - 窗口打不开/闪退：`DialogBoxParamW` 返回 `-1` 通常是 `.rc` 资源未链接进 exe、控件类名未调 `InitCommonControlsEx` 初始化，或 `app.manifest` XML 语法错误。调用 `GetLastError()` 排查，不要盲改代码。
   - 中文乱码：检查 `app.rc` 是否有 `#pragma code_page(65001)` 及 `rc /c65001` 参数。
   - 控件老旧（Win95风）：检查 `1 24 "app.manifest"` 是否生效。
   - 界面卡死/空白：检查是否在 `WM_INITDIALOG` 或 `WM_COMMAND` 里写了阻塞代码。
2. 当用户反馈“布局重叠、文字截断、显示错位”时，**只调整 `app.rc` 中的 DLU 坐标和宽高**，严禁把代码重构成 `CreateWindowEx`；如果无法判断视觉效果，直接请用户运行后截图发给你看。