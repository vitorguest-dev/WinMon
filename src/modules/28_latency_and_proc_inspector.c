#include "../winmon.h"
#include <stdint.h>

/* ========================================================================= */
/* 28_latency_and_proc_inspector.c                                           */
/*   Part 1: Real-Time Micro-Stutter & Scheduling Latency Monitor (Ctrl+J)   */
/*           100% read-only, zero kernel driver, zero timer-period mutation  */
/*   Part 2: Deep Process Inspector (Process Explorer-Lite, 4 Tabs)          */
/*           Overview/I/O/Exploit Mitigations, Loaded DLLs, Threads, Sockets */
/* ========================================================================= */

/* ------------------------------------------------------------------------- */
/* Part 1: Micro-Stutter & Scheduling Latency Monitor                        */
/* ------------------------------------------------------------------------- */

#define LM_WND_CLASS        "WinMonLatencyMonitorClass"
#define LM_CANVAS_CLS       "WinMonLatencyCanvasClass"
#define LM_HISTORY_N        240
#define LM_MAX_SPIKES       128

#define IDC_LM_PAUSE        9401
#define IDC_LM_RESET        9402
#define IDC_LM_CSV          9403
#define IDC_LM_STATUS       9404
#define IDC_LM_SPIKES_LV    9405
#define TIMER_LM_UI         88

typedef struct
{
    SYSTEMTIME ts;
    double jitterMs;
    double cpuPct;
    double diskMBs;
    char culprit[96];
} LmSpikeEvent;

static HWND g_hLmWnd = NULL;
static HWND g_hLmCanvas = NULL;
static HWND g_hLmSpikesLv = NULL;
static HWND g_hLmStatus = NULL;
static HWND g_hLmBtnPause = NULL;
static UiBackBuffer g_lmBB = {0};

static CRITICAL_SECTION g_lmLock;
static int g_lmLockReady = 0;
static HANDLE g_lmThread = NULL;
static volatile LONG g_lmRun = 0;
static volatile LONG g_lmPaused = 0;

static double g_lmHistUs[LM_HISTORY_N];
static int    g_lmPos = 0;
static int    g_lmCount = 0;
static double g_lmCurUs = 0.0;
static double g_lmMaxUs = 0.0;
static double g_lmBaselineUs = 15625.0;
static ULONGLONG g_lmTotalSamples = 0;
static ULONGLONG g_lmStutterCount = 0;
static LmSpikeEvent g_lmSpikes[LM_MAX_SPIKES];
static int    g_lmSpikeCount = 0;
static unsigned g_lmSpikeRev = 0;
static unsigned g_lmSpikeRevShown = (unsigned)-1;

static int LmCmpDouble(const void *a, const void *b)
{
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

static void LmResetStats(void)
{
    if (!g_lmLockReady) return;
    EnterCriticalSection(&g_lmLock);
    ZeroMemory(g_lmHistUs, sizeof(g_lmHistUs));
    g_lmPos = 0;
    g_lmCount = 0;
    g_lmCurUs = 0.0;
    g_lmMaxUs = 0.0;
    g_lmTotalSamples = 0;
    g_lmStutterCount = 0;
    g_lmSpikeCount = 0;
    g_lmSpikeRev++;
    LeaveCriticalSection(&g_lmLock);
}

static DWORD WINAPI LmProbeThread(LPVOID lp)
{
    LARGE_INTEGER freq, t0, t1;
    double warmSamples[20];
    int warmIdx = 0;
    (void)lp;

    QueryPerformanceFrequency(&freq);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    /* Quick non-invasive baseline calibration (~300ms) for OS tick granularity */
    for (warmIdx = 0; warmIdx < 20 && InterlockedCompareExchange(&g_lmRun, 0, 0); warmIdx++)
    {
        QueryPerformanceCounter(&t0);
        Sleep(15);
        QueryPerformanceCounter(&t1);
        warmSamples[warmIdx] = (double)(t1.QuadPart - t0.QuadPart) * 1e6 / (double)freq.QuadPart;
    }
    if (warmIdx >= 5)
    {
        qsort(warmSamples, (size_t)warmIdx, sizeof(double), LmCmpDouble);
        g_lmBaselineUs = warmSamples[warmIdx / 2];
        if (g_lmBaselineUs < 14000.0) g_lmBaselineUs = 15000.0;
    }

    while (InterlockedCompareExchange(&g_lmRun, 0, 0))
    {
        double elapsedUs, jitterUs;
        if (InterlockedCompareExchange(&g_lmPaused, 0, 0))
        {
            Sleep(100);
            continue;
        }

        QueryPerformanceCounter(&t0);
        Sleep(15);
        QueryPerformanceCounter(&t1);
        elapsedUs = (double)(t1.QuadPart - t0.QuadPart) * 1e6 / (double)freq.QuadPart;

        /* Slowly adapt baseline downwards if OS timer resolution tightens (e.g. game running) */
        if (elapsedUs < g_lmBaselineUs && elapsedUs >= 14500.0)
            g_lmBaselineUs = g_lmBaselineUs * 0.9 + elapsedUs * 0.1;

        jitterUs = elapsedUs - g_lmBaselineUs;
        if (jitterUs < 0.0) jitterUs = 0.0;

        EnterCriticalSection(&g_lmLock);
        g_lmHistUs[g_lmPos] = jitterUs;
        g_lmPos = (g_lmPos + 1) % LM_HISTORY_N;
        if (g_lmCount < LM_HISTORY_N) g_lmCount++;
        g_lmCurUs = jitterUs;
        if (jitterUs > g_lmMaxUs) g_lmMaxUs = jitterUs;
        g_lmTotalSamples++;

        if (jitterUs >= 5000.0) /* >= 5 ms stutter spike */
        {
            LmSpikeEvent sp;
            ZeroMemory(&sp, sizeof(sp));
            GetLocalTime(&sp.ts);
            sp.jitterMs = jitterUs / 1000.0;
            sp.cpuPct   = ultimoCpuPercent;
            sp.diskMBs  = (ultimoDiskRead + ultimoDiskWrite) / 1048576.0;
            snprintf(sp.culprit, sizeof(sp.culprit), "%s (%.1f%%)",
                     g_topCpuName[0] ? g_topCpuName : "System", g_topCpuVal);

            g_lmStutterCount++;
            if (g_lmSpikeCount < LM_MAX_SPIKES)
                g_lmSpikes[g_lmSpikeCount++] = sp;
            else
            {
                memmove(&g_lmSpikes[0], &g_lmSpikes[1], (LM_MAX_SPIKES - 1) * sizeof(LmSpikeEvent));
                g_lmSpikes[LM_MAX_SPIKES - 1] = sp;
            }
            g_lmSpikeRev++;
        }
        LeaveCriticalSection(&g_lmLock);
    }
    return 0;
}

static void LmComputePercentiles(double *outAvg, double *outP95, double *outP99)
{
    double tmp[LM_HISTORY_N];
    double sum = 0.0;
    int n, i;

    EnterCriticalSection(&g_lmLock);
    n = g_lmCount;
    for (i = 0; i < n; i++)
    {
        tmp[i] = g_lmHistUs[i];
        sum += tmp[i];
    }
    LeaveCriticalSection(&g_lmLock);

    if (n <= 0)
    {
        if (outAvg) *outAvg = 0.0;
        if (outP95) *outP95 = 0.0;
        if (outP99) *outP99 = 0.0;
        return;
    }
    qsort(tmp, (size_t)n, sizeof(double), LmCmpDouble);
    if (outAvg) *outAvg = sum / (double)n;
    if (outP95) *outP95 = tmp[(int)((n - 1) * 0.95)];
    if (outP99) *outP99 = tmp[(int)((n - 1) * 0.99)];
}

static void LmRefreshSpikesLv(void)
{
    LmSpikeEvent copy[LM_MAX_SPIKES];
    int n, i;
    if (!g_hLmSpikesLv || g_lmSpikeRevShown == g_lmSpikeRev) return;

    EnterCriticalSection(&g_lmLock);
    n = g_lmSpikeCount;
    memcpy(copy, g_lmSpikes, (size_t)n * sizeof(LmSpikeEvent));
    g_lmSpikeRevShown = g_lmSpikeRev;
    LeaveCriticalSection(&g_lmLock);

    ListView_DeleteAllItems(g_hLmSpikesLv);
    for (i = 0; i < n; i++)
    {
        const LmSpikeEvent *e = &copy[n - 1 - i]; /* newest first */
        LVITEMA lvi;
        char buf[64];
        ZeroMemory(&lvi, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = i;
        snprintf(buf, sizeof(buf), "%02u:%02u:%02u.%03u",
                 e->ts.wHour, e->ts.wMinute, e->ts.wSecond, e->ts.wMilliseconds);
        lvi.pszText = buf;
        ListView_InsertItem(g_hLmSpikesLv, &lvi);

        snprintf(buf, sizeof(buf), "%.2f ms", e->jitterMs);
        ListView_SetItemText(g_hLmSpikesLv, i, 1, buf);
        snprintf(buf, sizeof(buf), "%.1f%%", e->cpuPct);
        ListView_SetItemText(g_hLmSpikesLv, i, 2, buf);
        snprintf(buf, sizeof(buf), "%.1f MB/s", e->diskMBs);
        ListView_SetItemText(g_hLmSpikesLv, i, 3, buf);
        ListView_SetItemText(g_hLmSpikesLv, i, 4, (LPSTR)e->culprit);
    }
}

static void LmExportCsv(HWND owner)
{
    char fname[96], path[MAX_PATH], msg[MAX_PATH + 80];
    SYSTEMTIME st;
    FILE *f = NULL;
    int i;
    GetLocalTime(&st);
    snprintf(fname, sizeof(fname), "winmon_latency_%04u%02u%02u_%02u%02u%02u.csv",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(fname, path, sizeof(path));
    if (fopen_s(&f, path, "w") != 0 || !f) return;

    EnterCriticalSection(&g_lmLock);
    fprintf(f, "time,jitter_ms,cpu_pct,disk_mbs,top_culprit\n");
    for (i = 0; i < g_lmSpikeCount; i++)
    {
        const LmSpikeEvent *e = &g_lmSpikes[i];
        fprintf(f, "%02u:%02u:%02u.%03u,%.2f,%.1f,%.1f,\"%s\"\n",
                e->ts.wHour, e->ts.wMinute, e->ts.wSecond, e->ts.wMilliseconds,
                e->jitterMs, e->cpuPct, e->diskMBs, e->culprit);
    }
    LeaveCriticalSection(&g_lmLock);
    fclose(f);
    snprintf(msg, sizeof(msg), "Latency spikes exported to:\n%s", path);
    MessageBoxA(owner, msg, "Latency Monitor", MB_OK | MB_ICONINFORMATION);
}

static LRESULT CALLBACK LmCanvasProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc, plot;
        HDC dc;
        int w, h, i, n, pos;
        double samples[LM_HISTORY_N];
        double curUs, maxUs, avgUs = 0, p95Us = 0, p99Us = 0;
        ULONGLONG stutters;
        double maxScaleUs = 8000.0; /* 8 ms default scale */

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        dc = UiBackBufferBegin(&g_lmBB, paint, w, h);
        if (!dc) dc = paint;

        if (g_brWindow) FillRect(dc, &rc, g_brWindow);
        SetBkMode(dc, TRANSPARENT);

        EnterCriticalSection(&g_lmLock);
        n = g_lmCount;
        pos = g_lmPos;
        curUs = g_lmCurUs;
        maxUs = g_lmMaxUs;
        stutters = g_lmStutterCount;
        memcpy(samples, g_lmHistUs, sizeof(samples));
        LeaveCriticalSection(&g_lmLock);

        LmComputePercentiles(&avgUs, &p95Us, &p99Us);

        /* Top 4 KPI cards */
        {
            const char *labs[4] = {"Current Jitter", "P95 / P99 Latency", "Max Spike", "Stutters (>5ms)"};
            char vals[4][48];
            COLORREF cols[4];
            int cw = (w - 30) / 4;
            snprintf(vals[0], sizeof(vals[0]), "%.2f ms", curUs / 1000.0);
            snprintf(vals[1], sizeof(vals[1]), "%.2f / %.2f ms", p95Us / 1000.0, p99Us / 1000.0);
            snprintf(vals[2], sizeof(vals[2]), "%.2f ms", maxUs / 1000.0);
            snprintf(vals[3], sizeof(vals[3]), "%llu", (unsigned long long)stutters);

            cols[0] = (curUs < 1500.0) ? g_ui.okText : (curUs < 5000.0 ? g_ui.warnText : g_ui.alertText);
            cols[1] = (p95Us < 2000.0) ? g_ui.okText : (p95Us < 5000.0 ? g_ui.warnText : g_ui.alertText);
            cols[2] = (maxUs < 5000.0) ? g_ui.okText : (maxUs < 15000.0 ? g_ui.warnText : g_ui.alertText);
            cols[3] = (stutters == 0)  ? g_ui.okText : (stutters < 5 ? g_ui.warnText : g_ui.alertText);

            for (i = 0; i < 4; i++)
            {
                RECT cr = {i * (cw + 10), 0, i * (cw + 10) + cw, 62};
                RECT lr = {cr.left + 12, cr.top + 8, cr.right - 10, cr.top + 24};
                RECT vr = {cr.left + 12, cr.top + 26, cr.right - 10, cr.bottom - 8};
                UiDrawRoundedRect(dc, cr, 8, g_ui.bgCard, g_ui.border, 1);
                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, labs[i], -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                SelectObject(dc, g_fontHeading ? g_fontHeading : hFontUI);
                SetTextColor(dc, cols[i]);
                DrawTextA(dc, vals[i], -1, &vr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }
        }

        /* Readiness verdict bar */
        {
            const char *verdict;
            COLORREF vCol;
            RECT vr = {0, 70, w, 98};
            if (p99Us < 1500.0 && stutters == 0)
            {
                verdict = "OPTIMAL — Real-time audio & competitive gaming scheduling is rock-solid (< 1.5 ms jitter)";
                vCol = g_ui.okText;
            }
            else if (p99Us < 4500.0)
            {
                verdict = "GOOD — Minor OS scheduling jitter observed; normal for desktop multitasking";
                vCol = RGB(56, 189, 248);
            }
            else if (p99Us < 10000.0)
            {
                verdict = "ELEVATED — Periodic micro-stutters detected (> 5 ms); check background disk/driver activity below";
                vCol = g_ui.warnText;
            }
            else
            {
                verdict = "STUTTERING — High scheduling latency spikes detected; inspect culprit processes below";
                vCol = g_ui.alertText;
            }
            UiDrawRoundedRect(dc, vr, 7, UiBlendColor(vCol, g_ui.bgCard, 30), vCol, 1);
            SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
            SetTextColor(dc, g_ui.textPrimary);
            {
                RECT tr = {vr.left + 12, vr.top, vr.right - 12, vr.bottom};
                DrawTextA(dc, verdict, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
        }

        /* Live bar chart */
        {
            RECT card = {0, 106, w, h};
            UiDrawRoundedRect(dc, card, 10, g_ui.bgCard, g_ui.border, 1);
            plot = (RECT){56, 120, w - 16, h - 22};

            for (i = 0; i < n; i++)
                if (samples[i] > maxScaleUs * 0.9) maxScaleUs = samples[i] / 0.9;
            if (maxScaleUs > 50000.0) maxScaleUs = 50000.0;

            /* Grid + Y labels */
            {
                HPEN gp = CreatePen(PS_DOT, 1, g_ui.border);
                HPEN op = (HPEN)SelectObject(dc, gp);
                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, g_ui.textMuted);
                for (i = 0; i <= 4; i++)
                {
                    int y = plot.top + ((plot.bottom - plot.top) * i) / 4;
                    char lbl[24];
                    RECT lr = {4, y - 8, 50, y + 8};
                    MoveToEx(dc, plot.left, y, NULL);
                    LineTo(dc, plot.right, y);
                    snprintf(lbl, sizeof(lbl), "%.1f ms", (maxScaleUs * (1.0 - (double)i / 4.0)) / 1000.0);
                    DrawTextA(dc, lbl, -1, &lr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                }
                SelectObject(dc, op);
                DeleteObject(gp);
            }

            /* 5ms stutter threshold line */
            if (5000.0 <= maxScaleUs)
            {
                int sy = plot.bottom - (int)((5000.0 / maxScaleUs) * (plot.bottom - plot.top));
                HPEN sp = CreatePen(PS_DASH, 1, g_ui.alertText);
                HPEN op = (HPEN)SelectObject(dc, sp);
                MoveToEx(dc, plot.left, sy, NULL);
                LineTo(dc, plot.right, sy);
                SelectObject(dc, op);
                DeleteObject(sp);
            }

            /* Bars */
            if (n > 0 && plot.right > plot.left + 10)
            {
                int startIdx = (n < LM_HISTORY_N) ? 0 : pos;
                int pw = plot.right - plot.left;
                int ph = plot.bottom - plot.top;
                for (i = 0; i < n; i++)
                {
                    double v = samples[(startIdx + i) % LM_HISTORY_N];
                    double clamped = (v > maxScaleUs) ? maxScaleUs : v;
                    int x1 = plot.left + (i * pw) / LM_HISTORY_N;
                    int x2 = plot.left + ((i + 1) * pw) / LM_HISTORY_N;
                    int bh = (int)((clamped / maxScaleUs) * ph);
                    COLORREF bc = (v < 1500.0) ? g_ui.okText : (v < 5000.0 ? g_ui.warnText : g_ui.alertText);
                    HBRUSH br;
                    RECT bar;
                    if (x2 <= x1) x2 = x1 + 1;
                    if (bh < 2 && v > 50.0) bh = 2;
                    bar = (RECT){x1, plot.bottom - bh, x2, plot.bottom};
                    br = CreateSolidBrush(bc);
                    if (br) { FillRect(dc, &bar, br); DeleteObject(br); }
                }
            }
        }

        if (dc != paint) BitBlt(paint, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static void LmLayout(HWND hwnd)
{
    RECT rc;
    int w, h, canvasH;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 460) w = 460;
    if (h < 380) h = 380;

    if (g_hLmBtnPause) MoveWindow(g_hLmBtnPause, 14, 12, 110, 28, TRUE);
    {
        HWND hR = GetDlgItem(hwnd, IDC_LM_RESET);
        HWND hC = GetDlgItem(hwnd, IDC_LM_CSV);
        if (hR) MoveWindow(hR, 130, 12, 92, 28, TRUE);
        if (hC) MoveWindow(hC, 228, 12, 110, 28, TRUE);
    }
    if (g_hLmStatus) MoveWindow(g_hLmStatus, 348, 15, w - 362, 22, TRUE);

    canvasH = (h - 70) * 60 / 100;
    if (canvasH < 210) canvasH = 210;
    if (g_hLmCanvas) MoveWindow(g_hLmCanvas, 14, 48, w - 28, canvasH, TRUE);
    if (g_hLmSpikesLv) MoveWindow(g_hLmSpikesLv, 14, 48 + canvasH + 10, w - 28, h - (48 + canvasH + 10) - 14, TRUE);
}

static LRESULT CALLBACK LmWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandleA(NULL);
        LVCOLUMNA col;
        static const struct { const char *t; int w; } kC[5] = {
            {"Timestamp", 108}, {"Spike Jitter", 96}, {"System CPU", 88}, {"Disk I/O", 92}, {"Top Process at Spike", 280}
        };
        int i;

        g_hLmBtnPause = CreateWindowExA(0, "BUTTON", "Pause", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                        0, 0, 110, 28, hwnd, (HMENU)IDC_LM_PAUSE, hi, NULL);
        UiEnableHoverButton(g_hLmBtnPause);
        {
            HWND hR = CreateWindowExA(0, "BUTTON", "Reset", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                      0, 0, 92, 28, hwnd, (HMENU)IDC_LM_RESET, hi, NULL);
            HWND hC = CreateWindowExA(0, "BUTTON", "Export CSV", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                      0, 0, 110, 28, hwnd, (HMENU)IDC_LM_CSV, hi, NULL);
            UiEnableHoverButton(hR);
            UiEnableHoverButton(hC);
        }
        g_hLmStatus = CreateWindowExA(0, "STATIC", "Probing OS scheduler jitter (read-only)...",
                                      WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
                                      0, 0, 300, 22, hwnd, (HMENU)IDC_LM_STATUS, hi, NULL);
        if (g_hLmStatus && g_fontSmall) SendMessageA(g_hLmStatus, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

        g_hLmCanvas = CreateWindowExA(0, LM_CANVAS_CLS, "", WS_CHILD | WS_VISIBLE, 0, 0, 400, 240, hwnd, NULL, hi, NULL);
        g_hLmSpikesLv = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
                                        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL,
                                        0, 0, 400, 160, hwnd, (HMENU)IDC_LM_SPIKES_LV, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hLmSpikesLv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
        ZeroMemory(&col, sizeof(col)); col.mask = LVCF_TEXT | LVCF_WIDTH;
        for (i = 0; i < 5; i++) { col.pszText = (LPSTR)kC[i].t; col.cx = kC[i].w; ListView_InsertColumn(g_hLmSpikesLv, i, &col); }
        UiApplyListViewTheme(g_hLmSpikesLv);

        UiApplyWindowFrame(hwnd);
        LmLayout(hwnd);

        if (!g_lmLockReady) { InitializeCriticalSection(&g_lmLock); g_lmLockReady = 1; }
        LmResetStats();
        InterlockedExchange(&g_lmPaused, 0);
        InterlockedExchange(&g_lmRun, 1);
        g_lmThread = CreateThread(NULL, 0, LmProbeThread, NULL, 0, NULL);
        SetTimer(hwnd, TIMER_LM_UI, 250, NULL);
        return 0;
    }

    case WM_ERASEBKGND:
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (g_brWindow) FillRect((HDC)wParam, &rc, g_brWindow);
        return 1;
    }
    case WM_CTLCOLORSTATIC:
        SetBkColor((HDC)wParam, g_ui.bgWindow);
        SetTextColor((HDC)wParam, g_ui.textSecondary);
        return (LRESULT)(g_brWindow ? g_brWindow : GetStockObject(NULL_BRUSH));
    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int isAct = (dis->CtlID == IDC_LM_PAUSE && InterlockedCompareExchange(&g_lmPaused, 0, 0));
            UiDrawToolbarButton(dis, isAct);
            return TRUE;
        }
        break;
    }
    case WM_SIZE:
        LmLayout(hwnd);
        return 0;
    case WM_TIMER:
        if (wParam == TIMER_LM_UI)
        {
            if (g_hLmCanvas) InvalidateRect(g_hLmCanvas, NULL, FALSE);
            LmRefreshSpikesLv();
            if (g_hLmStatus)
            {
                char st[128];
                snprintf(st, sizeof(st), "Baseline tick: %.2f ms  |  Samples: %llu",
                         g_lmBaselineUs / 1000.0, (unsigned long long)g_lmTotalSamples);
                SetWindowTextA(g_hLmStatus, st);
            }
        }
        return 0;
    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        if (id == IDC_LM_PAUSE)
        {
            LONG p = InterlockedCompareExchange(&g_lmPaused, 0, 0);
            InterlockedExchange(&g_lmPaused, p ? 0 : 1);
            if (g_hLmBtnPause)
            {
                SetWindowTextA(g_hLmBtnPause, p ? "Pause" : "Resume");
                InvalidateRect(g_hLmBtnPause, NULL, FALSE);
            }
            return 0;
        }
        if (id == IDC_LM_RESET)
        {
            LmResetStats();
            g_lmSpikeRevShown = (unsigned)-1;
            LmRefreshSpikesLv();
            if (g_hLmCanvas) InvalidateRect(g_hLmCanvas, NULL, FALSE);
            return 0;
        }
        if (id == IDC_LM_CSV)
        {
            LmExportCsv(hwnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        KillTimer(hwnd, TIMER_LM_UI);
        InterlockedExchange(&g_lmRun, 0);
        if (g_lmThread) { WaitForSingleObject(g_lmThread, 1000); CloseHandle(g_lmThread); g_lmThread = NULL; }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_hLmWnd = NULL;
        g_hLmCanvas = NULL;
        g_hLmSpikesLv = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void LatencyMonitor_Open(HWND hwndParent)
{
    WNDCLASSEXA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);

    if (g_hLmWnd && IsWindow(g_hLmWnd))
    {
        ShowWindow(g_hLmWnd, SW_RESTORE);
        SetForegroundWindow(g_hLmWnd);
        return;
    }

    if (!GetClassInfoExA(hi, LM_CANVAS_CLS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = LmCanvasProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = LM_CANVAS_CLS;
        RegisterClassExA(&wc);
    }
    if (!GetClassInfoExA(hi, LM_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = LmWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(101));
        wc.lpszClassName = LM_WND_CLASS;
        RegisterClassExA(&wc);
    }

    g_hLmWnd = CreateWindowExA(
        0, LM_WND_CLASS, "WinMon Latency Monitor — Real-Time Micro-Stutter & Scheduler Jitter",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 840, 560,
        hwndParent, NULL, hi, NULL);
}

void LatencyMonitor_Cleanup(void)
{
    InterlockedExchange(&g_lmRun, 0);
    if (g_hLmWnd && IsWindow(g_hLmWnd)) DestroyWindow(g_hLmWnd);
    g_hLmWnd = NULL;
    if (g_lmThread) { WaitForSingleObject(g_lmThread, 1000); CloseHandle(g_lmThread); g_lmThread = NULL; }
    UiBackBufferFree(&g_lmBB);
    if (g_lmLockReady) { DeleteCriticalSection(&g_lmLock); g_lmLockReady = 0; }
}

/* ------------------------------------------------------------------------- */
/* Part 2: Deep Process Inspector (Process Explorer-Lite, 4 Tabs)            */
/* ------------------------------------------------------------------------- */

#define DP_WND_CLASS        "WinMonDeepProcInspectorClass"
#define DP_TAB_COUNT        4
#define IDC_DP_TAB_0        9450
#define IDC_DP_TAB_1        9451
#define IDC_DP_TAB_2        9452
#define IDC_DP_TAB_3        9453
#define IDC_DP_REFRESH      9455
#define IDC_DP_EXPORT       9456
#define IDC_DP_OVERVIEW     9457
#define IDC_DP_DLL_FILTER   9458
#define IDC_DP_DLL_LV       9459
#define IDC_DP_DLL_OPEN     9460
#define IDC_DP_THR_LV       9461
#define IDC_DP_NET_LV       9462

static HWND g_hDpWnd = NULL;
static DWORD g_dpPid = 0;
static char g_dpExe[MAX_PATH] = {0};
static int g_dpTab = 0;
static HWND g_hDpTabs[DP_TAB_COUNT] = {NULL};
static HWND g_hDpOverview = NULL;
static HWND g_hDpDllFilter = NULL;
static HWND g_hDpDllOpen = NULL;
static HWND g_hDpDllLv = NULL;
static HWND g_hDpThrLv = NULL;
static HWND g_hDpNetLv = NULL;

typedef BOOL (WINAPI *PFN_GetProcessMitigationPolicy)(HANDLE, int, PVOID, SIZE_T);

static void DpPopulateOverview(void)
{
    char *buf = (char *)calloc(1, 8192);
    size_t off = 0;
    HANDLE hProc;
    char fullPath[MAX_PATH] = "(protected or unavailable)";
    DWORD pathLen = MAX_PATH;
    DWORD handles = 0;
    BOOL isWow64 = FALSE;
    PROCESS_MEMORY_COUNTERS pmc;
    IO_COUNTERS ioc;

    if (!buf || !g_hDpOverview) { free(buf); return; }

    hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, g_dpPid);
    if (hProc)
    {
        if (!QueryFullProcessImageNameA(hProc, 0, fullPath, &pathLen))
            strcpy_s(fullPath, sizeof(fullPath), "(unavailable)");
        GetProcessHandleCount(hProc, &handles);
        IsWow64Process(hProc, &isWow64);
    }

    off += (size_t)snprintf(buf + off, 8192 - off,
        "=== PROCESS IDENTITY ===\r\n"
        "Executable : %s\r\n"
        "PID        : %lu\r\n"
        "Full Path  : %s\r\n"
        "Arch       : %s\r\n"
        "Handles    : %lu\r\n\r\n",
        g_dpExe, (unsigned long)g_dpPid, fullPath,
        isWow64 ? "32-bit (WOW64)" : "64-bit Native",
        (unsigned long)handles);

    if (hProc && GetProcessMemoryInfo(hProc, &pmc, sizeof(pmc)))
    {
        off += (size_t)snprintf(buf + off, 8192 - off,
            "=== MEMORY COUNTERS ===\r\n"
            "Working Set      : %.1f MB (Peak: %.1f MB)\r\n"
            "Pagefile / Priv  : %.1f MB (Peak: %.1f MB)\r\n"
            "Page Faults      : %lu\r\n\r\n",
            (double)pmc.WorkingSetSize / 1048576.0,
            (double)pmc.PeakWorkingSetSize / 1048576.0,
            (double)pmc.PagefileUsage / 1048576.0,
            (double)pmc.PeakPagefileUsage / 1048576.0,
            (unsigned long)pmc.PageFaultCount);
    }

    if (hProc && GetProcessIoCounters(hProc, &ioc))
    {
        off += (size_t)snprintf(buf + off, 8192 - off,
            "=== CUMULATIVE DISK & I/O COUNTERS ===\r\n"
            "Read Operations  : %llu  (%.2f MB)\r\n"
            "Write Operations : %llu  (%.2f MB)\r\n"
            "Other I/O Ops    : %llu  (%.2f MB)\r\n\r\n",
            (unsigned long long)ioc.ReadOperationCount,  (double)ioc.ReadTransferCount / 1048576.0,
            (unsigned long long)ioc.WriteOperationCount, (double)ioc.WriteTransferCount / 1048576.0,
            (unsigned long long)ioc.OtherOperationCount, (double)ioc.OtherTransferCount / 1048576.0);
    }

    off += (size_t)snprintf(buf + off, 8192 - off, "=== WINDOWS EXPLOIT MITIGATIONS (READ-ONLY) ===\r\n");
    if (hProc)
    {
        HMODULE hK32 = GetModuleHandleA("kernel32.dll");
        PFN_GetProcessMitigationPolicy pMit = hK32
            ? (PFN_GetProcessMitigationPolicy)(void *)GetProcAddress(hK32, "GetProcessMitigationPolicy")
            : NULL;
        if (pMit)
        {
            DWORD dep[2] = {0};
            DWORD aslr = 0, dynCode = 0, strictH = 0, cfg = 0;
            /* ProcessDEPPolicy=0, ProcessASLRPolicy=1, ProcessDynamicCodePolicy=2,
               ProcessStrictHandleCheckPolicy=3, ProcessControlFlowGuardPolicy=7 */
            if (pMit(hProc, 0, dep, sizeof(dep)))
                off += (size_t)snprintf(buf + off, 8192 - off, "DEP (Data Execution Prevention) : %s\r\n", (dep[0] & 1) ? "ENABLED" : "OFF");
            if (pMit(hProc, 1, &aslr, sizeof(aslr)))
                off += (size_t)snprintf(buf + off, 8192 - off, "ASLR Bottom-Up / High-Entropy   : %s / %s\r\n",
                                        (aslr & 1) ? "ENABLED" : "OFF", (aslr & 4) ? "ENABLED" : "OFF");
            if (pMit(hProc, 7, &cfg, sizeof(cfg)))
                off += (size_t)snprintf(buf + off, 8192 - off, "Control Flow Guard (CFG)        : %s\r\n", (cfg & 1) ? "ENABLED" : "OFF");
            if (pMit(hProc, 2, &dynCode, sizeof(dynCode)))
                off += (size_t)snprintf(buf + off, 8192 - off, "Arbitrary Code Guard (ACG)      : %s\r\n", (dynCode & 1) ? "ENABLED" : "OFF");
            if (pMit(hProc, 3, &strictH, sizeof(strictH)))
                off += (size_t)snprintf(buf + off, 8192 - off, "Strict Handle Check             : %s\r\n", (strictH & 1) ? "ENABLED" : "OFF");
        }
        else
        {
            off += (size_t)snprintf(buf + off, 8192 - off, "(Mitigation API unavailable on this Windows build)\r\n");
        }
        CloseHandle(hProc);
    }
    else
    {
        off += (size_t)snprintf(buf + off, 8192 - off, "(Access denied — protected/elevated system process)\r\n");
    }

    SetWindowTextA(g_hDpOverview, buf);
    free(buf);
}

static void DpPopulateModules(void)
{
    HANDLE snap;
    MODULEENTRY32 me;
    char filt[96] = {0}, filtLow[96] = {0};
    int row = 0;

    if (!g_hDpDllLv) return;
    if (g_hDpDllFilter) GetWindowTextA(g_hDpDllFilter, filt, (int)sizeof(filt));
    ParaMinusculas(filtLow, sizeof(filtLow), filt);

    ListView_DeleteAllItems(g_hDpDllLv);
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, g_dpPid);
    if (snap == INVALID_HANDLE_VALUE)
    {
        LVITEMA lvi;
        ZeroMemory(&lvi, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.pszText = "(Protected / elevated process — module list requires matching privileges)";
        ListView_InsertItem(g_hDpDllLv, &lvi);
        return;
    }

    ZeroMemory(&me, sizeof(me));
    me.dwSize = sizeof(me);
    if (Module32First(snap, &me))
    {
        do
        {
            if (filtLow[0])
            {
                char ml[MAX_PATH];
                ParaMinusculas(ml, sizeof(ml), me.szModule);
                if (strstr(ml, filtLow) == NULL) continue;
            }
            {
                LVITEMA lvi;
                char buf[64];
                ZeroMemory(&lvi, sizeof(lvi));
                lvi.mask = LVIF_TEXT;
                lvi.iItem = row;
                lvi.pszText = me.szModule;
                ListView_InsertItem(g_hDpDllLv, &lvi);

                snprintf(buf, sizeof(buf), "0x%p", (void *)me.modBaseAddr);
                ListView_SetItemText(g_hDpDllLv, row, 1, buf);
                snprintf(buf, sizeof(buf), "%.0f KB", (double)me.modBaseSize / 1024.0);
                ListView_SetItemText(g_hDpDllLv, row, 2, buf);
                ListView_SetItemText(g_hDpDllLv, row, 3, me.szExePath);
                row++;
            }
        } while (Module32Next(snap, &me) && row < 1024);
    }
    CloseHandle(snap);
}

static void DpPopulateThreads(void)
{
    HANDLE snap;
    THREADENTRY32 te;
    int row = 0;

    if (!g_hDpThrLv) return;
    ListView_DeleteAllItems(g_hDpThrLv);

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;

    ZeroMemory(&te, sizeof(te));
    te.dwSize = sizeof(te);
    if (Thread32First(snap, &te))
    {
        do
        {
            if (te.th32OwnerProcessID != g_dpPid) continue;
            {
                LVITEMA lvi;
                char buf[64];
                HANDLE ht;
                double kMs = 0.0, uMs = 0.0;

                ZeroMemory(&lvi, sizeof(lvi));
                lvi.mask = LVIF_TEXT;
                lvi.iItem = row;
                snprintf(buf, sizeof(buf), "%lu", (unsigned long)te.th32ThreadID);
                lvi.pszText = buf;
                ListView_InsertItem(g_hDpThrLv, &lvi);

                snprintf(buf, sizeof(buf), "%ld", (long)te.tpBasePri);
                ListView_SetItemText(g_hDpThrLv, row, 1, buf);

                ht = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
                if (ht)
                {
                    FILETIME c, e, k, u;
                    if (GetThreadTimes(ht, &c, &e, &k, &u))
                    {
                        ULONGLONG ku = (((ULONGLONG)k.dwHighDateTime) << 32) | k.dwLowDateTime;
                        ULONGLONG uu = (((ULONGLONG)u.dwHighDateTime) << 32) | u.dwLowDateTime;
                        kMs = (double)ku / 10000.0;
                        uMs = (double)uu / 10000.0;
                    }
                    CloseHandle(ht);
                }
                snprintf(buf, sizeof(buf), "%.1f ms", kMs);
                ListView_SetItemText(g_hDpThrLv, row, 2, buf);
                snprintf(buf, sizeof(buf), "%.1f ms", uMs);
                ListView_SetItemText(g_hDpThrLv, row, 3, buf);
                row++;
            }
        } while (Thread32Next(snap, &te) && row < 1024);
    }
    CloseHandle(snap);
}

static void DpPopulateSockets(void)
{
    int i, row = 0;
    if (!g_hDpNetLv) return;
    ListView_DeleteAllItems(g_hDpNetLv);
    ConexoesRecolher();

    for (i = 0; i < g_conexoesTotal && row < 512; i++)
    {
        if (g_conexoes[i].pid != g_dpPid) continue;
        {
            LVITEMA lvi;
            ZeroMemory(&lvi, sizeof(lvi));
            lvi.mask = LVIF_TEXT;
            lvi.iItem = row;
            lvi.pszText = (LPSTR)CxProtoTxt(&g_conexoes[i]);
            ListView_InsertItem(g_hDpNetLv, &lvi);
            ListView_SetItemText(g_hDpNetLv, row, 1, g_conexoes[i].local);
            ListView_SetItemText(g_hDpNetLv, row, 2, g_conexoes[i].remoto);
            ListView_SetItemText(g_hDpNetLv, row, 3, g_conexoes[i].estabelecida ? "ESTABLISHED" : (g_conexoes[i].udp ? "UDP" : "OTHER"));
            row++;
        }
    }
}

static void DpExportReport(HWND owner)
{
    char fname[128], path[MAX_PATH], msg[MAX_PATH + 80];
    SYSTEMTIME st;
    FILE *f = NULL;
    int len;
    char *ov;

    GetLocalTime(&st);
    snprintf(fname, sizeof(fname), "winmon_proc_%lu_%04u%02u%02u_%02u%02u%02u.txt",
             (unsigned long)g_dpPid, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(fname, path, sizeof(path));
    if (fopen_s(&f, path, "w") != 0 || !f) return;

    len = g_hDpOverview ? GetWindowTextLengthA(g_hDpOverview) : 0;
    ov = (char *)calloc(1, (size_t)len + 4);
    if (ov && len > 0)
    {
        GetWindowTextA(g_hDpOverview, ov, len + 1);
        fprintf(f, "%s\n", ov);
    }
    free(ov);

    fprintf(f, "\n=== LOADED MODULES (%d) ===\n", g_hDpDllLv ? ListView_GetItemCount(g_hDpDllLv) : 0);
    if (g_hDpDllLv)
    {
        int i, n = ListView_GetItemCount(g_hDpDllLv);
        for (i = 0; i < n; i++)
        {
            char mod[128] = {0}, base[32] = {0}, pth[MAX_PATH] = {0};
            ListView_GetItemText(g_hDpDllLv, i, 0, mod, sizeof(mod));
            ListView_GetItemText(g_hDpDllLv, i, 1, base, sizeof(base));
            ListView_GetItemText(g_hDpDllLv, i, 3, pth, sizeof(pth));
            fprintf(f, "%-28s  %-18s  %s\n", mod, base, pth);
        }
    }
    fclose(f);
    snprintf(msg, sizeof(msg), "Process forensics report exported to:\n%s", path);
    MessageBoxA(owner, msg, "Deep Process Inspector", MB_OK | MB_ICONINFORMATION);
}

static void DpShowTab(int tab)
{
    int i;
    g_dpTab = tab;
    for (i = 0; i < DP_TAB_COUNT; i++)
        if (g_hDpTabs[i]) InvalidateRect(g_hDpTabs[i], NULL, FALSE);

    ShowWindow(g_hDpOverview,  tab == 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hDpDllFilter, tab == 1 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hDpDllOpen,   tab == 1 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hDpDllLv,     tab == 1 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hDpThrLv,     tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hDpNetLv,     tab == 3 ? SW_SHOW : SW_HIDE);
}

static void DpLayout(HWND hwnd)
{
    RECT rc;
    int w, h, i, tx = 14, top = 54;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 540) w = 540;
    if (h < 380) h = 380;

    for (i = 0; i < DP_TAB_COUNT; i++)
    {
        if (g_hDpTabs[i]) MoveWindow(g_hDpTabs[i], tx, 12, 132, 30, TRUE);
        tx += 138;
    }
    {
        HWND hRef = GetDlgItem(hwnd, IDC_DP_REFRESH);
        HWND hExp = GetDlgItem(hwnd, IDC_DP_EXPORT);
        if (hRef) MoveWindow(hRef, w - 210, 12, 86, 30, TRUE);
        if (hExp) MoveWindow(hExp, w - 118, 12, 104, 30, TRUE);
    }

    MoveWindow(g_hDpOverview,  14, top, w - 28, h - top - 14, TRUE);
    MoveWindow(g_hDpDllFilter, 14, top, 240, 26, TRUE);
    MoveWindow(g_hDpDllOpen,   262, top, 140, 26, TRUE);
    MoveWindow(g_hDpDllLv,     14, top + 34, w - 28, h - (top + 34) - 14, TRUE);
    MoveWindow(g_hDpThrLv,     14, top, w - 28, h - top - 14, TRUE);
    MoveWindow(g_hDpNetLv,     14, top, w - 28, h - top - 14, TRUE);
}

static LRESULT CALLBACK DpWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandleA(NULL);
        LVCOLUMNA col;
        const char *tabNames[DP_TAB_COUNT] = {"Overview & Security", "Loaded DLLs", "Threads", "Network Sockets"};
        int i;

        for (i = 0; i < DP_TAB_COUNT; i++)
        {
            g_hDpTabs[i] = CreateWindowExA(0, "BUTTON", tabNames[i],
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                0, 0, 132, 30, hwnd, (HMENU)(UINT_PTR)(IDC_DP_TAB_0 + i), hi, NULL);
            UiEnableHoverButton(g_hDpTabs[i]);
        }
        {
            HWND hR = CreateWindowExA(0, "BUTTON", "Refresh", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                      0, 0, 86, 30, hwnd, (HMENU)IDC_DP_REFRESH, hi, NULL);
            HWND hE = CreateWindowExA(0, "BUTTON", "Export Report", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                      0, 0, 104, 30, hwnd, (HMENU)IDC_DP_EXPORT, hi, NULL);
            UiEnableHoverButton(hR);
            UiEnableHoverButton(hE);
        }

        g_hDpOverview = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
            WS_CHILD | ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_HSCROLL,
            0, 0, 400, 300, hwnd, (HMENU)IDC_DP_OVERVIEW, hi, NULL);
        if (g_hDpOverview && hFontMonitor)
            SendMessageA(g_hDpOverview, WM_SETFONT, (WPARAM)hFontMonitor, TRUE);

        g_hDpDllFilter = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | ES_AUTOHSCROLL,
                                         0, 0, 240, 26, hwnd, (HMENU)IDC_DP_DLL_FILTER, hi, NULL);
        SendMessageW(g_hDpDllFilter, 0x1501, TRUE, (LPARAM)L"Filter DLL name...");
        g_hDpDllOpen = CreateWindowExA(0, "BUTTON", "Open DLL Location", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                       0, 0, 140, 26, hwnd, (HMENU)IDC_DP_DLL_OPEN, hi, NULL);
        UiEnableHoverButton(g_hDpDllOpen);

        g_hDpDllLv = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "", WS_CHILD | LVS_REPORT | LVS_SINGLESEL,
                                     0, 0, 400, 300, hwnd, (HMENU)IDC_DP_DLL_LV, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hDpDllLv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
        {
            const struct { const char *t; int w; } kC[4] = {{"Module", 180}, {"Base Addr", 136}, {"Size", 76}, {"Full Path", 420}};
            ZeroMemory(&col, sizeof(col)); col.mask = LVCF_TEXT | LVCF_WIDTH;
            for (i = 0; i < 4; i++) { col.pszText = (LPSTR)kC[i].t; col.cx = kC[i].w; ListView_InsertColumn(g_hDpDllLv, i, &col); }
        }
        UiApplyListViewTheme(g_hDpDllLv);

        g_hDpThrLv = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "", WS_CHILD | LVS_REPORT | LVS_SINGLESEL,
                                     0, 0, 400, 300, hwnd, (HMENU)IDC_DP_THR_LV, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hDpThrLv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
        {
            const struct { const char *t; int w; } kC[4] = {{"Thread ID (TID)", 120}, {"Base Priority", 110}, {"Kernel Time", 120}, {"User Time", 120}};
            ZeroMemory(&col, sizeof(col)); col.mask = LVCF_TEXT | LVCF_WIDTH;
            for (i = 0; i < 4; i++) { col.pszText = (LPSTR)kC[i].t; col.cx = kC[i].w; ListView_InsertColumn(g_hDpThrLv, i, &col); }
        }
        UiApplyListViewTheme(g_hDpThrLv);

        g_hDpNetLv = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "", WS_CHILD | LVS_REPORT | LVS_SINGLESEL,
                                     0, 0, 400, 300, hwnd, (HMENU)IDC_DP_NET_LV, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hDpNetLv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
        {
            const struct { const char *t; int w; } kC[4] = {{"Proto", 70}, {"Local Endpoint", 220}, {"Remote Endpoint", 240}, {"State", 120}};
            ZeroMemory(&col, sizeof(col)); col.mask = LVCF_TEXT | LVCF_WIDTH;
            for (i = 0; i < 4; i++) { col.pszText = (LPSTR)kC[i].t; col.cx = kC[i].w; ListView_InsertColumn(g_hDpNetLv, i, &col); }
        }
        UiApplyListViewTheme(g_hDpNetLv);

        UiApplyWindowFrame(hwnd);
        DpLayout(hwnd);
        DpPopulateOverview();
        DpPopulateModules();
        DpPopulateThreads();
        DpPopulateSockets();
        DpShowTab(0);
        return 0;
    }

    case WM_ERASEBKGND:
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (g_brWindow) FillRect((HDC)wParam, &rc, g_brWindow);
        return 1;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wParam, g_ui.bgInput);
        SetTextColor((HDC)wParam, g_ui.textPrimary);
        return (LRESULT)(g_brInput ? g_brInput : GetStockObject(NULL_BRUSH));
    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int isAct = (dis->CtlID >= IDC_DP_TAB_0 && dis->CtlID <= IDC_DP_TAB_3 &&
                         (int)(dis->CtlID - IDC_DP_TAB_0) == g_dpTab) ||
                        (dis->CtlID == IDC_DP_EXPORT);
            UiDrawToolbarButton(dis, isAct);
            return TRUE;
        }
        break;
    }
    case WM_SIZE:
        DpLayout(hwnd);
        return 0;
    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        if (id >= IDC_DP_TAB_0 && id <= IDC_DP_TAB_3) { DpShowTab(id - IDC_DP_TAB_0); return 0; }
        if (id == IDC_DP_DLL_FILTER && HIWORD(wParam) == EN_CHANGE) { DpPopulateModules(); return 0; }
        if (id == IDC_DP_REFRESH)
        {
            DpPopulateOverview();
            DpPopulateModules();
            DpPopulateThreads();
            DpPopulateSockets();
            return 0;
        }
        if (id == IDC_DP_EXPORT) { DpExportReport(hwnd); return 0; }
        if (id == IDC_DP_DLL_OPEN && g_hDpDllLv)
        {
            int sel = ListView_GetNextItem(g_hDpDllLv, -1, LVNI_SELECTED);
            if (sel >= 0)
            {
                char pth[MAX_PATH] = {0}, arg[MAX_PATH + 32];
                ListView_GetItemText(g_hDpDllLv, sel, 3, pth, sizeof(pth));
                if (pth[0])
                {
                    snprintf(arg, sizeof(arg), "/select,\"%s\"", pth);
                    ShellExecuteA(hwnd, "open", "explorer.exe", arg, NULL, SW_SHOWNORMAL);
                }
            }
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_hDpWnd = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void DeepProcInspector_Open(HWND hwndParent, DWORD pid, const char *exeName)
{
    WNDCLASSEXA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);
    char title[320];

    g_dpPid = pid;
    strncpy_s(g_dpExe, sizeof(g_dpExe), (exeName && exeName[0]) ? exeName : "Process", _TRUNCATE);
    snprintf(title, sizeof(title), "WinMon Deep Process Inspector — %s (PID %lu)", g_dpExe, (unsigned long)g_dpPid);

    if (g_hDpWnd && IsWindow(g_hDpWnd))
    {
        SetWindowTextA(g_hDpWnd, title);
        DpPopulateOverview();
        DpPopulateModules();
        DpPopulateThreads();
        DpPopulateSockets();
        ShowWindow(g_hDpWnd, SW_RESTORE);
        SetForegroundWindow(g_hDpWnd);
        return;
    }

    if (!GetClassInfoExA(hi, DP_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DpWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(101));
        wc.lpszClassName = DP_WND_CLASS;
        RegisterClassExA(&wc);
    }

    g_hDpWnd = CreateWindowExA(
        0, DP_WND_CLASS, title,
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 860, 560,
        hwndParent, NULL, hi, NULL);
}

void DeepProcInspector_Cleanup(void)
{
    if (g_hDpWnd && IsWindow(g_hDpWnd)) DestroyWindow(g_hDpWnd);
    g_hDpWnd = NULL;
}
