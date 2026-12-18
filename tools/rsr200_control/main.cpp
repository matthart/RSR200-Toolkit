// RSR200 Control: the control panel in a window of its own, without a browser.
// It shows the page that the driver (OnAir, SDRangel, FoxSDR ...) or rsr200_server
// serves on the control port, in the system's web view (WebView2 on Windows,
// WebKitGTK on Linux). The page sizes the window to its content and the pin
// button keeps the window on top of the others.
//
//   rsr200_control [port]      (default 55590)
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "webview/webview.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#else
#include <arpa/inet.h>
#include <gtk/gtk.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

// True once something listens on 127.0.0.1:port.
bool portOpen(int port)
{
#ifdef _WIN32
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
#else
    int s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return false;
#endif
    sockaddr_in a;
    std::memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(uint16_t(port));
    ::inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    const bool ok = ::connect(s, reinterpret_cast<sockaddr *>(&a), sizeof(a)) == 0;
#ifdef _WIN32
    ::closesocket(s);
#else
    ::close(s);
#endif
    return ok;
}

// The arguments of a bound call, from its JSON array: "[400,620]" -> {"400", "620"}.
std::vector<std::string> callArgs(const std::string &req)
{
    std::vector<std::string> out;
    std::string cur;
    for (char c : req) {
        if (c == '[' || c == ']' || c == ' ' || c == '"') continue;
        if (c == ',') { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::string waitingPage(int port)
{
    return "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><style>"
           "html,body{margin:0;height:100%;background:#15191f;color:#e6e9ee;font:13px/1.45 'Segoe UI',system-ui,sans-serif}"
           "body{display:flex;flex-direction:column;justify-content:center;gap:8px;padding:0 20px}"
           "b{font-size:15px}span{color:#9aa4b2}i{font-style:normal;color:#f2a93b}</style></head><body>"
           "<b>RSR200 Control</b><span>Waiting for the receiver on 127.0.0.1:" + std::to_string(port) +
           ".</span><span>Start a stream with the RSR200 driver (OnAir, SDRangel, FoxSDR ...) or start "
           "rsr200_server. The panel opens by itself.</span><i>&#9679; waiting</i></body></html>";
}

#ifdef _WIN32
std::string settingsDir()
{
    char path[MAX_PATH];
    if (SHGetFolderPathA(nullptr, CSIDL_APPDATA, nullptr, 0, path) != S_OK) return std::string();
    std::string dir = std::string(path) + "\\SoapyRSR200";
    CreateDirectoryA(dir.c_str(), nullptr);
    return dir;
}
#endif

} // namespace

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    int argc = __argc;
    char **argv = __argv;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    // The web view's cache and settings (the panel's layout) go to %LOCALAPPDATA%, not next to the exe.
    char local[MAX_PATH];
    if (SHGetFolderPathA(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local) == S_OK) {
        std::string d = std::string(local) + "\\SoapyRSR200";
        CreateDirectoryA(d.c_str(), nullptr);
        d += "\\panel-webview";
        SetEnvironmentVariableA("WEBVIEW2_USER_DATA_FOLDER", d.c_str());
    }
#else
int main(int argc, char **argv)
{
#endif
    int port = 55590;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a.compare(0, 5, "port=") == 0) a = a.substr(5);
        const int p = std::atoi(a.c_str());
        if (p > 0 && p < 65536) port = p;
    }
    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/";

    try {
        webview::webview w(false, nullptr);
        w.set_title("RSR200 Control");
        w.set_size(400, 260, WEBVIEW_HINT_NONE);
        void *window = w.window().value();

#ifdef _WIN32
        HWND hwnd = static_cast<HWND>(window);
        // Where the window was last time (if that place is still on a screen).
        const std::string posFile = settingsDir() + "\\panel-window.txt";
        {
            std::ifstream f(posFile);
            int x = 0, y = 0;
            if (f >> x >> y) {
                POINT pt = {x + 40, y + 10};
                if (MonitorFromPoint(pt, MONITOR_DEFAULTTONULL))
                    SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
#endif

        // Called by the page (panel/index.html): window.rsr200NativeResize(width, height)
        // in CSS pixels of the content, and window.rsr200NativeOnTop(true|false).
        w.bind("rsr200NativeResize", [&](const std::string &req) -> std::string {
            const auto a = callArgs(req);
            if (a.size() < 2) return "";
            const int width = std::atoi(a[0].c_str()), height = std::atoi(a[1].c_str());
            if (width >= 200 && height >= 40 && width <= 8000 && height <= 8000) w.set_size(width, height, WEBVIEW_HINT_NONE);
            return "";
        });
        // window.rsr200NativeOpen(url): opens a GitHub page (the update notice) in the default browser.
        w.bind("rsr200NativeOpen", [&](const std::string &req) -> std::string {
            const auto a = callArgs(req);
            if (a.empty() || a[0].compare(0, 19, "https://github.com/") != 0) return "";
            for (char c : a[0])
                if (c == '"' || c == '\'' || c == '\\' || c < ' ') return "";
#ifdef _WIN32
            ShellExecuteA(nullptr, "open", a[0].c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
            const std::string cmd = "xdg-open '" + a[0] + "' >/dev/null 2>&1 &";
            if (std::system(cmd.c_str()) != 0) std::fprintf(stderr, "rsr200_control: could not open %s\n", a[0].c_str());
#endif
            return "";
        });
        w.bind("rsr200NativeOnTop", [&](const std::string &req) -> std::string {
            const auto a = callArgs(req);
            const bool top = !a.empty() && a[0] == "true";
#ifdef _WIN32
            SetWindowPos(hwnd, top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#else
            // Honoured by X11 window managers; Wayland compositors decide for themselves.
            gtk_window_set_keep_above(GTK_WINDOW(window), top ? TRUE : FALSE);
#endif
            return "";
        });

        w.set_html(waitingPage(port));

        // Open the panel as soon as the control port answers. After that the
        // page reconnects by itself when the program restarts the stream.
        std::atomic<bool> run{true};
        std::thread waiter([&] {
            while (run && !portOpen(port)) std::this_thread::sleep_for(std::chrono::seconds(1));
            if (run) w.dispatch([&] { w.navigate(url); });
        });
#ifdef _WIN32
        RECT last = {0, 0, 0, 0};
        bool haveLast = false;
        std::thread tracker([&] {
            while (run) {
                RECT r;
                if (IsWindow(hwnd) && !IsIconic(hwnd) && GetWindowRect(hwnd, &r)) {
                    last = r;
                    haveLast = true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
        });
#endif
        w.run();
        run = false;
        waiter.join();
#ifdef _WIN32
        tracker.join();
        if (haveLast) {
            std::ofstream f(posFile);
            f << last.left << " " << last.top << "\n";
        }
#endif
    } catch (const std::exception &e) {
#ifdef _WIN32
        MessageBoxA(nullptr, (std::string("RSR200 Control could not open its window:\n") + e.what() +
                              "\n\nIt needs the Microsoft Edge WebView2 Runtime (part of Windows 10 and 11).")
                                 .c_str(),
                    "RSR200 Control", MB_ICONERROR);
#else
        std::fprintf(stderr, "rsr200_control: %s\n", e.what());
#endif
        return 1;
    }
    return 0;
}
