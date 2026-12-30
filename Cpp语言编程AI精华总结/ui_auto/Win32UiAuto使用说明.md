# Win32UiAuto 使用说明

面向后续 AI 与开发者的 Windows 桌面软件界面自动化脚本库说明。

- 脚本位置：[Win32UiAuto.ps1](Win32UiAuto.ps1)
- 适用对象：使用标准 Win32 控件的 Windows 软件（Edit、Button、ComboBox、Static、TabControl 等）
- 编码要求：脚本必须保持 UTF-8 BOM，供 Windows PowerShell 5.1 正确解析中文
- 权限要求：PowerShell 与目标软件必须处于相同权限级别（同为普通或同为管理员）

## 一、基本原理

脚本通过 Win32 API 从外部控制目标窗口，不依赖目标软件的源码改动：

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
| `Wait-UiWindow` | 按标题或类名等待顶层窗口 | `-Title`、`-ClassName`、`-TimeoutSeconds` |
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
7. 测试结束必须关闭主窗口，并用 `Wait-UiProcessExit` 确认退出，最后清理测试产生的临时文件。
8. 若目标软件控件较多，先为其维护一份“控件 ID 对照表”，不要每次重新猜。

## 五、常见问题与限制

1. **子控件文字读不到**：跨进程 `GetWindowText` 对子控件无效，必须使用 `Get-UiControlText`（内部 `WM_GETTEXT`）。
2. **消息被忽略**：检查权限级别是否一致，管理员程序需用管理员 PowerShell；同时确认窗口未最小化。
3. **按钮点了没反应**：有些按钮依赖 `BN_CLICKED` 或需要真实焦点，可尝试 `Invoke-UiButton -UseBMClick` 或 `-Sync`。
4. **弹窗阻塞**：`Send-UiCommand -Sync`、`Invoke-UiButton -Sync` 在程序线程弹模态框时会等待，建议默认异步方式，再用 `Wait-UiDialog` 捕获弹窗。
5. **Qt / Electron / WPF / 自绘界面**：标准 Win32 消息可能无法操作，应改用 UI Automation（FlaUI、pywinauto 等）或截图加视觉识别。
6. **高 DPI 与屏幕坐标**：脚本进程若需要截图或鼠标点击，先声明 DPI 感知（如 `SetProcessDpiAwarenessContext(-4)`），否则 125% 缩放下 `GetWindowRect` 等逻辑坐标与屏幕物理像素不一致。
7. **Tab 控件切页**：跨进程发送 `WM_NOTIFY` 不一定生效，可先取标签矩形（`TCM_GETITEMRECT` 消息号 `0x130A`），再模拟鼠标点击标签切页。
8. **模型/自绘对话框**：不要依赖固定坐标；优先用消息和控件 ID，只有确实没有可操作控件时才使用坐标点击或图像识别。
9. **测试脚本存放**：自动化测试脚本和测试产物放在系统临时目录，测试结束清理；不要写入目标项目的只读或受保护目录，也不要在项目工作区遗留测试产物。
10. **脚本复用**：把 `Win32UiAuto.ps1` 与本说明一起复制到其他项目即可使用；新建的 PowerShell 脚本一律保存为 UTF-8 BOM。
