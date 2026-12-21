# Pcdd 桌面版（C++ + WebView2，单文件 exe）

和浏览器版共用上一层的 `index.html`。**构建时 `index.html` 会被编进 exe**，所以最终只发布一个 `Pcdd.exe`，旁边不需要放 `index.html`。

- 打开（Ctrl+O）、保存（Ctrl+S）、Ctrl+Shift+S 另存为、导出 PNG：全部走 Windows 原生文件对话框。
- 顶过一次「打开」或「保存」后，再按 Ctrl+S 直接写回同一个文件，不会再弹对话框。
- 页面通过 `https://pcdd.local/index.html` 加载（WebView2 的 `WebResourceRequested` 直接从内存返回），localStorage 等正常。
- 启动时窗口先显示原生「正在加载…」画面（WebView2 内核启动期间不再空白），页面 `init()` 末尾发 `{cmd:'ready'}` 后切到页面；页面加载完 1.5 秒还没收到 ready 也会兜底显示。

## 构建

环境要求：Visual Studio（带「使用 C++ 的桌面开发」）、Windows SDK、WebView2 Runtime。
WebView2 SDK（NuGet 包 `Microsoft.Web.WebView2`）会自动从 `%USERPROFILE%\.nuget\packages\microsoft.web.webview2\*` 里找最新一份。

```powershell
$cmake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
& $cmake -S . -B build -G 'Visual Studio 18 2026' -A x64
& $cmake --build build --config Release
```

生成物：`build\Release\Pcdd.exe`（已包含网页和 WebView2Loader 静态库）。

改了上一层的 `index.html` 之后重新 `cmake --build build --config Release` 即可，会自动重新生成 `build\embedded_html.h` 并编进 exe。

运行：直接双击 `build\Release\Pcdd.exe`。WebView2 的用户数据（含 localStorage）放在 `%LOCALAPPDATA%\PcddDesktop\UserData`，该目录不可用时改用 exe 旁的 `UserData`；可以在关于-删除数据中删除

> 注意：WebView2 Runtime 是系统组件（Win10/11 一般自带），不走 exe 内嵌；没装的机器会弹提示。

## 文件说明

- `main.cpp`：Win32 窗口 + WebView2，原生对话框，页面与宿主之间的消息桥，启动加载画面
- `embed.cmake`：把 `../index.html` 的字节转成 `embedded_html.h`
- `pcdd.ico` / `pcdd.rc`：程序图标（exe、窗口、任务栏；HTML 里也带了同款 favicon）
- `CMakeLists.txt`：自动找 WebView2 SDK、生成嵌入头文件、编译资源、构建 exe

## 和网页的通信（`index.html` 里的 `hostWebView` 桥）

宿主和页面之间用 `window.chrome.webview.postMessage` 通信，页面检测到 `window.chrome.webview` 存在时自动走原生对话框，否则仍用原来的浏览器保存方式（File System Access API / 下载）。

| 页面 → 宿主 | 宿主 → 页面 |
|---|---|
| `{cmd:'open', id}` | `{id, ok:1, nameB64, dataB64}` |
| `{cmd:'save', id, saveAs:0/1, dataB64}` | `{id, ok:1, nameB64}` |
| `{cmd:'file', id, nameB64, dataB64}`（导出 PNG） | `{id, ok:1, nameB64}` |
| `{cmd:'dirty', dirty:0/1}`（是否有未保存修改） | `{cmd:'askClose'}`（关闭前让页面弹“是否保存”） |
| `{cmd:'closeChoice', choice:0/1}`（页面答复） | |

`ok:0` 表示用户取消；文本和文件名都用 base64 传，避免 JSON 转义问题。

关闭窗口时若页面有未保存修改，宿主会通知页面弹**程序自己的对话框**（“关闭程序”：不保存 / 取消 / 保存），不再用系统的老式 MessageBox：
- 保存 → 保存成功后关闭；
- 不保存 → 直接关闭；
- 取消 → 不关闭。
