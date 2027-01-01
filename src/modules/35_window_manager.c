#include "../exocet.h"

/* ========================================================================= */
/* 35_window_manager.c                                                       */
/*   EXOCET Window Manager & Multitasking Hub (Ctrl+W)                       */
/*   - Live Window Switcher with CPU%, RAM MB, Monitor, Pin & Hung status    */
/*   - Multi-Monitor Snap (Halves, Quadrants, Thirds, Center, Next Monitor)  */
/*   - Auto-Tile Grid for all visible windows on a monitor                   */
/*   - Always-on-Top (Pin) & Window Opacity (50%..100%) + Ctrl+Shift+T       */
/*   - Persistent Workspace Layouts (4 slots saved to disk)                  */
/*   - Focus Mode (Solo) & Restore All                                       */
/* ========================================================================= */

#define WMGR_WND_CLASS      "ExocetWindowManagerClass"
#define WMGR_TIMER_REFRESH  9501
#define WMGR_MAX_WINDOWS    256
#define WMGR_MAX_MONITORS   16
#define WMGR_MAX_SOLO       128
#define WMGR_WS_SLOTS       4
#define WMGR_WS_MAX_ENTRIES 48

enum
{
    IDC_WM_SEARCH = 9510,
    IDC_WM_REFRESH,
    IDC_WM_LIST,
    IDC_WM_BTN_FOCUS,
    IDC_WM_BTN_PIN,
    IDC_WM_BTN_SOLO,
    IDC_WM_BTN_RESTORE_ALL,
    IDC_WM_BTN_MIN,
    IDC_WM_BTN_CLOSE,
    IDC_WM_SNAP_L,
    IDC_WM_SNAP_R,
    IDC_WM_SNAP_CENTER,
    IDC_WM_SNAP_MAX,
    IDC_WM_SNAP_TL,
    IDC_WM_SNAP_TR,
    IDC_WM_SNAP_BL,
    IDC_WM_SNAP_BR,
    IDC_WM_SNAP_T1,
    IDC_WM_SNAP_T2,
    IDC_WM_SNAP_T3,
    IDC_WM_NEXT_MON,
    IDC_WM_AUTO_TILE,
    IDC_WM_OP_100,
    IDC_WM_OP_85,
    IDC_WM_OP_70,
    IDC_WM_OP_50,
    IDC_WM_WS_1,
    IDC_WM_WS_2,
    IDC_WM_WS_3,
    IDC_WM_WS_4,
    IDC_WM_WS_SAVE,
    IDC_WM_WS_RESTORE
};

typedef struct
{
    HWND hwnd;
    DWORD pid;
    char title[160];
    char exe[64];
    int monIdx;
    int isTopmost;
    int isMin;
    int isMax;
    int isHung;
    int opacityPct;
    double cpuPct;
    double ramMB;
} WmWindowInfo;

typedef struct
{
    HMONITOR hMon;
    RECT workRc;
} WmMonitorInfo;

typedef struct
{
    char exe[64];
    char titleHint[64];
    RECT rc;
    int maximized;
} WmWorkspaceEntry;

typedef struct
{
    WmWorkspaceEntry entries[WMGR_WS_MAX_ENTRIES];
    int count;
} WmWorkspaceSlot;

static HWND g_hWmWnd = NULL;
static HWND g_hWmSearch = NULL;
static HWND g_hWmRefresh = NULL;
static HWND g_hWmList = NULL;
static HWND g_hWmStatus = NULL;
static HWND g_hWmWsInfo = NULL;
static HWND g_hWmBtns[32];
static int g_hWmBtnCount = 0;

static WmWindowInfo g_wmList[WMGR_MAX_WINDOWS];
static int g_wmCount = 0;
static int g_wmVisIdx[WMGR_MAX_WINDOWS];
static int g_wmVisCount = 0;

static WmMonitorInfo g_wmMonitors[WMGR_MAX_MONITORS];
static int g_wmMonCount = 0;

static HWND g_wmSoloMin[WMGR_MAX_SOLO];
static int g_wmSoloCount = 0;

static WmWorkspaceSlot g_wmWorkspaces[WMGR_WS_SLOTS];
static int g_wmActiveSlot = 0;
static int g_wmWsLoaded = 0;

typedef HRESULT (WINAPI *DwmGetWindowAttributeFn)(HWND, DWORD, PVOID, DWORD);
static DwmGetWindowAttributeFn g_pDwmGetAttr = NULL;
static int g_dwmChecked = 0;

/* ------------------------------------------------------------------------- */
/* Helpers: Monitors, DWM Cloaked Check, Process Lookup                      */
/* ------------------------------------------------------------------------- */
static int WmIsWindowCloaked(HWND hwnd)
{
    DWORD cloaked = 0;
    if (!g_dwmChecked)
    {
        HMODULE hDwm = LoadLibraryA("dwmapi.dll");
        if (hDwm)
            g_pDwmGetAttr = (DwmGetWindowAttributeFn)(void *)GetProcAddress(hDwm, "DwmGetWindowAttribute");
        g_dwmChecked = 1;
    }
    if (g_pDwmGetAttr)
    {
        /* DWMWA_CLOAKED == 14 */
        if (SUCCEEDED(g_pDwmGetAttr(hwnd, 14, &cloaked, sizeof(cloaked))) && cloaked != 0)
            return 1;
    }
    return 0;
}

static BOOL CALLBACK WmEnumMonProc(HMONITOR hMon, HDC dc, LPRECT rc, LPARAM lp)
{
    MONITORINFO mi;
    (void)dc;
    (void)rc;
    (void)lp;
    if (g_wmMonCount >= WMGR_MAX_MONITORS)
        return FALSE;
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoA(hMon, &mi))
    {
        g_wmMonitors[g_wmMonCount].hMon = hMon;
        g_wmMonitors[g_wmMonCount].workRc = mi.rcWork;
        g_wmMonCount++;
    }
    return TRUE;
}

static void WmRefreshMonitors(void)
{
    g_wmMonCount = 0;
    EnumDisplayMonitors(NULL, NULL, WmEnumMonProc, 0);
}

static int WmFindMonitorIndex(HMONITOR hMon)
{
    int i;
    for (i = 0; i < g_wmMonCount; i++)
        if (g_wmMonitors[i].hMon == hMon)
            return i;
    return 0;
}

static void WmLookupProcessStats(DWORD pid, char *outExe, size_t exeSz, double *outCpu, double *outRam)
{
    int i;
    outExe[0] = '\0';
    *outCpu = 0.0;
    *outRam = 0.0;

    for (i = 0; i < totalListaProcessos; i++)
    {
        if (listaProcessos[i].pid == pid)
        {
            strncpy_s(outExe, exeSz, listaProcessos[i].exeFile, _TRUNCATE);
            *outCpu = listaProcessos[i].cpuPercent;
            *outRam = (double)listaProcessos[i].memUsageMB;
            return;
        }
    }

    if (pid > 4)
    {
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (hp)
        {
            char full[MAX_PATH];
            DWORD sz = (DWORD)sizeof(full);
            if (QueryFullProcessImageNameA(hp, 0, full, &sz))
            {
                const char *slash = strrchr(full, '\\');
                strncpy_s(outExe, exeSz, slash ? (slash + 1) : full, _TRUNCATE);
            }
            CloseHandle(hp);
        }
    }
    if (!outExe[0])
        strncpy_s(outExe, exeSz, "unknown.exe", _TRUNCATE);
}

static int WmIsManageableWindow(HWND hwnd)
{
    LONG_PTR style, exStyle;
    char cls[64] = "";
    int len;

    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd))
        return 0;
    if (hwnd == g_hWmWnd)
        return 0;
    if (GetWindow(hwnd, GW_OWNER) != NULL)
        return 0;

    style = GetWindowLongPtrA(hwnd, GWL_STYLE);
    exStyle = GetWindowLongPtrA(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW))
        return 0;
    if (style & WS_CHILD)
        return 0;

    len = GetWindowTextLengthA(hwnd);
    if (len <= 0)
        return 0;

    GetClassNameA(hwnd, cls, (int)sizeof(cls));
    if (strcmp(cls, "Progman") == 0 || strcmp(cls, "WorkerW") == 0 ||
        strcmp(cls, "Shell_TrayWnd") == 0 || strcmp(cls, "Shell_SecondaryTrayWnd") == 0 ||
        strcmp(cls, "Windows.UI.Core.CoreWindow") == 0)
        return 0;

    if (WmIsWindowCloaked(hwnd))
        return 0;

    return 1;
}

static BOOL CALLBACK WmEnumWindowsProc(HWND hwnd, LPARAM lp)
{
    WmWindowInfo *wi;
    DWORD pid = 0;
    LONG_PTR exStyle;
    BYTE alpha = 255;
    DWORD lFlags = 0;
    HMONITOR hMon;
    (void)lp;

    if (g_wmCount >= WMGR_MAX_WINDOWS)
        return FALSE;
    if (!WmIsManageableWindow(hwnd))
        return TRUE;

    wi = &g_wmList[g_wmCount];
    ZeroMemory(wi, sizeof(*wi));
    wi->hwnd = hwnd;
    GetWindowThreadProcessId(hwnd, &pid);
    wi->pid = pid;
    GetWindowTextA(hwnd, wi->title, (int)sizeof(wi->title));
    if (!wi->title[0])
        return TRUE;

    WmLookupProcessStats(pid, wi->exe, sizeof(wi->exe), &wi->cpuPct, &wi->ramMB);

    hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    wi->monIdx = WmFindMonitorIndex(hMon) + 1;

    exStyle = GetWindowLongPtrA(hwnd, GWL_EXSTYLE);
    wi->isTopmost = (exStyle & WS_EX_TOPMOST) ? 1 : 0;
    wi->isMin = IsIconic(hwnd) ? 1 : 0;
    wi->isMax = IsZoomed(hwnd) ? 1 : 0;
    wi->isHung = IsHungAppWindow(hwnd) ? 1 : 0;
    wi->opacityPct = 100;
    if ((exStyle & WS_EX_LAYERED) && GetLayeredWindowAttributes(hwnd, NULL, &alpha, &lFlags) && (lFlags & LWA_ALPHA))
        wi->opacityPct = (int)((alpha * 100 + 127) / 255);

    g_wmCount++;
    return TRUE;
}

static void WmCollectWindows(void)
{
    WmRefreshMonitors();
    g_wmCount = 0;
    EnumWindows(WmEnumWindowsProc, 0);
}

/* ------------------------------------------------------------------------- */
/* Window Manipulation Primitives                                            */
/* ------------------------------------------------------------------------- */
static void WmFocusWindow(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd))
        return;
    if (IsIconic(hwnd))
        ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
}

static void WmTogglePin(HWND hwnd)
{
    LONG_PTR exStyle;
    int nowPin;
    char title[80] = "", msg[140];

    if (!hwnd || !IsWindow(hwnd))
        return;
    exStyle = GetWindowLongPtrA(hwnd, GWL_EXSTYLE);
    nowPin = (exStyle & WS_EX_TOPMOST) ? 0 : 1;
    SetWindowPos(hwnd, nowPin ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    GetWindowTextA(hwnd, title, (int)sizeof(title));
    snprintf(msg, sizeof(msg), "%s: %s", nowPin ? "Pinned on top" : "Unpinned", title[0] ? title : "Window");
    TtsAnunciarAcao(msg);
}

static void WmSetOpacity(HWND hwnd, int pct)
{
    LONG_PTR exStyle;
    if (!hwnd || !IsWindow(hwnd))
        return;
    if (pct < 25) pct = 25;
    if (pct > 100) pct = 100;
    exStyle = GetWindowLongPtrA(hwnd, GWL_EXSTYLE);
    if (pct >= 100)
    {
        if (exStyle & WS_EX_LAYERED)
        {
            SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
            SetWindowLongPtrA(hwnd, GWL_EXSTYLE, exStyle & ~WS_EX_LAYERED);
            RedrawWindow(hwnd, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
        }
    }
    else
    {
        BYTE alpha = (BYTE)((pct * 255) / 100);
        if (!(exStyle & WS_EX_LAYERED))
            SetWindowLongPtrA(hwnd, GWL_EXSTYLE, exStyle | WS_EX_LAYERED);
        SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
    }
}

static void WmSnapWindow(HWND hwnd, int mode)
{
    HMONITOR hMon;
    MONITORINFO mi;
    RECT wa;
    int w, h, x, y, nw, nh;

    if (!hwnd || !IsWindow(hwnd))
        return;
    if (IsIconic(hwnd) || IsZoomed(hwnd))
        ShowWindow(hwnd, SW_RESTORE);

    if (mode == IDC_WM_SNAP_MAX)
    {
        ShowWindow(hwnd, SW_MAXIMIZE);
        SetForegroundWindow(hwnd);
        return;
    }

    hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoA(hMon, &mi))
        return;
    wa = mi.rcWork;
    w = wa.right - wa.left;
    h = wa.bottom - wa.top;
    x = wa.left; y = wa.top; nw = w; nh = h;

    switch (mode)
    {
    case IDC_WM_SNAP_L:      nw = w / 2; break;
    case IDC_WM_SNAP_R:      x = wa.left + w / 2; nw = w - w / 2; break;
    case IDC_WM_SNAP_TL:     nw = w / 2; nh = h / 2; break;
    case IDC_WM_SNAP_TR:     x = wa.left + w / 2; nw = w - w / 2; nh = h / 2; break;
    case IDC_WM_SNAP_BL:     y = wa.top + h / 2; nw = w / 2; nh = h - h / 2; break;
    case IDC_WM_SNAP_BR:     x = wa.left + w / 2; y = wa.top + h / 2; nw = w - w / 2; nh = h - h / 2; break;
    case IDC_WM_SNAP_T1:     nw = w / 3; break;
    case IDC_WM_SNAP_T2:     x = wa.left + w / 3; nw = w / 3; break;
    case IDC_WM_SNAP_T3:     x = wa.left + (w * 2) / 3; nw = w - (w * 2) / 3; break;
    case IDC_WM_SNAP_CENTER:
        nw = (w * 72) / 100;
        nh = (h * 76) / 100;
        x = wa.left + (w - nw) / 2;
        y = wa.top + (h - nh) / 2;
        break;
    default:
        return;
    }

    SetWindowPos(hwnd, NULL, x, y, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void WmMoveNextMonitor(HWND hwnd)
{
    HMONITOR hMon;
    int curIdx, nextIdx;
    RECT curWa, dstWa, wRc;
    int curW, curH, dstW, dstH, nx, ny, nw, nh;
    int wasMax;

    if (!hwnd || !IsWindow(hwnd))
        return;
    WmRefreshMonitors();
    if (g_wmMonCount < 2)
    {
        TtsAnunciarAcao("Only one monitor detected.");
        return;
    }

    hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    curIdx = WmFindMonitorIndex(hMon);
    nextIdx = (curIdx + 1) % g_wmMonCount;
    curWa = g_wmMonitors[curIdx].workRc;
    dstWa = g_wmMonitors[nextIdx].workRc;

    wasMax = IsZoomed(hwnd) ? 1 : 0;
    if (IsIconic(hwnd) || wasMax)
        ShowWindow(hwnd, SW_RESTORE);

    GetWindowRect(hwnd, &wRc);
    curW = curWa.right - curWa.left;
    curH = curWa.bottom - curWa.top;
    dstW = dstWa.right - dstWa.left;
    dstH = dstWa.bottom - dstWa.top;
    if (curW < 1) curW = 1;
    if (curH < 1) curH = 1;

    nw = wRc.right - wRc.left;
    nh = wRc.bottom - wRc.top;
    if (nw > dstW) nw = dstW;
    if (nh > dstH) nh = dstH;

    nx = dstWa.left + ((wRc.left - curWa.left) * dstW) / curW;
    ny = dstWa.top  + ((wRc.top  - curWa.top)  * dstH) / curH;
    if (nx + nw > dstWa.right) nx = dstWa.right - nw;
    if (ny + nh > dstWa.bottom) ny = dstWa.bottom - nh;
    if (nx < dstWa.left) nx = dstWa.left;
    if (ny < dstWa.top) ny = dstWa.top;

    SetWindowPos(hwnd, NULL, nx, ny, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
    if (wasMax)
        ShowWindow(hwnd, SW_MAXIMIZE);
}

static void WmAutoTileMonitor(HMONITOR targetMon)
{
    HWND targets[16];
    int n = 0, i;
    MONITORINFO mi;
    RECT wa;
    int cols, rows, cellW, cellH;

    WmCollectWindows();
    if (!targetMon)
        targetMon = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTONEAREST);

    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoA(targetMon, &mi))
        return;
    wa = mi.rcWork;

    for (i = 0; i < g_wmCount && n < 9; i++)
    {
        if (g_wmList[i].isMin)
            continue;
        if (g_wmList[i].hwnd == hMainWindow || g_wmList[i].hwnd == g_hWmWnd)
            continue;
        if (MonitorFromWindow(g_wmList[i].hwnd, MONITOR_DEFAULTTONEAREST) == targetMon)
            targets[n++] = g_wmList[i].hwnd;
    }

    if (n == 0)
    {
        TtsAnunciarAcao("No visible windows to tile on this monitor.");
        return;
    }

    if (n == 1)      { cols = 1; rows = 1; }
    else if (n == 2) { cols = 2; rows = 1; }
    else if (n <= 4) { cols = 2; rows = 2; }
    else if (n <= 6) { cols = 3; rows = 2; }
    else             { cols = 3; rows = 3; }

    cellW = (wa.right - wa.left) / cols;
    cellH = (wa.bottom - wa.top) / rows;

    for (i = 0; i < n; i++)
    {
        int r = i / cols;
        int c = i % cols;
        int x = wa.left + c * cellW;
        int y = wa.top  + r * cellH;
        int cw = (c == cols - 1) ? (wa.right - x) : cellW;
        int ch = (r == rows - 1) ? (wa.bottom - y) : cellH;

        /* If last row has fewer items than cols, stretch the final window cleanly */
        if (i == n - 1 && c < cols - 1)
            cw = wa.right - x;

        if (IsZoomed(targets[i]))
            ShowWindow(targets[i], SW_RESTORE);
        SetWindowPos(targets[i], NULL, x, y, cw, ch, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    {
        char msg[80];
        snprintf(msg, sizeof(msg), "Auto-tiled %d windows.", n);
        TtsAnunciarAcao(msg);
    }
}

void WindowManager_FocusModeSolo(HWND keepHwnd)
{
    int i;
    WmCollectWindows();
    if (!keepHwnd || !IsWindow(keepHwnd))
        keepHwnd = GetForegroundWindow();

    g_wmSoloCount = 0;
    for (i = 0; i < g_wmCount; i++)
    {
        HWND hw = g_wmList[i].hwnd;
        if (hw == keepHwnd || hw == g_hWmWnd || g_wmList[i].isMin)
            continue;
        if (g_wmSoloCount < WMGR_MAX_SOLO)
            g_wmSoloMin[g_wmSoloCount++] = hw;
        ShowWindow(hw, SW_MINIMIZE);
    }
    WmFocusWindow(keepHwnd);
    TtsAnunciarAcao("Focus solo mode enabled.");
}

static void WmRestoreSoloWindows(void)
{
    int i, restored = 0;
    for (i = 0; i < g_wmSoloCount; i++)
    {
        if (IsWindow(g_wmSoloMin[i]) && IsIconic(g_wmSoloMin[i]))
        {
            ShowWindow(g_wmSoloMin[i], SW_RESTORE);
            restored++;
        }
    }
    g_wmSoloCount = 0;
    if (restored == 0)
    {
        /* Fallback: restore all currently minimized manageable windows */
        WmCollectWindows();
        for (i = 0; i < g_wmCount; i++)
        {
            if (g_wmList[i].isMin)
            {
                ShowWindow(g_wmList[i].hwnd, SW_RESTORE);
                restored++;
            }
        }
    }
    {
        char msg[64];
        snprintf(msg, sizeof(msg), "Restored %d windows.", restored);
        TtsAnunciarAcao(msg);
    }
}

/* ------------------------------------------------------------------------- */
/* Persistent Workspaces (Save & Restore Window Layouts)                     */
/* ------------------------------------------------------------------------- */
static int WmGetWorkspacePath(char *out, size_t outSz)
{
    char base[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", base, (DWORD)sizeof(base));
    if (n > 0 && n < MAX_PATH - 40)
    {
        char dir[MAX_PATH];
        snprintf(dir, sizeof(dir), "%.219s\\EXOCET", base);
        CreateDirectoryA(dir, NULL);
        snprintf(out, outSz, "%.228s\\workspaces.tsv", dir);
        return 1;
    }
    n = GetTempPathA((DWORD)sizeof(base), base);
    if (n > 0 && n < MAX_PATH - 32)
    {
        snprintf(out, outSz, "%.228sexocet_workspaces.tsv", base);
        return 1;
    }
    out[0] = '\0';
    return 0;
}

static void WmSanitizeTsv(const char *src, char *dst, size_t dstSz)
{
    size_t i = 0;
    if (!src || dstSz < 2)
    {
        if (dst && dstSz > 0) dst[0] = '\0';
        return;
    }
    while (*src && i + 1 < dstSz)
    {
        unsigned char c = (unsigned char)*src++;
        dst[i++] = (c < 0x20 || c == '\t') ? ' ' : (char)c;
    }
    dst[i] = '\0';
}

static void WmLoadWorkspaces(void)
{
    char path[MAX_PATH], line[512];
    FILE *fp;

    if (g_wmWsLoaded)
        return;
    g_wmWsLoaded = 1;
    ZeroMemory(g_wmWorkspaces, sizeof(g_wmWorkspaces));

    if (!WmGetWorkspacePath(path, sizeof(path)))
        return;
    fp = fopen(path, "rb");
    if (!fp)
        return;

    while (fgets(line, sizeof(line), fp) != NULL)
    {
        char *f[9] = {0};
        int nf = 0;
        char *p = line;
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n'))
            line[--len] = '\0';
        if (len == 0 || line[0] == '#')
            continue;
        while (nf < 9 && p)
        {
            f[nf++] = p;
            p = strchr(p, '\t');
            if (p) *p++ = '\0';
        }
        if (nf >= 8)
        {
            int slot = atoi(f[0]);
            if (slot >= 0 && slot < WMGR_WS_SLOTS && g_wmWorkspaces[slot].count < WMGR_WS_MAX_ENTRIES)
            {
                WmWorkspaceEntry *e = &g_wmWorkspaces[slot].entries[g_wmWorkspaces[slot].count++];
                strncpy_s(e->exe, sizeof(e->exe), f[1], _TRUNCATE);
                strncpy_s(e->titleHint, sizeof(e->titleHint), f[2], _TRUNCATE);
                e->rc.left   = atoi(f[3]);
                e->rc.top    = atoi(f[4]);
                e->rc.right  = atoi(f[5]);
                e->rc.bottom = atoi(f[6]);
                e->maximized = atoi(f[7]) ? 1 : 0;
            }
        }
    }
    fclose(fp);
}

static void WmSaveWorkspacesToDisk(void)
{
    char path[MAX_PATH], tmp[MAX_PATH + 8];
    FILE *fp;
    int s, i;

    if (!WmGetWorkspacePath(path, sizeof(path)))
        return;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fp = fopen(tmp, "wb");
    if (!fp)
        return;
    fprintf(fp, "#EXOCET_WORKSPACES_V1\r\n");
    for (s = 0; s < WMGR_WS_SLOTS; s++)
    {
        for (i = 0; i < g_wmWorkspaces[s].count; i++)
        {
            const WmWorkspaceEntry *e = &g_wmWorkspaces[s].entries[i];
            char exe[64], tit[64];
            WmSanitizeTsv(e->exe, exe, sizeof(exe));
            WmSanitizeTsv(e->titleHint, tit, sizeof(tit));
            fprintf(fp, "%d\t%s\t%s\t%ld\t%ld\t%ld\t%ld\t%d\r\n",
                    s, exe, tit, (long)e->rc.left, (long)e->rc.top,
                    (long)e->rc.right, (long)e->rc.bottom, e->maximized ? 1 : 0);
        }
    }
    fclose(fp);
    MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
}

static void WmCaptureWorkspace(int slot)
{
    int i;
    if (slot < 0 || slot >= WMGR_WS_SLOTS)
        return;
    WmCollectWindows();
    g_wmWorkspaces[slot].count = 0;
    for (i = 0; i < g_wmCount && g_wmWorkspaces[slot].count < WMGR_WS_MAX_ENTRIES; i++)
    {
        WINDOWPLACEMENT wp;
        WmWorkspaceEntry *e;
        if (g_wmList[i].isMin)
            continue;
        if (g_wmList[i].hwnd == g_hWmWnd)
            continue;
        ZeroMemory(&wp, sizeof(wp));
        wp.length = sizeof(wp);
        if (!GetWindowPlacement(g_wmList[i].hwnd, &wp))
            continue;
        e = &g_wmWorkspaces[slot].entries[g_wmWorkspaces[slot].count++];
        strncpy_s(e->exe, sizeof(e->exe), g_wmList[i].exe, _TRUNCATE);
        strncpy_s(e->titleHint, sizeof(e->titleHint), g_wmList[i].title, _TRUNCATE);
        e->rc = wp.rcNormalPosition;
        e->maximized = g_wmList[i].isMax ? 1 : 0;
    }
    WmSaveWorkspacesToDisk();
    {
        char msg[80];
        snprintf(msg, sizeof(msg), "Saved %d windows to Workspace %d.", g_wmWorkspaces[slot].count, slot + 1);
        TtsAnunciarAcao(msg);
    }
}

static void WmRestoreWorkspace(int slot)
{
    unsigned char used[WMGR_MAX_WINDOWS];
    int i, j, applied = 0;

    if (slot < 0 || slot >= WMGR_WS_SLOTS)
        return;
    WmLoadWorkspaces();
    if (g_wmWorkspaces[slot].count == 0)
    {
        TtsAnunciarAcao("This workspace slot is empty.");
        return;
    }

    WmCollectWindows();
    ZeroMemory(used, sizeof(used));

    for (i = 0; i < g_wmWorkspaces[slot].count; i++)
    {
        const WmWorkspaceEntry *e = &g_wmWorkspaces[slot].entries[i];
        int bestIdx = -1;

        /* Pass 1: exact exe + title match */
        for (j = 0; j < g_wmCount; j++)
        {
            if (used[j]) continue;
            if (_stricmp(g_wmList[j].exe, e->exe) == 0 &&
                e->titleHint[0] && strstr(g_wmList[j].title, e->titleHint) != NULL)
            {
                bestIdx = j;
                break;
            }
        }
        /* Pass 2: exe match */
        if (bestIdx < 0)
        {
            for (j = 0; j < g_wmCount; j++)
            {
                if (used[j]) continue;
                if (_stricmp(g_wmList[j].exe, e->exe) == 0)
                {
                    bestIdx = j;
                    break;
                }
            }
        }
        if (bestIdx >= 0)
        {
            HWND hw = g_wmList[bestIdx].hwnd;
            int w = e->rc.right - e->rc.left;
            int h = e->rc.bottom - e->rc.top;
            used[bestIdx] = 1;
            if (IsIconic(hw) || IsZoomed(hw))
                ShowWindow(hw, SW_RESTORE);
            if (w >= 120 && h >= 80)
                SetWindowPos(hw, NULL, e->rc.left, e->rc.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
            if (e->maximized)
                ShowWindow(hw, SW_MAXIMIZE);
            applied++;
        }
    }

    {
        char msg[80];
        snprintf(msg, sizeof(msg), "Restored %d windows from Workspace %d.", applied, slot + 1);
        TtsAnunciarAcao(msg);
    }
}

/* ------------------------------------------------------------------------- */
/* UI Helpers: ListView Population, Selection & Layout                       */
/* ------------------------------------------------------------------------- */
static HWND WmGetSelectedHwnd(void)
{
    int sel;
    if (!g_hWmList)
        return NULL;
    sel = ListView_GetNextItem(g_hWmList, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= g_wmVisCount)
        return NULL;
    return g_wmList[g_wmVisIdx[sel]].hwnd;
}

static void WmUpdateWorkspaceInfo(void)
{
    if (g_hWmWsInfo && IsWindow(g_hWmWsInfo))
    {
        char txt[96];
        snprintf(txt, sizeof(txt), "Active: Workspace %d  (%d windows saved)",
                 g_wmActiveSlot + 1, g_wmWorkspaces[g_wmActiveSlot].count);
        SetWindowTextA(g_hWmWsInfo, txt);
    }
}

static void WmPopulateListView(void)
{
    HWND prevSel = WmGetSelectedHwnd();
    char kw[128] = "", kwLow[128] = "";
    int i, pinned = 0, hung = 0, newSel = -1;

    if (!g_hWmList || !IsWindow(g_hWmList))
        return;

    if (g_hWmSearch)
        GetWindowTextA(g_hWmSearch, kw, (int)sizeof(kw));
    ParaMinusculas(kwLow, sizeof(kwLow), kw);

    WmCollectWindows();
    g_wmVisCount = 0;

    SendMessage(g_hWmList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_hWmList);

    for (i = 0; i < g_wmCount; i++)
    {
        const WmWindowInfo *wi = &g_wmList[i];
        if (wi->isTopmost) pinned++;
        if (wi->isHung) hung++;

        if (kwLow[0])
        {
            char tLow[160], eLow[64];
            ParaMinusculas(tLow, sizeof(tLow), wi->title);
            ParaMinusculas(eLow, sizeof(eLow), wi->exe);
            if (!strstr(tLow, kwLow) && !strstr(eLow, kwLow))
                continue;
        }

        {
            LVITEMA lvi;
            char monTxt[16], cpuTxt[24], ramTxt[24], flgTxt[48];
            int row = g_wmVisCount;

            g_wmVisIdx[g_wmVisCount++] = i;
            if (wi->hwnd == prevSel)
                newSel = row;

            ZeroMemory(&lvi, sizeof(lvi));
            lvi.mask = LVIF_TEXT;
            lvi.iItem = row;
            lvi.pszText = (LPSTR)wi->title;
            ListView_InsertItem(g_hWmList, &lvi);

            snprintf(monTxt, sizeof(monTxt), "M%d", wi->monIdx);
            snprintf(cpuTxt, sizeof(cpuTxt), "%.1f%%", wi->cpuPct);
            snprintf(ramTxt, sizeof(ramTxt), "%.0f MB", wi->ramMB);
            flgTxt[0] = '\0';
            if (wi->isHung) strcat_s(flgTxt, sizeof(flgTxt), "[HUNG] ");
            if (wi->isTopmost) strcat_s(flgTxt, sizeof(flgTxt), "[PIN] ");
            if (wi->isMin) strcat_s(flgTxt, sizeof(flgTxt), "[MIN] ");
            if (wi->opacityPct < 100)
            {
                char op[16];
                snprintf(op, sizeof(op), "%d%%", wi->opacityPct);
                strcat_s(flgTxt, sizeof(flgTxt), op);
            }
            if (!flgTxt[0])
                strncpy_s(flgTxt, sizeof(flgTxt), wi->isMax ? "Max" : "Normal", _TRUNCATE);

            ListView_SetItemText(g_hWmList, row, 1, (LPSTR)wi->exe);
            ListView_SetItemText(g_hWmList, row, 2, monTxt);
            ListView_SetItemText(g_hWmList, row, 3, cpuTxt);
            ListView_SetItemText(g_hWmList, row, 4, ramTxt);
            ListView_SetItemText(g_hWmList, row, 5, flgTxt);
        }
    }

    if (newSel >= 0)
    {
        ListView_SetItemState(g_hWmList, newSel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(g_hWmList, newSel, FALSE);
    }

    SendMessage(g_hWmList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_hWmList, NULL, FALSE);

    if (g_hWmStatus && IsWindow(g_hWmStatus))
    {
        char st[128];
        snprintf(st, sizeof(st), "%d/%d windows  |  %d monitors  |  %d pinned%s",
                 g_wmVisCount, g_wmCount, g_wmMonCount, pinned,
                 hung > 0 ? "  |  HUNG DETECTED" : "");
        SetWindowTextA(g_hWmStatus, st);
    }
    WmUpdateWorkspaceInfo();
}

static HWND WmAddBtn(HWND parent, int id, const char *label)
{
    HWND h = CreateWindowExA(0, "BUTTON", label,
                             WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                             0, 0, 80, 26, parent, (HMENU)(UINT_PTR)id, GetModuleHandleA(NULL), NULL);
    if (h)
    {
        SendMessage(h, WM_SETFONT, (WPARAM)(g_fontSmall ? g_fontSmall : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        UiEnableHoverButton(h);
        if (g_hWmBtnCount < 32)
            g_hWmBtns[g_hWmBtnCount++] = h;
    }
    return h;
}

static void WmLayoutControls(HWND hwnd)
{
    RECT rc;
    int w, h, deckW = 340, listW, rx, y, bw2, bw3, bw4;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 680) deckW = 280;
    listW = w - deckW - 32;
    if (listW < 260) listW = 260;

    /* Top bar */
    if (g_hWmSearch)  MoveWindow(g_hWmSearch, 12, 12, 260, 24, TRUE);
    if (g_hWmRefresh) MoveWindow(g_hWmRefresh, 280, 12, 76, 24, TRUE);
    if (g_hWmStatus)  MoveWindow(g_hWmStatus, 368, 15, w - 380, 20, TRUE);

    /* Left ListView */
    if (g_hWmList)
        MoveWindow(g_hWmList, 12, 46, listW, h - 58, TRUE);

    /* Right Control Deck */
    rx = 12 + listW + 12;
    y = 46;
    bw2 = (deckW - 6) / 2;
    bw3 = (deckW - 12) / 3;
    bw4 = (deckW - 18) / 4;

    /* Section 1: Window Actions (2 rows of 3) */
    y += 20;
    MoveWindow(GetDlgItem(hwnd, IDC_WM_BTN_FOCUS),       rx,                 y, bw3, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_BTN_PIN),         rx + bw3 + 6,       y, bw3, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_BTN_SOLO),        rx + (bw3 + 6) * 2, y, bw3, 28, TRUE);
    y += 34;
    MoveWindow(GetDlgItem(hwnd, IDC_WM_BTN_RESTORE_ALL), rx,                 y, bw3, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_BTN_MIN),         rx + bw3 + 6,       y, bw3, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_BTN_CLOSE),       rx + (bw3 + 6) * 2, y, bw3, 28, TRUE);

    /* Section 2: Snap & Multi-Monitor */
    y += 50;
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_L),      rx,                 y, bw4, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_R),      rx + bw4 + 6,       y, bw4, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_CENTER), rx + (bw4 + 6) * 2, y, bw4, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_MAX),    rx + (bw4 + 6) * 3, y, bw4, 28, TRUE);
    y += 34;
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_TL),     rx,                 y, bw4, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_TR),     rx + bw4 + 6,       y, bw4, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_BL),     rx + (bw4 + 6) * 2, y, bw4, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_BR),     rx + (bw4 + 6) * 3, y, bw4, 28, TRUE);
    y += 34;
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_T1),     rx,                 y, bw4, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_T2),     rx + bw4 + 6,       y, bw4, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_SNAP_T3),     rx + (bw4 + 6) * 2, y, bw4, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_NEXT_MON),    rx + (bw4 + 6) * 3, y, bw4, 28, TRUE);
    y += 34;
    MoveWindow(GetDlgItem(hwnd, IDC_WM_AUTO_TILE),   rx,                 y, deckW, 30, TRUE);

    /* Section 3: Opacity */
    y += 52;
    MoveWindow(GetDlgItem(hwnd, IDC_WM_OP_100), rx,                 y, bw4, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_OP_85),  rx + bw4 + 6,       y, bw4, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_OP_70),  rx + (bw4 + 6) * 2, y, bw4, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_OP_50),  rx + (bw4 + 6) * 3, y, bw4, 26, TRUE);

    /* Section 4: Workspaces */
    y += 50;
    MoveWindow(GetDlgItem(hwnd, IDC_WM_WS_1), rx,                 y, bw4, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_WS_2), rx + bw4 + 6,       y, bw4, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_WS_3), rx + (bw4 + 6) * 2, y, bw4, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_WS_4), rx + (bw4 + 6) * 3, y, bw4, 26, TRUE);
    y += 32;
    MoveWindow(GetDlgItem(hwnd, IDC_WM_WS_SAVE),    rx,           y, bw2, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WM_WS_RESTORE), rx + bw2 + 6, y, bw2, 28, TRUE);
    y += 34;
    if (g_hWmWsInfo)
        MoveWindow(g_hWmWsInfo, rx, y, deckW, 20, TRUE);
}

static void WmShowRowContextMenu(HWND hwnd, HWND targetHwnd)
{
    HMENU hMenu;
    POINT pt;
    UINT cmd;
    if (!targetHwnd || !IsWindow(targetHwnd))
        return;

    hMenu = CreatePopupMenu();
    if (!hMenu)
        return;

    AppendMenuA(hMenu, MF_STRING, IDC_WM_BTN_FOCUS, "Focus Window");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_BTN_PIN,
                (GetWindowLongPtrA(targetHwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) ? "Unpin (Not Topmost)" : "Pin Always-on-Top");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_BTN_SOLO, "Focus Mode (Solo)");
    AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuA(hMenu, MF_STRING, IDC_WM_SNAP_L, "Snap Left Half");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_SNAP_R, "Snap Right Half");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_SNAP_CENTER, "Center Window");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_SNAP_MAX, "Maximize");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_NEXT_MON, "Move to Next Monitor");
    AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuA(hMenu, MF_STRING, IDC_WM_OP_100, "Opacity 100%");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_OP_85, "Opacity 85%");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_OP_70, "Opacity 70%");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_OP_50, "Opacity 50%");
    AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuA(hMenu, MF_STRING, IDC_WM_BTN_MIN, "Minimize");
    AppendMenuA(hMenu, MF_STRING, IDC_WM_BTN_CLOSE, "Close Window");

    GetCursorPos(&pt);
    cmd = (UINT)TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(hMenu);
    if (cmd)
        SendMessage(hwnd, WM_COMMAND, MAKEWPARAM(cmd, BN_CLICKED), 0);
}

static LRESULT CALLBACK WmWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        LVCOLUMNA col;
        HINSTANCE hi = GetModuleHandleA(NULL);
        HFONT fBody = g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HFONT fSmall = g_fontSmall ? g_fontSmall : fBody;

        g_hWmBtnCount = 0;
        WmLoadWorkspaces();

        g_hWmSearch = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                      WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                      12, 12, 260, 24, hwnd, (HMENU)(UINT_PTR)IDC_WM_SEARCH, hi, NULL);
        SendMessage(g_hWmSearch, WM_SETFONT, (WPARAM)fBody, TRUE);
        SendMessageA(g_hWmSearch, EM_SETCUEBANNER, FALSE, (LPARAM)L"Filter windows by title or process...");

        g_hWmRefresh = WmAddBtn(hwnd, IDC_WM_REFRESH, "Refresh");

        g_hWmStatus = CreateWindowExA(0, "STATIC", "Scanning windows...",
                                      WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
                                      368, 15, 400, 20, hwnd, NULL, hi, NULL);
        SendMessage(g_hWmStatus, WM_SETFONT, (WPARAM)fSmall, TRUE);

        g_hWmList = CreateWindowExA(0, WC_LISTVIEWA, "",
                                    WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                    12, 46, 620, 560, hwnd, (HMENU)(UINT_PTR)IDC_WM_LIST, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hWmList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
        SendMessage(g_hWmList, WM_SETFONT, (WPARAM)fBody, TRUE);
        UiApplyListViewTheme(g_hWmList);

        ZeroMemory(&col, sizeof(col));
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        col.fmt = LVCFMT_LEFT;
        col.cx = 250; col.pszText = "Window Title"; ListView_InsertColumn(g_hWmList, 0, &col);
        col.cx = 115; col.pszText = "Process";      ListView_InsertColumn(g_hWmList, 1, &col);
        col.cx = 42;  col.pszText = "Mon";          ListView_InsertColumn(g_hWmList, 2, &col);
        col.fmt = LVCFMT_RIGHT;
        col.cx = 56;  col.pszText = "CPU";          ListView_InsertColumn(g_hWmList, 3, &col);
        col.cx = 68;  col.pszText = "RAM";          ListView_InsertColumn(g_hWmList, 4, &col);
        col.fmt = LVCFMT_LEFT;
        col.cx = 92;  col.pszText = "Status";       ListView_InsertColumn(g_hWmList, 5, &col);

        /* Control Deck Buttons */
        WmAddBtn(hwnd, IDC_WM_BTN_FOCUS, "Focus");
        WmAddBtn(hwnd, IDC_WM_BTN_PIN, "Pin Top");
        WmAddBtn(hwnd, IDC_WM_BTN_SOLO, "Solo");
        WmAddBtn(hwnd, IDC_WM_BTN_RESTORE_ALL, "Restore All");
        WmAddBtn(hwnd, IDC_WM_BTN_MIN, "Minimize");
        WmAddBtn(hwnd, IDC_WM_BTN_CLOSE, "Close App");

        WmAddBtn(hwnd, IDC_WM_SNAP_L, "Left 1/2");
        WmAddBtn(hwnd, IDC_WM_SNAP_R, "Right 1/2");
        WmAddBtn(hwnd, IDC_WM_SNAP_CENTER, "Center");
        WmAddBtn(hwnd, IDC_WM_SNAP_MAX, "Maximize");
        WmAddBtn(hwnd, IDC_WM_SNAP_TL, "Top-L");
        WmAddBtn(hwnd, IDC_WM_SNAP_TR, "Top-R");
        WmAddBtn(hwnd, IDC_WM_SNAP_BL, "Bot-L");
        WmAddBtn(hwnd, IDC_WM_SNAP_BR, "Bot-R");
        WmAddBtn(hwnd, IDC_WM_SNAP_T1, "Left 1/3");
        WmAddBtn(hwnd, IDC_WM_SNAP_T2, "Mid 1/3");
        WmAddBtn(hwnd, IDC_WM_SNAP_T3, "Right 1/3");
        WmAddBtn(hwnd, IDC_WM_NEXT_MON, "Next Mon");
        WmAddBtn(hwnd, IDC_WM_AUTO_TILE, "Auto-Tile Visible Windows on Monitor");

        WmAddBtn(hwnd, IDC_WM_OP_100, "100%");
        WmAddBtn(hwnd, IDC_WM_OP_85, "85%");
        WmAddBtn(hwnd, IDC_WM_OP_70, "70%");
        WmAddBtn(hwnd, IDC_WM_OP_50, "50%");

        WmAddBtn(hwnd, IDC_WM_WS_1, "WS 1");
        WmAddBtn(hwnd, IDC_WM_WS_2, "WS 2");
        WmAddBtn(hwnd, IDC_WM_WS_3, "WS 3");
        WmAddBtn(hwnd, IDC_WM_WS_4, "WS 4");
        WmAddBtn(hwnd, IDC_WM_WS_SAVE, "Save Layout");
        WmAddBtn(hwnd, IDC_WM_WS_RESTORE, "Restore Layout");

        g_hWmWsInfo = CreateWindowExA(0, "STATIC", "",
                                      WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
                                      0, 0, 300, 20, hwnd, NULL, hi, NULL);
        SendMessage(g_hWmWsInfo, WM_SETFONT, (WPARAM)fSmall, TRUE);

        WmLayoutControls(hwnd);
        WmPopulateListView();
        SetTimer(hwnd, WMGR_TIMER_REFRESH, 1500, NULL);
        return 0;
    }

    case WM_SIZE:
        WmLayoutControls(hwnd);
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;

    case WM_TIMER:
        if (wParam == WMGR_TIMER_REFRESH)
            WmPopulateListView();
        return 0;

    case WM_CTLCOLORSTATIC:
    {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, g_ui.textSecondary);
        SetBkColor(hdc, g_ui.bgWindow);
        return (LRESULT)g_brWindow;
    }

    case WM_CTLCOLOREDIT:
    {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, g_ui.textPrimary);
        SetBkColor(hdc, g_ui.bgInput);
        return (LRESULT)g_brInput;
    }

    case WM_DRAWITEM:
    {
        const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int accent = (dis->CtlID == IDC_WM_AUTO_TILE ||
                          dis->CtlID == IDC_WM_WS_SAVE ||
                          dis->CtlID == (UINT)(IDC_WM_WS_1 + g_wmActiveSlot));
            UiDrawToolbarButton(dis, accent ? 1 : 0);
            return TRUE;
        }
        break;
    }

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        int w, deckW = 340, listW, rx;
        HFONT oldF;
        GetClientRect(hwnd, &rc);
        FillRect(dc, &rc, g_brWindow);

        w = rc.right - rc.left;
        if (w < 680) deckW = 280;
        listW = w - deckW - 32;
        if (listW < 260) listW = 260;
        rx = 12 + listW + 12;

        SetBkMode(dc, TRANSPARENT);
        oldF = (HFONT)SelectObject(dc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textPrimary);

        {
            RECT r1 = {rx, 46,  rx + deckW, 64};
            RECT r2 = {rx, 132, rx + deckW, 150};
            RECT r3 = {rx, 286, rx + deckW, 304};
            RECT r4 = {rx, 336, rx + deckW, 354};
            RECT rHint = {rx, 444, rx + deckW, 496};
            DrawTextA(dc, "Quick Window Actions", -1, &r1, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            DrawTextA(dc, "Snap & Multi-Monitor Tiling", -1, &r2, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            DrawTextA(dc, "Window Transparency", -1, &r3, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            DrawTextA(dc, "Workspaces (Save / Restore Layouts)", -1, &r4, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

            SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, "Tip: Double-click any window to focus it.\nGlobal hotkey: Ctrl+Shift+T pins/unpins the active window.",
                      -1, &rHint, DT_LEFT | DT_WORDBREAK);
        }

        SelectObject(dc, oldF);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_NOTIFY:
    {
        NMHDR *nm = (NMHDR *)lParam;
        if (nm && nm->idFrom == IDC_WM_LIST)
        {
            if (nm->code == NM_DBLCLK)
            {
                HWND target = WmGetSelectedHwnd();
                if (target)
                    WmFocusWindow(target);
                return 0;
            }
            if (nm->code == NM_RCLICK)
            {
                HWND target = WmGetSelectedHwnd();
                if (target)
                    WmShowRowContextMenu(hwnd, target);
                return 0;
            }
        }
        break;
    }

    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        HWND target = WmGetSelectedHwnd();

        if (id == IDC_WM_SEARCH && code == EN_CHANGE)
        {
            WmPopulateListView();
            return 0;
        }
        if (id == IDC_WM_REFRESH)
        {
            WmPopulateListView();
            return 0;
        }

        switch (id)
        {
        case IDC_WM_BTN_FOCUS:
            if (target) WmFocusWindow(target);
            break;
        case IDC_WM_BTN_PIN:
            if (target) { WmTogglePin(target); WmPopulateListView(); }
            break;
        case IDC_WM_BTN_SOLO:
            if (target) { WindowManager_FocusModeSolo(target); WmPopulateListView(); }
            break;
        case IDC_WM_BTN_RESTORE_ALL:
            WmRestoreSoloWindows();
            WmPopulateListView();
            break;
        case IDC_WM_BTN_MIN:
            if (target) { ShowWindow(target, SW_MINIMIZE); WmPopulateListView(); }
            break;
        case IDC_WM_BTN_CLOSE:
            if (target) { PostMessageA(target, WM_CLOSE, 0, 0); WmPopulateListView(); }
            break;

        case IDC_WM_SNAP_L:
        case IDC_WM_SNAP_R:
        case IDC_WM_SNAP_CENTER:
        case IDC_WM_SNAP_MAX:
        case IDC_WM_SNAP_TL:
        case IDC_WM_SNAP_TR:
        case IDC_WM_SNAP_BL:
        case IDC_WM_SNAP_BR:
        case IDC_WM_SNAP_T1:
        case IDC_WM_SNAP_T2:
        case IDC_WM_SNAP_T3:
            if (target) { WmSnapWindow(target, id); WmPopulateListView(); }
            break;
        case IDC_WM_NEXT_MON:
            if (target) { WmMoveNextMonitor(target); WmPopulateListView(); }
            break;
        case IDC_WM_AUTO_TILE:
            WmAutoTileMonitor(target ? MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST) : NULL);
            WmPopulateListView();
            break;

        case IDC_WM_OP_100: if (target) { WmSetOpacity(target, 100); WmPopulateListView(); } break;
        case IDC_WM_OP_85:  if (target) { WmSetOpacity(target, 85);  WmPopulateListView(); } break;
        case IDC_WM_OP_70:  if (target) { WmSetOpacity(target, 70);  WmPopulateListView(); } break;
        case IDC_WM_OP_50:  if (target) { WmSetOpacity(target, 50);  WmPopulateListView(); } break;

        case IDC_WM_WS_1:
        case IDC_WM_WS_2:
        case IDC_WM_WS_3:
        case IDC_WM_WS_4:
            g_wmActiveSlot = id - IDC_WM_WS_1;
            WmUpdateWorkspaceInfo();
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case IDC_WM_WS_SAVE:
            WmCaptureWorkspace(g_wmActiveSlot);
            WmUpdateWorkspaceInfo();
            break;
        case IDC_WM_WS_RESTORE:
            WmRestoreWorkspace(g_wmActiveSlot);
            WmPopulateListView();
            break;
        }
        return 0;
    }

    case WM_DESTROY:
        KillTimer(hwnd, WMGR_TIMER_REFRESH);
        g_hWmWnd = NULL;
        g_hWmSearch = NULL;
        g_hWmRefresh = NULL;
        g_hWmList = NULL;
        g_hWmStatus = NULL;
        g_hWmWsInfo = NULL;
        g_hWmBtnCount = 0;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */
void WindowManager_Open(HWND hwndParent)
{
    WNDCLASSA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);

    if (g_hWmWnd && IsWindow(g_hWmWnd))
    {
        if (IsIconic(g_hWmWnd))
            ShowWindow(g_hWmWnd, SW_RESTORE);
        SetForegroundWindow(g_hWmWnd);
        WmPopulateListView();
        return;
    }

    if (!GetClassInfoA(hi, WMGR_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WmWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = g_brWindow;
        wc.lpszClassName = WMGR_WND_CLASS;
        RegisterClassA(&wc);
    }

    g_hWmWnd = CreateWindowExA(0, WMGR_WND_CLASS,
                               "EXOCET - Window Manager & Multitasking (Ctrl+W)",
                               WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                               CW_USEDEFAULT, CW_USEDEFAULT, 1020, 620,
                               hwndParent, NULL, hi, NULL);
    if (g_hWmWnd)
    {
        UiApplyWindowFrame(g_hWmWnd);
        ShowWindow(g_hWmWnd, SW_SHOW);
        UpdateWindow(g_hWmWnd);
    }
}

void WindowManager_TogglePinForeground(void)
{
    HWND fg = GetForegroundWindow();
    if (fg && IsWindow(fg))
        WmTogglePin(fg);
}

void WindowManager_AutoTileCurrentMonitor(void)
{
    WmAutoTileMonitor(NULL);
}

void WindowManager_Cleanup(void)
{
    if (g_hWmWnd && IsWindow(g_hWmWnd))
        DestroyWindow(g_hWmWnd);
    g_hWmWnd = NULL;
}
