# Win32 多标签页界面与 UI 自动化踩坑经验

适用环境：Windows 11 + MinGW-w64（g++）+ 纯 Win32 API 标准控件 + PowerShell UI 自动化。
来源：tar_backup_gui 原生版增加“备份 / 解包”双标签页时，从界面空白到端到端测试通过的实际排查过程。

## 一、血泪教训（先看这几条）

1. **自定义页面容器窗口会吞掉子控件的 `WM_COMMAND` / `WM_NOTIFY`**。按钮点了没反应时，先查父子层级，不要怀疑按钮。
2. **页面容器窗口可能被 Tab 控件盖住**。控件全部存在、坐标正确、`IsWindowVisible` 为真，界面却是空白——原因就是 Z 序。
3. **`PrintWindow` 截图可能和屏幕实际显示不一致**：自定义窗口类未处理 `WM_PRINTCLIENT` 时，截图会漏画其子树。判定界面是否正常必须用屏幕实际截图（`CopyFromScreen`）或人眼看一次。
4. **禁止用“反复启动可见窗口 + 移动真实鼠标”的方式跑自动化测试**。用户屏幕上会连续弹出几十次窗口、鼠标被抢，体验极差；且弹窗未清理会残留进程。
5. **现代 `IFileOpenDialog` 的文件名输入框不是 `GetDlgItem(dlg, 1152)`**，而是嵌套三层的 `Edit`（ID 1148），且跨进程 `GetWindowText` 读不到它的文本。
6. **`ShowWindow` 要尊重 `nCmdShow`**，否则无法用 `Start-Process -WindowStyle Hidden` 做安静诊断。
7. **进度条接口只保留一种语义**：调用方永远传“真实进度值 + 真实总量”，由唯一函数统一换算为进度条刻度。不要靠“总量是否大于 1000”之类的阈值去猜调用方传的是千分比还是原始值——批量任务中最后一个归档/文件夹往往很小或为空，总量落到 1000 以内就会把原始值当千分比，进度条永远走不满。
8. **任务结束必须显式收尾进度条**：成功置满格、取消归零、开始时先清零；不要依赖“最后一条进度消息恰好是满值”。
9. **初始窗口尺寸必须大于等于自己的最小尺寸**（两边都按同一 DPI 换算）。初始尺寸比 `WM_GETMINMAXINFO` 的最小值还小时，用户一拖动窗口，系统会先把窗口拉到最小值，触发一次隐藏的 `WM_SIZE` 重新布局——这就是“只是拖了一下窗口，界面就错位”的常见起因。
10. **拖动/缩放/DPI 变化结束后要整棵控件树同步重绘**（`WM_EXITSIZEMOVE`、`WM_DPICHANGED`、`WM_SIZE`）：`Layout()` 只改几何不会清掉旧画面；拖动过程中的异步 `RedrawWindow` 可能不生效，必须等移动循环结束再做一次 `RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW` 并 `UpdateWindow`。

## 二、坑 1：页面容器被 Tab 控件遮住，界面一片空白

### 现象

- 窗口只有标题栏、标签、进度条、状态栏、日志可见，标签页内容区纯白，所有页面控件不可见。
- 控件已创建，`WS_VISIBLE` 样式位为真，父窗口正确，控件屏幕坐标也在页面容器内。
- `PrintWindow` 截图空白，屏幕截图也空白。

### 根因

- Tab 页实现方式：`SysTabControl32` + 两个独立子窗口（注册自定义类 `TarBackupPageWindow`）承载两页控件。
- 实际 Z 序为：`Tab` 在最上，页面容器在 `Tab` 之下。可以在排查脚本中用 `GetWindow(hwnd, GW_HWNDPREV)` 验证：`prevOfPage == tab` 即 Tab 盖在页面上。
- Tab 控件自身的内容区不透明，把页面窗口整个挡在后面，所以看起来是空白。

### 修复

在每次 `Layout()` 中，把当前标签对应的页面窗口提升到 Z 序顶部：

```cpp
SetWindowPos(hPageBackup_, nullptr, pageX, pageY, pageW, pageH, SWP_NOZORDER);
SetWindowPos(hPageExtract_, nullptr, pageX, pageY, pageW, pageH, SWP_NOZORDER);

// 关键：页面窗口必须位于标签控件之上
HWND activePage = TabCtrl_GetCurSel(hTab_) == 1 ? hPageExtract_ : hPageBackup_;
SetWindowPos(activePage, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
```

`OnTabChanged()` 里 `ShowWindow` 切换显隐后调用 `Layout()`，自然完成 Z 序调整。

### 排查方法（推荐）

不要靠猜、不要反复弹窗。给程序加上“隐藏启动”能力后，用脚本在隐藏状态下枚举窗口树：

```powershell
$p = Start-Process -FilePath $exe -PassThru -WindowStyle Hidden   # 需要 Run() 里用 nCmdShow
# EnumChildWindows 打印每个窗口的 hwnd / parent / id / class / rect / WS_VISIBLE 样式位
# GetWindow(h_page, GW_HWNDPREV) 与 tab 句柄对比即可确认 Z 序
```

控件都存在但屏幕空白时，优先怀疑 **Z 序遮挡** 与 **裁剪区域**，而不是布局计算。

## 三、坑 2：页面容器吞掉 `WM_COMMAND` / `WM_NOTIFY`

### 现象

- 页面内的“添加归档…”按钮真实点击无任何反应，进程不崩溃也不报错。
- 主窗口的 `WM_COMMAND` 分支逻辑完全正确。

### 根因

- `BN_CLICKED` 等通知消息发给控件的**直接父窗口**。
- 控件父窗口从主窗口改成页面容器后，`WM_COMMAND` 发给了页面窗口，页面窗口默认 `DefWindowProcW` 直接丢弃，不会转发给主窗口。

### 修复

页面容器窗口过程统一把 `WM_COMMAND` / `WM_NOTIFY` 转发给主窗口，并处理白底背景：

```cpp
LRESULT CALLBACK PageProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_COMMAND || message == WM_NOTIFY) {
        return SendMessageW(GetParent(hwnd), message, wParam, lParam);
    }
    if (message == WM_CTLCOLORSTATIC || message == WM_CTLCOLORBTN) {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkColor(dc, RGB(255, 255, 255));
        return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}
```

同时注意：

- 主窗口的 `WM_CTLCOLORSTATIC / WM_CTLCOLORBTN` 白刷处理**不会**作用于页面容器里的控件；页面窗口必须自己处理，否则静态文本/复选框背景发灰。
- 页面窗口要设 `WS_EX_CONTROLPARENT`，否则 `IsDialogMessageW` 无法在页面控件间用 Tab 键切换焦点。

## 四、坑 3：`PrintWindow` 截图与真实界面不一致

### 现象

- 控件已正常显示在屏幕上，但 `PrintWindow(hwnd, hdc, PW_RENDERFULLCONTENT)` 截图里自定义页面容器的子控件全空白。

### 根因

- `PrintWindow` 依赖目标窗口处理 `WM_PRINT` / `WM_PRINTCLIENT`。自定义窗口类（`PageProc`）默认不绘制子树，导致容器下方的标准控件在截图里缺失。

### 修复 / 规避

- 验证真实界面用屏幕截图：

```powershell
$g.CopyFromScreen($r.Left, $r.Top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
```

- 若确实需要 `PrintWindow`，给自定义容器补 `WM_PRINTCLIENT` 填充白底；但排查“界面是否真的空白”时**永远以屏幕截图或人眼为准**。

## 五、坑 4：`ShowWindow` 忽略 `nCmdShow` 导致无法隐藏启动

### 现象

- `Start-Process -WindowStyle Hidden` 依然弹窗。
- 想安静诊断控件树却不断打扰用户。

### 修复

`Run(int showCommand)` 中直接使用传入的 `showCommand`：

```cpp
Layout();
ShowWindow(hwnd_, showCommand);   // 不要写死 SW_SHOWNORMAL
UpdateWindow(hwnd_);
```

之后可用 `Start-Process -WindowStyle Hidden` 零打扰地启动并枚举控件、定位 Z 序与布局问题。只有在需要确认最终视觉时才正常显示一次窗口，截图后立即关闭。

## 六、坑 5：UI 自动化测试的正确姿势与具体陷阱

### 1. 总体原则

- **先核心自检**：`--selftest` 验证打包/解包/校验逻辑，不弹任何窗口。
- **再隐藏状态诊断**：隐藏窗口枚举控件树、检查可见性/坐标/Z 序。
- **单次可见验证**：只启动一次，先截图，再执行交互，结束即关闭；任何失败路径都要 `finally` 里杀进程。
- **能发消息就不动鼠标**：按钮用 `PostMessage(WM_COMMAND)` 或向按钮 `PostMessage(BM_CLICK)`；测试标签切换才需要真实点击。
- **不在脚本里连续 `Start-Process` 十几次**：用户会看到十几次窗口闪屏，属于严重干扰。
- PowerShell 脚本文件必须保存为 UTF-8 BOM，否则中文 `FindWindow` 标题匹配和输出会乱码。

### 2. 不要跨进程伪造 `WM_NOTIFY` 指针

- `SendMessage(hwnd, WM_NOTIFY, 0, lParam=远程结构体指针)` 会把别的进程地址当指针解引用，程序直接崩溃。
- 切换标签页应真实点击标签头，或让被测程序自身支持命令行/测试接口。

### 3. 真实鼠标点击标签页要处理 DPI 与激活时机

- 仅 `PostMessage(WM_LBUTTONDOWN/UP)` 给 Tab 控件往往不触发切换；必须 `SetForegroundWindow` + 等待窗口激活，再 `SetCursorPos` + `mouse_event`。
- 高 DPI（120/144）下标签头的实际坐标不是按 96 DPI 估算的简单比例，最稳妥的是读取 Tab 控件 `GetWindowRect`，沿 y = top + 18 对 x 做小步扫描，直到 `GetDlgItem(hwnd, 1081)` 的 `IsWindowVisible` 为真。

### 4. 现代 `IFileOpenDialog` 文件名输入框

控件层级（可见控件枚举结果）：

```
#32770 文件对话框
  └─ ComboBoxEx32  id=1148
       └─ ComboBox id=1148
            └─ Edit    id=1148   ← 真正要写文本的控件
  └─ Button id=1  [打开(&O)]
```

踩坑点：

- `GetDlgItem(dlg, 1152)` 返回 0；`GetDlgItem(dlg, 1148)` 返回的是 `ComboBoxEx32`，向它 `WM_SETTEXT` 无效。
- 必须递归枚举子窗口，找 `class == "Edit" && GetDlgCtrlID(h) == 1148`。
- 向该 `Edit` 发 `WM_SETTEXT` 是有效的；但**跨进程 `GetWindowTextW` 读取可能返回空字符串**，不要用“读回文本相等”做断言。改为：发完 `WM_SETTEXT` 后点“打开”，等待对话框关闭（`IsWindow(dlg) == false`），再断言结果数据（例如 ListView 的 `LVM_GETITEMCOUNT` 增加）。
- 文件名输入框所在对话框通常需要 `SetForegroundWindow` 之前不要发键盘输入；直接发消息最稳。

### 5. MessageBox 与对话框文案读取

- 标准 MessageBox 的正文可通过 `GetDlgItem(dlg, 65535)` 或枚举 `Static` 子窗口拼接获得。
- 确认/完成框按钮：`IDYES = 6`，`IDOK = 1`；用 `PostMessage(BM_CLICK)` 点击，避免阻塞在模态循环里。
- 若对话框未出现，脚本要立即失败并清理进程，不能留下半开窗口。

### 6. 编码与路径

- Git Bash 里调用 PowerShell 时，含 `$` 的命令用单引号包裹；中文路径与标题通过 UTF-8 输出编码（`[Console]::OutputEncoding = [Text.Encoding]::UTF8`）。
- 临时测试脚本与测试数据放 `%TEMP%` 下的独立目录，测试结束清理，不动用户文件。

## 七、坑 6：全部完成但进度条停在中间

### 现象

- 任务日志已显示“全部完成”，状态栏也是“全部完成。”，进度条却停在 10%～15% 左右不动。
- 批量备份的最后一个文件夹为空目录（0 文件 / 0 B），归档只有几十到上百字节。

### 根因

- 进度更新函数同时承担两种语义：

```cpp
void MainWindow::SetProgress(uint64_t value, uint64_t maximum) {
    if (maximum > 1000) {           // 假设“总量大 = 调用方传的是原始值”
        PBM_SETPOS(ProgressUnits(value, maximum));  // 换算成千分比
        return;
    }
    PBM_SETPOS(value);              // 假设“总量小 = 调用方传的就是千分比刻度”
}
```

- 设计初衷：让调用方可以按千分比传 `(进度, 1000)`，也可以传真实 `(done, total)`。
- 实际上所有调用方都传的是真实值，于是当 `total <= 1000`（空归档、小归档、文件数很少的文件夹）时，原始数值被直接写进 0～1000 范围的进度条。几十字节的归档显示为几十到一百多的位置，恰好约 10%。
- `OnWorkerDone` 里只更新了状态栏和日志，从未把进度条置满或清零。

### 修复原则

1. **一个入口、一种语义**。`SetProgress` 一律把 `(value, maximum)` 交给 `ProgressUnits` 换算：

```cpp
uint64_t ProgressUnits(uint64_t value, uint64_t maximum) {
    if (maximum == 0) return value > 0 ? 1000 : 0;
    if (value == 0) return 0;
    return std::min<uint64_t>(1000, value * 1000 / maximum);
}

void MainWindow::SetProgress(uint64_t value, uint64_t maximum) {
    if (hProgress_ == nullptr) return;
    SendMessageW(hProgress_, PBM_SETPOS,
                 static_cast<WPARAM>(ProgressUnits(value, maximum)), 0);
}
```

   不要再按总量大小分情况猜语义；`maximum == 0` 在函数内统一处理。

2. **任务生命周期三处显式收尾**：
   - 开始任务时 `PBM_SETPOS 0`，清除上次残留。
   - 完成回调里：成功 `PBM_SETPOS 1000`（满格），取消 `PBM_SETPOS 0`。
   - 不要指望“最后一次 `PostProgress(total, total)` 一定到达主线程”：大量 `PostMessage` 进度消息、异常路径、`continue` 跳过都会让最终值不可靠。

3. **进度条范围固定为 0～1000**（`PBM_SETRANGE32 0, 1000`），所有调用方（压缩、校验、解包）统一按真实值上报；`value * 1000 / maximum` 用 64 位整数避免溢出。

### 测试要点

- 必须用小归档（< 1 KB）或空文件夹跑一次界面端到端，才能覆盖“总量很小”的分支；只看大文件备份测不出来。
- 自动化断言：完成框出现后读取进度条位置 `SendMessage(GetDlgItem(main, idProgress), PBM_GETPOS /*0x0408*/, 0, 0)`，应为 1000；取消后应为 0。

## 八、坑 7：拖动窗口后界面错位，看起来像“显示了两层”

### 现象

- 刚启动时界面完全正常；用鼠标拖动标题栏把窗口挪到别的位置后，界面出现错位碎片：
  - 列表左侧多出一列小格子，像某个控件被压扁重复绘制；
  - 列表底部和右上方出现灰条、蓝框、竖线等残片；
  - 像是旧界面和新界面叠在了一起（“两层”）。
- 关闭再启动又恢复正常；拖动后等待数秒、甚至手动刷新窗口也不消失。

### 根因

这是两个问题叠加的结果：

1. **初始窗口尺寸小于自己的最小窗口尺寸**。
   - 创建窗口用的是写死的物理像素 `880×720`，而在 125% 缩放下初始窗口物理宽度就是 880。
   - `WM_GETMINMAXINFO` 里最小宽度写的是 `ScaleDpi(720, 120) = 900` 物理像素，比 880 还大。
   - 用户第一次拖动窗口时，系统按最小尺寸把窗口钳到 900 宽（`+20px`），于是拖动过程中触发了一次 `WM_SIZE` 重新布局。仅仅“移动位置”的拖动本不该改变尺寸，这就是“坐标对不上”的来源。

2. **拖动过程中被重新布局的 ListView 留下了旧画面残片**。
   - 拖动处于 `SC_MOVE` 模态移动循环内，此时因强制改尺寸触发 `Layout()`，`SetWindowPos` 改变了 ListView 宽度；ListView 在新尺寸下的重绘不完整，把滚动条/边框等旧内容画到了错误位置。
   - 此时在 `WM_SIZE` 里做异步 `RedrawWindow` 不生效（移动循环结束后画面仍是残片）。
   - 碎片的归属与触发时机可以用两次实验确认：隐藏 ListView，碎片全部消失；隐藏标签控件，碎片也消失（因为这次隐藏/显示触发了一次真实重绘）。

### 修复（直接重绘 GUI）

1. **初始窗口尺寸按系统 DPI 缩放**，保证不小于最小尺寸：

```cpp
int initDpi = GetDpiForSystem();
if (initDpi <= 0) initDpi = 96;
hwnd_ = CreateWindowExW(0, kWindowClass, kTitle,
                        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                        ScaleDpi(880, initDpi), ScaleDpi(720, initDpi),
                        nullptr, nullptr, instance_, this);
```

   普通拖动不再触发尺寸变化，也就没有拖动中的重新布局。

2. **抽出统一的整树重排 + 同步重绘函数**：

```cpp
void MainWindow::RefreshAll() {
    Layout();
    RedrawWindow(hwnd_, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW);
    UpdateWindow(hwnd_);
}
```

3. **三个消息统一兜底**：

```cpp
case WM_SIZE:
    Layout();
    RedrawWindow(hwnd_, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
    return 0;
case WM_EXITSIZEMOVE:      // 拖动/缩放结束，移动循环退出后同步重绘
    RefreshAll();
    return 0;
case WM_DPICHANGED: {      // 跨不同缩放比例的显示器
    dpi_ = LOWORD(wParam);
    RecreateFonts();
    ApplyFonts();
    auto* suggested = reinterpret_cast<const RECT*>(lParam);
    SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                 suggested->right - suggested->left,
                 suggested->bottom - suggested->top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    RefreshAll();
    return 0;
}
```

   `WM_DPICHANGED` 还要把字体按新 DPI 重建（`DeleteObject` 旧字体后重新 `CreateFontIndirectW`），并把最小尺寸 `WM_GETMINMAXINFO` 改为按当前 `dpi_` 计算。

### 真正的根因与根治：透明分组框不擦自身背景

前面的“拖动移动”修好后，拖边框**缩放**仍会出现多重残影。用隐藏法做对照实验（缩放后依次隐藏分组框、列表、标签并截图）定位到：隐藏 `BS_GROUPBOX` 分组框后残影立刻消失，数据表明残影位于**分组框窗口内部底部**——那是 `SysListView32` 缩小后留在原底边的旧边框。

原因链条：

1. `BS_GROUPBOX`（Button 控件）是**透明绘制**的：它只画新边框和标题，不擦除自己窗口内旧的像素。
2. 列表与分组框是兄弟窗口（列表在分组框之上），列表缩小时，旧列表底边区域现在属于分组框窗口内部。
3. 父页面窗口带 `WS_CLIPCHILDREN`，重绘页面背景时会**跳过所有子窗口区域**（包括整个分组框窗口），所以父页面也擦不到这块旧像素。
4. 结果：旧列表边框永远留在分组框里面；只有隐藏/显示分组框或切换标签触发一次真正的整块擦除才消失。

**根治方案**：用自绘分组框替换 `BS_GROUPBOX`，并让原本叠在分组框内的按钮和列表成为它的**子窗口**：

1. 自绘窗口类（`TarBackupGroupWindow`）：`WM_PAINT` 里先 `FillRect(WHITE_BRUSH)` 填满客户区，再画浅灰边框与标题文字；`WM_ERASEBKGND` 返回 1；`WM_NCHITTEST` 返回 `HTTRANSPARENT`。
2. 创建样式 `WS_CLIPSIBLINGS | WS_CLIPCHILDREN`，扩展样式 `WS_EX_CONTROLPARENT`（保证 Tab 键能进入分组内的按钮/列表）。
3. 按钮、列表的父窗口改为分组框（不是页面），坐标不变（分组框位于页面 `(0,0)`，与页面同宽）。这样子控件永远在分组框之上，分组框填白不会盖住它们，旧列表残影则会被分组框重绘时擦掉。
4. 自绘窗口的 `WM_SETFONT`/`WM_GETFONT` 要自己保存字体句柄（`GWLP_USERDATA`）；`WM_COMMAND`/`WM_NOTIFY` 要转发给父窗口（→ 页面 → 主窗口），`WM_CTLCOLORSTATIC`/`WM_CTLCOLORBTN` 返回白刷，否则按钮命令收不到、静态文本变灰。
5. `WM_SIZE`、`WM_EXITSIZEMOVE` 里对主窗口、页面、分组框、列表逐层 `InvalidateRect + UpdateWindow`（`RefreshAll`）。
6. 保留初始窗口按系统 DPI 缩放、`WM_GETMINMAXINFO` 最小尺寸、`WM_DPICHANGED` 重建字体并重排。

修复后恢复了 `WS_OVERLAPPEDWINDOW` 可自由缩放；实测缩小到 720×560、放大到 960×740，备份页与解包页截图均无残影，按钮命令（添加归档弹框）正常。

**备用方案**：若不想引入自绘分组框，可以固定窗口大小（去掉 `WS_THICKFRAME` 与 `WS_MAXIMIZEBOX`），代价是用户不能调整窗口。彻底重写界面时可直接选 DuiLib、wxWidgets、Qt 等成熟库。

### 走过的弯路（不要重复）

- 只加 `WM_SIZE` 里的异步 `RedrawWindow`：无效，残片仍在。
- 只对主窗口调用 `RedrawWindow(hwnd, ..., RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW)`（不带 `RDW_ALLCHILDREN`）：无效，因为子窗口区域不会被重画。
- 怀疑 `LVS_EX_DOUBLEBUFFER` 导致，移除双缓冲样式：无效，不是这个原因。
- 试过 `WS_EX_COMPOSITED` 整窗合成：在自绘页面容器上出现黑色未绘制区域，不可用。
- 试过只对主窗口 `RedrawWindow(RDW_ALLCHILDREN)`、逐层 `InvalidateRect+UpdateWindow`：对“透明分组框内部残留的旧列表边框”无效，因为父页面 `WS_CLIPCHILDREN` 根本不擦子窗口区域。必须让分组框自身重绘并擦背景。
- 试过锁死窗口尺寸（去掉 `WS_THICKFRAME`/`WS_MAXIMIZEBOX`）：能规避问题但用户不能调整窗口，属于下策。
- 反复启动可见窗口、移动真实鼠标去试：既慢又打扰用户。正确做法是先隐藏法定位到具体控件（隐藏某个子窗口看残片是否消失），再一次性写脚本验证。

### 测试要点

- 一次启动内完成：启动 → 屏幕截图 → 真实鼠标拖动标题栏 → 再次截图，比对拖动后是否还有残片；分别测备份页与解包页。
- 断言窗口拖动前后 `GetWindowRect` 的宽高不变（不应被最小尺寸钳制而变大）。
- `--selftest` 不应受影响，改完界面后照跑一次。

## 九、验证清单（新增标签页或进度功能时照做）

1. `mingw32-make clean && mingw32-make` 全量构建无警告。
2. `--selftest` 退出码 0，覆盖新增核心逻辑与原有断言。
3. 隐藏启动，枚举页面容器与子控件：确认存在、`WS_VISIBLE`、坐标在容器内。
4. `GetWindow(page, GW_HWNDPREV)` 确认当前页面位于 Tab 之上。
5. 正常显示一次并屏幕截图：确认两页控件外观、白底、无 3D 阴影；切换标签后再截一张。
6. 端到端：添加归档（含中文路径）、设置目标目录、开始解包、验证文件内容与完成框错误数；覆盖确认、无 `.mf` 跳过校验、`.mf` 篡改检出各测一次。
7. 进度条：用小于 1 KB 的归档或空文件夹跑一次，完成后 `PBM_GETPOS` 为 1000；取消后为 0。
8. 拖动与缩放窗口：拖动标题栏后宽高不变、截图无残片；拖边框缩小到最小尺寸、再放大，备份页与解包页各截图一次，确认列表与分组框无重影；点击按钮确认命令转发正常（如“添加归档”能弹出文件对话框）。
9. 清理临时脚本、测试数据与遗留进程。
