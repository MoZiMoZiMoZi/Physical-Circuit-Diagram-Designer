# 初中物理电路图绘制器（Pcdd）

一个给初中物理用的电路图绘制小工具，用AI做的。单文件网页版 + 一个 C++/WebView2 桌面版，两者共用同一份 `index.html`。

## 如何使用
下载Release中的Pcdd.exe（桌面版）或者index.html（网页版），打开即可使用。

## 目录结构

```
index.html          主程序（HTML/CSS/JS，单文件，无外部依赖）
winapp/             桌面版外壳（C++ + WebView2 + CMake）
  main.cpp          Win32 窗口、WebView2、原生文件对话框、页面通信桥
  CMakeLists.txt    构建脚本
  embed.cmake       构建时把 index.html 编进 exe
  pcdd.ico / pcdd.rc 程序图标
  README.md         桌面版构建与通信协议说明
```

## 网页版

用 Edge / Chrome 直接打开 `index.html` 即可。

- 打开（Ctrl+O）：用文件选择框选择 JSON 存档
- 保存（Ctrl+S）：在浏览器里保存为下载（浏览器对本地页面的文件写入有限制）
- 另存为（Ctrl+Shift+S）：换一个文件名/位置保存
- 导出 PNG（Ctrl+E）：透明背景的电路图

## 桌面版

`winapp/` 是 C++ + WebView2 外壳，最终产物是**单个 `Pcdd.exe`**（`index.html` 已编进 exe）。

环境要求：Visual Studio（带「使用 C++ 的桌面开发」）、Windows SDK、WebView2 Runtime、WebView2 SDK（NuGet 包 `Microsoft.Web.WebView2`，构建脚本会自动从 `%USERPROFILE%\.nuget\packages` 里找）。

```powershell
$cmake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
cd winapp
& $cmake -S . -B build -G 'Visual Studio 18 2026' -A x64
& $cmake --build build --config Release
```

生成物：`winapp\build\Release\Pcdd.exe`。改了 `index.html` 后重新 `cmake --build build --config Release` 会自动重新嵌入。

WebView2 的用户数据（含 localStorage）放在 `%LOCALAPPDATA%\PcddDesktop\UserData`，该目录不可用时改用 exe 旁的 `UserData`；可以在关于-删除数据中删除。

## 主要功能

- 元件：电源、开关、电阻、小灯泡、滑动变阻器、光敏电阻、发光二极管、电流表、电压表、电动机、节点、自定义元件、墙 / 墙（带框）
- 辅助图形：虚线框、文字标注、多边形（正六边形）、椭圆，纯装饰，没有接线柱
- 导线：点击接线柱连线、只走横平竖直、自动绕开墙体
- 滑动变阻器：接线柱可设置为两端 / 只左端（默认）/ 只右端，滑片也能接导线
- 自定义元件：边框任意格点（非四角）都能接线柱，可拖角改大小
- 标注：斜体衬线、支持 `_` 下标 / `^` 上标 / `{}` 分组，可拖动绕元件八个方向摆放
- 每个元件都能在「设置（F2）」里改名、切换开关闭合状态、设置接线柱
- 图层：上移 / 下移，元件和导线共用同一图层顺序
- 撤销、护眼模式、JSON 存档、透明 PNG 导出

## 许可证

[MIT](LICENSE)
