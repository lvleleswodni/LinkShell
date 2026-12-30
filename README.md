# LinkShell

<img src="https://github.com/lvleleswodni/LinkShell/blob/main/src/ico.png?raw=true" alt="ico" style="zoom: 25%;" />

LinkShell 是面向 Windows 10/11 x64 的轻量原生链接工具，用于创建和管理硬链接、目录联接、符号链接和卷挂载点，并提供目录克隆、智能复制、智能镜像以及资源管理器右键菜单集成。

程序使用 C++17 与 Win32 API 编写，产物为单文件可执行程序，不依赖外部 DLL。

## 功能

- 创建链接：为文件创建硬链接或符号链接，为文件夹创建目录联接或符号链接。
- 克隆与智能同步：硬链接克隆、符号链接克隆、智能复制、智能镜像，支持外部链接的展开、裁剪和拼接。
- 链接检查与属性：查看类型、文件系统、引用计数、状态和链接目标，修改或打开目标，枚举硬链接路径。
- 外壳集成：添加或删除所有用户的资源管理器右键菜单，重启资源管理器。
- 命令行：提供与图形界面等价的链接、目录树和检查命令。

## 运行要求

- Windows 10 或 Windows 11 x64。
- 硬链接要求源与目标位于同一 NTFS 或 ReFS 分区。
- 安装右键菜单需要管理员权限，程序启动时会请求提权。

## 构建

需要 MinGW-w64，包含 g++、gcc 和 windres。build.bat 中默认工具路径为 `D:\Dev_Env\mingw64\bin`，可按本机环境修改。

在项目根目录运行：

```bat
build.bat
```

生成 `dist\LinkShell.exe` 和右键菜单扩展组件。构建会使用 `third_party\lzma\` 中的 LZMA 工具与解码器源码。

## 使用

运行 `dist\LinkShell.exe` 启动图形界面。各页面功能说明见程序中的“使用说明”页。

命令行示例：

```text
LinkShell.exe --hardlink <源> <目标>
LinkShell.exe --junction <源目录> <目标目录>
LinkShell.exe --symlink <源> <目标> [--abs]
LinkShell.exe --clone <源...> <目标目录>
LinkShell.exe --copy <源...> <目标目录>
LinkShell.exe --mirror <源...> <目标目录>
LinkShell.exe --info <路径>
LinkShell.exe --install-menu
LinkShell.exe --uninstall-menu
LinkShell.exe --help
```

## 目录结构

- `src\app`：图形界面与命令行入口
- `src\common`：链接、目录树与路径核心实现
- `src\shellext`：资源管理器右键菜单扩展
- `third_party\lzma`：LZMA 压缩与内嵌资源解码
- `build.bat`：构建脚本，运行后在 `dist\LinkShell.exe` 生成成品

## 许可

本项目基于 MIT 许可证开源，详见 LICENSE。

- GitHub：https://github.com/lvleleswodni/LinkShell
- 个人网站：https://lvlele.top
