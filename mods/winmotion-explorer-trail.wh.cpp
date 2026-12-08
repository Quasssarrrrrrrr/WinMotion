// ==WindhawkMod==
// @id              winmotion-explorer-trail
// @name            WinMotion Explorer Trail
// @description     Proportional minimize, restore and close transitions with a composited motion trail for ordinary desktop app windows, including custom title bars.
// @version         0.3.2
// @author          WinMotion project (adapted from Abdullah Masood and contributors)
// @include         *
// @exclude         dwm.exe
// @exclude         LogonUI.exe
// @exclude         consent.exe
// @exclude         StartMenuExperienceHost.exe
// @exclude         ShellExperienceHost.exe
// @exclude         TextInputHost.exe
// @exclude         SearchHost.exe
// @exclude         GameBar.exe
// @exclude         GameBarFTServer.exe
// @exclude         steam.exe
// @exclude         steamwebhelper.exe
// @exclude         windhawk.exe
// @compilerOptions -ldwmapi -lgdi32 -ld2d1 -lole32 -loleaut32 -luuid -lshell32 -ladvapi32 -ld3d11 -ldcomp -ldxgi
// @license         MIT
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# WinMotion Explorer Trail
按窗口特征识别桌面应用，同一套动效可用于新安装的软件。文件管理器沿用原有识别方式。直接使用减号、任务栏还原和右上角的关闭按钮。
探测不到对应任务栏按钮时，采用任务栏上的估计位置。关闭单个标签页时，窗口仍然存在。
多个动效模组同时处理同一个窗口时可能重叠，测试时请只启用一个接管最小化、还原和关闭的模组。

Window event handling, snapshot capture and lifecycle derived from MacOS Minimize Animation 3.2.2
by Abdullah Masood, with contributions from Potassiumuncher and MrCrustyToast and credited
Firefox compatibility work from ReDrag. Source: https://github.com/ramensoftware/windhawk-mods/blob/main/mods/macos-minimize-animation.wh.cpp
Upstream Git blob: 7702308ddc956c250ab84c6dcc740bcc25b37c10.
The WinMotion renderer replaces the genie warp with aspect-preserving scaling and a temporal trail.
*/
// ==/WindhawkModReadme==

/*
MIT License

Copyright (c) Abdullah Masood and the upstream contributors to MacOS Minimize Animation
Copyright (c) WinMotion contributors for the original rendering changes

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

// ==WindhawkModSettings==
/*
- skipBrowsers: false
  $name: 为 Edge、Chrome、Firefox 保留系统动画
- useOutlineFallback: true
  $name: 应用无法提供窗口画面时，用主题色轮廓播放动效
- animateDesktopLaunch: true
  $name: 新开其他应用的主窗口时播放展开动效
- animateTrayHide: false
  $name: 其他应用隐藏到托盘时也播放收起动效（实验）
- motionTrail: true
  $name: 动态拖影
- animateNewFolders: false
  $name: 新开文件管理器窗口时播放展开动效
- minimizeMs: 275
  $name: 最小化时长（毫秒）
- restoreMs: 350
  $name: 还原时长（毫秒）
- closeMs: 225
  $name: 关闭时长（毫秒）
*/
// ==/WindhawkModSettings==

#include <windows.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <math.h>
#include <atomic>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <new>
#include <memory>
#include <vector>
#include <string>
#include <algorithm>
#include <d3d11.h>
#include <dcomp.h>
#include <wrl/client.h>
#undef min
#undef max
#include <cwctype>
#include <uiautomation.h>
#include <shellapi.h>
#include <oleacc.h>

#ifndef DWMWA_EXTENDED_FRAME_BOUNDS
#define DWMWA_EXTENDED_FRAME_BOUNDS 9
#endif

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 2
#endif

// High-resolution waitable timer flag (Win10 1803+). The kernel rejects the
// flag on 1709 and earlier (and Win7/8.1), so CreateWaitableTimerExW is retried
// without it; the pacer then just ticks coarser. A plain Sleep(1) floor keeps
// the loop from ever degrading to a busy spin.
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

// Ported from Potassiumuncher's genie engine (github.com/Potassiumuncher).
#define PI 3.14159265f
#define COMPAT_TASKBAR_HEIGHT 70
#define COMPAT_ICON_SIZE      33
// Close-animation completion marker for a held ShowWindowAsync(SW_HIDE).
#define MACGENIE_ASYNC_HIDE (WM_APP + 0x4A1)

// Ported from Potassiumuncher's genie engine (github.com/Potassiumuncher).
struct Geometry { float x, y, width, height; };

typedef LRESULT (WINAPI *DefWindowProcW_t)(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
DefWindowProcW_t DefWindowProcW_Original;

typedef BOOL (WINAPI *DestroyWindow_t)(HWND hWnd);
DestroyWindow_t DestroyWindow_Original;

typedef BOOL (WINAPI *ShowWindow_t)(HWND hWnd, int nCmdShow);
ShowWindow_t ShowWindow_Original;

typedef BOOL (WINAPI *ShowWindowAsync_t)(HWND hWnd, int nCmdShow);
ShowWindowAsync_t ShowWindowAsync_Original;

typedef BOOL (WINAPI *SetWindowPlacement_t)(HWND hWnd, const WINDOWPLACEMENT* lpwndpl);
SetWindowPlacement_t SetWindowPlacement_Original;

typedef BOOL (WINAPI *CloseWindow_t)(HWND hWnd);
CloseWindow_t CloseWindow_Original;

typedef BOOL (WINAPI *SetWindowPos_t)(HWND hWnd, HWND hWndInsertAfter, int X, int Y,
                                      int cx, int cy, UINT uFlags);
SetWindowPos_t SetWindowPos_Original;

// Shared Direct2D factory (multi-threaded: several worker threads may render at
// once). Ported from Potassiumuncher's genie engine.
enum class WindowHost { Explorer, Notepad, Browser, Desktop, Other };
static WindowHost host=WindowHost::Other;
static std::atomic<bool> includeBrowsers{true}, useOutlineFallback{true};

static bool IsHelperArg(PCWSTR arg) {
    return !_wcsnicmp(arg,L"--type=",7) || !_wcsicmp(arg,L"--type") ||
        !_wcsicmp(arg,L"-contentproc") || !_wcsicmp(arg,L"--crashpad-handler");
}
static WindowHost IdentifyHost() {
    wchar_t path[MAX_PATH]{};
    DWORD count=GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
    if (!count || count>=ARRAYSIZE(path)) return WindowHost::Other;
    PCWSTR name=wcsrchr(path,L'\\');
    name=name ? name+1 : path;
    if (!_wcsicmp(name,L"explorer.exe")) return WindowHost::Explorer;
    if (!_wcsicmp(name,L"notepad.exe")) return WindowHost::Notepad;
    int argc=0; auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    bool helper=false;
    if(argv) { for(int i=1;i<argc;++i) helper |= IsHelperArg(argv[i]); LocalFree(argv); }
    if(helper) return WindowHost::Other;
    if(!_wcsicmp(name,L"msedge.exe") || !_wcsicmp(name,L"chrome.exe") ||
       !_wcsicmp(name,L"firefox.exe")) return WindowHost::Browser;
    return WindowHost::Desktop;
}

static bool DesktopFrame(WindowHost kind, PCWSTR cls, LONG_PTR style,LONG_PTR ex,bool owned) {
    if(kind==WindowHost::Explorer)
        return !_wcsicmp(cls,L"CabinetWClass") || !_wcsicmp(cls,L"ExploreWClass");
    if(kind==WindowHost::Other || (style&WS_CHILD) ||
       (ex&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE)) || (owned && !(ex&WS_EX_APPWINDOW))) return false;
    if(!_wcsicmp(cls,L"Static") || !_wcsicmp(cls,L"tooltips_class32") ||
       !_wcsicmp(cls,L"#32768") || !_wcsicmp(cls,L"Progman") || !_wcsicmp(cls,L"WorkerW") ||
       !_wcsicmp(cls,L"Xaml_WindowedPopupClass") || !_wcsicmp(cls,L"Windows.UI.Input.InputSite.WindowClass")) return false;
    if(kind==WindowHost::Notepad && (!_wcsicmp(cls,L"Notepad") ||
        !_wcsicmp(cls,L"WinUIDesktopWin32WindowClass"))) return true;
    const bool caption=(style&WS_CAPTION)==WS_CAPTION;
    if(!_wcsicmp(cls,L"#32770")) return !owned && caption && (style&WS_MINIMIZEBOX);
    return (style&(WS_MINIMIZEBOX|WS_MAXIMIZEBOX)) || (caption && (style&WS_SYSMENU)) ||
           (ex&WS_EX_APPWINDOW);

}

struct WindowIntent {
    bool up, ownedCloak, cancelled;
};
static std::unordered_map<HWND,std::shared_ptr<WindowIntent>> intents;


struct MacGenieAnimData {
    std::shared_ptr<WindowIntent> intent;
    UINT32 paper=0xff202020u;
    HWND hRealWnd;
    HBITMAP hBitmap;      // 32-bit top-down premultiplied DIB snapshot (w x h)
    void* pBits;          // its bits (fed straight to D2D CreateBitmap)
    RECT targetRect;      // the window's DWM extended-frame rect when anim started
    HMONITOR hMon;        // monitor the genie targets (window's when multi-monitor
                          // support is on, else the primary)
    int width;
    int height;
    int targetDockX;      // taskbar button X located via UI Automation
    bool freshLaunch=false;
    POINT launchOrigin{};
    BOOL isRising;        // FALSE = minimize (flow in), TRUE = restore (flow out)
    LONG_PTR originalExStyle;
    BOOL hiddenByCloak;   // rising only: TRUE = hidden via DWM cloak (restore and
                          // launch paths), FALSE = via WS_EX_LAYERED + alpha 0
                          // (launch of a Firefox-family first window)
    HANDLE hFirstFrameShown; // falling only: event signaled once the ghost's first
                             // frame is composed; NULL when unused
    int durationMs;
    // Auto-hide "unhide" (deferred minimize) - Potassiumuncher's engine. Only used
    // on the DefWindowProcW SC_MINIMIZE path when the taskbar is set to auto-hide.
    BOOL requestedUnhide;
    HWND hNextApp;
    int  unhideDurationMs;
    BOOL deferredMinimize;
    // Close animation (MrCrustyToast). Falling only: the window flows to the
    // close-direction edge instead of the taskbar, and the teardown finishes the
    // close the hook held back (see closeMsg).
    BOOL isClosing;
    // How the teardown completes the close: WM_DESTROY = nothing (the hook lets
    // the held DestroyWindow / hide through once we're done), WM_CLOSE /
    // WM_SYSCOMMAND = repost that close, MACGENIE_ASYNC_HIDE = ShowWindowAsync(SW_HIDE).
    UINT closeMsg;
};

// Handed to MacGenieLaunchThread: the window, its TRUE pre-hide extended style
// (captured at the hook site, before any WS_EX_LAYERED was added) and how the hook
// hid it, so the worker can undo exactly that hide.
struct MacGenieLaunchData {
    HWND     hWnd;
    POINT origin{};
    HANDLE cookie=nullptr;
    LONG_PTR originalExStyle;
    BOOL     hiddenByCloak;   // TRUE = DWM cloak, FALSE = WS_EX_LAYERED + alpha 0
};

// Cached snapshot for the restore animation. The DIB section owns pBits, so
// DeleteObject(hBmp) frees both. Snapshot model from Potassiumuncher's engine.
struct SnapCache { HBITMAP hBmp; void* pBits; int w; int h; UINT32 paper; };

// --- THE VAULTS ---
std::unordered_map<HWND, SnapCache> g_SnapshotCache;
std::unordered_map<HWND, int> g_IconPositions;            // per-window learned icon X
// Window properties belong to one HWND lifetime, including windows which handle
// their destruction messages without forwarding them to DefWindowProc.
static constexpr wchar_t kLaunchState[]=L"WinMotionTrail_LaunchState_032";
static const HANDLE launchSeen=reinterpret_cast<HANDLE>(UINT_PTR(1));
static std::unordered_map<HWND,MacGenieLaunchData> pendingLaunches;
static UINT_PTR nextLaunchCookie=1;  // guarded by g_CacheMutex
std::unordered_set<HWND> g_AnimActive;   // windows with a genie currently in flight
std::mutex g_CacheMutex;

// --- SETTINGS ---
std::atomic<int> g_minMs{275}, g_restoreMs{350}, g_closeMs{225};
std::atomic<bool> g_trail{true};
// First release targets File Explorer windows. Fresh launches keep the system transition.
std::atomic<bool> g_openAnimation{true}, g_launchAnimation{false}, g_multiMonitor{true};
std::atomic<int> g_unhideDurationMs{275};
std::atomic<bool> g_unhideEnabled{false}, g_closeAnimation{true}, g_hideAsClose{false};

// --- UNLOAD COORDINATION ---
// Windhawk unmaps the mod DLL right after Wh_ModUninit returns, so a worker thread
// still running mod code at that point (even just its function epilogue) would
// crash its host process. Every worker is started through MacGenieSpawnWorker,
// which keeps its handle and refuses new workers once g_unloading is set (checked
// under the same lock). Wh_ModBeforeUninit sets the flag, the workers notice it
// and wind down, and Wh_ModUninit - which runs after the hooks are disabled, so no
// new worker can appear - joins every handle before the DLL goes away. The join
// doesn't pump messages (that could re-enter hooks), and no worker sends a message
// to the unloading thread once g_unloading is set.
std::atomic<bool> g_unloading{false};
std::mutex g_WorkerThreadsMutex;
std::vector<HANDLE> g_WorkerThreads;

// Returns false (nothing started) when unloading or CreateThread fails; callers
// then undo their hide exactly as on any other failed start.
static bool MacGenieSpawnWorker(LPTHREAD_START_ROUTINE proc, void* param) {
    std::lock_guard<std::mutex> lock(g_WorkerThreadsMutex);
    if (g_unloading.load(std::memory_order_relaxed)) return false;
    // Drop handles of workers that already finished.
    for (size_t i = g_WorkerThreads.size(); i-- > 0;) {
        if (WaitForSingleObject(g_WorkerThreads[i], 0) == WAIT_OBJECT_0) {
            CloseHandle(g_WorkerThreads[i]);
            g_WorkerThreads.erase(g_WorkerThreads.begin() + i);
        }
    }
    HANDLE hThread = CreateThread(NULL, 0, proc, param, 0, NULL);
    if (!hThread) return false;
    g_WorkerThreads.push_back(hThread);
    return true;
}

static int WMReadDuration(PCWSTR name, int fallback) {
    int value=Wh_GetIntSetting(name);
    return value>0 ? std::clamp(value,80,1200) : fallback;
}
void MacGenieLoadSettings() {
    g_minMs.store(WMReadDuration(L"minimizeMs",275));
    g_restoreMs.store(WMReadDuration(L"restoreMs",350));
    g_closeMs.store(WMReadDuration(L"closeMs",225));
    includeBrowsers.store(Wh_GetIntSetting(L"skipBrowsers")==0);
    useOutlineFallback.store(Wh_GetIntSetting(L"useOutlineFallback")!=0);
    g_trail.store(Wh_GetIntSetting(L"motionTrail")!=0);
    g_launchAnimation.store(Wh_GetIntSetting(host==WindowHost::Explorer ? L"animateNewFolders":L"animateDesktopLaunch")!=0);
    g_hideAsClose.store(host!=WindowHost::Explorer && Wh_GetIntSetting(L"animateTrayHide")!=0);
}
static bool IsTargetMainWindow(HWND hwnd) {
    if(host==WindowHost::Browser && !includeBrowsers.load(std::memory_order_relaxed)) return false;
    DWORD owner=0;
    if(!hwnd || !GetWindowThreadProcessId(hwnd,&owner) || owner!=GetCurrentProcessId()) return false;
    WCHAR cls[96]{};
    if(!GetClassNameW(hwnd,cls,ARRAYSIZE(cls))) return false;
    if(GetAncestor(hwnd,GA_ROOT)!=hwnd) return false;
    const auto style=GetWindowLongPtrW(hwnd,GWL_STYLE), ex=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
    if(!DesktopFrame(host,cls,style,ex,GetWindow(hwnd,GW_OWNER)!=nullptr)) return false;
    if(host!=WindowHost::Explorer && (style&WS_CAPTION)!=WS_CAPTION &&
       !(style&(WS_MINIMIZEBOX|WS_MAXIMIZEBOX)) && !IsIconic(hwnd)) {
        RECT rect{};
        if(!GetWindowRect(hwnd,&rect) || rect.right-rect.left<160 || rect.bottom-rect.top<100) return false;
        MONITORINFO mi{}; mi.cbSize=sizeof(mi);
        if(!IsZoomed(hwnd) && GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&mi) &&
           rect.left<=mi.rcMonitor.left && rect.top<=mi.rcMonitor.top &&
           rect.right>=mi.rcMonitor.right && rect.bottom>=mi.rcMonitor.bottom) return false;
    }
    return true;
}
// Called with g_CacheMutex held. A pending launch owns the first show.
static void MarkShownLocked(HWND window) {
    if (!GetPropW(window,kLaunchState)) SetPropW(window,kLaunchState,launchSeen);
}
static bool EnsureGraphics();
static bool MacGenieIsExcluded(HWND hwnd) {
    BOOL animations=TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animations,0);
    DWORD affinity=WDA_NONE;
    return !IsTargetMainWindow(hwnd) || !animations ||
        (GetWindowDisplayAffinity(hwnd,&affinity) && affinity!=WDA_NONE);
}

void MacGenieSetDwmTransitions(HWND hWnd, BOOL enable) {
    BOOL disable = !enable;
    DwmSetWindowAttribute(hWnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disable, sizeof(disable));
}

// Hide / show a window at the DWM level. A cloaked window is simply not rendered
// (frame included) while staying "visible" to Win32 and painting normally
// underneath, so a restore can happen invisibly under the genie with no
// layered-surface rebuild flash. Kept from MINE in preference to HIS's
// WS_EX_LAYERED + alpha 0 restore hide, which flashes the bare frame.
void MacGenieSetCloak(HWND hWnd, BOOL cloak) {
    DwmSetWindowAttribute(hWnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
}

// Undo a rising caller's pre-animation hide (used whenever the animation can't run
// or is refused): uncloak or un-hide depending on how the window was hidden, and
// re-enable its DWM transitions.
static void MacGenieUndoRisingHide(HWND hWnd, LONG_PTR originalExStyle, BOOL cloakHidden) {
    if (cloakHidden) {
        MacGenieSetCloak(hWnd, FALSE);
    } else {
        SetLayeredWindowAttributes(hWnd, 0, 255, LWA_ALPHA);
        if (!(originalExStyle & WS_EX_LAYERED)) {
            SetWindowLongPtrW(hWnd, GWL_EXSTYLE, GetWindowLongPtrW(hWnd,GWL_EXSTYLE) & ~WS_EX_LAYERED);
        }
    }
    MacGenieSetDwmTransitions(hWnd, TRUE);
}

// Should we animate this window at all? Skip child / tiny windows so the effect
// only fires on real top-level windows. The size check stays on the placement /
// window rect; the animation geometry (below) uses the DWM extended frame bounds.
static bool MacGenieShouldAnimate(HWND hWnd) {
    if (MacGenieIsExcluded(hWnd)) return false;
    LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
    if (style & WS_CHILD) return false;

    RECT r;
    if (IsIconic(hWnd)) {
        WINDOWPLACEMENT wp;
        wp.length = sizeof(wp);
        if (!GetWindowPlacement(hWnd, &wp)) return false;
        r = wp.rcNormalPosition;
    } else if (!GetWindowRect(hWnd, &r)) {
        return false;
    }
    if ((r.right - r.left) < 40 || (r.bottom - r.top) < 40) return false;
    return EnsureGraphics();
}

// A real, top-level window with a title bar (skips child windows, tool windows,
// and borderless popups / menus / tooltips / splash screens).
static bool MacGenieIsLaunchWindow(HWND hWnd) {
    if (!hWnd) return false;
    if (GetAncestor(hWnd, GA_ROOT) != hWnd) return false;
    LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
    if (host==WindowHost::Explorer && !(style&WS_CAPTION)) return false;
    LONG_PTR exStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if (exStyle & WS_EX_TOOLWINDOW) return false;
    return MacGenieShouldAnimate(hWnd);
}

// -------------------------------------------------------------------------
// Find the taskbar on the same monitor as the folder window.
HWND FindTaskbarForMonitor(HMONITOR hMon) {
    HWND hMainTray = FindWindowW(L"Shell_TrayWnd", NULL);
    HMONITOR mainMon = MonitorFromWindow(hMainTray, MONITOR_DEFAULTTOPRIMARY);
    if (hMon == mainMon || !hMon) return hMainTray;

    HWND hSecTray = NULL;
    while ((hSecTray = FindWindowExW(NULL, hSecTray, L"Shell_SecondaryTrayWnd", NULL)) != NULL) {
        if (MonitorFromWindow(hSecTray, MONITOR_DEFAULTTONULL) == hMon) {
            return hSecTray;
        }
    }
    return hMainTray;
}

// Close animation teardown, run by both render threads once the genie is done
// (MrCrustyToast). The hook that started a close keeps the real window cloaked;
// how the close is completed depends on what the hook held back:
//  - WM_DESTROY: nothing here - the DestroyWindow / hide hook is waiting for this
//    thread to finish and then lets the app's call through itself;
//  - MACGENIE_ASYNC_HIDE: perform the app's ShowWindowAsync(SW_HIDE) now;
//  - WM_CLOSE / WM_SYSCOMMAND: repost the swallowed close with a bypass marker.
// The window is uncloaked once it is gone or hidden (or after a bounded wait, e.g.
// when the app showed a "save changes?" prompt and the close was cancelled).
// While unloading, the held close is still completed - posted plainly, since the
// hooks are going away and will no longer intercept it - and the cloak undone.
static void MacGenieFinishClose(MacGenieAnimData* data) {
    HWND hWnd = data->hRealWnd;
    if (!IsWindow(hWnd)) return;
    if (g_unloading.load(std::memory_order_relaxed)) {
        MacGenieSetCloak(hWnd, FALSE);
        MacGenieSetDwmTransitions(hWnd, TRUE);
        RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating");
        RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseBypass");
        if (data->closeMsg == MACGENIE_ASYNC_HIDE) {
            ShowWindowAsync_Original(hWnd, SW_HIDE);
        } else if (data->closeMsg == WM_SYSCOMMAND) {
            PostMessageW(hWnd, WM_SYSCOMMAND, SC_CLOSE, 0);
        } else if (data->closeMsg == WM_CLOSE) {
            PostMessageW(hWnd, WM_CLOSE, 0, 0);
        }
        return;
    }
    if (data->closeMsg == WM_DESTROY) return;

    SetPropW(hWnd, L"WinMotionExplorerTrail_CloseHandled", (HANDLE)1);
    int waitSteps;
    if (data->closeMsg == MACGENIE_ASYNC_HIDE) {
        ShowWindowAsync_Original(hWnd, SW_HIDE);
        waitSteps = 50;
    } else {
        SetPropW(hWnd, L"WinMotionExplorerTrail_CloseBypass", (HANDLE)1);
        if (data->closeMsg == WM_SYSCOMMAND) {
            PostMessageW(hWnd, WM_SYSCOMMAND, SC_CLOSE, 0);
        } else {
            PostMessageW(hWnd, WM_CLOSE, 0, 0);
        }
        waitSteps = 200;
    }
    for (int i = 0; i < waitSteps && IsWindow(hWnd) && IsWindowVisible(hWnd) &&
                    !g_unloading.load(std::memory_order_relaxed); ++i) {
        Sleep(10);
    }
    if (IsWindow(hWnd)) {
        MacGenieSetCloak(hWnd, FALSE);
        RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating");
        MacGenieSetDwmTransitions(hWnd, TRUE);
        // Still visible: the app cancelled the close (e.g. "close all tabs?" ->
        // No). Re-arm so the next close of this window animates again.
        if (IsWindowVisible(hWnd)) {
            RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseHandled");
            RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseBypass");
        }
    }
}

// Run by both render threads when they couldn't set up rendering (out of memory /
// GDI objects, or nothing of the canvas on screen): no frame is drawn and the
// common teardown completes the operation. A minimize hook waiting on the
// first-frame event is released by the teardown itself, after DWM transitions
// are back on, so the system animation plays instead. A close hook only cloaks
// the window once that event fires, so release it here and hold the close for
// the animation's length - the same order as a played genie, so
// MacGenieFinishClose never uncloaks before the hook has cloaked.
static void MacGenieSkipRender(MacGenieAnimData* data) {
    if (!data->isClosing || !data->hFirstFrameShown) return;
    SetEvent(data->hFirstFrameShown);
    // Chunked so an unload (which joins this thread) never waits it out.
    int remaining = data->durationMs;
    while (remaining > 0 && !g_unloading.load(std::memory_order_relaxed)) {
        int chunk = remaining < 20 ? remaining : 20;
        Sleep(chunk);
        remaining -= chunk;
    }
}

// The three curves and temporal sampling weights follow the approved palette study.
static float WMProgress(float elapsed, float duration, bool rising, bool closing) {
    float x = fminf(1.f, fmaxf(0.f, elapsed / duration));
    if (x <= 0 || x >= 1) return rising ? x : 1.f - x;
    const float x1 = rising ? .2f : .38f;
    const float y1 = rising ? .8f : (closing ? .04f : .02f);
    const float x2 = rising ? .2f : (closing ? .46f : .36f);
    float lo = 0, hi = 1;
    for (int i = 0; i < 16; ++i) {
        float t = (lo + hi) * .5f, u = 1 - t;
        float at = 3*u*u*t*x1 + 3*u*t*t*x2 + t*t*t;
        if (at < x) lo = t; else hi = t;
    }
    float t = (lo + hi) * .5f, u = 1 - t;
    float p = 3*u*u*t*y1 + 3*u*t*t + t*t*t;
    return rising ? p : 1 - p;
}

static Geometry WMPose(Geometry full, float endX, float endY, float small, float p) {
    float size = small + (1 - small)*p;
    float x = endX + (full.x + full.width*.5f - endX)*p;
    float y = endY + (full.y + full.height*.5f - endY)*p;
    return {x - full.width*size*.5f, y - full.height*size*.5f, full.width*size, full.height*size};
}

struct LaunchOffset {
    float dx=0, dy=0, pivot=-1;
    void apply(Geometry& pose, float progress) const {
        float weight=1.f-progress;
        if (pivot>=0.f && progress<pivot)
            weight=pivot>0.f ? progress*(1.f-pivot)/pivot : 0.f;
        pose.x+=dx*weight;
        pose.y+=dy*weight;
    }
};
struct WMTrailState { float offset, strength; };
static WMTrailState WMTrail(float p, float past, float distance, float radius, float small, float dpi) {
    float delta = past - p;
    float reach = fabsf(delta)*(distance + (1-small)*radius);
    if (reach <= dpi) return {0,0};
    float strength = fminf(1, (reach - dpi)/(25*dpi));
    return { delta*fminf(1, 58*dpi/reach), strength*strength*(3-2*strength) };
}

// Progress is a window position: 0 is the taskbar, 1 is the normal window.
struct MotionTrack {
    bool rising;
    float from, started, duration;
    MotionTrack(bool up, float ms) : rising(up), from(up ? 0.f : 1.f), started(0), duration(ms) {}
    float sample(float now, bool closing = false) const {
        const float t = WMProgress(now - started, duration, rising, closing);
        return rising ? from + (1.f-from)*t : from*t;
    }
    void redirect(bool up, float now, float ms) {
        if (up == rising) return;
        from = sample(now);
        started = now;
        rising = up;
        duration = fmaxf(1.f, ms*fabsf((up ? 1.f : 0.f)-from));
    }
    bool finished(float now) const { return now >= started+duration; }
};

static void FillOutline(UINT32* pixels,int w,int h,int radius,UINT32 paper) {
    radius=std::min(radius,std::min(w,h)/2);
    std::fill_n(pixels,size_t(w)*h,paper);
    for(int y=0;y<radius;++y) for(int x=0;x<radius;++x) {
        float dx=radius-x-.5f,dy=radius-y-.5f;
        if(dx*dx+dy*dy<=float(radius*radius)) continue;
        pixels[size_t(y)*w+x]=pixels[size_t(y)*w+w-1-x]=0;
        pixels[size_t(h-1-y)*w+x]=pixels[size_t(h-1-y)*w+w-1-x]=0;
    }
}
static float WMBodyAlpha(float progress) {
    float t = fminf(1.f, fmaxf(0.f, progress/.12f));
    return t*t*(3.f-2.f*t);
}

// Blend premultiplied DWM pixels over a single background for the entire capture.
// Some GDI windows supply valid straight RGB with a zero alpha byte.
static UINT32 WMOpaquePixel(UINT32 pixel, UINT32 paper) {
    unsigned a=pixel>>24;
    if (a==255) return pixel;
    if (a==0 && (pixel&0xffffff)) return pixel|0xff000000u;
    unsigned result=0xff000000u;
    for(int shift=0;shift<24;shift+=8) {
        unsigned c=(pixel>>shift)&255, background=(paper>>shift)&255;
        result |= std::min(255u,c+((255-a)*background+127)/255)<<shift;
    }
    return result;
}

struct TrailHistory {
    struct Frame {float time, position;};
    Frame frames[64]{};
    int next=0, count=0;
    void add(float now,float position) {
        frames[next]={now,position};
        next=(next+1)%64;
        count=std::min(64,count+1);
    }
    float at(float time) const {
        int newest=(next+63)%64;
        Frame later=frames[newest];
        for(int i=1;i<count;++i) {
            Frame older=frames[(newest+64-i)%64];
            if(older.time<=time) {
                float t=fminf(1.f,(time-older.time)/fmaxf(.001f,later.time-older.time));
                return older.position+t*(later.position-older.position);
            }
            later=older;
        }
        return later.position;
    }
};

// Each image is uploaded once; the desktop compositor moves the same surfaces.
using Microsoft::WRL::ComPtr;
static ComPtr<ID3D11Device> gpu;
static ComPtr<ID3D11DeviceContext> uploadContext;
static ComPtr<IDXGIDevice> dxgiDevice;
static std::mutex uploadMutex;

static bool InitGraphics() {
    for (auto driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (SUCCEEDED(D3D11CreateDevice(nullptr,driver,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr,0,D3D11_SDK_VERSION,gpu.GetAddressOf(),nullptr,uploadContext.GetAddressOf())) &&
            SUCCEEDED(gpu.As(&dxgiDevice))) return true;
        uploadContext.Reset(); dxgiDevice.Reset(); gpu.Reset();
    }
    return false;
}

static bool EnsureGraphics() {
    static std::once_flag once;
    static bool available=false;
    std::call_once(once,[]{available=InitGraphics();});
    return available;
}

struct CompositionScene {
    ComPtr<IDCompositionDevice> device;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> root;
    struct Layer {
        ComPtr<IDCompositionVisual> visual;
        ComPtr<IDCompositionEffectGroup> effect;
        float w=1,h=1;
    };
    Layer trails[4], body, shell;

    bool upload(UINT w, UINT h, const UINT32* pixels, IDCompositionSurface** out) {
        ComPtr<IDCompositionSurface> surface;
        if (FAILED(device->CreateSurface(w,h,DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED,surface.GetAddressOf()))) return false;
        std::lock_guard<std::mutex> lock(uploadMutex);
        ComPtr<IDXGISurface> draw; POINT offset{};
        if (FAILED(surface->BeginDraw(nullptr,IID_PPV_ARGS(draw.GetAddressOf()),&offset))) return false;
        ComPtr<ID3D11Texture2D> texture;
        HRESULT result=draw.As(&texture);
        if (SUCCEEDED(result)) {
            D3D11_BOX box{UINT(offset.x),UINT(offset.y),0,UINT(offset.x)+w,UINT(offset.y)+h,1};
            uploadContext->UpdateSubresource(texture.Get(),0,&box,pixels,w*4,0);
            uploadContext->Flush();
        }
        texture.Reset(); draw.Reset();
        HRESULT end=surface->EndDraw();
        if (FAILED(result) || FAILED(end)) return false;
        *out=surface.Detach(); return true;
    }
    bool addLayer(Layer& layer, IDCompositionSurface* surface, int w, int h) {
        layer.w=float(w);layer.h=float(h);
        return SUCCEEDED(device->CreateVisual(layer.visual.GetAddressOf())) &&
            SUCCEEDED(device->CreateEffectGroup(layer.effect.GetAddressOf())) &&
            SUCCEEDED(layer.effect->SetOpacity(0.f)) &&
            SUCCEEDED(layer.visual->SetContent(surface)) &&
            SUCCEEDED(layer.visual->SetEffect(layer.effect.Get())) &&
            SUCCEEDED(layer.visual->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR)) &&
            SUCCEEDED(root->AddVisual(layer.visual.Get(),TRUE,nullptr));
    }
    bool setup(HWND window, const MacGenieAnimData& d, bool trail) {
        if (!EnsureGraphics() || FAILED(DCompositionCreateDevice(dxgiDevice.Get(),IID_PPV_ARGS(device.GetAddressOf()))) ||
            FAILED(device->CreateTargetForHwnd(window,TRUE,target.GetAddressOf())) ||
            FAILED(device->CreateVisual(root.GetAddressOf())) ||
            FAILED(target->SetRoot(root.Get()))) return false;
        const auto* pixels=static_cast<const UINT32*>(d.pBits);
        ComPtr<IDCompositionSurface> full,soft,solid;
        if (!upload(d.width,d.height,pixels,full.GetAddressOf())) return false;
        if (trail) {
            const int w=(d.width+7)/8,h=(d.height+7)/8;
            std::unique_ptr<UINT32[]> small(new(std::nothrow) UINT32[size_t(w)*h]);
            if (small) {
                for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
                    unsigned sum[4]{},n=0;
                    for(int yy=y*8;yy<std::min(d.height,y*8+8);yy+=3)
                        for(int xx=x*8;xx<std::min(d.width,x*8+8);xx+=3) {
                            UINT32 color=pixels[size_t(yy)*d.width+xx];
                            for(int c=0;c<4;++c) sum[c]+=(color>>(8*c))&255;
                            ++n;
                        }
                    small[size_t(y)*w+x]=(sum[0]/n)|((sum[1]/n)<<8)|((sum[2]/n)<<16)|((sum[3]/n)<<24);
                }
                if(upload(w,h,small.get(),soft.GetAddressOf()))
                    for(auto& layer:trails) if (!addLayer(layer,soft.Get(),w,h)) return false;
            }
        }
        if (d.isClosing) {
            UINT32 color=d.paper;
            if (!upload(1,1,&color,solid.GetAddressOf()) || !addLayer(shell,solid.Get(),1,1)) return false;
        }
        return addLayer(body,full.Get(),d.width,d.height);
    }
    static bool place(Layer& layer, Geometry bounds, int left, int top, float alpha) {
        if (!layer.effect) return true;
        if (FAILED(layer.effect->SetOpacity(alpha))) return false;
        if (alpha<=0) return true;
        D2D_MATRIX_3X2_F matrix{};
        matrix._11=bounds.width/layer.w;matrix._22=bounds.height/layer.h;
        matrix._31=bounds.x-left;matrix._32=bounds.y-top;
        return SUCCEEDED(layer.visual->SetTransform(matrix));
    }
};

struct WorkClip { RECT canvas; HRGN region; bool any; };
static BOOL CALLBACK AddWorkArea(HMONITOR monitor,HDC,LPRECT,LPARAM param) {
    auto& clip=*reinterpret_cast<WorkClip*>(param);
    MONITORINFO info{}; info.cbSize=sizeof(info);
    RECT part{};
    if(!GetMonitorInfoW(monitor,&info) || !IntersectRect(&part,&clip.canvas,&info.rcWork)) return TRUE;
    OffsetRect(&part,-clip.canvas.left,-clip.canvas.top);
    HRGN region=CreateRectRgnIndirect(&part);
    if(!region) return FALSE;
    int added=CombineRgn(clip.region,clip.region,region,RGN_OR);
    DeleteObject(region);
    if(added==ERROR) return FALSE;
    clip.any=true;
    return TRUE;
}

static RECT GetGenieMonitorUnion(const RECT& winRect, HMONITOR hDockMon) {
    RECT winMon;
    HMONITOR hWinMon = MonitorFromRect(&winRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO wmi = {0};
    wmi.cbSize = sizeof(wmi);
    if (hWinMon && GetMonitorInfoW(hWinMon, &wmi)) {
        winMon = wmi.rcMonitor;
    } else {
        winMon = winRect;
    }

    RECT dockMon;
    MONITORINFO dmi = {0};
    dmi.cbSize = sizeof(dmi);
    if (hDockMon && GetMonitorInfoW(hDockMon, &dmi)) {
        dockMon = dmi.rcMonitor;
    } else {
        dockMon = winMon;
    }

    RECT u;
    u.left   = (winMon.left   < dockMon.left)   ? winMon.left   : dockMon.left;
    u.top    = (winMon.top    < dockMon.top)    ? winMon.top    : dockMon.top;
    u.right  = (winMon.right  > dockMon.right)  ? winMon.right  : dockMon.right;
    u.bottom = (winMon.bottom > dockMon.bottom) ? winMon.bottom : dockMon.bottom;
    return u;
}

// Shared by both engines: clamp a proposed canvas rect to the union of the
// monitors involved, then re-expand it so it can never clip the window rect or
// the dock target column away. The monitor clamp only trims the box to the
// screens actually used; it must never cut geometry the animation draws.
static void ClampGenieCanvas(int& left, int& top, int& right, int& bottom,
                             const RECT& winRect, int dockX, const RECT& monUnion) {
    if (left   < monUnion.left)   left   = monUnion.left;
    if (right  > monUnion.right)  right  = monUnion.right;
    if (top    < monUnion.top)    top    = monUnion.top;
    if (bottom > monUnion.bottom) bottom = monUnion.bottom;

    if (left  > winRect.left)  left  = winRect.left;
    if (right < winRect.right) right = winRect.right;
    if (top   > winRect.top)   top   = winRect.top;
    if (bottom < winRect.bottom) bottom = winRect.bottom;
    if (left  > dockX - 16)    left  = dockX - 16;   // iGeom is dockX ± 11
    if (right < dockX + 16)    right = dockX + 16;
}

// Largest snapshot or canvas the genie will allocate: 64 MPixels (256 MB at 32
// bits). Far above any real monitor setup (two 8K screens side by side fit), so
// it only stops pathological sizes - e.g. a huge window, which the hook then
// handles with the system animation instead.
static const long long MACGENIE_MAX_CANVAS_PIXELS = 64LL * 1024 * 1024;

// -------------------------------------------------------------------------
// All intent updates and the final transfer back to the real window are serialized.
static bool RedirectWindow(HWND window, bool up, bool callerCloaked) {
    std::lock_guard<std::mutex> lock(g_CacheMutex);
    auto it=intents.find(window);
    if (it==intents.end()) return false;
    auto& intent=*it->second;
    if (intent.cancelled) return false;
    if (up && !intent.up && !callerCloaked) MacGenieSetCloak(window,TRUE);
    intent.ownedCloak |= callerCloaked || (up && !intent.up);
    intent.up=up;
    return true;
}
// Called with g_CacheMutex held. A finishing worker cannot reveal a newer transition.
static void WMReleaseTrack(MacGenieAnimData* data) {
    auto it=intents.find(data->hRealWnd);
    if (it==intents.end() || it->second!=data->intent) return;
    if (IsWindow(data->hRealWnd)) {
        if (data->intent->ownedCloak) MacGenieSetCloak(data->hRealWnd,FALSE);
        if (data->isRising && !data->hiddenByCloak)
            MacGenieUndoRisingHide(data->hRealWnd,data->originalExStyle,FALSE);
        else MacGenieSetDwmTransitions(data->hRealWnd,TRUE);
    }
    g_AnimActive.erase(data->hRealWnd);
    intents.erase(it);
}

DWORD WINAPI MacGenieAnimThread(LPVOID lpParam) {
    MacGenieAnimData* data = (MacGenieAnimData*)lpParam;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    // --- Target geometry (Potassiumuncher's engine), using the monitor picked by
    // the multi-monitor setting (data->hMon), so "off" keeps the primary-monitor
    // behavior and "on" targets the window's monitor taskbar edge. ---
    Geometry wGeom = { (float)data->targetRect.left, (float)data->targetRect.top, (float)data->width, (float)data->height };

    MONITORINFO mi = {0};
    mi.cbSize = sizeof(MONITORINFO);
    HMONITOR hMon = data->hMon;
    GetMonitorInfoW(hMon, &mi);

    UINT dpiX = 96, dpiY = 96;
    // Read the monitor DPI using the system copy of Shcore.
    HMODULE hShcore = LoadLibraryExW(L"Shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (hShcore) {
        typedef HRESULT (WINAPI *GetDpiForMonitor_t)(HMONITOR, int, UINT*, UINT*);
        auto pGetDpiForMonitor = (GetDpiForMonitor_t)GetProcAddress(hShcore, "GetDpiForMonitor");
        if (pGetDpiForMonitor) pGetDpiForMonitor(hMon, 0, &dpiX, &dpiY);
        FreeLibrary(hShcore);
    }
    float dpiScale = dpiY / 96.0f;
    float scaledTaskbarHeight = COMPAT_TASKBAR_HEIGHT * dpiScale;
    float scaledIconSize = COMPAT_ICON_SIZE * dpiScale;

    float iGeomTaskbarTop = (float)mi.rcMonitor.bottom - scaledTaskbarHeight;

    HWND hTrayGeom = FindTaskbarForMonitor(hMon);
    if (hTrayGeom) {
        RECT tr;
        if (GetWindowRect(hTrayGeom, &tr)) {
            int th = tr.bottom - tr.top;
            if (th > 0) iGeomTaskbarTop = (float)tr.top;
        }
    }

    float endX=(float)data->targetDockX;
    float endY=iGeomTaskbarTop + scaledIconSize*.5f;
    if (hTrayGeom) {
        RECT bar;
        if (GetWindowRect(hTrayGeom,&bar)) {
            if(bar.right-bar.left >= bar.bottom-bar.top)
                endY=(bar.top+bar.bottom)*.5f;
            else { endX=(bar.left+bar.right)*.5f; endY=(bar.top+bar.bottom)*.5f; }
        }
    }
    const float sourceX=data->freshLaunch ? float(data->launchOrigin.x) : endX;
    const float sourceY=data->freshLaunch ? float(data->launchOrigin.y) : endY;
    LaunchOffset launchOffset{sourceX-endX,sourceY-endY};
    int dockXB=(int)endX;
    const float small=fminf(1,28.f*dpiScale/fmaxf(1,wGeom.width));
    const float dx=wGeom.x+wGeom.width*.5f-endX, dy=wGeom.y+wGeom.height*.5f-endY;
    const float distance=hypotf(dx-launchOffset.dx,dy-launchOffset.dy), radius=hypotf(wGeom.width,wGeom.height)*.5f;
    const float pad=ceilf(60.f*dpiScale + fmaxf(wGeom.width,wGeom.height)*small*.5f);
    int boundLeft=(int)floorf(fminf(fminf(wGeom.x,endX),sourceX)-pad);
    int boundRight=(int)ceilf(fmaxf(fmaxf(wGeom.x+wGeom.width,endX),sourceX)+pad);
    int boundTop=(int)floorf(fminf(fminf(wGeom.y,endY),sourceY)-pad);
    int boundBottom=(int)ceilf(fmaxf(fmaxf(wGeom.y+wGeom.height,endY),sourceY)+pad);
    // Trim the box to the union of the monitors actually involved, but never
    // clip the window rect or the dock target column away.
    RECT monUnion = GetGenieMonitorUnion(data->targetRect, data->hMon);
    ClampGenieCanvas(boundLeft, boundTop, boundRight, boundBottom,
                     data->targetRect, dockXB, monUnion);
    // Stay inside the work area so a taskbar click always reaches its real button.
    HWND overlay = nullptr;
    RECT visible{boundLeft,boundTop,boundRight,boundBottom};
    HRGN workRegion=CreateRectRgn(0,0,0,0);
    WorkClip clip{visible,workRegion,false};
    if (workRegion && EnumDisplayMonitors(nullptr,nullptr,AddWorkArea,LPARAM(&clip)) && clip.any) {
        overlay=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|
            WS_EX_TOPMOST|WS_EX_TOOLWINDOW,L"STATIC",nullptr,WS_POPUP|WS_DISABLED,
            visible.left,visible.top,visible.right-visible.left,visible.bottom-visible.top,
            nullptr,nullptr,nullptr,nullptr);
        if (overlay && SetWindowRgn(overlay,workRegion,FALSE)) workRegion=nullptr;
        else if(overlay) { DestroyWindow(overlay); overlay=nullptr; }
    }
    if(workRegion) DeleteObject(workRegion);
    const bool wantsTrail=g_trail.load();
    CompositionScene scene;
    bool ready=overlay && scene.setup(overlay,*data,wantsTrail);
    if(!ready) Wh_Log(L"transition skipped: composition surface unavailable");
    MotionTrack track(data->isRising,data->durationMs);
    TrailHistory history;
    LARGE_INTEGER frequency{},start{},now{};
    QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&start);
    DWM_TIMING_INFO timing{};
    timing.cbSize=sizeof(timing);
    double refreshMs=1000./120.;
    if(SUCCEEDED(DwmGetCompositionTimingInfo(nullptr,&timing)) && timing.rateRefresh.uiNumerator)
        refreshMs=std::clamp(1000.*timing.rateRefresh.uiDenominator/timing.rateRefresh.uiNumerator,1.,40.);
    bool first=true, released=false;
    unsigned commits=0, reversals=0;
    float lastMs=0, maxGapMs=0;
    const wchar_t* endReason=ready ? L"window gone or unloading" : L"setup failed";
    while (ready && !g_unloading.load() && (data->isClosing || IsWindow(data->hRealWnd))) {
        QueryPerformanceCounter(&now);
        float ms=first ? 0.f : float((now.QuadPart-start.QuadPart)*1000.0/frequency.QuadPart);
        maxGapMs=fmaxf(maxGapMs, ms-lastMs);
        lastMs=ms;
        if (!data->isClosing) {
            std::lock_guard<std::mutex> lock(g_CacheMutex);
            if (data->intent->cancelled) { endReason=L"cancelled"; break; }
            bool up=data->intent->up;
            if (up != track.rising) {
                if (data->freshLaunch && !up && launchOffset.pivot<0)
                    launchOffset.pivot=track.sample(ms);
                ++reversals;
            }
            track.redirect(up,ms,float(up ? g_restoreMs.load() : g_minMs.load()));
        }
        float p=track.sample(ms,data->isClosing);
        history.add(ms,p);
        bool last=!first && track.finished(ms);
        WMTrailState trail=first || last || !wantsTrail ? WMTrailState{0,0}
            : WMTrail(p,history.at(ms-34.f),distance,radius,small,dpiScale);
        float opacity=WMBodyAlpha(p);
        float detail=data->isClosing ? fmaxf(0.f,1.f-ms/95.f) : 1.f;
        Geometry body=WMPose(wGeom,endX,endY,small,p);
        launchOffset.apply(body,p);
        constexpr float phase[4]={1.f,.72f,.46f,.20f}, weights[4]={.24f,.34f,.47f,.59f};
        for(int i=0;i<4 && ready;++i) {
            Geometry past=WMPose(wGeom,endX,endY,small,p+phase[i]*trail.offset);
            launchOffset.apply(past,p+phase[i]*trail.offset);
            ready=scene.place(scene.trails[i],past,visible.left,visible.top,opacity*weights[i]*trail.strength);
        }
        ready=ready && scene.place(scene.shell,body,visible.left,visible.top,opacity) &&
            scene.place(scene.body,body,visible.left,visible.top,opacity*detail) &&
            SUCCEEDED(scene.device->Commit());
        if (!ready) { endReason=L"composition failed"; break; }
        ++commits;
        if (first) {
            Wh_Log(L"first frame: %s",data->isClosing?L"close":(data->freshLaunch?L"launch":(data->isRising?L"restore":L"minimize")));
            ShowWindow(overlay,SW_SHOWNOACTIVATE);
            QueryPerformanceCounter(&start);
            DwmFlush();
            if (data->hFirstFrameShown) SetEvent(data->hFirstFrameShown);
            first=false;
            continue;
        }
        if (last) {
            if (data->isClosing) { endReason=L"complete"; break; }
            std::lock_guard<std::mutex> lock(g_CacheMutex);
            if (data->intent->up != track.rising) continue;
            WMReleaseTrack(data);
            endReason=L"complete";
            released=true;
            break;
        }
        DwmFlush();
        LARGE_INTEGER completed{};
        QueryPerformanceCounter(&completed);
        double spent=(completed.QuadPart-now.QuadPart)*1000./frequency.QuadPart;
        if(spent+1.<refreshMs*.8) Sleep(DWORD(refreshMs*.8-spent));
    }
    if (first && data->isClosing) MacGenieSkipRender(data);
    if (!data->isClosing && !released) {
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        WMReleaseTrack(data);
    }
    if (released && track.rising) DwmFlush();
    if (overlay) DestroyWindow(overlay);
    Wh_Log(L"WinMotion end %s: commits=%u elapsed=%dms target=%dms reversals=%u maxGap=%dms reason=%s",
           data->isClosing ? L"close" : (data->freshLaunch ? L"launch" : (data->isRising ? L"restore" : L"minimize")),
           commits, int(lastMs+0.5f), data->durationMs, reversals, int(maxGapMs+0.5f), endReason);
    if (data->isClosing) MacGenieFinishClose(data);
    DeleteObject(data->hBitmap);
    if (data->hFirstFrameShown) {
        SetEvent(data->hFirstFrameShown);
        CloseHandle(data->hFirstFrameShown);
    }
    if (data->isClosing) {
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        g_AnimActive.erase(data->hRealWnd);
    }
    delete data;
    return 0;
}

// -------------------------------------------------------------------------

// Windows can publish the restore through an asynchronous window-placement
// change. Consume one prior minimize for a given HWND. Never animate a resize.
static void StartObserverForMainWindow();
static constexpr wchar_t kNativeRestore[]=L"WinMotionTrail_NativeRestore_v03";
static constexpr wchar_t kMinimized[]=L"WinMotionTrail_WasMinimized_v03";
// A request to minimize can precede several ordinary layout notifications.
static bool NoteMinimized(HWND window) {
    if (host == WindowHost::Explorer || g_unloading.load() ||
        !IsIconic(window) || GetPropW(window, kNativeRestore)) return false;
    StartObserverForMainWindow();
    return SetPropW(window, kMinimized, reinterpret_cast<HANDLE>(UINT_PTR(1))) != FALSE;
}
template<class NativeCall>
static auto MinimizeWithNative(HWND window, NativeCall call) -> decltype(call()) {
    auto result = call();
    NoteMinimized(window);
    return result;
}
static bool IsRestoreCommand(UINT cmd) {
    return cmd==SW_RESTORE || cmd==SW_SHOWNORMAL || cmd==SW_SHOWMAXIMIZED ||
           cmd==SW_SHOW || cmd==SW_SHOWDEFAULT;
}

static bool ReleaseLaunchClaimLocked(MacGenieLaunchData* launch, bool allowRetry) {
    auto it=pendingLaunches.find(launch->hWnd);
    if (it==pendingLaunches.end() || it->second.cookie!=launch->cookie) return false;
    pendingLaunches.erase(it);
    if (GetPropW(launch->hWnd,kLaunchState)!=launch->cookie) return false;
    if (allowRetry || !SetPropW(launch->hWnd,kLaunchState,launchSeen))
        RemovePropW(launch->hWnd,kLaunchState);
    return true;
}

static bool ReleaseLaunchClaim(MacGenieLaunchData* launch, bool allowRetry) {
    std::lock_guard<std::mutex> lock(g_CacheMutex);
    return ReleaseLaunchClaimLocked(launch,allowRetry);
}

static bool CancelPendingLaunch(HWND window) {
    MacGenieLaunchData saved{};
    {
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        auto it=pendingLaunches.find(window);
        if (it==pendingLaunches.end()) return false;
        saved=it->second;
        pendingLaunches.erase(it);
        if (GetPropW(window,kLaunchState)!=saved.cookie) return false;
        if (!SetPropW(window,kLaunchState,launchSeen)) RemovePropW(window,kLaunchState);
    }
    MacGenieUndoRisingHide(window,saved.originalExStyle,saved.hiddenByCloak);
    return true;
}

bool StartMacGenieAnim(HWND hWnd, BOOL rising, LONG_PTR originalExStyle,
                       BOOL cloakHidden = FALSE, BOOL deferredMinimize = FALSE,
                       BOOL requestedUnhide = FALSE, HWND hNextApp = NULL,
                       BOOL isClosing = FALSE, UINT closeMsg = WM_DESTROY, bool cachedOnly=false, MacGenieLaunchData* launch=nullptr) {
    auto abandonBeforeStart=[&] {
        if (rising) {
            if (!launch || ReleaseLaunchClaim(launch,!IsWindowVisible(hWnd)))
                MacGenieUndoRisingHide(hWnd,originalExStyle,cloakHidden);
        } else MacGenieSetDwmTransitions(hWnd,TRUE);
    };
    if (launch && (IsIconic(hWnd) || !IsWindowVisible(hWnd))) {
        abandonBeforeStart();
        return false;
    }
    if (!rising && CancelPendingLaunch(hWnd)) MacGenieSetDwmTransitions(hWnd,FALSE);
    if(host!=WindowHost::Explorer && !isClosing && !launch) {
        if (rising || !IsIconic(hWnd)) RemovePropW(hWnd, kMinimized);
        if (!rising) StartObserverForMainWindow();
    }
    if (!launch && !isClosing && RedirectWindow(hWnd,rising,cloakHidden)) return true;
    // Bound the snapshot cache: windows closed while minimized (the common
    // WM_DESTROY + PostQuitMessage path never reaches DefWindowProcW, where the
    // usual cleanup lives) would otherwise leave their full DIB behind until
    // unload. Cheap sweep at the single animation entry point.
    {
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        for (auto it = g_SnapshotCache.begin(); it != g_SnapshotCache.end();) {
            if (!IsWindow(it->first)) {
                DeleteObject(it->second.hBmp);
                it = g_SnapshotCache.erase(it);
            } else {
                ++it;
            }
        }
    }

    // "Excluded programs" gate - single choke point for every animation path
    // (all six minimize/restore hooks AND the launch thread funnel through here).
    // Bail exactly like the other early-outs so hook-side state is restored: a
    // rising caller gets its hide undone, a falling caller gets DWM transitions
    // back so the DEFAULT system animation plays for the excluded app.
    if (MacGenieIsExcluded(hWnd) || !EnsureGraphics()) {
        abandonBeforeStart();
        return false;
    }

    // Animation geometry via DWM extended frame bounds (Goal D / bug #4670):
    // GetWindowRect returns the legacy frame (invisible resize borders / shadow),
    // which is offset a few px from where the pixels actually are on composited
    // windows. Snapshot AND warp both use the extended-frame rect, so keyboard /
    // AutoHotkey minimizes are pixel-aligned. Scheme from Potassiumuncher's engine.
    RECT winRect;
    if (!GetWindowRect(hWnd, &winRect)) {
        abandonBeforeStart();
        return false;
    }
    RECT rect = winRect, extRect;
    if (SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, &extRect, sizeof(extRect)))) {
        rect = extRect;
    }
    int w = rect.right - rect.left;
    int h = rect.bottom - rect.top;
    int offsetX = rect.left - winRect.left;
    int offsetY = rect.top - winRect.top;
    int rawW = winRect.right - winRect.left;
    int rawH = winRect.bottom - winRect.top;

    // A window too large to snapshot safely (see MACGENIE_MAX_CANVAS_PIXELS) gets
    // the system animation instead of a multi-hundred-MB allocation.
    if (w <= 0 || h <= 0 || rawW <= 0 || rawH <= 0 ||
        (long long)w * h > MACGENIE_MAX_CANVAS_PIXELS ||
        (long long)rawW * rawH > MACGENIE_MAX_CANVAS_PIXELS) {
        abandonBeforeStart();
        return false;
    }

    // One genie per window at a time (MINE). Any window we animate also counts as
    // "seen", so the launch path won't fire on it later. Refused while unloading.
    std::shared_ptr<WindowIntent> intent;
    bool blocked = g_unloading.load(std::memory_order_relaxed);
    if (blocked && launch) { abandonBeforeStart(); return false; }
    if (!blocked) {
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        // Publish the launch track under the same lock that retires the
        // pre-show claim. A genuine minimize can cancel or reverse it safely.
        if (launch && !ReleaseLaunchClaimLocked(launch,false)) return false;
        blocked = !g_AnimActive.insert(hWnd).second;
        if (!blocked) {
            MarkShownLocked(hWnd);
            if (!isClosing) {
                intent=std::make_shared<WindowIntent>(WindowIntent{bool(rising),bool(cloakHidden),false});
                intents[hWnd]=intent;
            }
        } else if (!isClosing) {
            auto it=intents.find(hWnd);
            if(it!=intents.end() && !it->second->cancelled) {
                it->second->up=rising; it->second->ownedCloak|=bool(cloakHidden); return true;
            }
        } else {
            auto it=intents.find(hWnd);
            if(it!=intents.end()) it->second->cancelled=true;
        }
    }
    if (blocked) {
        if (rising) {
            MacGenieUndoRisingHide(hWnd, originalExStyle, cloakHidden);
        } else {
            bool owned;
            {
                std::lock_guard<std::mutex> lock(g_CacheMutex);
                owned = g_AnimActive.count(hWnd) != 0;
            }
            if (!owned) MacGenieSetDwmTransitions(hWnd, TRUE);
        }
        return false;
    }

    // Monitor the genie targets. Multi-monitor support (experimental) targets the
    // window's monitor; otherwise the primary, which reproduces the old behavior.
    // A close always flows to an edge of the window's own monitor.
    bool multiMon = isClosing || g_multiMonitor.load(std::memory_order_relaxed);
    HMONITOR hMon = multiMon
        ? MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) {
        mi.rcMonitor.left = 0; mi.rcMonitor.top = 0;
        mi.rcMonitor.right = GetSystemMetrics(SM_CXSCREEN);
        mi.rcMonitor.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    int monWidth = mi.rcMonitor.right - mi.rcMonitor.left;

    // Default dock target before UIA (Potassiumuncher's engine): left-aligned
    // taskbars start near the monitor's left, centered ones at its middle.
    // All three transitions head toward the taskbar.
    int learnedTargetX = mi.rcMonitor.left + monWidth / 2;
    {
        DWORD alignVal = 1, dataSize = sizeof(alignVal);
        RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                     L"TaskbarAl", RRF_RT_REG_DWORD, NULL, &alignVal, &dataSize);
        learnedTargetX = (alignVal == 0) ? (mi.rcMonitor.left + 160)
                                         : (mi.rcMonitor.left + monWidth / 2);

        // Learn the anchor from native taskbar interaction.
        POINT pt;
        GetCursorPos(&pt);
        RECT workArea;
        MONITORINFO cursorMi;
        cursorMi.cbSize = sizeof(cursorMi);
        if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &cursorMi)) {
            workArea = cursorMi.rcWork;
        } else {
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        }

        RECT trayRectangle{};
        HWND clickTray=FindTaskbarForMonitor(hMon);
        if (clickTray && GetWindowRect(clickTray,&trayRectangle) && PtInRect(&trayRectangle,pt) &&
            MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)==hMon && !PtInRect(&workArea,pt)) {
            learnedTargetX = pt.x;                        // steal the click X
            std::lock_guard<std::mutex> lock(g_CacheMutex);
            g_IconPositions[hWnd] = learnedTargetX;       // remember it for this window
        } else {
            std::lock_guard<std::mutex> lock(g_CacheMutex);
            auto it=g_IconPositions.find(hWnd);
            if(it!=g_IconPositions.end() && it->second>=mi.rcMonitor.left && it->second<mi.rcMonitor.right)
                learnedTargetX=it->second;
        }
    }

    MacGenieAnimData* data = new MacGenieAnimData();
    data->hRealWnd = hWnd;
    data->targetRect = rect;
    data->hMon = hMon;
    data->width = w;
    data->height = h;
    data->intent=intent;
    data->isRising = rising;
    data->targetDockX = learnedTargetX;
    if (launch) {
        data->freshLaunch=true;
        data->launchOrigin=launch->origin;
    }
    data->originalExStyle = originalExStyle;
    data->hiddenByCloak = cloakHidden;
    data->hFirstFrameShown = NULL;
    data->durationMs = isClosing ? g_closeMs.load() : (rising ? g_restoreMs.load() : g_minMs.load());
    data->requestedUnhide = requestedUnhide;
    data->hNextApp = hNextApp;
    data->unhideDurationMs = g_unhideDurationMs.load(std::memory_order_relaxed);
    data->deferredMinimize = deferredMinimize;
    data->isClosing = isClosing;
    data->closeMsg = closeMsg;
    data->pBits = nullptr;
    data->hBitmap = NULL;

    HDC hScreenDC = GetDC(NULL);

    // Premultiplied 32-bit top-down DIB - D2D's CreateBitmap reads pBits directly.
    BITMAPINFO bmi = {{0}};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    if (rising) {
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        auto it=g_SnapshotCache.find(hWnd);
        if(it!=g_SnapshotCache.end()) {
            auto cached=it->second;
            if(cached.w==w && cached.h==h) {
                data->hBitmap=cached.hBmp; data->pBits=cached.pBits; data->paper=cached.paper;
            } else DeleteObject(cached.hBmp);
            g_SnapshotCache.erase(it);
        }
    }
    const bool reused=data->hBitmap!=nullptr;
    if(!reused) data->hBitmap = hScreenDC
        ? CreateDIBSection(hScreenDC, &bmi, DIB_RGB_COLORS, &data->pBits, NULL, 0)
        : NULL;

    // Undo everything set up so far (snapshot allocation or capture failed, e.g.
    // the process is out of memory or GDI objects): the hook then performs the
    // operation itself with the system animation.
    auto BailOut = [&]() {
        if (hScreenDC) ReleaseDC(NULL, hScreenDC);
        if (rising) MacGenieUndoRisingHide(hWnd, originalExStyle, cloakHidden);
        else MacGenieSetDwmTransitions(hWnd, TRUE);
        if (data->hBitmap) DeleteObject(data->hBitmap);
        delete data;
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        intents.erase(hWnd);
        g_AnimActive.erase(hWnd);
    };

    if (!data->hBitmap || !data->pBits) {
        BailOut();
        return false;
    }

    // Determine a stable paper color from opaque window pixels once. A GDI-only
    // capture can omit alpha everywhere; use the app theme as its fallback.
    auto CopySnapshot = [&](void* srcBits) {
        const auto* src=static_cast<const UINT32*>(srcBits);
        auto* dst=static_cast<UINT32*>(data->pBits);
        unsigned bins[64]{}, colors[64][3]{};
        bool hasContent=false;
        for(int y=0;y<rawH;y+=16) for(int x=0;x<rawW;x+=16) {
            UINT32 color=src[size_t(y)*rawW+x];
            hasContent |= color!=0;
            if ((color>>24)<248) continue;
            unsigned b=color&255,g=(color>>8)&255,r=(color>>16)&255;
            unsigned bin=(b>>6)|((g>>6)<<2)|((r>>6)<<4);
            ++bins[bin]; colors[bin][0]+=b;colors[bin][1]+=g;colors[bin][2]+=r;
        }
        if (!hasContent && std::none_of(src,src+size_t(rawH)*rawW,[](UINT32 px){return px!=0;})) return false;
        unsigned best=0;
        for(unsigned i=1;i<64;++i) if(bins[i]>bins[best]) best=i;
        DWORD light=1,bytes=sizeof(light);
        if (!bins[best]) RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&bytes);
        UINT32 paper=light ? 0xfff3f3f3u : 0xff202020u;
        if(bins[best]) paper=0xff000000u | (colors[best][0]/bins[best]) |
            ((colors[best][1]/bins[best])<<8) | ((colors[best][2]/bins[best])<<16);
        data->paper=paper;
        // Preserve the rectangular geometry of maximized windows and the outer
        // rounded corners of normal windows without punching holes in the body.
        const int corner=IsZoomed(hWnd) ? 0 : int((8*GetDpiForWindow(hWnd)+95)/96);
        for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
            int sx=x+offsetX, sy=y+offsetY;
            UINT32 out=0;
            if(sx>=0 && sx<rawW && sy>=0 && sy<rawH) {
                UINT32 pixel=src[size_t(sy)*rawW+sx];
                const int dx=std::min(x,w-1-x),dy=std::min(y,h-1-y);
                const bool outside=dx<corner && dy<corner &&
                    (corner-dx)*(corner-dx)+(corner-dy)*(corner-dy)>corner*corner;
                out=outside && pixel==0 ? 0 : WMOpaquePixel(pixel,paper);
            }
            dst[size_t(y)*w+x]=out;
        }
        return true;
    };

    // Window-only capture: grab the window into a rawW x rawH DIB via PrintWindow,
    // then CopySnapshot into the extended-frame snapshot. PrintWindow renders only
    // the window's own content, so the taskbar / other windows can never bleed into
    // the animation (Potassiumuncher's taskbar fix) - and it also works on a
    // cloaked window (the rising-no-cache path), where a screen grab would not.
    auto CaptureNow = [&]() -> bool {
        HDC hTempDC = CreateCompatibleDC(hScreenDC);
        if (!hTempDC) return false;
        BITMAPINFO bmiTemp = bmi;
        bmiTemp.bmiHeader.biWidth = rawW;
        bmiTemp.bmiHeader.biHeight = -rawH;
        void* pTempBits = nullptr;
        HBITMAP hTempBmp = CreateDIBSection(hScreenDC, &bmiTemp, DIB_RGB_COLORS, &pTempBits, NULL, 0);
        if (!hTempBmp || !pTempBits) {
            if (hTempBmp) DeleteObject(hTempBmp);
            DeleteDC(hTempDC);
            return false;
        }
        HBITMAP hOldTempBmp = (HBITMAP)SelectObject(hTempDC, hTempBmp);
        if (!hOldTempBmp) {
            DeleteObject(hTempBmp);
            DeleteDC(hTempDC);
            return false;
        }
        BOOL captured = PrintWindow(hWnd, hTempDC, PW_RENDERFULLCONTENT);
        GdiFlush();
        if (captured) captured=CopySnapshot(pTempBits);
        SelectObject(hTempDC, hOldTempBmp);
        DeleteObject(hTempBmp);
        DeleteDC(hTempDC);
        return captured != FALSE;
    };

    auto OutlineIfAllowed = [&]() {
        if(!useOutlineFallback.load() || MacGenieIsExcluded(hWnd)) return false;
        DWORD light=1, bytes=sizeof(light);
        RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&bytes);
        data->paper=light ? 0xfff3f3f3u : 0xff202020u;
        int radius=IsZoomed(hWnd) ? 0 : int((8*GetDpiForWindow(hWnd)+95)/96);
        FillOutline(static_cast<UINT32*>(data->pBits),w,h,radius,data->paper);
        Wh_Log(L"using theme outline; app image unavailable");
        return true;
    };
    if (rising) {
        // No cached minimize snapshot (e.g. window was already minimized before the
        // mod loaded): snapshot the freshly-restored (cloaked) window directly.
        // A failed capture (out of memory / GDI objects) would animate an empty
        // snapshot, so the window is just revealed instead.
        if (!reused && (cachedOnly || !CaptureNow()) && !OutlineIfAllowed()) {
            Wh_Log(L"restore skipped: matching window image unavailable");
            BailOut();
            return false;
        }
    } else {
        // Falling: capture the WINDOW ONLY via PrintWindow (Potassiumuncher's
        // method), NOT a screen BitBlt. A screen grab of the window rect also pulls
        // in whatever is behind / around the window - most visibly the taskbar on
        // maximized / fullscreen apps, which then warps inside the genie. PrintWindow
        // renders just the window's own content, so the taskbar (a separate window)
        // can never bleed in. Tradeoff: DWM acrylic/translucency backdrops aren't
        // part of the window's own render, so translucent windows animate opaque - a
        // documented limitation, far less jarring than the taskbar appearing.
        // A failed capture falls back to the system animation, as above.
        if (!CaptureNow() && !OutlineIfAllowed()) {
            Wh_Log(L"transition skipped: window did not supply a usable image");
            BailOut();
            return false;
        }
        // Cache a copy keyed by HWND for the later restore animation (not for a
        // closing window - there's no restore after a close).
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        auto it = g_SnapshotCache.find(hWnd);
        if (it != g_SnapshotCache.end()) {
            DeleteObject(it->second.hBmp);
            g_SnapshotCache.erase(it);
        }
        void* pCacheBits = nullptr;
        // Not while unloading: Wh_ModUninit may already have cleared the cache, and
        // nothing would ever free a bitmap added after that.
        HBITMAP hCacheBmp = (isClosing || g_unloading.load(std::memory_order_relaxed)) ? NULL :
            CreateDIBSection(hScreenDC, &bmi, DIB_RGB_COLORS, &pCacheBits, NULL, 0);
        if (hCacheBmp && pCacheBits) {
            memcpy(pCacheBits, data->pBits, (size_t)w * h * 4);
            g_SnapshotCache[hWnd] = { hCacheBmp, pCacheBits, w, h, data->paper };
        } else if (hCacheBmp) {
            DeleteObject(hCacheBmp);
        }
    }

    ReleaseDC(NULL, hScreenDC);

    // For a minimize (normal OR deferred) hold the caller back until the ghost's
    // first frame is composed - otherwise the window (or, on the deferred path, the
    // cloak-hide) would happen a few frames before the genie appears (a visible
    // gap, especially on power-throttled CPUs). Two handles to one event: the
    // thread owns its duplicate, we own and wait on the original.
    HANDLE hFirstShown = NULL;
    if (!rising) {
        hFirstShown = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (hFirstShown &&
            !DuplicateHandle(GetCurrentProcess(), hFirstShown, GetCurrentProcess(),
                             &data->hFirstFrameShown, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
            data->hFirstFrameShown = NULL;
        }
    }
    bool waitForFirstFrame = (data->hFirstFrameShown != NULL);

    LPTHREAD_START_ROUTINE renderProc = MacGenieAnimThread;
    if (MacGenieSpawnWorker(renderProc, data)) {
        if (hFirstShown) {
            if (waitForFirstFrame) {
                WaitForSingleObject(hFirstShown, 200);   // capped: worst case = old behavior
            }
            CloseHandle(hFirstShown);
        }
        return true;
    }

    // Thread couldn't start (or the mod is unloading) - undo our state so the window
    // isn't left invisible or with transitions permanently disabled.
    if (rising) {
        MacGenieUndoRisingHide(hWnd, data->originalExStyle, data->hiddenByCloak);
    } else {
        MacGenieSetDwmTransitions(hWnd, TRUE);
    }
    if (hFirstShown) CloseHandle(hFirstShown);
    if (data->hFirstFrameShown) CloseHandle(data->hFirstFrameShown);
    DeleteObject(data->hBitmap);
    delete data;
    {
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        intents.erase(hWnd);
        g_AnimActive.erase(hWnd);
    }
    return false;
}

// -------------------------------------------------------------------------
// Hooks
// -------------------------------------------------------------------------
DWORD WINAPI MacGenieLaunchThread(LPVOID lpParam);   // defined below

// Firefox-family browsers (Firefox, Zen, Floorp... all MozillaWindowClass): is
// hWnd the process's first browser window? See MacGenieLaunchPrepare.
struct MacGenieGeckoSearch { HWND self; DWORD pid; bool found; };

static BOOL CALLBACK MacGenieFindOtherGeckoWindow(HWND w, LPARAM lp) {
    MacGenieGeckoSearch* s = (MacGenieGeckoSearch*)lp;
    if (w == s->self || (!IsWindowVisible(w) && !IsIconic(w)) ||
        GetAncestor(w, GA_ROOT) != w) {
        return TRUE;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    WCHAR cls[64];
    if (pid == s->pid && GetClassNameW(w, cls, ARRAYSIZE(cls)) &&
        _wcsicmp(cls, L"MozillaWindowClass") == 0) {
        s->found = true;
        return FALSE;
    }
    return TRUE;
}

static bool MacGenieIsFirstGeckoWindow(HWND hWnd) {
    WCHAR cls[64];
    if (!GetClassNameW(hWnd, cls, ARRAYSIZE(cls)) ||
        _wcsicmp(cls, L"MozillaWindowClass") != 0) {
        return false;
    }
    // The hooks run in whichever process makes the call, so match the window's
    // owner, not the calling process.
    DWORD pid = 0;
    GetWindowThreadProcessId(hWnd, &pid);
    MacGenieGeckoSearch search = { hWnd, pid, false };
    EnumWindows(MacGenieFindOtherGeckoWindow, (LPARAM)&search);
    return !search.found;
}

static bool IsLaunchShowCommand(int cmd) {
    switch (cmd) {
    case SW_SHOW: case SW_SHOWNORMAL: case SW_SHOWDEFAULT: case SW_SHOWMAXIMIZED:
    case SW_SHOWNOACTIVATE: case SW_SHOWNA: case SW_RESTORE:
        return true;
    default:
        return false;
    }
}

static MacGenieLaunchData* PrepareLaunch(HWND window, int command) {
    if (!IsLaunchShowCommand(command) || g_unloading.load() || !g_launchAnimation.load() ||
        IsWindowVisible(window) || IsIconic(window) || GetPropW(window,kLaunchState) ||
        GetPropW(window,kMinimized) || GetPropW(window,kNativeRestore) ||
        !MacGenieIsLaunchWindow(window)) return nullptr;

    auto launch=std::unique_ptr<MacGenieLaunchData>(new(std::nothrow) MacGenieLaunchData{});
    if (!launch) return nullptr;
    launch->hWnd=window;
    launch->originalExStyle=GetWindowLongPtrW(window,GWL_EXSTYLE);
    UINT cloaked=0;
    DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked));
    // An application-owned cloak can only be lifted by its owner.
    if (cloaked&DWM_CLOAKED_APP) return nullptr;
    launch->hiddenByCloak=!MacGenieIsFirstGeckoWindow(window);
    if (!launch->hiddenByCloak && (launch->originalExStyle&WS_EX_LAYERED)) return nullptr;

    RECT bounds{};
    if (!GetWindowRect(window,&bounds)) return nullptr;
    POINT point{};
    if (!GetCursorPos(&point) || MonitorFromPoint(point,MONITOR_DEFAULTTONULL)!=
                                  MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST)) {
        point={(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2};
    }
    launch->origin=point;
    {
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        if (GetPropW(window,kLaunchState) || IsWindowVisible(window) || IsIconic(window)) return nullptr;
        if (++nextLaunchCookie<2) nextLaunchCookie=2;
        launch->cookie=reinterpret_cast<HANDLE>(nextLaunchCookie);
        if (!SetPropW(window,kLaunchState,launch->cookie)) return nullptr;
        pendingLaunches[window]=*launch;
    }
    MacGenieSetDwmTransitions(window,FALSE);
    bool hidden=false;
    if (launch->hiddenByCloak) {
        BOOL yes=TRUE;
        hidden=SUCCEEDED(DwmSetWindowAttribute(window,DWMWA_CLOAK,&yes,sizeof(yes)));
    } else {
        SetWindowLongPtrW(window,GWL_EXSTYLE,launch->originalExStyle|WS_EX_LAYERED);
        hidden=SetLayeredWindowAttributes(window,0,0,LWA_ALPHA)!=FALSE;
    }
    if (!hidden) {
        if (ReleaseLaunchClaim(launch.get(),true)) {
            if (!launch->hiddenByCloak)
                SetWindowLongPtrW(window,GWL_EXSTYLE,GetWindowLongPtrW(window,GWL_EXSTYLE)&~WS_EX_LAYERED);
            MacGenieSetDwmTransitions(window,TRUE);
        }
        return nullptr;
    }
    StartObserverForMainWindow();
    return launch.release();
}

static void RollBackLaunch(MacGenieLaunchData* launch) {
    if (ReleaseLaunchClaim(launch,!IsWindowVisible(launch->hWnd)))
        MacGenieUndoRisingHide(launch->hWnd,launch->originalExStyle,launch->hiddenByCloak);
}

static void CommitLaunch(MacGenieLaunchData* launch,bool accepted=true) {
    if (!launch) return;
    if (accepted && MacGenieSpawnWorker(MacGenieLaunchThread,launch)) return;
    RollBackLaunch(launch);
    delete launch;
}

// -------------------------------------------------------------------------
// Close animation (experimental) - contributed by MrCrustyToast, from his MacOS
// Genie Closing Animation mod; its triggers are based on ReDrag's Windows
// Animations. Every path: start a falling genie (StartMacGenieAnim waits for its
// first frame), cloak the real window behind the ghost, then finish the close the
// hook held back (MacGenieFinishClose / the hook itself). Window props:
//  - GenieCloseAnimating: a close genie is in flight for this window;
//  - GenieCloseHandled: this close already played - a later hide / destroy of the
//    same close must not replay it (cleared on the next real show);
//  - GenieCloseBypass: our own reposted close, let it through untouched.
// -------------------------------------------------------------------------
static bool MacGenieIsCloaked(HWND hWnd) {
    UINT cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
           cloaked;
}

static void MacGenieClearCloseHandled(HWND hWnd) {
    if (GetPropW(hWnd, L"WinMotionExplorerTrail_CloseHandled")) RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseHandled");
}

// Cloak the real window behind the close ghost. Under the worker lock so an unload
// can't slip between the check and the cloak (the unload path uncloaks).
static bool MacGenieMarkCloseAndCloak(HWND hWnd) {
    std::lock_guard<std::mutex> lock(g_WorkerThreadsMutex);
    if (g_unloading.load(std::memory_order_relaxed)) return false;
    SetPropW(hWnd, L"WinMotionExplorerTrail_CloseHandled", (HANDLE)1);
    MacGenieSetCloak(hWnd, TRUE);
    return true;
}

// Wait (bounded) for the close genie of hWnd to finish. Runs on the app's UI
// thread, which is holding the app's DestroyWindow / hide call back meanwhile. The
// render thread never sends this thread a message, so this can't deadlock; and
// while waiting, nonqueued SENT messages are still handled (other threads that
// SendMessage to this thread's windows - the app's workers, the taskbar,
// accessibility tools, broadcasts - aren't stuck behind the genie), while posted
// input stays queued. Same wait as ReDrag's Windows Animations. A sent message
// may destroy the window meanwhile; the callers check IsWindow afterwards.
static void MacGenieWaitCloseAnim(HWND hWnd, DWORD timeoutMs) {
    const DWORD start = GetTickCount();
    while (IsWindow(hWnd) && !g_unloading.load(std::memory_order_relaxed)) {
        {
            std::lock_guard<std::mutex> lock(g_CacheMutex);
            if (!g_AnimActive.count(hWnd)) break;
        }
        const DWORD elapsed = GetTickCount() - start;
        if (elapsed >= timeoutMs) break;
        DWORD slice = timeoutMs - elapsed;
        if (slice > 10) slice = 10;
        if (MsgWaitForMultipleObjectsEx(0, nullptr, slice, QS_SENDMESSAGE,
                                        MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0) {
            MSG msg;
            PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        }
    }
}

// Does the process have another visible app window besides hWnd? Then closing
// hWnd doesn't end the process, so DestroyWindow needn't be held for the whole
// genie (the ghost is a snapshot on its own thread) - and holding it would freeze
// the app's other windows on the same UI thread (Chromium, Edge...).
struct MacGenieOtherWindowSearch { HWND self; DWORD pid; bool found; };

static BOOL CALLBACK MacGenieFindOtherAppWindow(HWND w, LPARAM lp) {
    MacGenieOtherWindowSearch* s = (MacGenieOtherWindowSearch*)lp;
    if (w == s->self || !IsWindowVisible(w) || GetAncestor(w, GA_ROOT) != w ||
        GetWindow(w, GW_OWNER) ||
        (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) {
        return TRUE;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == s->pid && !MacGenieIsCloaked(w)) {
        s->found = true;
        return FALSE;
    }
    return TRUE;
}

static bool MacGenieHasOtherAppWindow(HWND hWnd) {
    MacGenieOtherWindowSearch search = { hWnd, GetCurrentProcessId(), false };
    EnumWindows(MacGenieFindOtherAppWindow, (LPARAM)&search);
    return search.found;
}

// Start a close genie for hWnd. On failure everything is undone and false returned.
static bool MacGenieStartClose(HWND hWnd, UINT closeMsg) {
    MacGenieSetDwmTransitions(hWnd, FALSE);
    SetPropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating", (HANDLE)1);
    if (StartMacGenieAnim(hWnd, FALSE, GetWindowLongPtrW(hWnd, GWL_EXSTYLE),
                          FALSE, FALSE, FALSE, NULL, TRUE, closeMsg)) {
        if (MacGenieMarkCloseAndCloak(hWnd)) return true;
        // Unloading: the genie still plays, the window just isn't hidden behind it.
        RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating");
        return false;
    }
    RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating");
    MacGenieSetDwmTransitions(hWnd, TRUE);
    return false;
}

// Popup / overlay / shell-surface classes that are never an app's main window.
static bool MacGenieIsPopupClass(const WCHAR* cls) {
    static const WCHAR* const kClasses[] = {
        L"Xaml_WindowedPopupClass", L"Popup", L"Overlay", L"ToolTip",
        L"CoreWindow", L"XamlExplorerHostIslandWindow",
        L"Windows.Internal.Shell.TabProxyWindow",
    };
    for (const WCHAR* c : kClasses) {
        if (_wcsicmp(cls, c) == 0) return true;
    }
    return false;
}

// Inside explorer.exe only File Explorer windows count as app windows: the shell's
// own full-monitor surfaces (around lock / power transitions, the desktop, flyouts)
// look like large unowned windows and would otherwise play a whole-screen genie and
// hold a shell thread for it. Same rule as ReDrag's Windows Animations.
static bool MacGenieIsExplorerProcess() {
    static const bool isExplorer = [] {
        WCHAR path[MAX_PATH];
        DWORD len = GetModuleFileNameW(NULL, path, MAX_PATH);
        if (!len || len >= MAX_PATH) return false;
        const WCHAR* name = wcsrchr(path, L'\\');
        return _wcsicmp(name ? name + 1 : path, L"explorer.exe") == 0;
    }();
    return isExplorer;
}

static bool MacGenieIsBlockedShellWindow(const WCHAR* cls) {
    return MacGenieIsExplorerProcess() &&
           _wcsicmp(cls, L"CabinetWClass") != 0 && _wcsicmp(cls, L"ExploreWClass") != 0;
}

// A window being destroyed by DestroyWindow on its own thread that is an app's main
// window: visible, on this desktop, a root window with no owner, not a tool window
// or popup / shell surface, at least 300x300 (the Windows Animations rule - smaller
// unowned windows are mostly splash screens, toasts and overlays).
static bool MacGenieIsCloseTarget(HWND hWnd) {
    if (!g_closeAnimation.load(std::memory_order_relaxed) || MacGenieIsExcluded(hWnd)) return false;
    if (!hWnd || !IsWindowVisible(hWnd) || IsIconic(hWnd) ||
        GetAncestor(hWnd, GA_ROOT) != hWnd ||
        GetWindowThreadProcessId(hWnd, nullptr) != GetCurrentThreadId()) {
        return false;
    }
    LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
    LONG_PTR exStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if ((style & WS_CHILD) || (exStyle & WS_EX_TOOLWINDOW) || GetWindow(hWnd, GW_OWNER)) {
        return false;
    }
    // (The popup list includes Explorer's small taskbar tab proxy for browser
    // windows, which would otherwise play a second, thin genie.)
    WCHAR cls[128];
    if (!GetClassNameW(hWnd, cls, ARRAYSIZE(cls)) || MacGenieIsPopupClass(cls) ||
        MacGenieIsBlockedShellWindow(cls)) {
        return false;
    }
    // Cloaked = not on screen here (another virtual desktop, or already hidden).
    if (MacGenieIsCloaked(hWnd)) return false;
    RECT r;
    return GetWindowRect(hWnd, &r) && r.right - r.left >= 300 && r.bottom - r.top >= 300;
}

// Classes whose close is caught at WM_CLOSE / SC_CLOSE in DefWindowProcW (they
// don't reach DestroyWindow on their own thread with their content intact).
static bool MacGenieIsCloseMessageClass(HWND hWnd) {
    return host==WindowHost::Explorer && !MacGenieIsExcluded(hWnd);
}

// "Hide to the tray" treated as a close: a visible, real app main window of this
// process (>= 300x300), not a popup / shell / close-message class.
static bool MacGenieShouldTreatHideAsClose(HWND hWnd) {
    if (!g_closeAnimation.load(std::memory_order_relaxed) ||
        !g_hideAsClose.load(std::memory_order_relaxed)) {
        return false;
    }
    if (!IsWindow(hWnd) || !IsWindowVisible(hWnd) || IsIconic(hWnd) ||
        GetAncestor(hWnd, GA_ROOT) != hWnd) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hWnd, &pid);
    if (pid != GetCurrentProcessId()) return false;
    LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
    LONG_PTR exStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if ((style & WS_CHILD) || (exStyle & WS_EX_TOOLWINDOW) ||
        GetWindow(hWnd, GW_OWNER) || MacGenieIsCloseMessageClass(hWnd)) {
        return false;
    }
    WCHAR cls[128];
    if (!GetClassNameW(hWnd, cls, ARRAYSIZE(cls)) || MacGenieIsPopupClass(cls) ||
        MacGenieIsBlockedShellWindow(cls)) {
        return false;
    }
    if (MacGenieIsCloaked(hWnd)) return false;
    RECT r;
    return GetWindowRect(hWnd, &r) && r.right - r.left >= 300 && r.bottom - r.top >= 300;
}

static bool MacGenieCloseBlocked(HWND hWnd) {
    return GetPropW(hWnd, L"WinMotionExplorerTrail_CloseBypass") || GetPropW(hWnd, L"WinMotionExplorerTrail_CloseHandled") ||
           GetPropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating") ||
           g_unloading.load(std::memory_order_relaxed);
}

// Synchronous hide (ShowWindow / SetWindowPlacement / SetWindowPos): play the
// genie first, then the caller performs the hide and MacGenieFinishNativeHide
// uncloaks the (now hidden) window.
static bool MacGenieAnimateBeforeNativeHide(HWND hWnd) {
    if (!MacGenieShouldTreatHideAsClose(hWnd) || MacGenieCloseBlocked(hWnd)) return false;
    if (!MacGenieStartClose(hWnd, WM_DESTROY)) return false;
    MacGenieWaitCloseAnim(hWnd, 3500);
    return true;
}

static void MacGenieFinishNativeHide(HWND hWnd, bool animated) {
    if (!animated || !IsWindow(hWnd)) return;
    MacGenieSetCloak(hWnd, FALSE);
    RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating");
    // GenieCloseHandled stays until the next real show: some apps hide first and
    // destroy later, and that destroy must not replay the close.
    MacGenieSetDwmTransitions(hWnd, TRUE);
}

BOOL WINAPI DestroyWindow_Hook(HWND hWnd) {
    if (!IsTargetMainWindow(hWnd)) return DestroyWindow_Original(hWnd);
    // Chromium, Firefox and Electron windows destroy themselves directly after
    // their own close handling, without WM_CLOSE reaching DefWindowProcW. Animate
    // at this confirmed-destruction point, then let the destroy through. The
    // destroy is held for the whole genie only for the process's last window (so
    // the process doesn't exit under the ghost); otherwise only for its first frame.
    bool animated = false;
    if (MacGenieIsCloseTarget(hWnd) && !MacGenieCloseBlocked(hWnd)) {
        animated = MacGenieStartClose(hWnd, WM_DESTROY);
        if (animated && !MacGenieHasOtherAppWindow(hWnd)) MacGenieWaitCloseAnim(hWnd, 4000);
    }
    BOOL result = DestroyWindow_Original(hWnd);
    if (!result && animated && IsWindow(hWnd)) {
        RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseHandled");
        RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating");
        MacGenieSetCloak(hWnd, FALSE);
        MacGenieSetDwmTransitions(hWnd, TRUE);
    }
    return result;
}

static void AfterNativeRestore(HWND window,bool cachedOnly) {
    if(g_unloading.load() || GetPropW(window,kNativeRestore) || !g_openAnimation.load() || IsIconic(window) ||
       !IsWindowVisible(window) || !IsTargetMainWindow(window) || !GetPropW(window,kMinimized)) return;
    // The observer uses an existing snapshot or an optional outline. Window capture stays on the normal path.
    if(cachedOnly) {
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        if(!g_SnapshotCache.count(window) && !intents.count(window) && !useOutlineFallback.load()) return;
    }
    if(!RemovePropW(window,kMinimized)) return;
    CancelPendingLaunch(window);
    if(MacGenieIsExcluded(window) || !MacGenieShouldAnimate(window)) return;
    if(RedirectWindow(window,true,false)) return;
    UINT cloaked=0;
    if(SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return;
    BOOL on=TRUE;
    if(FAILED(DwmSetWindowAttribute(window,DWMWA_CLOAK,&on,sizeof(on)))) return;
    MacGenieSetDwmTransitions(window,FALSE);
    Wh_Log(L"restore via %s",cachedOnly ? L"system event" : L"window state");
    StartMacGenieAnim(window,TRUE,GetWindowLongPtrW(window,GWL_EXSTYLE),TRUE,
                      FALSE,FALSE,nullptr,FALSE,WM_DESTROY,cachedOnly);
}

static void HandleResizeNotification(HWND window, WPARAM reason) {
    if (reason != SIZE_MINIMIZED && reason != SIZE_RESTORED && reason != SIZE_MAXIMIZED) return;
    if (host == WindowHost::Explorer) {
        RedirectWindow(window, reason != SIZE_MINIMIZED, false);
    } else if (reason == SIZE_MINIMIZED) {
        if (NoteMinimized(window)) RedirectWindow(window, false, false);
    } else {
        // SIZE_RESTORED also describes ordinary resizes. Only a confirmed
        // minimized-to-visible transition can reverse an active contraction.
        AfterNativeRestore(window, false);
    }
}

// Process-local accessibility notifications also cover taskbar actions initiated
// by the shell. This thread receives only minimize/restore notifications from
// this app. Events may arrive just before Windows changes its visible state.
static HANDLE observerStop=nullptr;
struct PendingWindowState { DWORD tick; bool minimizing; };
static thread_local std::unordered_map<HWND,PendingWindowState>* pendingStates=nullptr;
static void CALLBACK OnMinimizeEvent(HWINEVENTHOOK,DWORD event,HWND window,LONG object,LONG child,DWORD,DWORD tick) {
    if(!pendingStates || !window || object!=OBJID_WINDOW || child!=CHILDID_SELF ||
       g_unloading.load() || !IsTargetMainWindow(window)) return;
    if(event==EVENT_SYSTEM_MINIMIZESTART) {
        if (NoteMinimized(window)) pendingStates->erase(window);
        else (*pendingStates)[window]={tick,true};
    } else if(event==EVENT_SYSTEM_MINIMIZEEND) {
        (*pendingStates)[window]={tick,false};
    }
}
static DWORD WINAPI ObserveRestores(void*) {
    std::unordered_map<HWND,PendingWindowState> pending;
    pendingStates=&pending;
    auto hook=SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART,EVENT_SYSTEM_MINIMIZEEND,nullptr,
        OnMinimizeEvent,GetCurrentProcessId(),0,WINEVENT_OUTOFCONTEXT);
    if(!hook) { pendingStates=nullptr; Wh_Log(L"local restore observer unavailable"); return 0; }
    while(!g_unloading.load()) {
        DWORD wait=MsgWaitForMultipleObjectsEx(1,&observerStop,pending.empty()?INFINITE:12,
                                                QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(wait==WAIT_OBJECT_0 || wait==WAIT_FAILED) break;
        MSG message;
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&message); DispatchMessageW(&message);
            if(g_unloading.load()) break;
        }
        if(g_unloading.load()) break;
        std::vector<HWND> ready;
        for(auto it=pending.begin();it!=pending.end();) {
            HWND w=it->first;
            if (!IsWindow(w) || GetTickCount()-it->second.tick>220) it=pending.erase(it);
            else if (it->second.minimizing) {
                if (NoteMinimized(w)) it=pending.erase(it);
                else ++it;
            } else if (!IsIconic(w)) {ready.push_back(w);it=pending.erase(it);}
            else ++it;
        }
        for(auto w:ready) AfterNativeRestore(w,true);
    }
    UnhookWinEvent(hook);pendingStates=nullptr;
    return 0;
}

static std::mutex observerMutex;
static void StartObserverForMainWindow() {
    if(host==WindowHost::Explorer || g_unloading.load()) return;
    static std::once_flag create;
    std::call_once(create,[] {
        std::lock_guard<std::mutex> lock(observerMutex);
        if(g_unloading.load()) return;
        observerStop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if(observerStop && !MacGenieSpawnWorker(ObserveRestores,nullptr)) {
            CloseHandle(observerStop); observerStop=nullptr;
        }
    });
}
static void StopWork() {
    {
        std::lock_guard<std::mutex> lock(g_WorkerThreadsMutex);
        g_unloading.store(true,std::memory_order_relaxed);
    }
    std::lock_guard<std::mutex> lock(observerMutex);
    if(observerStop) SetEvent(observerStop);
}
template<class NativeCall>
static auto RestoreWithNative(HWND window, NativeCall call) -> decltype(call()) {
    CancelPendingLaunch(window);
    if (host==WindowHost::Explorer) {
        MacGenieSetDwmTransitions(window,FALSE);
        MacGenieSetCloak(window,TRUE);
        auto result=call();
        StartMacGenieAnim(window,TRUE,GetWindowLongPtrW(window,GWL_EXSTYLE),TRUE);
        return result;
    }
    if (GetPropW(window,kNativeRestore) || !SetPropW(window,kNativeRestore,reinterpret_cast<HANDLE>(UINT_PTR(1))))
        return call();
    RemovePropW(window,kMinimized);
    BOOL on=TRUE;
    UINT existingCloak=0;
    bool alreadyHidden=SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&existingCloak,sizeof(existingCloak))) && existingCloak;
    if(alreadyHidden && !RedirectWindow(window,true,false)) {
        auto result=call(); RemovePropW(window,kNativeRestore); return result;
    }
    if(FAILED(DwmSetWindowAttribute(window,DWMWA_CLOAK,&on,sizeof(on)))) {
        auto result=call(); RemovePropW(window,kNativeRestore); return result;
    }
    MacGenieSetDwmTransitions(window,FALSE);
    auto result=call();
    if (IsWindow(window)) {
        if (!IsIconic(window) && IsWindowVisible(window))
            StartMacGenieAnim(window,TRUE,GetWindowLongPtrW(window,GWL_EXSTYLE),TRUE);
        else { MacGenieSetCloak(window,FALSE); MacGenieSetDwmTransitions(window,TRUE); }
        if(!IsIconic(window)) RemovePropW(window,kMinimized);
        RemovePropW(window,kNativeRestore);
    }
    return result;
}
BOOL WINAPI ShowWindow_Hook(HWND hWnd, int nCmdShow) {
    if (!IsTargetMainWindow(hWnd)) return ShowWindow_Original(hWnd,nCmdShow);
    if (nCmdShow == SW_HIDE) {
        bool animated = MacGenieAnimateBeforeNativeHide(hWnd);
        BOOL res = ShowWindow_Original(hWnd, nCmdShow);
        MacGenieFinishNativeHide(hWnd, animated);
        return res;
    }
    MacGenieClearCloseHandled(hWnd);

    if (nCmdShow == SW_MINIMIZE || nCmdShow == SW_SHOWMINIMIZED || nCmdShow == SW_SHOWMINNOACTIVE) {
        if (MacGenieShouldAnimate(hWnd)) {
            MacGenieSetDwmTransitions(hWnd, FALSE);
            StartMacGenieAnim(hWnd, FALSE, GetWindowLongPtrW(hWnd, GWL_EXSTYLE));
        }
        return MinimizeWithNative(hWnd, [&] { return ShowWindow_Original(hWnd, nCmdShow); });
    }

    if ((host==WindowHost::Explorer ? (nCmdShow==SW_RESTORE || nCmdShow==SW_SHOWNORMAL)
                                   : IsRestoreCommand(nCmdShow)) && IsIconic(hWnd)) {
        if (g_openAnimation.load(std::memory_order_relaxed) && MacGenieShouldAnimate(hWnd)) {
            return RestoreWithNative(hWnd,[&] { return ShowWindow_Original(hWnd,nCmdShow); });
        }
        return ShowWindow_Original(hWnd, nCmdShow);
    }

    if (auto* launch=PrepareLaunch(hWnd,nCmdShow)) {
        BOOL result=ShowWindow_Original(hWnd, nCmdShow);
        CommitLaunch(launch);
        return result;
    }

    return ShowWindow_Original(hWnd, nCmdShow);
}

LRESULT WINAPI DefWindowProcW_Hook(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    // Ignore ordinary move/size messages on this hot path.
    if (Msg==WM_WINDOWPOSCHANGING) {
        auto* pos=reinterpret_cast<const WINDOWPOS*>(lParam);
        if (!pos || !(pos->flags&SWP_SHOWWINDOW) || (pos->flags&SWP_HIDEWINDOW))
            return DefWindowProcW_Original(hWnd,Msg,wParam,lParam);
    }
    if (Msg!=WM_WINDOWPOSCHANGING && Msg!=WM_WINDOWPOSCHANGED && Msg!=WM_SIZE && Msg!=WM_CLOSE && Msg!=WM_SYSCOMMAND && Msg!=WM_DESTROY && Msg!=WM_SHOWWINDOW)
        return DefWindowProcW_Original(hWnd,Msg,wParam,lParam);
    if (Msg==WM_WINDOWPOSCHANGED && host==WindowHost::Explorer) return DefWindowProcW_Original(hWnd,Msg,wParam,lParam);
    if (!IsTargetMainWindow(hWnd)) return DefWindowProcW_Original(hWnd,Msg,wParam,lParam);
    if (Msg==WM_WINDOWPOSCHANGING || (Msg==WM_SHOWWINDOW && wParam && lParam==0 && !IsIconic(hWnd))) {
        if (Msg==WM_SHOWWINDOW) {
            StartObserverForMainWindow();
            MacGenieClearCloseHandled(hWnd);
        }
        auto* launch=PrepareLaunch(hWnd,SW_SHOW);
        LRESULT result=DefWindowProcW_Original(hWnd,Msg,wParam,lParam);
        CommitLaunch(launch);
        return result;
    }
    if (host!=WindowHost::Explorer && Msg==WM_WINDOWPOSCHANGED) {
        if(IsIconic(hWnd)) NoteMinimized(hWnd);
        const auto* placement=reinterpret_cast<const WINDOWPOS*>(lParam);
        bool firstShow=placement && (placement->flags&SWP_SHOWWINDOW);
        LRESULT result=DefWindowProcW_Original(hWnd,Msg,wParam,lParam);
        if(!IsIconic(hWnd)) {
            AfterNativeRestore(hWnd,false);
            if (firstShow && IsWindowVisible(hWnd)) {
                std::lock_guard<std::mutex> lock(g_CacheMutex);
                if (!GetPropW(hWnd,kLaunchState))
                    Wh_Log(L"WinMotion launch: window already visible, kept its first show");
                MarkShownLocked(hWnd);
            }
        }
        return result;
    }
    if (Msg==WM_SIZE) {
        HandleResizeNotification(hWnd, wParam);
        return DefWindowProcW_Original(hWnd,Msg,wParam,lParam);
    }
    if (Msg == WM_SHOWWINDOW && wParam && !IsIconic(hWnd)) {
        StartObserverForMainWindow();
        MacGenieClearCloseHandled(hWnd);   // shown again: a later close animates
    }

    // Close animation: WM_CLOSE / SC_CLOSE for the close-message classes. The close
    // is swallowed while the genie plays and reposted (with a bypass marker) by the
    // render thread's teardown.
    bool closeMessage = Msg == WM_CLOSE ||
                        (Msg == WM_SYSCOMMAND && (wParam & 0xFFF0) == SC_CLOSE);
    if (closeMessage && GetPropW(hWnd, L"WinMotionExplorerTrail_CloseBypass")) {
        // SC_CLOSE's default processing generates WM_CLOSE synchronously: carry the
        // bypass through that handoff and consume it at WM_CLOSE.
        if (Msg == WM_CLOSE) RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseBypass");
        return DefWindowProcW_Original(hWnd, Msg, wParam, lParam);
    }
    if (closeMessage && IsWindowVisible(hWnd) && GetPropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating")) {
        return 0;   // a second close click while the close genie is playing
    }
    if (closeMessage && g_closeAnimation.load(std::memory_order_relaxed) &&
        MacGenieIsCloseMessageClass(hWnd) &&
        IsWindowVisible(hWnd) && !IsIconic(hWnd) && GetAncestor(hWnd, GA_ROOT) == hWnd &&
        !MacGenieIsCloaked(hWnd) && !MacGenieCloseBlocked(hWnd)) {
        if (MacGenieStartClose(hWnd, Msg)) return 0;
    }

    if (Msg == WM_DESTROY) {
        RemovePropW(hWnd,kMinimized);
        RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseHandled");
        RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseAnimating");
        RemovePropW(hWnd, L"WinMotionExplorerTrail_CloseBypass");
        std::lock_guard<std::mutex> lock(g_CacheMutex);
        auto it = g_SnapshotCache.find(hWnd);
        if (it != g_SnapshotCache.end()) {
            DeleteObject(it->second.hBmp);
            g_SnapshotCache.erase(it);
        }
        auto motion=intents.find(hWnd);
        if (motion!=intents.end()) {
            motion->second->cancelled=true;
            intents.erase(motion);
            g_AnimActive.erase(hWnd);
        }
        g_IconPositions.erase(hWnd);
        pendingLaunches.erase(hWnd);
        RemovePropW(hWnd,kLaunchState);
    }

    if (Msg == WM_SYSCOMMAND) {
        UINT cmd = wParam & 0xFFF0;
        if (cmd == SC_MINIMIZE) {
            // Our own deferred minimize (auto-hide path) re-enters here via
            // SendMessageTimeoutW - let it pass straight through, no recursion.
            if (GetPropW(hWnd, L"WinMotionExplorerTrail_Bypass")) {
                return MinimizeWithNative(hWnd, [&] { return DefWindowProcW_Original(hWnd, Msg, wParam, lParam); });
            }
            if (MacGenieShouldAnimate(hWnd)) {
                // Auto-hide taskbar? Reveal it, defer the real minimize until the
                // animation finishes so it doesn't slide away mid-genie.
                // (Potassiumuncher's engine, reconciled with MINE's cloak hide.)
                BOOL requestedUnhide = FALSE;
                HWND hNext = NULL;
                if (g_unhideEnabled.load(std::memory_order_relaxed)) {
                    HWND hTray = FindTaskbarForMonitor(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST));
                    if (hTray) {
                        APPBARDATA abd = { sizeof(APPBARDATA) };
                        abd.hWnd = hTray;
                        UINT uState = (UINT)SHAppBarMessage(ABM_GETSTATE, &abd);
                        if (uState & ABS_AUTOHIDE) {
                            requestedUnhide = TRUE;
                            HWND hwndIter = GetWindow(hWnd, GW_HWNDNEXT);
                            while (hwndIter) {
                                if (IsWindowVisible(hwndIter) && !IsIconic(hwndIter) &&
                                    GetAncestor(hwndIter, GA_ROOT) == hwndIter &&
                                    GetWindowTextLengthW(hwndIter) > 0 &&
                                    hwndIter != hWnd && hwndIter != hTray) {
                                    DWORD exStyle = GetWindowLongPtrW(hwndIter, GWL_EXSTYLE);
                                    if (!(exStyle & WS_EX_TOOLWINDOW)) { hNext = hwndIter; break; }
                                }
                                hwndIter = GetWindow(hwndIter, GW_HWNDNEXT);
                            }
                            SetForegroundWindow(hTray);
                        }
                    }
                }

                MacGenieSetDwmTransitions(hWnd, FALSE);
                if (requestedUnhide) {
                    // Deferred path: animate, then (in the worker) cloak-hide is
                    // applied by us here after the first frame, and the worker does
                    // the real minimize + focus juggle at the end.
                    bool ok = StartMacGenieAnim(hWnd, FALSE, GetWindowLongPtrW(hWnd, GWL_EXSTYLE),
                                                FALSE, TRUE, TRUE, hNext);
                    if (ok) {
                        // First frame is up (StartMacGenieAnim waited): hide the real
                        // window with a flash-free cloak; worker minimizes it later.
                        MacGenieSetCloak(hWnd, TRUE);
                        return 0;
                    }
                    // Spawn failed: fall back to a normal immediate minimize.
                    return MinimizeWithNative(hWnd, [&] { return DefWindowProcW_Original(hWnd, Msg, wParam, lParam); });
                }
                // Normal minimize (MINE): first-frame gate, then real minimize.
                StartMacGenieAnim(hWnd, FALSE, GetWindowLongPtrW(hWnd, GWL_EXSTYLE));
            }
            return MinimizeWithNative(hWnd, [&] { return DefWindowProcW_Original(hWnd, Msg, wParam, lParam); });
        }
        else if (cmd == SC_RESTORE && IsIconic(hWnd) &&
                 g_openAnimation.load(std::memory_order_relaxed) &&
                 MacGenieShouldAnimate(hWnd)) {
            return RestoreWithNative(hWnd,[&] { return DefWindowProcW_Original(hWnd,Msg,wParam,lParam); });
        }
    }
    return DefWindowProcW_Original(hWnd, Msg, wParam, lParam);
}

// Custom-title-bar apps (Zed/GPUI, some Electron) minimize via ShowWindowAsync,
// SetWindowPlacement, or CloseWindow. Shared minimize kick-off for those paths (no
// unhide handling - that lives on the SC_MINIMIZE path only).
static void MacGenieTryMinimizeAnim(HWND hWnd) {
    if (!IsWindowVisible(hWnd) || IsIconic(hWnd)) return;
    if (!MacGenieShouldAnimate(hWnd)) return;
    MacGenieSetDwmTransitions(hWnd, FALSE);
    StartMacGenieAnim(hWnd, FALSE, GetWindowLongPtrW(hWnd, GWL_EXSTYLE));
}

BOOL WINAPI ShowWindowAsync_Hook(HWND hWnd, int nCmdShow) {
    if (!IsTargetMainWindow(hWnd)) return ShowWindowAsync_Original(hWnd,nCmdShow);
    if(host!=WindowHost::Explorer && IsRestoreCommand(nCmdShow) && IsIconic(hWnd)) {
        NoteMinimized(hWnd);
        return ShowWindowAsync_Original(hWnd,nCmdShow);
    }
    if (nCmdShow == SW_HIDE) {
        // Async hide treated as a close: the hook can't hold the caller for the
        // whole genie, so the hide is performed by the render thread's teardown.
        if (MacGenieShouldTreatHideAsClose(hWnd) && !MacGenieCloseBlocked(hWnd) &&
            MacGenieStartClose(hWnd, MACGENIE_ASYNC_HIDE)) {
            return TRUE;
        }
        return ShowWindowAsync_Original(hWnd, nCmdShow);
    }
    MacGenieClearCloseHandled(hWnd);

    if (nCmdShow == SW_MINIMIZE || nCmdShow == SW_SHOWMINIMIZED ||
        nCmdShow == SW_SHOWMINNOACTIVE) {
        MacGenieTryMinimizeAnim(hWnd);
        return MinimizeWithNative(hWnd, [&] { return ShowWindowAsync_Original(hWnd, nCmdShow); });
    } else {
        if (auto* launch=PrepareLaunch(hWnd,nCmdShow)) {
            BOOL result=ShowWindowAsync_Original(hWnd, nCmdShow);
            CommitLaunch(launch,result!=FALSE);
            return result;
        }
    }
    return ShowWindowAsync_Original(hWnd, nCmdShow);
}

BOOL WINAPI SetWindowPlacement_Hook(HWND hWnd, const WINDOWPLACEMENT* lpwndpl) {
    if (!IsTargetMainWindow(hWnd)) return SetWindowPlacement_Original(hWnd,lpwndpl);
    if (lpwndpl && lpwndpl->showCmd == SW_HIDE &&
        !(lpwndpl->flags & WPF_ASYNCWINDOWPLACEMENT)) {
        bool animated = MacGenieAnimateBeforeNativeHide(hWnd);
        BOOL res = SetWindowPlacement_Original(hWnd, lpwndpl);
        MacGenieFinishNativeHide(hWnd, animated);
        return res;
    }
    if (lpwndpl && lpwndpl->showCmd != SW_HIDE && lpwndpl->showCmd != SW_MINIMIZE &&
        lpwndpl->showCmd != SW_SHOWMINIMIZED && lpwndpl->showCmd != SW_SHOWMINNOACTIVE) {
        MacGenieClearCloseHandled(hWnd);
    }
    if (lpwndpl && (lpwndpl->showCmd == SW_MINIMIZE ||
                    lpwndpl->showCmd == SW_SHOWMINIMIZED ||
                    lpwndpl->showCmd == SW_SHOWMINNOACTIVE)) {
        MacGenieTryMinimizeAnim(hWnd);
        return MinimizeWithNative(hWnd, [&] { return SetWindowPlacement_Original(hWnd, lpwndpl); });
    }
    if(host!=WindowHost::Explorer && lpwndpl && IsRestoreCommand(lpwndpl->showCmd) && IsIconic(hWnd)) {
        NoteMinimized(hWnd);
        BOOL result=SetWindowPlacement_Original(hWnd,lpwndpl);
        if(result && !(lpwndpl->flags&WPF_ASYNCWINDOWPLACEMENT)) AfterNativeRestore(hWnd,false);
        return result;
    }
    if (lpwndpl) {
        if (auto* launch=PrepareLaunch(hWnd,lpwndpl->showCmd)) {
            BOOL result=SetWindowPlacement_Original(hWnd,lpwndpl);
            CommitLaunch(launch,result!=FALSE);
            return result;
        }
    }
    return SetWindowPlacement_Original(hWnd, lpwndpl);
}

BOOL WINAPI CloseWindow_Hook(HWND hWnd) {
    if (!IsTargetMainWindow(hWnd)) return CloseWindow_Original(hWnd);
    MacGenieTryMinimizeAnim(hWnd);
    return MinimizeWithNative(hWnd, [&] { return CloseWindow_Original(hWnd); });
}

// Store / UWP apps show their first window via SetWindowPos + SWP_SHOWWINDOW.
BOOL WINAPI SetWindowPos_Hook(HWND hWnd, HWND hWndInsertAfter, int X, int Y,
                              int cx, int cy, UINT uFlags) {
    if (!IsTargetMainWindow(hWnd)) return SetWindowPos_Original(hWnd,hWndInsertAfter,X,Y,cx,cy,uFlags);
    if ((uFlags & SWP_HIDEWINDOW) && !(uFlags & SWP_ASYNCWINDOWPOS)) {
        bool animated = MacGenieAnimateBeforeNativeHide(hWnd);
        BOOL res = SetWindowPos_Original(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
        MacGenieFinishNativeHide(hWnd, animated);
        return res;
    }
    if (uFlags & SWP_SHOWWINDOW) {
        MacGenieClearCloseHandled(hWnd);
        if (auto* launch=PrepareLaunch(hWnd,SW_SHOW)) {
            BOOL result=SetWindowPos_Original(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
            CommitLaunch(launch,result!=FALSE);
            return result;
        }
    }
    return SetWindowPos_Original(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
}

// -------------------------------------------------------------------------
// App-launch animation (experimental)
// -------------------------------------------------------------------------
DWORD WINAPI MacGenieLaunchThread(LPVOID lpParam) {
    MacGenieLaunchData* ld = (MacGenieLaunchData*)lpParam;
    std::unique_ptr<MacGenieLaunchData> launch(ld);
    HWND window=launch->hWnd;
    const DWORD started=GetTickCount();
    unsigned readyChecks=0;
    while (!g_unloading.load() && GetPropW(window,kLaunchState)==launch->cookie &&
           !IsIconic(window) && GetTickCount()-started<600) {
        UINT cloaked=0;
        const UINT ownCloak=launch->hiddenByCloak ? DWM_CLOAKED_APP : 0;
        DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked));
        bool ready=IsWindowVisible(window) && !(cloaked&~ownCloak);
        if (ready && ++readyChecks>=4) {
            StartMacGenieAnim(window,TRUE,launch->originalExStyle,launch->hiddenByCloak,
                              FALSE,FALSE,nullptr,FALSE,WM_DESTROY,false,launch.get());
            return 0;
        }
        if (!ready) readyChecks=0;
        Sleep(12);
    }
    RollBackLaunch(launch.get());
    return 0;
}

BOOL Wh_ModInit() {
    USEROBJECTFLAGS station{};
    if(!GetUserObjectInformationW(GetProcessWindowStation(),UOI_FLAGS,&station,sizeof(station),nullptr) ||
       !(station.dwFlags&WSF_VISIBLE)) return FALSE;
    host=IdentifyHost();
    MacGenieLoadSettings();
    if (host==WindowHost::Other) return FALSE;
    Wh_SetFunctionHook((void*)DefWindowProcW, (void*)DefWindowProcW_Hook, (void**)&DefWindowProcW_Original);
    Wh_SetFunctionHook((void*)DestroyWindow, (void*)DestroyWindow_Hook, (void**)&DestroyWindow_Original);
    Wh_SetFunctionHook((void*)ShowWindow, (void*)ShowWindow_Hook, (void**)&ShowWindow_Original);
    Wh_SetFunctionHook((void*)ShowWindowAsync, (void*)ShowWindowAsync_Hook, (void**)&ShowWindowAsync_Original);
    Wh_SetFunctionHook((void*)SetWindowPlacement, (void*)SetWindowPlacement_Hook, (void**)&SetWindowPlacement_Original);
    Wh_SetFunctionHook((void*)CloseWindow, (void*)CloseWindow_Hook, (void**)&CloseWindow_Original);
    Wh_SetFunctionHook((void*)SetWindowPos, (void*)SetWindowPos_Hook, (void**)&SetWindowPos_Original);
    return TRUE;
}

void Wh_ModSettingsChanged() {
    MacGenieLoadSettings();
}

// Signal workers to wind down (the animation loop checks the flag every frame, the
// launch worker every 50 ms) and stop new ones from starting. They're joined in
// Wh_ModUninit, once the hooks are gone (see UNLOAD COORDINATION).
void Wh_ModBeforeUninit() { StopWork(); }
static BOOL CALLBACK ClearMotionProperties(HWND window,LPARAM) {
    DWORD pid=0; GetWindowThreadProcessId(window,&pid);
    if(pid==GetCurrentProcessId()) { RemovePropW(window,kLaunchState); RemovePropW(window,kMinimized); RemovePropW(window,kNativeRestore); }
    return TRUE;
}
void Wh_ModUninit() {
    StopWork();
    // Join every worker before releasing anything they use (D2D factory, caches).
    // Not under g_CacheMutex: workers take it during their teardown.
    std::vector<HANDLE> threads;
    {
        std::lock_guard<std::mutex> lock(g_WorkerThreadsMutex);
        threads.swap(g_WorkerThreads);
    }
    for (HANDLE h : threads) {
        WaitForSingleObject(h, INFINITE);
        CloseHandle(h);
    }

    if(observerStop) { CloseHandle(observerStop); observerStop=nullptr; }
    EnumWindows(ClearMotionProperties,0);
    uploadContext.Reset(); dxgiDevice.Reset(); gpu.Reset();
    std::lock_guard<std::mutex> lock(g_CacheMutex);
    for (auto& pair : g_SnapshotCache) {
        DeleteObject(pair.second.hBmp);
    }
    g_SnapshotCache.clear();
    g_IconPositions.clear();
    pendingLaunches.clear();

}
