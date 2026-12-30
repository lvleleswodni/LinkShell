# Win32 原生界面“又老又丑”的根因与修复经验

适用环境：Windows 11 + MinGW-w64（g++ / windres）+ 纯 Win32 API 自绘或标准控件。
来源：tar_backup_gui 原生重写时，用户反馈“按钮下面阴影太重、界面很难看”的实际排查与修复。

## 一、现象

- 标题栏是 Windows 11 风格，但窗口内所有控件（按钮、复选框、下拉框、分组框）都是 Windows 95 风格：灰底、黑边、按钮下方厚重的 3D 阴影。
- C++ 代码里没有任何自定义绘制，控件全部是标准 BUTTON / COMBOBOX / LISTVIEW。

## 二、根因

不是代码画得丑，而是**应用程序清单（manifest）没有生效**，导致进程没有启用 Common Controls v6 视觉样式。具体有三个叠加问题，缺一不可：

1. **资源类型写错**：`.rc` 中写了 `IDR_APP_MANIFEST RT_MANIFEST "app.manifest"`，但 `.rc` 没有包含 `winuser.h`，`RT_MANIFEST` 未被定义成数字 24，windres 把它当成名为 `"RT_MANIFEST"` 的字符串类型写入资源表，Windows 完全不识别。
2. **资源 ID 写错**：清单 ID 必须是 `1`（`CREATEPROCESS_MANIFEST_RESOURCE_ID`），写成 102 等其它值会被忽略。
3. **被工具链默认清单覆盖**：MinGW-w64 的 gcc spec 在链接时自动加入 `%:if-exists(default-manifest.o%s)`（位于 `x86_64-w64-mingw32/lib/default-manifest.o`）。当自己的清单改成标准类型/ID 后，ld 报错 `.rsrc merge failure: multiple non-default manifests`，最终留下的仍是工具链默认清单（约 599 字节，无 Common Controls v6 依赖）。

## 三、修复方案（可直接复用）

### 1. 独立的清单资源脚本 `src/app_manifest.rc`

```rc
// 编译为 default-manifest.o，链接时用 -B 指向其所在目录，取代工具链默认清单。
// 清单资源 ID 必须为 1，类型必须为数值 24。
#include "app_resources.h"

#ifndef RT_MANIFEST
#define RT_MANIFEST 24
#endif

IDR_APP_MANIFEST RT_MANIFEST "app.manifest"
```

其中 `app_resources.h`：

```c
#define IDI_APP_ICON 101
#define IDR_APP_MANIFEST 1
```

### 2. `src/app.manifest` 关键内容

- `Microsoft.Windows.Common-Controls` 版本 `6.0.0.0` 依赖（启用视觉样式）。
- `asInvoker` 执行级别、`PerMonitorV2` DPI、`longPathAware`、`supportedOS` 列表。

### 3. Makefile 要点

```make
MANIFEST_OBJ := $(OBJ)/default-manifest.o

$(MANIFEST_OBJ): $(SRC_DIR)/app_manifest.rc $(SRC_DIR)/app_resources.h $(SRC_DIR)/app.manifest
	@$(call MKDIR,$(OBJ))
	@cd $(SRC_DIR) && $(WINDRES) -c 65001 -i app_manifest.rc -o ../$(MANIFEST_OBJ) -O coff

# 关键：
# 1) 生成的文件名必须是 default-manifest.o（匹配 gcc spec 的 if-exists 探测）；
# 2) -B 后必须跟“绝对路径”，相对路径 gcc 找不到，仍会链接工具链默认清单；
# 3) 链接列表里用 filter-out 排除它，避免被显式 + 自动各链接一次。
$(CXX) $(CXXFLAGS) -o $@ $(filter-out $(MANIFEST_OBJ),$^) -B$(abspath $(OBJ)) $(LDFLAGS)
```

`windres` 编译中文 `.rc` 必须加 `-c 65001`（UTF-8）。

### 4. 图标与版本信息仍然放在 `app_resources.rc`

修复后清单从 `app_resources.rc` 中移除，只保留 ICON、VERSIONINFO，避免与 `default-manifest.o` 重复。

## 四、验证方法（不要只看“能运行”）

1. **看资源表**：
   ```
   objdump -p TarBackupGUI.exe | sed -n '/Type Table/,$p'
   ```
   应看到类型 `0x000018`（24，RT_MANIFEST）、ID `1`，且 Leaf 的 Size 等于自己 `app.manifest` 的字节数（可 `wc -c src/app.manifest` 对照）。如果 Size 约 599 字节，说明仍是 MinGW 默认清单，没生效。
2. **看进程加载的 comctl32**：
   ```powershell
   $p = Start-Process .\dist\TarBackupGUI.exe -PassThru; Start-Sleep 2
   $p.Modules | Where-Object { $_.ModuleName -ieq 'comctl32.dll' } | ForEach-Object FileName
   ```
   只应出现 `...common-controls_..._6.0....\COMCTL32.dll`。若出现 5.82 路径或同时出现两个，说明清单未生效。
3. **截图确认**：DPI 缩放下 `CopyFromScreen` 容易截全蓝/截不全，用 `PrintWindow(hwnd, hdc, 2)`（PW_RENDERFULLCONTENT）后 `Bitmap.Save`。修复后复选框应为蓝色勾、下拉箭头为扁平折线、按钮为浅灰扁平样式。
4. 改完 Makefile 后如果提示 `Nothing to be done for 'all'`，删除 `build/*.exe`、`dist/*.exe` 再 make（Makefile 本身不作依赖）。

## 五、界面观感经验（纯 Win32 也能干净）

- **背景用白色**：窗口类 `hbrBackground = (HBRUSH)(COLOR_WINDOW + 1)`；`WM_CTLCOLORSTATIC` 和 `WM_CTLCOLORBTN` 中 `SetBkColor(hdc, RGB(255,255,255))` 并返回 `GetStockObject(WHITE_BRUSH)`，否则静态文本、复选框、分组框仍是灰底。
- **视觉样式生效后不要再自绘按钮边框/阴影**，系统主题已经处理悬停、按下、禁用与焦点状态。
- 默认按钮（`BS_DEFPUSHBUTTON`）配合粗体字体即可突出重点，不必自绘彩色主按钮。
- 字体：`Microsoft YaHei UI`，9pt（`lfHeight = -MulDiv(12, dpi, 96)`），按 DPI 缩放所有尺寸。
- 文案遵循 Windows 中文风格：标题简短（如“流式 tar 备份工具”），分组标题直接说明作用，按钮不加“+”等装饰符号，标签不带冒号或统一风格。
- 标题过长会显得拥挤，括号里的功能说明应移到分组标题或控件文字里。

## 六、排查清单（遇到“界面是 Win95 风格”时按序检查）

1. `.rc` 中是否直接写了未定义的 `RT_MANIFEST`？→ 用 `24` 或自定义宏。
2. 清单资源 ID 是否为 `1`？
3. 是否被 MinGW 默认 `default-manifest.o` 顶掉？→ 用 `-B$(abspath $(OBJ))` + 自己的 `default-manifest.o`。
4. 进程里 comctl32 是否加载 6.0？
5. `InitCommonControlsEx` 是否在创建窗口前调用，且包含 `ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS`？
6. 若以上都对仍发灰，检查截图方式是否是 `PrintWindow` 正常渲染，而不是自动化窗口未刷新。
