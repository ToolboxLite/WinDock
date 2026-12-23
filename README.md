# WinDock

仿 macOS 的 Windows Dock，内置 Spotlight 风格搜索和桌面整理。纯 C 编写，可以单独运行，也可以作为 [WinToolboxLite](https://github.com/ToolboxLite/WinToolboxLite) 的工具嵌入。

## 主要功能

- **Dock**：屏幕底部的程序栏，图标悬停放大，支持拖入固定、拖动排序和移入回收站。
- **搜索**：按 Alt+Space 呼出，支持拼音和英文别名，常用项排在前面。
- **启动台**：全屏应用网格，可搜索、翻页、启动应用。
- **桌面整理**：按类型或修改月份把桌面文件归类，可撤销上次整理。

## 构建与打包

见 [ToolboxLite 统一构建文档](https://github.com/ToolboxLite/WinToolboxLite/blob/main/BUILD.md)。发布产物是便携版 `WinDock.exe`，不需要安装包。

## 运行环境

Windows 10 或 11。
