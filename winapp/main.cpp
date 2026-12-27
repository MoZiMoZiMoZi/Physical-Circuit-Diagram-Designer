// PcddDesktop: 用 C++ + WebView2 承载编进 exe 的 index.html（单个 exe 即可运行）。
// 打开 / 保存 / 另存为 / 导出 都走 Windows 原生对话框，保存直接写回原文件。
#include <windows.h>
#include <wrl.h>
#include <WebView2.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <cstdint>

#include "embedded_html.h"   // 构建时由 embed.cmake 从 index.html 生成

using Microsoft::WRL::ComPtr;

static HWND g_hwnd = nullptr;
static ComPtr<ICoreWebView2Controller> g_controller;
static ComPtr<ICoreWebView2> g_webview;
static ComPtr<ICoreWebView2Environment> g_env;
static std::wstring g_currentPath;
static std::wstring g_dataDir;        /* WebView2 用户数据目录（退出时删除） */
static bool g_dirty = false;          /* 页面有未保存修改 */
static bool g_closeAsked = false;     /* 已让页面弹“是否保存”对话框，等它回复 */
static bool g_forceClose = false;

/* ---------------- 文本编码 ---------------- */
static std::wstring toW(const std::string& s){
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring out(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
  return out;
}
static std::string toU8(const std::wstring& s){
  if (s.empty()) return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  std::string out(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n, nullptr, nullptr);
  return out;
}

/* ---------------- base64 ---------------- */
static const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static std::string b64enc(const std::string& in){
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  int val = 0, valb = -6;
  for (unsigned char c : in){
    val = (val << 8) + c;
    valb += 8;
    while (valb >= 0){
      out.push_back(B64[(val >> valb) & 0x3F]);
      valb -= 6;
    }
  }
  if (valb > -6) out.push_back(B64[((val << 8) >> (valb + 8)) & 0x3F]);
  while (out.size() % 4) out.push_back('=');
  return out;
}
static std::string b64dec(const std::string& in){
  static int T[256];
  static bool init = false;
  if (!init){
    for (int i = 0; i < 256; i++) T[i] = -1;
    for (int i = 0; i < 64; i++) T[(unsigned char)B64[i]] = i;
    init = true;
  }
  std::string out;
  int val = 0, valb = -8;
  for (unsigned char c : in){
    if (c == '=') break;
    int d = T[c];
    if (d == -1) continue;
    val = (val << 6) + d;
    valb += 6;
    if (valb >= 0){
      out.push_back((char)((val >> valb) & 0xFF));
      valb -= 8;
    }
  }
  return out;
}

/* ---------------- 极简 JSON 取值（只处理我们自己发的平铺对象） ---------------- */
static std::string jstr(const std::string& s, const char* key){
  std::string pat = std::string("\"") + key + "\":\"";
  size_t p = s.find(pat);
  if (p == std::string::npos) return std::string();
  p += pat.size();
  std::string out;
  while (p < s.size()){
    char c = s[p];
    if (c == '\\' && p + 1 < s.size()){ out.push_back(s[p + 1]); p += 2; continue; }
    if (c == '"') break;
    out.push_back(c);
    p++;
  }
  return out;
}
static long long jnum(const std::string& s, const char* key){
  std::string pat = std::string("\"") + key + "\":";
  size_t p = s.find(pat);
  if (p == std::string::npos) return 0;
  p += pat.size();
  while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) p++;
  bool neg = false;
  if (p < s.size() && s[p] == '-'){ neg = true; p++; }
  long long v = 0;
  while (p < s.size() && s[p] >= '0' && s[p] <= '9'){ v = v * 10 + (s[p] - '0'); p++; }
  return neg ? -v : v;
}

/* ---------------- 文件读写 ---------------- */
static std::wstring baseName(const std::wstring& path){
  size_t p = path.find_last_of(L"\\/");
  return p == std::wstring::npos ? path : path.substr(p + 1);
}
static bool fileExists(const std::wstring& path){
  DWORD a = GetFileAttributesW(path.c_str());
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool readAll(const std::wstring& path, std::string& out){
  std::ifstream f(path.c_str(), std::ios::binary);
  if (!f) return false;
  std::ostringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}
static bool writeAll(const std::wstring& path, const std::string& data){
  std::ofstream f(path.c_str(), std::ios::binary | std::ios::trunc);
  if (!f) return false;
  f.write(data.data(), (std::streamsize)data.size());
  return (bool)f;
}

/* ---------------- 原生文件对话框 ---------------- */
static bool pickFile(bool save, const std::wstring& suggested, bool png, std::wstring& outPath){
  ComPtr<IFileDialog> dlg;
  HRESULT hr = save
    ? CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg))
    : CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg));
  if (FAILED(hr)) return false;
  COMDLG_FILTERSPEC types[2];
  if (png){
    types[0] = {L"PNG 图片 (*.png)", L"*.png"};
    types[1] = {L"所有文件 (*.*)", L"*.*"};
  } else {
    types[0] = {L"电路图存档 (*.json)", L"*.json"};
    types[1] = {L"所有文件 (*.*)", L"*.*"};
  }
  dlg->SetFileTypes(2, types);
  dlg->SetDefaultExtension(png ? L"png" : L"json");
  /* 直接保存（还没有当前文件）时，先定位到「文档」，避免停在不可写的位置 */
  if (save && g_currentPath.empty()){
    PWSTR docs = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs)) && docs){
      ComPtr<IShellItem> folder;
      if (SUCCEEDED(SHCreateItemFromParsingName(docs, nullptr, IID_PPV_ARGS(&folder)))){
        dlg->SetFolder(folder.Get());
      }
      CoTaskMemFree(docs);
    }
  }
  if (save && !suggested.empty()) dlg->SetFileName(suggested.c_str());
  if (dlg->Show(g_hwnd) != S_OK) return false;
  ComPtr<IShellItem> item;
  if (FAILED(dlg->GetResult(&item))) return false;
  LPWSTR p = nullptr;
  if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) return false;
  outPath = p;
  CoTaskMemFree(p);
  return true;
}

/* ---------------- 和网页通信 ---------------- */
static void postReply(long long id, bool ok, const std::wstring& name, const std::string& dataB64, const char* err){
  if (!g_webview) return;
  std::string j = "{\"id\":" + std::to_string(id) + ",\"ok\":" + (ok ? "1" : "0");
  if (!name.empty()) j += ",\"nameB64\":\"" + b64enc(toU8(name)) + "\"";
  if (!dataB64.empty()) j += ",\"dataB64\":\"" + dataB64 + "\"";
  if (err) j += ",\"err\":\"" + std::string(err) + "\"";
  j += "}";
  std::wstring w = toW(j);
  g_webview->PostWebMessageAsJson(w.c_str());
}

/* 启动画面：WebView2 启动 + 页面初始化完成前先画这张，完成后才显示 WebView2 */
static bool g_pageReady = false;

static void finishLoading(){
  if (g_pageReady) return;
  g_pageReady = true;
  if (g_controller) g_controller->put_IsVisible(TRUE);
  if (g_hwnd) InvalidateRect(g_hwnd, nullptr, TRUE);
}

static void drawLoading(HDC hdc, const RECT& rc){
  HBRUSH br = CreateSolidBrush(RGB(255, 255, 255));
  FillRect(hdc, &rc, br);
  DeleteObject(br);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, RGB(60, 60, 60));
  HFONT f1 = CreateFontW(-24, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
  HFONT old = (HFONT)SelectObject(hdc, f1);
  RECT r = rc;
  DrawTextW(hdc, L"正在加载…", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  SelectObject(hdc, old);
  DeleteObject(f1);
}

static void scheduleDeleteDir(const std::wstring& dir);

static void handleMessage(const std::string& s){
  std::string cmd = jstr(s, "cmd");
  long long id = jnum(s, "id");
  if (cmd == "ready"){
    finishLoading();
    return;
  }
  if (cmd == "dirty"){
    g_dirty = jnum(s, "dirty") != 0;
    if (g_hwnd) SetWindowTextW(g_hwnd, g_dirty ? L"● 电路图绘制" : L"电路图绘制");
    return;
  }
  if (cmd == "forgetFile"){
    g_currentPath.clear();   /* 新建后与旧文件断开，下次保存重新选位置 */
    return;
  }
  if (cmd == "clearData"){
    /* 页面点了“删除数据”：关闭程序并清除 UserData（平时关闭不删除） */
    scheduleDeleteDir(g_dataDir);
    g_forceClose = true;
    if (g_hwnd) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    return;
  }
  if (cmd == "openUrl"){
    std::string u = jstr(s, "url");
    if (!u.empty()){
      std::wstring w = toW(u);
      ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    return;
  }
  if (cmd == "closeChoice"){
    g_closeAsked = false;
    if (jnum(s, "choice") != 0){
      g_forceClose = true;
      if (g_hwnd) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    }
    return;
  }
  if (cmd == "open"){
    std::wstring path;
    if (!pickFile(false, L"", false, path)){ postReply(id, false, L"", "", nullptr); return; }
    std::string text;
    if (!readAll(path, text)){ postReply(id, false, L"", "", "read"); return; }
    g_currentPath = path;
    postReply(id, true, baseName(path), b64enc(text), nullptr);
  } else if (cmd == "save"){
    std::string data = b64dec(jstr(s, "dataB64"));
    bool saveAs = jnum(s, "saveAs") != 0;
    std::wstring path = g_currentPath;
    if (saveAs || path.empty()){
      std::wstring suggested = path.empty() ? std::wstring(L"电路图.json") : baseName(path);
      if (!pickFile(true, suggested, false, path)){ postReply(id, false, L"", "", nullptr); return; }
    }
    if (!writeAll(path, data)){ postReply(id, false, L"", "", "write"); return; }
    g_currentPath = path;
    postReply(id, true, baseName(path), "", nullptr);
  } else if (cmd == "file"){
    std::wstring name = toW(b64dec(jstr(s, "nameB64")));
    std::string bytes = b64dec(jstr(s, "dataB64"));
    std::wstring path;
    if (!pickFile(true, name.empty() ? std::wstring(L"导出.png") : name, true, path)){
      postReply(id, false, L"", "", nullptr);
      return;
    }
    if (!writeAll(path, bytes)){ postReply(id, false, L"", "", "write"); return; }
    postReply(id, true, baseName(path), "", nullptr);
  }
}

/* ---------------- 窗口 ---------------- */
/* 程序关闭后删除 UserData：WebView2 子进程退出有延迟，用后台命令稍等一会儿再删 */
static void scheduleDeleteDir(const std::wstring& dir){
  if (dir.empty()) return;
  /* 等 WebView2 子进程退出，多试几次直到文件夹删掉 */
  std::wstring cmd = L"cmd.exe /c ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + dir + L"\""
    L" & ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + dir + L"\""
    L" & ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + dir + L"\"";
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  std::vector<wchar_t> buf(cmd.begin(), cmd.end());
  buf.push_back(L'\0');
  if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)){
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l){
  switch (m){
    case WM_SIZE:
      if (g_controller){
        RECT rc;
        GetClientRect(h, &rc);
        g_controller->put_Bounds(rc);
      }
      if (!g_pageReady) InvalidateRect(h, nullptr, FALSE);
      return 0;
    case WM_ERASEBKGND:
      if (!g_pageReady) return 1;   /* 加载画面自己画背景，避免闪烁 */
      break;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC hdc = BeginPaint(h, &ps);
      if (!g_pageReady){
        RECT rc;
        GetClientRect(h, &rc);
        drawLoading(hdc, rc);
      }
      EndPaint(h, &ps);
      return 0;
    }
    case WM_TIMER:
      if (w == 1){
        KillTimer(h, 1);
        finishLoading();   /* 页面没发 ready 时的兜底 */
      }
      return 0;
    case WM_CLOSE:
      if (!g_pageReady || !g_dirty || g_forceClose){
        KillTimer(h, 1);
        if (g_controller){ g_controller->Close(); g_controller.Reset(); }
        DestroyWindow(h);
        return 0;
      }
      /* 用页面自己的对话框问“是否保存”，不用系统的老式 MessageBox */
      if (!g_closeAsked){
        g_closeAsked = true;
        if (g_webview) g_webview->PostWebMessageAsJson(L"{\"cmd\":\"askClose\"}");
      }
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

/* 找一个可写的缓存目录：优先 %LOCALAPPDATA%\PcddDesktop\UserData，不行再用 exe 旁边的 UserData */
static std::wstring chooseDataDir(const std::wstring& exeDir){
  PWSTR localApp = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp){
    std::wstring base = std::wstring(localApp) + L"\\PcddDesktop";
    CreateDirectoryW(base.c_str(), nullptr);
    std::wstring dir = base + L"\\UserData";
    CoTaskMemFree(localApp);
    if (CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) return dir;
  }
  std::wstring dir = exeDir + L"\\UserData";
  if (CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) return dir;
  return std::wstring();
}

static void initWebView2(const std::wstring& exeDir){
  g_dataDir = chooseDataDir(exeDir);
  std::wstring& dataDir = g_dataDir;

  HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, dataDir.empty() ? nullptr : dataDir.c_str(), nullptr,
    Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
      [](HRESULT res, ICoreWebView2Environment* env) -> HRESULT {
        if (FAILED(res) || !env){
          MessageBoxW(g_hwnd, L"创建 WebView2 环境失败，请确认已安装 Microsoft Edge WebView2 Runtime。", L"电路图绘制", MB_ICONERROR);
          return S_OK;
        }
        g_env = env;
        env->CreateCoreWebView2Controller(g_hwnd,
          Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [](HRESULT res2, ICoreWebView2Controller* ctrl) -> HRESULT {
              if (FAILED(res2) || !ctrl) return S_OK;
              g_controller = ctrl;
              g_controller->put_IsVisible(FALSE);   /* 先藏起来，等页面 ready 再显示 */
              g_controller->get_CoreWebView2(&g_webview);
              if (!g_webview) return S_OK;

              /* 兜底：页面加载完了 1.5 秒还没发 ready，也把 WebView2 显示出来 */
              g_webview->add_NavigationCompleted(
                Microsoft::WRL::Callback<ICoreWebView2NavigationCompletedEventHandler>(
                  [](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
                    if (g_hwnd) SetTimer(g_hwnd, 1, 1500, nullptr);
                    return S_OK;
                  }).Get(), nullptr);

              ComPtr<ICoreWebView2Settings> st;
              if (SUCCEEDED(g_webview->get_Settings(&st)) && st){
                st->put_IsStatusBarEnabled(FALSE);
                st->put_AreDefaultContextMenusEnabled(FALSE);
              }
              RECT rc;
              GetClientRect(g_hwnd, &rc);
              g_controller->put_Bounds(rc);

              g_webview->add_WebMessageReceived(
                Microsoft::WRL::Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                  [](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                    LPWSTR json = nullptr;
                    if (SUCCEEDED(args->get_WebMessageAsJson(&json)) && json){
                      std::string s = toU8(json);
                      CoTaskMemFree(json);
                      handleMessage(s);
                    }
                    return S_OK;
                  }).Get(), nullptr);

              /* 内嵌的 index.html：拦截 https://pcdd.local/index.html，直接从内存返回 */
              g_webview->AddWebResourceRequestedFilter(L"https://pcdd.local/*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
              g_webview->add_WebResourceRequested(
                Microsoft::WRL::Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                  [](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                    if (!g_env) return S_OK;
                    ComPtr<ICoreWebView2WebResourceRequest> req;
                    if (FAILED(args->get_Request(&req)) || !req) return S_OK;
                    LPWSTR uri = nullptr;
                    if (FAILED(req->get_Uri(&uri)) || !uri) return S_OK;
                    std::wstring u(uri);
                    CoTaskMemFree(uri);
                    if (u.find(L"pcdd.local/index.html") == std::wstring::npos) return S_OK;
                    IStream* mem = SHCreateMemStream(kIndexHtml, kIndexHtmlLen);
                    if (!mem) return S_OK;
                    ComPtr<ICoreWebView2WebResourceResponse> resp;
                    g_env->CreateWebResourceResponse(mem, 200, L"OK",
                      L"Content-Type: text/html; charset=utf-8\r\n", &resp);
                    mem->Release();
                    if (resp) args->put_Response(resp.Get());
                    return S_OK;
                  }).Get(), nullptr);

              g_webview->Navigate(L"https://pcdd.local/index.html");
              return S_OK;
            }).Get());
        return S_OK;
      }).Get());

  if (FAILED(hr)){
    MessageBoxW(g_hwnd, L"缺少 WebView2 Runtime，请先安装 Microsoft Edge WebView2 Runtime。", L"电路图绘制", MB_ICONERROR);
  }
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show){
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hi;
  wc.lpszClassName = L"PcddWindow";
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
  wc.hIcon = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
  wc.hIconSm = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
  RegisterClassExW(&wc);

  int w = 1500, h = 950;
  RECT wa{};
  if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)){
    int sw = wa.right - wa.left, sh = wa.bottom - wa.top;
    if (sw > 0 && sh > 0){
      if (w > sw) w = sw;
      if (h > sh) h = sh;
    }
  }
  RECT rc{0, 0, w, h};
  AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
  g_hwnd = CreateWindowExW(0, L"PcddWindow", L"电路图绘制", WS_OVERLAPPEDWINDOW,
    CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
    nullptr, nullptr, hi, nullptr);
  if (!g_hwnd) return 1;
  ShowWindow(g_hwnd, show);
  UpdateWindow(g_hwnd);

  /* 网页已编进 exe，这里只需要 exe 所在目录来放缓存 */
  wchar_t exePath[MAX_PATH];
  GetModuleFileNameW(nullptr, exePath, MAX_PATH);
  std::wstring exeDir = exePath;
  size_t slash = exeDir.find_last_of(L"\\/");
  if (slash != std::wstring::npos) exeDir = exeDir.substr(0, slash);

  initWebView2(exeDir);

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)){
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  CoUninitialize();
  return 0;
}
