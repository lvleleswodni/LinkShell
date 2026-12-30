#Requires -Version 5.1

<#
# Win32UiAuto 使用说明

面向后续 AI 与开发者的 Windows 桌面软件界面自动化脚本库说明。

- 脚本位置：[Win32UiAuto.ps1](Win32UiAuto.ps1)
- 适用对象：使用标准 Win32 控件的 Windows 软件（Edit、Button、ComboBox、Static、TabControl 等）
- 编码要求：脚本必须保持 UTF-8 BOM，供 Windows PowerShell 5.1 正确解析中文
- 权限要求：PowerShell 与目标软件必须处于相同权限级别（同为普通或同为管理员）

## 一、基本原理

脚本通过 Win32 API 从外部控制目标窗口，不依赖目标软件的命令行参数或源码改动：

| 操作 | 使用 API |
| --- | --- |
| 查找窗口 / 对话框 | `FindWindowW` |
| 获取子控件 | `GetDlgItem` |
| 读取控件文字 | `SendMessageW(WM_GETTEXT)` |
| 设置控件文字 | `SendMessageW(WM_SETTEXT)` |
| 点击按钮 | `PostMessageW(WM_COMMAND, BN_CLICKED)` 或 `BM_CLICK` |
| 设置下拉框 | `SendMessageW(CB_SETCURSEL)` + 可选 `CBN_SELCHANGE` |
| 关闭窗口 | `PostMessageW(WM_CLOSE)` |

## 二、快速开始

在 PowerShell 中先 dot-source 脚本，再调用函数：

```powershell
. "C:\path\to\Win32UiAuto.ps1"

# 1. 启动目标软件
$proc = Start-UiApp -FilePath "C:\path\to\app.exe" -WaitSeconds 3

# 2. 获取主窗口句柄
$hMain = Get-UiMainWindow -Process $proc -TimeoutSeconds 10
if ($hMain -eq [IntPtr]::Zero) { throw "未找到主窗口" }

# 3. 探索控件（不知道控件 ID 时先枚举）
Get-UiControls -Window $hMain | Format-Table Id, ClassName, Visible, Text -AutoSize

# 4. 定位控件并读写文字
$hEdit = Get-UiControl -Window $hMain -Id 1502
$text = Get-UiControlText -Control $hEdit
Set-UiControlText -Control $hEdit -Text ($text -replace 'timeout 3', 'timeout 5')

# 5. 点击按钮（PostMessage 不阻塞，弹窗由下一步等待）
Invoke-UiButton -MainWindow $hMain -ButtonId 1503

# 6. 等待并读取弹窗内容
$dlg = Wait-UiDialog -Title '保存配置' -TimeoutSeconds 5
if ($dlg -ne [IntPtr]::Zero) {
    $msg = Get-UiDialogContent -Dialog $dlg
    Write-Output $msg
    [void](Close-UiWindow -Window $dlg -TimeoutSeconds 5)
}

# 7. 关闭主窗口并等待进程退出
[void](Close-UiWindow -Window $hMain -TimeoutSeconds 5)
if (-not (Wait-UiProcessExit -Process $proc -TimeoutSeconds 10)) {
    Stop-UiProcess -Process $proc
}
```

## 三、函数说明

| 函数 | 作用 | 关键参数 |
| --- | --- | --- |
| `Start-UiApp` | 启动程序并等待指定秒数 | `-FilePath`、`-ArgumentList`、`-WaitSeconds` |
| `Get-UiMainWindow` | 轮询获取进程主窗口句柄 | `-Process`、`-TimeoutSeconds` |
| `Wait-UiWindow` | 按标题/类名等待顶层窗口 | `-Title`、`-ClassName`、`-TimeoutSeconds` |
| `Wait-UiDialog` | 等待 `#32770` 标准对话框或 MessageBox | `-Title`、`-TimeoutSeconds` |
| `Get-UiControl` | 按控件 ID 获取子控件句柄 | `-Window`、`-Id` |
| `Get-UiControls` | 枚举全部子控件，返回 `Id / ClassName / Text / Visible` | `-Window` |
| `Get-UiControlText` | 读取控件文字（跨进程安全） | `-Control` |
| `Set-UiControlText` | 设置控件文字（可传空字符串） | `-Control`、`-Text` |
| `Send-UiCommand` | 向主窗口发送 `WM_COMMAND` 或通知码 | `-MainWindow`、`-ControlId`、`-NotifyCode`、`-ControlHandle`、`-Sync` |
| `Invoke-UiButton` | 点击按钮，默认发送 `WM_COMMAND`，也可 `-UseBMClick` | `-MainWindow`、`-ButtonId` |
| `Set-UiComboSelection` | 设置下拉框选中项，`-Notify` 触发 `CBN_SELCHANGE` | `-MainWindow`、`-ComboId`、`-Index` |
| `Get-UiDialogContent` | 读取对话框正文（合并 Static 子控件文字） | `-Dialog` |
| `Close-UiWindow` | 发送 `WM_CLOSE` 并等待窗口销毁 | `-Window`、`-TimeoutSeconds` |
| `Wait-UiProcessExit` | 等待进程退出 | `-Process`、`-TimeoutSeconds` |
| `Stop-UiProcess` | 强制结束进程，仅作为关闭失败后的兜底 | `-Process` |

## 四、操作未知软件的标准流程

1. `Start-UiApp` 启动程序，`Get-UiMainWindow` 拿主窗口。
2. 执行 `Get-UiControls -Window $hMain | Format-Table Id, ClassName, Visible, Text -AutoSize`，从输出中找目标控件的 `Id` 与 `ClassName`。
3. 若控件文字在另一个顶层对话框里，用 `Wait-UiDialog` 找到句柄后再 `Get-UiControls -Window $dlg`。
4. 文本输入优先 `Set-UiControlText` + 点击“确定/保存”按钮，不依赖坐标和输入法。
5. 需要下拉框切换时用 `Set-UiComboSelection -Notify`，可触发程序里的选择事件。
6. 每次点击可能弹窗的操作后，都要 `Wait-UiDialog` 并关闭弹窗，再继续下一步。
7. 测试结束必须关闭主窗口、`Wait-UiProcessExit` 检查退出，并确认目标程序临时目录/文件清理情况。

## 五、常见问题与限制

1. **子控件文字读不到**：跨进程 `GetWindowText` 对子控件无效，必须使用 `Get-UiControlText`（内部 `WM_GETTEXT`）。
2. **消息被忽略**：检查权限级别是否一致，管理员程序需用管理员 PowerShell；同时确认窗口未最小化。
3. **按钮点了没反应**：有些按钮依赖 `BN_CLICKED` 或需要真实焦点，可尝试 `Invoke-UiButton -UseBMClick` 或 `-Sync`。
4. **弹窗阻塞**：`Send-UiCommand -Sync`、`Invoke-UiButton -Sync` 在程序线程弹模态框时会等待，建议默认异步方式，再用 `Wait-UiDialog` 捕获弹窗。
5. **Qt / Electron / WPF / 自绘界面**：标准 Win32 消息可能无法操作，应改用 UI Automation（FlaUI、pywinauto 等）或截图 + 视觉识别。
6. **高 DPI 与屏幕坐标**：脚本进程若需要截图或鼠标点击，先声明 DPI 感知（如 `SetProcessDpiAwarenessContext(-4)`），否则高缩放下逻辑坐标与物理像素不一致。
7. **Tab 控件切页**：跨进程发送 `WM_NOTIFY` 不一定生效，可先取标签矩形（`TCM_GETITEMRECT` 消息号 `0x130A`），再模拟鼠标点击标签切页。
8. **测试临时脚本**：自动化测试脚本与测试产物放在系统临时目录，测试结束清理；不要写入目标项目的只读或受保护目录，也不要在项目工作区留下测试产物。
9. **脚本复用**：把 `Win32UiAuto.ps1` 与本说明一起复制到其他项目即可使用；新建的 PowerShell 脚本一律保存为 UTF-8 BOM。

#>

if (-not ('Win32UiNative' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public class Win32UiControlInfo {
    public int Id;
    public string ClassName;
    public string Text;
    public bool Visible;
}

public static class Win32UiNative {
    public delegate bool EnumChildProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr FindWindowW(string lpClassName, string lpWindowName);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern IntPtr GetDlgItem(IntPtr hDlg, int nIDDlgItem);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW", SetLastError = true)]
    private static extern IntPtr SendMessageString(IntPtr hWnd, uint msg, IntPtr wParam, string lParam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW", SetLastError = true)]
    private static extern IntPtr SendMessageBuilder(IntPtr hWnd, uint msg, IntPtr wParam, StringBuilder lParam);

    [DllImport("user32.dll", EntryPoint = "SendMessageW", SetLastError = true)]
    public static extern IntPtr SendMessagePtr(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll", EntryPoint = "PostMessageW", SetLastError = true)]
    public static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool IsWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern int GetDlgCtrlID(IntPtr hWnd);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassNameW(IntPtr hWnd, StringBuilder sb, int maxCount);

    [DllImport("user32.dll")]
    private static extern bool EnumChildWindows(IntPtr hWndParent, EnumChildProc lpEnumFunc, IntPtr lParam);

    public static IntPtr FindWindow(string className, string title) {
        if (string.IsNullOrEmpty(className)) className = null;
        if (string.IsNullOrEmpty(title)) title = null;
        return FindWindowW(className, title);
    }

    public static void SetText(IntPtr hWnd, string text) {
        SendMessageString(hWnd, 0x000C, IntPtr.Zero, text ?? "");
    }

    public static string GetText(IntPtr hWnd) {
        if (hWnd == IntPtr.Zero) return "";
        int len = (int)SendMessagePtr(hWnd, 0x000E, IntPtr.Zero, IntPtr.Zero);
        if (len <= 0) return "";
        StringBuilder sb = new StringBuilder(len + 2);
        SendMessageBuilder(hWnd, 0x000D, (IntPtr)(len + 1), sb);
        return sb.ToString();
    }

    public static List<Win32UiControlInfo> GetChildren(IntPtr parent) {
        List<Win32UiControlInfo> list = new List<Win32UiControlInfo>();
        if (parent == IntPtr.Zero) return list;
        EnumChildWindows(parent, (h, l) => {
            StringBuilder cls = new StringBuilder(128);
            GetClassNameW(h, cls, 128);
            list.Add(new Win32UiControlInfo {
                Id = GetDlgCtrlID(h),
                ClassName = cls.ToString(),
                Text = GetText(h),
                Visible = IsWindowVisible(h)
            });
            return true;
        }, IntPtr.Zero);
        return list;
    }
}
'@
}

# 启动程序并返回 Process 对象
function Start-UiApp {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [string[]]$ArgumentList = @(),
        [int]$WaitSeconds = 2
    )
    if ($ArgumentList.Count -gt 0) {
        $proc = Start-Process -FilePath $FilePath -ArgumentList $ArgumentList -PassThru
    } else {
        $proc = Start-Process -FilePath $FilePath -PassThru
    }
    if ($WaitSeconds -gt 0) { Start-Sleep -Seconds $WaitSeconds }
    $proc.Refresh()
    return $proc
}

# 等待并获取进程主窗口句柄
function Get-UiMainWindow {
    param(
        [Parameter(Mandatory = $true)][System.Diagnostics.Process]$Process,
        [int]$TimeoutSeconds = 10
    )
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        $Process.Refresh()
        if ($Process.HasExited) { return [IntPtr]::Zero }
        if ($Process.MainWindowHandle -ne [IntPtr]::Zero) { return $Process.MainWindowHandle }
        Start-Sleep -Milliseconds 150
    }
    return [IntPtr]::Zero
}

# 按标题和/或窗口类名等待顶层窗口或对话框出现，超时返回 IntPtr.Zero
function Wait-UiWindow {
    param(
        [string]$Title = $null,
        [string]$ClassName = $null,
        [int]$TimeoutSeconds = 10
    )
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        $h = [Win32UiNative]::FindWindow($ClassName, $Title)
        if ($h -ne [IntPtr]::Zero) { return $h }
        Start-Sleep -Milliseconds 100
    }
    return [IntPtr]::Zero
}

# 等待标准对话框 / MessageBox（窗口类 #32770），超时返回 IntPtr.Zero
function Wait-UiDialog {
    param(
        [string]$Title = $null,
        [int]$TimeoutSeconds = 10
    )
    return Wait-UiWindow -Title $Title -ClassName '#32770' -TimeoutSeconds $TimeoutSeconds
}

# 按控件 ID 获取子控件句柄
function Get-UiControl {
    param(
        [Parameter(Mandatory = $true)][IntPtr]$Window,
        [Parameter(Mandatory = $true)][int]$Id
    )
    return [Win32UiNative]::GetDlgItem($Window, $Id)
}

# 枚举窗口内全部子控件，返回 Id / ClassName / Text / Visible 对象列表
function Get-UiControls {
    param(
        [Parameter(Mandatory = $true)][IntPtr]$Window
    )
    return [Win32UiNative]::GetChildren($Window)
}

# 读取控件文本（跨进程，内部使用 WM_GETTEXT）
function Get-UiControlText {
    param(
        [Parameter(Mandatory = $true)][IntPtr]$Control
    )
    return [Win32UiNative]::GetText($Control)
}

# 设置控件文本（跨进程，内部使用 WM_SETTEXT）
function Set-UiControlText {
    param(
        [Parameter(Mandatory = $true)][IntPtr]$Control,
        [Parameter(Mandatory = $true)][AllowEmptyString()][string]$Text
    )
    [Win32UiNative]::SetText($Control, $Text)
}

# 向主窗口发送 WM_COMMAND 或控件通知消息
function Send-UiCommand {
    param(
        [Parameter(Mandatory = $true)][IntPtr]$MainWindow,
        [Parameter(Mandatory = $true)][int]$ControlId,
        [int]$NotifyCode = 0,
        [IntPtr]$ControlHandle = [IntPtr]::Zero,
        [switch]$Sync
    )
    $wp = [IntPtr](((($NotifyCode -band 0xFFFF) -shl 16) -bor ($ControlId -band 0xFFFF)))
    if ($Sync) {
        [void][Win32UiNative]::SendMessagePtr($MainWindow, 0x0111, $wp, $ControlHandle)
    } else {
        [void][Win32UiNative]::PostMessageW($MainWindow, 0x0111, $wp, $ControlHandle)
    }
}

# 点击按钮：默认发送 WM_COMMAND(BN_CLICKED)；-UseBMClick 改为向按钮发送 BM_CLICK
function Invoke-UiButton {
    param(
        [Parameter(Mandatory = $true)][IntPtr]$MainWindow,
        [Parameter(Mandatory = $true)][int]$ButtonId,
        [switch]$UseBMClick,
        [switch]$Sync
    )
    if ($UseBMClick) {
        $btn = [Win32UiNative]::GetDlgItem($MainWindow, $ButtonId)
        if ($btn -ne [IntPtr]::Zero) {
            [void][Win32UiNative]::PostMessageW($btn, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)
        }
        return
    }
    Send-UiCommand -MainWindow $MainWindow -ControlId $ButtonId -NotifyCode 0 -Sync:$Sync
}

# 设置下拉框选中项；-Notify 会额外发送 CBN_SELCHANGE 通知
function Set-UiComboSelection {
    param(
        [Parameter(Mandatory = $true)][IntPtr]$MainWindow,
        [Parameter(Mandatory = $true)][int]$ComboId,
        [Parameter(Mandatory = $true)][int]$Index,
        [switch]$Notify
    )
    $combo = [Win32UiNative]::GetDlgItem($MainWindow, $ComboId)
    if ($combo -eq [IntPtr]::Zero) { return $false }
    [void][Win32UiNative]::SendMessagePtr($combo, 0x014E, [IntPtr]$Index, [IntPtr]::Zero)
    if ($Notify) {
        Send-UiCommand -MainWindow $MainWindow -ControlId $ComboId -NotifyCode 1 -ControlHandle $combo
    }
    return $true
}

# 读取对话框（如 MessageBox）正文：合并其中 Static 子控件文字
function Get-UiDialogContent {
    param(
        [Parameter(Mandatory = $true)][IntPtr]$Dialog
    )
    $controls = [Win32UiNative]::GetChildren($Dialog)
    $lines = @()
    foreach ($c in $controls) {
        if ($c.ClassName -eq 'Static' -and -not [string]::IsNullOrEmpty($c.Text)) {
            $lines += $c.Text
        }
    }
    if ($lines.Count -eq 0) {
        return [Win32UiNative]::GetText($Dialog)
    }
    return ($lines -join "`n")
}

# 发送 WM_CLOSE 并等待窗口销毁，返回是否已关闭
function Close-UiWindow {
    param(
        [Parameter(Mandatory = $true)][IntPtr]$Window,
        [int]$TimeoutSeconds = 5
    )
    if ($Window -eq [IntPtr]::Zero) { return $true }
    [void][Win32UiNative]::PostMessageW($Window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        if (-not [Win32UiNative]::IsWindow($Window)) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

# 等待进程退出，返回是否已退出
function Wait-UiProcessExit {
    param(
        [Parameter(Mandatory = $true)][System.Diagnostics.Process]$Process,
        [int]$TimeoutSeconds = 10
    )
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        $Process.Refresh()
        if ($Process.HasExited) { return $true }
        Start-Sleep -Milliseconds 150
    }
    $Process.Refresh()
    return $Process.HasExited
}

# 强制结束进程（仅在正常关闭失败时使用）
function Stop-UiProcess {
    param(
        [Parameter(Mandatory = $true)][System.Diagnostics.Process]$Process
    )
    $Process.Refresh()
    if (-not $Process.HasExited) {
        Stop-Process -Id $Process.Id -Force -ErrorAction SilentlyContinue
    }
}
