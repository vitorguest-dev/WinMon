#include "../winmon.h"
#include <stdint.h>

/* ========================================================================= */
/* 27_syslab_forensics.c — WinMon SysLab Workstation (5 Tabs)                */
/*   Tab 0: Health Score Gauge, Subsystem Bars, Memory Leaks & Anomalies     */
/*   Tab 1: Startup & Persistence Manager (Autoruns HKCU/HKLM/Folders)       */
/*   Tab 2: Windows Event Log & Crash Forensics (Native EventLog API)        */
/*   Tab 3: Interactive Disk Space Treemap (Squarified GDI Visualizer)       */
/*   Tab 4: Hardware Benchmark Lab (CPU 1T/MT, RAM GB/s, Disk Seq/4K IOPS)   */
/* ========================================================================= */

#define SL_WND_CLASS        "WinMonSysLabClass"
#define SL_HEALTH_CLS       "WinMonSysLabHealthCanvas"
#define SL_TREEMAP_CLS      "WinMonSysLabTreemapCanvas"
#define SL_BENCH_CLS        "WinMonSysLabBenchCanvas"

#define SL_TAB_COUNT        5
#define IDC_SL_TAB_0        9300
#define IDC_SL_TAB_1        9301
#define IDC_SL_TAB_2        9302
#define IDC_SL_TAB_3        9303
#define IDC_SL_TAB_4        9304

/* Tab 0: Health */
#define IDC_SL_H_ANOM_LV    9310
#define IDC_SL_H_CLEAR      9311
#define IDC_SL_H_EXPORT     9312

/* Tab 1: Startup */
#define IDC_SL_ST_LV        9320
#define IDC_SL_ST_REFRESH   9321
#define IDC_SL_ST_TOGGLE    9322
#define IDC_SL_ST_OPEN      9323
#define IDC_SL_ST_VERIFY    9324
#define IDC_SL_ST_COPY      9325

/* Tab 2: Event Log */
#define IDC_SL_EV_LOG       9330
#define IDC_SL_EV_FILTER    9331
#define IDC_SL_EV_SEARCH    9332
#define IDC_SL_EV_LOAD      9333
#define IDC_SL_EV_CSV       9334
#define IDC_SL_EV_LV        9335
#define IDC_SL_EV_DETAIL    9336

/* Tab 3: Treemap */
#define IDC_SL_TM_PATH      9340
#define IDC_SL_TM_SCAN      9341
#define IDC_SL_TM_STOP      9342
#define IDC_SL_TM_UP        9343
#define IDC_SL_TM_EXPLORER  9344
#define IDC_SL_TM_STATUS    9345

/* Tab 4: Benchmarks */
#define IDC_SL_BM_RUN_ALL   9350
#define IDC_SL_BM_RUN_CPU   9351
#define IDC_SL_BM_RUN_RAM   9352
#define IDC_SL_BM_RUN_DISK  9353
#define IDC_SL_BM_STOP      9354
#define IDC_SL_BM_EXPORT    9355
#define IDC_SL_BM_STATUS    9356

#define WM_SL_TM_PROGRESS   (WM_APP + 70)
#define WM_SL_TM_DONE       (WM_APP + 71)
#define WM_SL_BM_UPDATE     (WM_APP + 72)
#define WM_SL_BM_DONE       (WM_APP + 73)

#define TIMER_SL_UI         81

static HWND g_hSlWnd = NULL;
static int  g_slTab  = 0;
static HWND g_hSlTabBtns[SL_TAB_COUNT] = {NULL};

/* Tab 0 handles */
static HWND g_hSlHealthCanvas = NULL;
static HWND g_hSlAnomLv = NULL;
static HWND g_hSlHClear = NULL;
static HWND g_hSlHExport = NULL;
static UiBackBuffer g_slHealthBB = {0};

/* Tab 1 handles & data */
#define SL_MAX_STARTUP 256
typedef struct
{
    char name[128];
    char location[96];
    char command[512];
    char exePath[MAX_PATH];
    int  enabled;
    int  fileExists;
    int  isHkcuRun; /* 1 = toggleable via HKCU Run <-> WinMon_DisabledRun */
} SlStartupItem;

static SlStartupItem g_slStartup[SL_MAX_STARTUP];
static int g_slStartupCount = 0;
static HWND g_hSlStLv = NULL;
static HWND g_hSlStBtns[5] = {NULL};

/* Tab 2 handles & data */
#define SL_MAX_EVENTS 400
typedef struct
{
    char timeStr[24];
    char logName[24];
    char level[16];
    DWORD eventId;
    char source[80];
    char message[320];
} SlEventItem;

static SlEventItem g_slEvents[SL_MAX_EVENTS];
static int g_slEventCount = 0;
static HWND g_hSlEvLog = NULL;
static HWND g_hSlEvFilter = NULL;
static HWND g_hSlEvSearch = NULL;
static HWND g_hSlEvLoad = NULL;
static HWND g_hSlEvCsv = NULL;
static HWND g_hSlEvLv = NULL;
static HWND g_hSlEvDetail = NULL;

/* Tab 3: Treemap handles & data */
#define SL_TM_MAX_TILES 128
typedef struct SlTmNode
{
    char name[MAX_PATH];
    char fullPath[MAX_PATH];
    ULONGLONG size;
    int isDir;
    struct SlTmNode *parent;
    struct SlTmNode **children;
    int childCount;
    int childCap;
} SlTmNode;

typedef struct
{
    RECT rc;
    SlTmNode *node;
    COLORREF color;
} SlTmTile;

static HWND g_hSlTmPath = NULL;
static HWND g_hSlTmScan = NULL;
static HWND g_hSlTmStop = NULL;
static HWND g_hSlTmUp = NULL;
static HWND g_hSlTmExplorer = NULL;
static HWND g_hSlTmStatus = NULL;
static HWND g_hSlTmCanvas = NULL;
static UiBackBuffer g_slTmBB = {0};

static SlTmNode *g_slTmRoot = NULL;
static SlTmNode *g_slTmView = NULL;
static SlTmTile  g_slTmTiles[SL_TM_MAX_TILES];
static int       g_slTmTileCount = 0;
static int       g_slTmHoverIdx  = -1;
static HANDLE    g_slTmThread    = NULL;
static volatile LONG g_slTmRunning = 0;
static volatile LONG g_slTmCancel  = 0;
static volatile LONG g_slTmFilesScanned = 0;
static ULONGLONG     g_slTmBytesScanned = 0;
static char          g_slTmScanTarget[MAX_PATH] = "C:\\Users";

/* Tab 4: Benchmark handles & data */
typedef struct
{
    double cpuSinglePts;
    double cpuMultiPts;
    double cpuSingleGops;
    double cpuMultiGops;
    double ramWriteGBs;
    double ramReadGBs;
    double ramCopyGBs;
    double diskSeqWriteMBs;
    double diskSeqReadMBs;
    double diskRand4kIops;
    int    hasCpu;
    int    hasRam;
    int    hasDisk;
    int    running;
    int    mode; /* 0=all, 1=cpu, 2=ram, 3=disk */
    char   phaseText[128];
} SlBenchState;

static SlBenchState g_slBench = {0};
static volatile LONG g_slBenchCancel = 0;
static HANDLE g_slBenchThread = NULL;
static HWND g_hSlBmBtns[6] = {NULL};
static HWND g_hSlBmStatus = NULL;
static HWND g_hSlBmCanvas = NULL;
static UiBackBuffer g_slBenchBB = {0};
static unsigned g_slAnomRevShown = (unsigned)-1;

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

static void SlFormatBytes(ULONGLONG bytes, char *out, size_t cap)
{
    double v = (double)bytes;
    if (v >= 1099511627776.0)      snprintf(out, cap, "%.2f TB", v / 1099511627776.0);
    else if (v >= 1073741824.0)    snprintf(out, cap, "%.2f GB", v / 1073741824.0);
    else if (v >= 1048576.0)       snprintf(out, cap, "%.1f MB", v / 1048576.0);
    else if (v >= 1024.0)          snprintf(out, cap, "%.1f KB", v / 1024.0);
    else                           snprintf(out, cap, "%llu B", (unsigned long long)bytes);
}

static COLORREF SlScoreColor(int score)
{
    if (score >= 85) return RGB(16, 185, 129);
    if (score >= 65) return RGB(245, 158, 11);
    return RGB(239, 68, 68);
}

/* ------------------------------------------------------------------------- */
/* Tab 0: Health Report Export & Canvas                                      */
/* ------------------------------------------------------------------------- */

void SysLab_ExportHealthReport(HWND hwndParent)
{
    SystemHealthSnapshot snap;
    HealthAnomalyEvent anoms[32];
    HealthLeakSuspect leaks[HEALTH_MAX_LEAKS];
    int nAnom, nLeak, i;
    SYSTEMTIME st;
    char fname[96], path[MAX_PATH], msg[MAX_PATH + 96];
    FILE *f = NULL;

    HealthEngine_GetSnapshot(&snap);
    nAnom = HealthEngine_GetAnomalies(anoms, 32);
    nLeak = HealthEngine_DetectMemoryLeaks(leaks, HEALTH_MAX_LEAKS);
    GetLocalTime(&st);

    snprintf(fname, sizeof(fname), "winmon_diagnostics_%04u%02u%02u_%02u%02u%02u.html",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(fname, path, sizeof(path));

    if (fopen_s(&f, path, "w") != 0 || !f)
    {
        MessageBoxA(hwndParent, "Could not write HTML diagnostic report.", "SysLab", MB_OK | MB_ICONERROR);
        return;
    }

    fprintf(f,
        "<!doctype html><html><head><meta charset='utf-8'><title>WinMon SysLab Diagnostic Report</title>"
        "<style>body{font:15px 'Segoe UI',sans-serif;background:#0f172a;color:#e2e8f0;max-width:1040px;margin:28px auto;padding:0 18px}"
        ".card{background:#1e293b;border:1px solid #334155;border-radius:12px;padding:18px;margin:14px 0}"
        "h1,h2{color:#f8fafc;margin-top:0}.score{font-size:44px;font-weight:700;color:#10b981}"
        "table{width:100%%;border-collapse:collapse}th,td{padding:8px 10px;border-bottom:1px solid #334155;text-align:left}"
        "th{color:#94a3b8;font-size:12px;text-transform:uppercase}</style></head><body>"
        "<h1>WinMon v9.0 — System Diagnostic Report</h1>"
        "<p>Generated: %04u-%02u-%02u %02u:%02u:%02u | Active Power Plan: %s | AutoPilot Interventions: %d</p>"
        "<div class='card'><div class='score'>%d / 100 (%s)</div><p>%s</p>"
        "<p>CPU: %d | RAM: %d | Thermal: %d | Storage: %d | Network: %d | Security: %d</p></div>",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        AutoPilot_GetActivePowerPlanName(), AutoPilot_GetInterventionCount(),
        snap.overallScore, snap.grade, snap.summary,
        snap.cpuScore, snap.ramScore, snap.thermalScore,
        snap.diskScore, snap.netScore, snap.securityScore);

    fprintf(f, "<div class='card'><h2>Memory Leak Suspects (%d)</h2><table><tr><th>Process</th><th>PID</th><th>Current RAM</th><th>Growth Slope</th></tr>", nLeak);
    for (i = 0; i < nLeak; i++)
        fprintf(f, "<tr><td>%s</td><td>%lu</td><td>%.1f MB</td><td>+%.1f MB/min</td></tr>",
                leaks[i].exeFile, (unsigned long)leaks[i].pid, leaks[i].currentMB, leaks[i].slopeMBPerMin);
    if (nLeak == 0) fprintf(f, "<tr><td colspan='4'>No sustained memory leaks detected.</td></tr>");
    fprintf(f, "</table></div>");

    fprintf(f, "<div class='card'><h2>Z-Score Telemetry Anomalies (%d)</h2><table><tr><th>Time</th><th>Metric</th><th>Value</th><th>Baseline</th><th>Z-Score</th><th>Culprit</th></tr>", nAnom);
    for (i = 0; i < nAnom; i++)
        fprintf(f, "<tr><td>%02u:%02u:%02u</td><td>%s</td><td>%.1f</td><td>%.1f</td><td>%.2f</td><td>%s</td></tr>",
                anoms[i].timestamp.wHour, anoms[i].timestamp.wMinute, anoms[i].timestamp.wSecond,
                anoms[i].metric, anoms[i].value, anoms[i].baselineMean, anoms[i].zScore, anoms[i].culprit);
    if (nAnom == 0) fprintf(f, "<tr><td colspan='6'>No anomalies recorded in this session.</td></tr>");
    fprintf(f, "</table></div></body></html>");
    fclose(f);

    snprintf(msg, sizeof(msg), "Diagnostic report exported to:\n%s", path);
    MessageBoxA(hwndParent, msg, "WinMon SysLab", MB_OK | MB_ICONINFORMATION);
}

static void SlRefreshAnomaliesLv(int force)
{
    HealthAnomalyEvent anoms[HEALTH_MAX_ANOMALIES];
    unsigned rev = HealthEngine_GetAnomalyRev();
    int n, i;
    if (!g_hSlAnomLv) return;
    if (!force && g_slAnomRevShown == rev) return;
    g_slAnomRevShown = rev;
    n = HealthEngine_GetAnomalies(anoms, HEALTH_MAX_ANOMALIES);
    ListView_DeleteAllItems(g_hSlAnomLv);
    for (i = 0; i < n; i++)
    {
        LVITEMA lvi;
        char buf[64];
        ZeroMemory(&lvi, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = i;
        snprintf(buf, sizeof(buf), "%02u:%02u:%02u",
                 anoms[i].timestamp.wHour, anoms[i].timestamp.wMinute, anoms[i].timestamp.wSecond);
        lvi.pszText = buf;
        ListView_InsertItem(g_hSlAnomLv, &lvi);
        ListView_SetItemText(g_hSlAnomLv, i, 1, anoms[i].severity);
        ListView_SetItemText(g_hSlAnomLv, i, 2, anoms[i].metric);
        snprintf(buf, sizeof(buf), "%.1f", anoms[i].value);
        ListView_SetItemText(g_hSlAnomLv, i, 3, buf);
        snprintf(buf, sizeof(buf), "%.1f", anoms[i].baselineMean);
        ListView_SetItemText(g_hSlAnomLv, i, 4, buf);
        snprintf(buf, sizeof(buf), "%.2f sigma", anoms[i].zScore);
        ListView_SetItemText(g_hSlAnomLv, i, 5, buf);
        ListView_SetItemText(g_hSlAnomLv, i, 6, anoms[i].culprit);
    }
}

static LRESULT CALLBACK SlHealthCanvasProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC dc;
        int w, h;
        SystemHealthSnapshot snap;
        HealthLeakSuspect leaks[4];
        int nLeaks;

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        dc = UiBackBufferBegin(&g_slHealthBB, paint, w, h);
        if (!dc) dc = paint;

        if (g_brWindow) FillRect(dc, &rc, g_brWindow);
        HealthEngine_GetSnapshot(&snap);
        nLeaks = HealthEngine_DetectMemoryLeaks(leaks, 4);

        SetBkMode(dc, TRANSPARENT);

        /* Left card: Health Score Gauge */
        {
            RECT card = {0, 0, 230, h - 2};
            int cx = 115, cy = 86, r = 58;
            COLORREF col = SlScoreColor(snap.overallScore);
            HPEN bgPen, fgPen, oldPen;
            HBRUSH oldBr;
            char txt[32];

            UiDrawRoundedRect(dc, card, 10, g_ui.bgCard, g_ui.border, 1);

            bgPen = CreatePen(PS_SOLID, 10, g_ui.border);
            oldPen = (HPEN)SelectObject(dc, bgPen);
            oldBr = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
            Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
            SelectObject(dc, oldPen);
            DeleteObject(bgPen);

            /* Proportional arc */
            if (snap.overallScore > 0)
            {
                double sweepRad = ((double)snap.overallScore / 100.0) * 6.283185307;
                double endAngle = 1.570796327 - sweepRad; /* clockwise from top */
                int ex = cx + (int)(cos(endAngle) * r);
                int ey = cy - (int)(sin(endAngle) * r);
                fgPen = CreatePen(PS_SOLID, 10, col);
                oldPen = (HPEN)SelectObject(dc, fgPen);
                if (snap.overallScore >= 99)
                    Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
                else
                    Arc(dc, cx - r, cy - r, cx + r, cy + r, ex, ey, cx, cy - r);
                SelectObject(dc, oldPen);
                DeleteObject(fgPen);
            }
            SelectObject(dc, oldBr);

            SelectObject(dc, g_fontMetric ? g_fontMetric : hFontUI);
            SetTextColor(dc, col);
            snprintf(txt, sizeof(txt), "%d", snap.overallScore);
            {
                RECT tr = {cx - 50, cy - 26, cx + 50, cy + 6};
                DrawTextA(dc, txt, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            SelectObject(dc, g_fontSubheading ? g_fontSubheading : hFontUI);
            SetTextColor(dc, g_ui.textPrimary);
            snprintf(txt, sizeof(txt), "Grade %s", snap.grade);
            {
                RECT gr = {cx - 50, cy + 8, cx + 50, cy + 30};
                DrawTextA(dc, txt, -1, &gr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
            SetTextColor(dc, g_ui.textSecondary);
            {
                RECT sr = {12, h - 46, 218, h - 8};
                DrawTextA(dc, snap.summary, -1, &sr, DT_CENTER | DT_WORDBREAK);
            }
        }

        /* Middle card: 6 Subsystem Health Bars */
        {
            int midL = 242, midR = (w > 640) ? (w - 250) : w;
            RECT card = {midL, 0, midR, h - 2};
            const char *labels[6] = {"CPU Pressure", "Memory Pressure", "Thermal Margin", "Storage Health", "Network Stability", "Security Posture"};
            int vals[6] = {snap.cpuScore, snap.ramScore, snap.thermalScore, snap.diskScore, snap.netScore, snap.securityScore};
            int i;
            UiDrawRoundedRect(dc, card, 10, g_ui.bgCard, g_ui.border, 1);

            SelectObject(dc, g_fontSubheading ? g_fontSubheading : hFontUI);
            SetTextColor(dc, g_ui.textPrimary);
            {
                RECT hdr = {midL + 14, 10, midR - 14, 30};
                DrawTextA(dc, "Subsystem Health Breakdown", -1, &hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }

            for (i = 0; i < 6; i++)
            {
                int y = 38 + i * 26;
                int barL = midL + 130;
                int barR = midR - 50;
                int barW = barR - barL;
                char pct[16];
                if (barW < 40) barW = 40;

                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, g_ui.textSecondary);
                {
                    RECT lr = {midL + 14, y, barL - 6, y + 18};
                    DrawTextA(dc, labels[i], -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                }

                {
                    RECT bgBar = {barL, y + 4, barL + barW, y + 14};
                    RECT fgBar = {barL, y + 4, barL + (barW * vals[i]) / 100, y + 14};
                    COLORREF bc = SlScoreColor(vals[i]);
                    UiDrawRoundedRect(dc, bgBar, 4, g_ui.bgWindow, g_ui.border, 1);
                    if (fgBar.right > fgBar.left + 2)
                        UiDrawRoundedRect(dc, fgBar, 4, bc, bc, 0);
                }

                SetTextColor(dc, g_ui.textPrimary);
                snprintf(pct, sizeof(pct), "%d%%", vals[i]);
                {
                    RECT pr = {barL + barW + 6, y, midR - 8, y + 18};
                    DrawTextA(dc, pct, -1, &pr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                }
            }
        }

        /* Right card: Memory Leak Detector */
        if (w > 640)
        {
            int rx = w - 238;
            RECT card = {rx, 0, w, h - 2};
            int i;
            UiDrawRoundedRect(dc, card, 10, g_ui.bgCard, g_ui.border, 1);

            SelectObject(dc, g_fontSubheading ? g_fontSubheading : hFontUI);
            SetTextColor(dc, g_ui.textPrimary);
            {
                RECT hdr = {rx + 12, 10, w - 12, 30};
                DrawTextA(dc, "Memory Leak Radar", -1, &hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }

            if (nLeaks == 0)
            {
                RECT nr = {rx + 14, 46, w - 14, h - 14};
                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, RGB(16, 185, 129));
                DrawTextA(dc, "No sustained memory growth (>3 MB/min) detected across tracked processes.",
                          -1, &nr, DT_LEFT | DT_WORDBREAK);
            }
            else
            {
                for (i = 0; i < nLeaks; i++)
                {
                    char line[128];
                    RECT lr = {rx + 12, 38 + i * 38, w - 12, 74 + i * 38};
                    SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                    SetTextColor(dc, RGB(245, 158, 11));
                    snprintf(line, sizeof(line), "%s (PID %lu)\n%.0f MB  (+%.1f MB/min)",
                             leaks[i].exeFile, (unsigned long)leaks[i].pid,
                             leaks[i].currentMB, leaks[i].slopeMBPerMin);
                    DrawTextA(dc, line, -1, &lr, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
                }
            }
        }

        if (dc != paint) BitBlt(paint, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

/* ------------------------------------------------------------------------- */
/* Tab 1: Startup & Persistence Manager (Autoruns)                           */
/* ------------------------------------------------------------------------- */

static void SlExtractExeFromCmd(const char *cmd, char *outPath, size_t cap)
{
    char expanded[512] = {0};
    const char *p;
    size_t i = 0;
    outPath[0] = '\0';
    if (!cmd || !cmd[0]) return;

    ExpandEnvironmentStringsA(cmd, expanded, (DWORD)sizeof(expanded));
    p = expanded;
    while (*p == ' ' || *p == '\t') p++;

    if (*p == '"')
    {
        p++;
        while (*p && *p != '"' && i + 1 < cap) outPath[i++] = *p++;
        outPath[i] = '\0';
    }
    else
    {
        while (*p && *p != ' ' && *p != '\t' && i + 1 < cap) outPath[i++] = *p++;
        outPath[i] = '\0';
    }
}

static void SlScanRegRunKey(HKEY root, const char *subkey, const char *locLabel, int enabled, int isHkcuRun)
{
    HKEY hKey = NULL;
    DWORD idx = 0;
    if (RegOpenKeyExA(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return;

    for (idx = 0; g_slStartupCount < SL_MAX_STARTUP; idx++)
    {
        char valName[128];
        BYTE data[512];
        DWORD nameLen = sizeof(valName);
        DWORD dataLen = sizeof(data) - 1;
        DWORD type = 0;
        LONG r = RegEnumValueA(hKey, idx, valName, &nameLen, NULL, &type, data, &dataLen);
        if (r != ERROR_SUCCESS) break;
        if (type != REG_SZ && type != REG_EXPAND_SZ) continue;
        data[dataLen] = '\0';

        {
            SlStartupItem *it = &g_slStartup[g_slStartupCount++];
            ZeroMemory(it, sizeof(*it));
            strncpy_s(it->name, sizeof(it->name), valName, _TRUNCATE);
            strncpy_s(it->location, sizeof(it->location), locLabel, _TRUNCATE);
            strncpy_s(it->command, sizeof(it->command), (const char *)data, _TRUNCATE);
            SlExtractExeFromCmd(it->command, it->exePath, sizeof(it->exePath));
            it->enabled = enabled;
            it->isHkcuRun = isHkcuRun;
            it->fileExists = (it->exePath[0] && GetFileAttributesA(it->exePath) != INVALID_FILE_ATTRIBUTES) ? 1 : 0;
        }
    }
    RegCloseKey(hKey);
}

static void SlScanStartupFolder(const char *envDir, const char *relPath, const char *locLabel)
{
    char base[MAX_PATH] = {0}, dir[MAX_PATH + 64], pattern[MAX_PATH + 80];
    WIN32_FIND_DATAA fd;
    HANDLE hFind;
    if (GetEnvironmentVariableA(envDir, base, (DWORD)sizeof(base)) == 0) return;
    snprintf(dir, sizeof(dir), "%s\\%s", base, relPath);
    snprintf(pattern, sizeof(pattern), "%s\\*", dir);

    hFind = FindFirstFileA(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (_stricmp(fd.cFileName, "desktop.ini") == 0) continue;
        if (g_slStartupCount >= SL_MAX_STARTUP) break;
        {
            SlStartupItem *it = &g_slStartup[g_slStartupCount++];
            ZeroMemory(it, sizeof(*it));
            strncpy_s(it->name, sizeof(it->name), fd.cFileName, _TRUNCATE);
            strncpy_s(it->location, sizeof(it->location), locLabel, _TRUNCATE);
            snprintf(it->command, sizeof(it->command), "%.240s\\%.240s", dir, fd.cFileName);
            strncpy_s(it->exePath, sizeof(it->exePath), it->command, _TRUNCATE);
            it->enabled = 1;
            it->fileExists = 1;
            it->isHkcuRun = 0;
        }
    } while (FindNextFileA(hFind, &fd));
    FindClose(hFind);
}

static void SlRefreshStartup(void)
{
    int i;
    g_slStartupCount = 0;
    SlScanRegRunKey(HKEY_CURRENT_USER,  "Software\\Microsoft\\Windows\\CurrentVersion\\Run",     "HKCU\\Run", 1, 1);
    SlScanRegRunKey(HKEY_CURRENT_USER,  "Software\\WinMon_DisabledRun",                           "HKCU\\Run (Disabled)", 0, 1);
    SlScanRegRunKey(HKEY_CURRENT_USER,  "Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce", "HKCU\\RunOnce", 1, 0);
    SlScanRegRunKey(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",     "HKLM\\Run", 1, 0);
    SlScanRegRunKey(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\RunOnce", "HKLM\\RunOnce", 1, 0);
    SlScanRegRunKey(HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run", "HKLM\\WOW64\\Run", 1, 0);
    SlScanStartupFolder("APPDATA",     "Microsoft\\Windows\\Start Menu\\Programs\\Startup", "User Startup Folder");
    SlScanStartupFolder("PROGRAMDATA", "Microsoft\\Windows\\Start Menu\\Programs\\Startup", "Common Startup Folder");

    if (!g_hSlStLv) return;
    ListView_DeleteAllItems(g_hSlStLv);
    for (i = 0; i < g_slStartupCount; i++)
    {
        LVITEMA lvi;
        ZeroMemory(&lvi, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = i;
        lvi.pszText = g_slStartup[i].enabled ? "Enabled" : "Disabled";
        ListView_InsertItem(g_hSlStLv, &lvi);
        ListView_SetItemText(g_hSlStLv, i, 1, g_slStartup[i].name);
        ListView_SetItemText(g_hSlStLv, i, 2, g_slStartup[i].location);
        ListView_SetItemText(g_hSlStLv, i, 3, g_slStartup[i].fileExists ? "OK" : "Missing");
        ListView_SetItemText(g_hSlStLv, i, 4, g_slStartup[i].command);
    }
}

static void SlToggleStartupSelected(HWND owner)
{
    int sel = g_hSlStLv ? ListView_GetNextItem(g_hSlStLv, -1, LVNI_SELECTED) : -1;
    SlStartupItem *it;
    HKEY hSrc = NULL, hDst = NULL;
    const char *srcKey, *dstKey;

    if (sel < 0 || sel >= g_slStartupCount) return;
    it = &g_slStartup[sel];
    if (!it->isHkcuRun)
    {
        MessageBoxA(owner,
                    "Only HKCU\\Run entries can be safely toggled without Administrator elevation.\n"
                    "Use 'Open Location' to inspect HKLM or Startup Folder items.",
                    "Startup Manager", MB_OK | MB_ICONINFORMATION);
        return;
    }

    srcKey = it->enabled ? "Software\\Microsoft\\Windows\\CurrentVersion\\Run" : "Software\\WinMon_DisabledRun";
    dstKey = it->enabled ? "Software\\WinMon_DisabledRun" : "Software\\Microsoft\\Windows\\CurrentVersion\\Run";

    {
        char confirm[512];
        snprintf(confirm, sizeof(confirm),
                 "%s startup entry '%s'?\n\nFrom: HKCU\\%s\nTo:   HKCU\\%s\n\nThis change is 100%% reversible.",
                 it->enabled ? "Disable" : "Re-enable", it->name, srcKey, dstKey);
        if (MessageBoxA(owner, confirm, "WinMon — Confirm Startup Change", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
    }

    if (RegCreateKeyExA(HKEY_CURRENT_USER, dstKey, 0, NULL, 0, KEY_WRITE, NULL, &hDst, NULL) == ERROR_SUCCESS)
    {
        if (RegSetValueExA(hDst, it->name, 0, REG_SZ,
                           (const BYTE *)it->command, (DWORD)strlen(it->command) + 1) == ERROR_SUCCESS)
        {
            if (RegOpenKeyExA(HKEY_CURRENT_USER, srcKey, 0, KEY_WRITE, &hSrc) == ERROR_SUCCESS)
            {
                RegDeleteValueA(hSrc, it->name);
                RegCloseKey(hSrc);
            }
        }
        RegCloseKey(hDst);
    }
    SlRefreshStartup();
}

/* ------------------------------------------------------------------------- */
/* Tab 2: Windows Event Log & Crash Forensics                                */
/* ------------------------------------------------------------------------- */

static int SlIsCrashEventId(DWORD id)
{
    return (id == 41 || id == 6008 || id == 1001 || id == 1000 || id == 1002 || id == 7031 || id == 7034);
}

static void SlLoadEventLog(void)
{
    int logIdx = g_hSlEvLog ? (int)SendMessageA(g_hSlEvLog, CB_GETCURSEL, 0, 0) : 0;
    int filtIdx = g_hSlEvFilter ? (int)SendMessageA(g_hSlEvFilter, CB_GETCURSEL, 0, 0) : 0;
    const char *logName = (logIdx == 1) ? "Application" : "System";
    char kw[96] = {0}, kwLow[96] = {0};
    HANDLE hLog;
    BYTE *buf;
    DWORD bufSize = 65536;
    DWORD bytesRead = 0, minNeeded = 0;
    int scanned = 0;
    int i;

    if (g_hSlEvSearch) GetWindowTextA(g_hSlEvSearch, kw, (int)sizeof(kw));
    ParaMinusculas(kwLow, sizeof(kwLow), kw);

    g_slEventCount = 0;
    hLog = OpenEventLogA(NULL, logName);
    if (!hLog)
    {
        if (g_hSlEvDetail) SetWindowTextA(g_hSlEvDetail, "Could not open Windows Event Log (check permissions).");
        return;
    }

    buf = (BYTE *)malloc(bufSize);
    if (!buf) { CloseEventLog(hLog); return; }

    while (g_slEventCount < SL_MAX_EVENTS && scanned < 2500 &&
           ReadEventLogA(hLog, EVENTLOG_SEQUENTIAL_READ | EVENTLOG_BACKWARDS_READ,
                         0, buf, bufSize, &bytesRead, &minNeeded))
    {
        DWORD off = 0;
        while (off + sizeof(EVENTLOGRECORD) <= bytesRead && g_slEventCount < SL_MAX_EVENTS)
        {
            EVENTLOGRECORD *rec = (EVENTLOGRECORD *)(buf + off);
            if (rec->Length < sizeof(EVENTLOGRECORD) || off + rec->Length > bytesRead)
                break;
            DWORD evId = rec->EventID & 0xFFFFu;
            const char *lvl = "Info";
            int keep = 1;
            const char *src = (const char *)(buf + off + sizeof(EVENTLOGRECORD));
            char msgBuf[320] = {0};

            scanned++;
            if (rec->EventType == EVENTLOG_ERROR_TYPE) lvl = "Error";
            else if (rec->EventType == EVENTLOG_WARNING_TYPE) lvl = "Warning";
            else if (rec->EventType == EVENTLOG_AUDIT_FAILURE) lvl = "AuditFail";
            else lvl = "Info";

            if (filtIdx == 0 && rec->EventType != EVENTLOG_ERROR_TYPE) keep = 0;
            else if (filtIdx == 1 && !SlIsCrashEventId(evId)) keep = 0;
            else if (filtIdx == 2 && rec->EventType != EVENTLOG_ERROR_TYPE && rec->EventType != EVENTLOG_WARNING_TYPE) keep = 0;

            if (keep)
            {
                /* Extract event insertion strings */
                if (rec->NumStrings > 0 && rec->StringOffset < rec->Length)
                {
                    const char *sp = (const char *)(buf + off + rec->StringOffset);
                    WORD s;
                    for (s = 0; s < rec->NumStrings; s++)
                    {
                        if (sp >= (const char *)(buf + off + rec->Length)) break;
                        if (msgBuf[0]) strncat_s(msgBuf, sizeof(msgBuf), " | ", _TRUNCATE);
                        strncat_s(msgBuf, sizeof(msgBuf), sp, _TRUNCATE);
                        sp += strlen(sp) + 1;
                    }
                }
                if (!msgBuf[0]) strcpy_s(msgBuf, sizeof(msgBuf), "(no detail strings)");

                if (kwLow[0])
                {
                    char comb[420], combLow[420];
                    snprintf(comb, sizeof(comb), "%s %lu %s", src, (unsigned long)evId, msgBuf);
                    ParaMinusculas(combLow, sizeof(combLow), comb);
                    if (strstr(combLow, kwLow) == NULL) keep = 0;
                }
            }

            if (keep)
            {
                SlEventItem *it = &g_slEvents[g_slEventCount++];
                FILETIME ft, lft;
                SYSTEMTIME st;
                ULONGLONG ull = ((ULONGLONG)rec->TimeGenerated + 11644473600ULL) * 10000000ULL;
                ft.dwLowDateTime = (DWORD)(ull & 0xFFFFFFFFULL);
                ft.dwHighDateTime = (DWORD)(ull >> 32);
                FileTimeToLocalFileTime(&ft, &lft);
                FileTimeToSystemTime(&lft, &st);

                snprintf(it->timeStr, sizeof(it->timeStr), "%02u/%02u %02u:%02u:%02u",
                         st.wDay, st.wMonth, st.wHour, st.wMinute, st.wSecond);
                strncpy_s(it->logName, sizeof(it->logName), logName, _TRUNCATE);
                strncpy_s(it->level, sizeof(it->level), lvl, _TRUNCATE);
                it->eventId = evId;
                strncpy_s(it->source, sizeof(it->source), src, _TRUNCATE);
                strncpy_s(it->message, sizeof(it->message), msgBuf, _TRUNCATE);
            }

            off += rec->Length;
        }
    }

    free(buf);
    CloseEventLog(hLog);

    if (!g_hSlEvLv) return;
    ListView_DeleteAllItems(g_hSlEvLv);
    for (i = 0; i < g_slEventCount; i++)
    {
        LVITEMA lvi;
        char idStr[16];
        ZeroMemory(&lvi, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = i;
        lvi.pszText = g_slEvents[i].timeStr;
        ListView_InsertItem(g_hSlEvLv, &lvi);
        ListView_SetItemText(g_hSlEvLv, i, 1, g_slEvents[i].level);
        snprintf(idStr, sizeof(idStr), "%lu", (unsigned long)g_slEvents[i].eventId);
        ListView_SetItemText(g_hSlEvLv, i, 2, idStr);
        ListView_SetItemText(g_hSlEvLv, i, 3, g_slEvents[i].source);
        ListView_SetItemText(g_hSlEvLv, i, 4, g_slEvents[i].message);
    }
    if (g_hSlEvDetail)
    {
        char info[128];
        snprintf(info, sizeof(info), "Loaded %d matching events from %s log (scanned %d latest records).",
                 g_slEventCount, logName, scanned);
        SetWindowTextA(g_hSlEvDetail, info);
    }
}

static void SlExportEventsCsv(HWND owner)
{
    char fname[96], path[MAX_PATH], msg[MAX_PATH + 80];
    SYSTEMTIME st;
    FILE *f = NULL;
    int i;
    GetLocalTime(&st);
    snprintf(fname, sizeof(fname), "winmon_events_%04u%02u%02u_%02u%02u%02u.csv",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(fname, path, sizeof(path));
    if (fopen_s(&f, path, "w") != 0 || !f) return;
    fprintf(f, "time,log,level,event_id,source,message\n");
    for (i = 0; i < g_slEventCount; i++)
        fprintf(f, "\"%s\",\"%s\",\"%s\",%lu,\"%s\",\"%s\"\n",
                g_slEvents[i].timeStr, g_slEvents[i].logName, g_slEvents[i].level,
                (unsigned long)g_slEvents[i].eventId, g_slEvents[i].source, g_slEvents[i].message);
    fclose(f);
    snprintf(msg, sizeof(msg), "Events exported to:\n%s", path);
    MessageBoxA(owner, msg, "Event Forensics", MB_OK | MB_ICONINFORMATION);
}

/* ------------------------------------------------------------------------- */
/* Tab 3: Interactive Disk Space Treemap (Squarified GDI Visualizer)         */
/* ------------------------------------------------------------------------- */

static void SlTmFreeTree(SlTmNode *n)
{
    int i;
    if (!n) return;
    for (i = 0; i < n->childCount; i++)
        SlTmFreeTree(n->children[i]);
    free(n->children);
    free(n);
}

static SlTmNode *SlTmCreateNode(const char *name, const char *fullPath, int isDir, SlTmNode *parent)
{
    SlTmNode *n = (SlTmNode *)calloc(1, sizeof(SlTmNode));
    if (!n) return NULL;
    strncpy_s(n->name, sizeof(n->name), name, _TRUNCATE);
    strncpy_s(n->fullPath, sizeof(n->fullPath), fullPath, _TRUNCATE);
    n->isDir = isDir;
    n->parent = parent;
    return n;
}

static void SlTmAddChild(SlTmNode *parent, SlTmNode *child)
{
    if (!parent || !child) return;
    if (parent->childCount >= parent->childCap)
    {
        int newCap = (parent->childCap == 0) ? 16 : parent->childCap * 2;
        SlTmNode **nc = (SlTmNode **)realloc(parent->children, (size_t)newCap * sizeof(SlTmNode *));
        if (!nc) return;
        parent->children = nc;
        parent->childCap = newCap;
    }
    parent->children[parent->childCount++] = child;
}

static int SlTmCmpDesc(const void *a, const void *b)
{
    const SlTmNode *na = *(const SlTmNode *const *)a;
    const SlTmNode *nb = *(const SlTmNode *const *)b;
    return (nb->size > na->size) - (nb->size < na->size);
}

static void SlTmScanDirRecursive(SlTmNode *dirNode, int depth)
{
    char pattern[MAX_PATH + 8];
    WIN32_FIND_DATAA fd;
    HANDLE hFind;

    if (InterlockedCompareExchange(&g_slTmCancel, 0, 0) != 0) return;
    if (InterlockedCompareExchange(&g_slTmFilesScanned, 0, 0) >= 200000) return;
    if (depth > 16) return;

    snprintf(pattern, sizeof(pattern), "%s\\*", dirNode->fullPath);
    hFind = FindFirstFileA(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do
    {
        char childPath[MAX_PATH];
        if (InterlockedCompareExchange(&g_slTmCancel, 0, 0) != 0) break;
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue; /* avoid symlink loops */
        if (strlen(dirNode->fullPath) + strlen(fd.cFileName) + 2 >= sizeof(childPath)) continue;

        snprintf(childPath, sizeof(childPath), "%.190s\\%.64s", dirNode->fullPath, fd.cFileName);

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            SlTmNode *sub = SlTmCreateNode(fd.cFileName, childPath, 1, dirNode);
            if (sub)
            {
                SlTmScanDirRecursive(sub, depth + 1);
                if (sub->size > 0)
                {
                    dirNode->size += sub->size;
                    SlTmAddChild(dirNode, sub);
                }
                else
                {
                    SlTmFreeTree(sub);
                }
            }
        }
        else
        {
            ULONGLONG sz = (((ULONGLONG)fd.nFileSizeHigh) << 32) | (ULONGLONG)fd.nFileSizeLow;
            dirNode->size += sz;
            g_slTmBytesScanned += sz;
            if ((InterlockedIncrement(&g_slTmFilesScanned) & 511) == 0 && g_hSlWnd)
                PostMessageA(g_hSlWnd, WM_SL_TM_PROGRESS, 0, 0);

            /* Keep significant files directly visible in treemap */
            if (depth <= 5 && sz >= 524288ULL) /* >= 512 KB */
            {
                SlTmNode *fn = SlTmCreateNode(fd.cFileName, childPath, 0, dirNode);
                if (fn)
                {
                    fn->size = sz;
                    SlTmAddChild(dirNode, fn);
                }
            }
        }
    } while (FindNextFileA(hFind, &fd));

    FindClose(hFind);

    if (dirNode->childCount > 1)
        qsort(dirNode->children, (size_t)dirNode->childCount, sizeof(SlTmNode *), SlTmCmpDesc);
}

static DWORD WINAPI SlTmWorkerThread(LPVOID lp)
{
    char rootPath[MAX_PATH];
    size_t len;
    SlTmNode *root;
    (void)lp;

    strncpy_s(rootPath, sizeof(rootPath), g_slTmScanTarget, _TRUNCATE);
    len = strlen(rootPath);
    while (len > 3 && (rootPath[len - 1] == '\\' || rootPath[len - 1] == '/'))
        rootPath[--len] = '\0';
    if (len == 2 && rootPath[1] == ':')
        strncat_s(rootPath, sizeof(rootPath), "\\", _TRUNCATE);

    g_slTmFilesScanned = 0;
    g_slTmBytesScanned = 0;

    root = SlTmCreateNode(rootPath, rootPath, 1, NULL);
    if (root)
    {
        /* Trim trailing backslash for pattern concatenation if root is C:\ */
        if (len == 3 && rootPath[2] == '\\')
            root->fullPath[2] = '\0';
        SlTmScanDirRecursive(root, 0);
        if (len == 3 && rootPath[2] == '\\')
            strcpy_s(root->fullPath, sizeof(root->fullPath), rootPath);
    }

    InterlockedExchange(&g_slTmRunning, 0);
    if (g_hSlWnd && IsWindow(g_hSlWnd))
        PostMessageA(g_hSlWnd, WM_SL_TM_DONE, 0, (LPARAM)root);
    else
        SlTmFreeTree(root);
    return 0;
}

static COLORREF SlTmColorForNode(const SlTmNode *n, int idx)
{
    static const COLORREF kDirPalette[8] = {
        RGB(59, 130, 246), RGB(99, 102, 241), RGB(139, 92, 246), RGB(14, 165, 233),
        RGB(16, 185, 129), RGB(20, 184, 166), RGB(245, 158, 11), RGB(236, 72, 153)
    };
    const char *ext;
    if (n->isDir) return kDirPalette[idx % 8];
    ext = strrchr(n->name, '.');
    if (!ext) return RGB(100, 116, 139);
    if (_stricmp(ext, ".mp4") == 0 || _stricmp(ext, ".mkv") == 0 || _stricmp(ext, ".avi") == 0 || _stricmp(ext, ".mov") == 0)
        return RGB(239, 68, 68);
    if (_stricmp(ext, ".zip") == 0 || _stricmp(ext, ".7z") == 0 || _stricmp(ext, ".rar") == 0 || _stricmp(ext, ".iso") == 0)
        return RGB(245, 158, 11);
    if (_stricmp(ext, ".exe") == 0 || _stricmp(ext, ".dll") == 0 || _stricmp(ext, ".msi") == 0)
        return RGB(16, 185, 129);
    if (_stricmp(ext, ".png") == 0 || _stricmp(ext, ".jpg") == 0 || _stricmp(ext, ".webp") == 0)
        return RGB(236, 72, 153);
    return RGB(71, 85, 105);
}

/* Recursive binary-split treemap layout (clean, balanced aspect ratios) */
static void SlTmLayoutRecursive(SlTmNode **nodes, int count, RECT area, int colorOffset)
{
    int i, split = 0;
    ULONGLONG total = 0, half = 0, acc = 0;
    int w = area.right - area.left;
    int h = area.bottom - area.top;

    if (count <= 0 || w < 4 || h < 4 || g_slTmTileCount >= SL_TM_MAX_TILES)
        return;

    if (count == 1)
    {
        SlTmTile *t = &g_slTmTiles[g_slTmTileCount++];
        t->rc = area;
        t->node = nodes[0];
        t->color = SlTmColorForNode(nodes[0], colorOffset);
        return;
    }

    for (i = 0; i < count; i++) total += nodes[i]->size;
    if (total == 0) return;

    half = total / 2;
    for (i = 0; i < count - 1; i++)
    {
        acc += nodes[i]->size;
        split = i + 1;
        if (acc >= half) break;
    }
    if (split <= 0) split = 1;
    if (split >= count) split = count - 1;

    {
        double ratio = (double)acc / (double)total;
        RECT r1 = area, r2 = area;
        if (w >= h)
        {
            int cut = area.left + (int)(w * ratio);
            if (cut <= area.left + 2) cut = area.left + 2;
            if (cut >= area.right - 2) cut = area.right - 2;
            r1.right = cut;
            r2.left  = cut;
        }
        else
        {
            int cut = area.top + (int)(h * ratio);
            if (cut <= area.top + 2) cut = area.top + 2;
            if (cut >= area.bottom - 2) cut = area.bottom - 2;
            r1.bottom = cut;
            r2.top    = cut;
        }
        SlTmLayoutRecursive(nodes, split, r1, colorOffset);
        SlTmLayoutRecursive(nodes + split, count - split, r2, colorOffset + split);
    }
}

static void SlTmRebuildTiles(void)
{
    RECT rc;
    g_slTmTileCount = 0;
    g_slTmHoverIdx = -1;
    if (!g_hSlTmCanvas || !g_slTmView || g_slTmView->childCount <= 0) return;
    GetClientRect(g_hSlTmCanvas, &rc);
    InflateRect(&rc, -4, -4);
    {
        int lim = (g_slTmView->childCount < SL_TM_MAX_TILES) ? g_slTmView->childCount : SL_TM_MAX_TILES;
        SlTmLayoutRecursive(g_slTmView->children, lim, rc, 0);
    }
}

static LRESULT CALLBACK SlTmCanvasProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        SlTmRebuildTiles();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_MOUSEMOVE:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int i, hit = -1;
        for (i = 0; i < g_slTmTileCount; i++)
        {
            if (PtInRect(&g_slTmTiles[i].rc, pt)) { hit = i; break; }
        }
        if (hit != g_slTmHoverIdx)
        {
            g_slTmHoverIdx = hit;
            if (hit >= 0 && g_slTmView && g_hSlTmStatus)
            {
                char sz[32], msgTxt[MAX_PATH + 96];
                double pct = g_slTmView->size ? (100.0 * (double)g_slTmTiles[hit].node->size / (double)g_slTmView->size) : 0.0;
                SlFormatBytes(g_slTmTiles[hit].node->size, sz, sizeof(sz));
                snprintf(msgTxt, sizeof(msgTxt), "%s  (%s — %.1f%%)  %s",
                         g_slTmTiles[hit].node->fullPath, sz, pct,
                         g_slTmTiles[hit].node->isDir ? "[Click to drill down]" : "[Right-click: Explorer]");
                SetWindowTextA(g_hSlTmStatus, msgTxt);
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_slTmHoverIdx >= 0 && g_slTmHoverIdx < g_slTmTileCount)
        {
            SlTmNode *n = g_slTmTiles[g_slTmHoverIdx].node;
            if (n && n->isDir && n->childCount > 0)
            {
                g_slTmView = n;
                if (g_hSlTmPath) SetWindowTextA(g_hSlTmPath, n->fullPath);
                SlTmRebuildTiles();
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    case WM_RBUTTONUP:
        if (g_slTmHoverIdx >= 0 && g_slTmHoverIdx < g_slTmTileCount)
        {
            SlTmNode *n = g_slTmTiles[g_slTmHoverIdx].node;
            if (n)
            {
                char arg[MAX_PATH + 32];
                snprintf(arg, sizeof(arg), "/select,\"%s\"", n->fullPath);
                ShellExecuteA(hwnd, "open", "explorer.exe", arg, NULL, SW_SHOWNORMAL);
            }
        }
        return 0;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC dc;
        int w, h, i;

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        dc = UiBackBufferBegin(&g_slTmBB, paint, w, h);
        if (!dc) dc = paint;

        UiDrawRoundedRect(dc, rc, 8, g_ui.bgCard, g_ui.border, 1);
        SetBkMode(dc, TRANSPARENT);

        if (g_slTmTileCount == 0)
        {
            const char *txt = InterlockedCompareExchange(&g_slTmRunning, 0, 0)
                                  ? "Scanning directory tree... please wait."
                                  : "Enter a drive or folder path above (e.g. C:\\Users) and click Scan.";
            SelectObject(dc, g_fontBody ? g_fontBody : hFontUI);
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, txt, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        else
        {
            for (i = 0; i < g_slTmTileCount; i++)
            {
                RECT tr = g_slTmTiles[i].rc;
                COLORREF fill = g_slTmTiles[i].color;
                COLORREF bdr = (i == g_slTmHoverIdx) ? RGB(255, 255, 255) : g_ui.bgWindow;
                int tw, th;
                InflateRect(&tr, -1, -1);
                tw = tr.right - tr.left;
                th = tr.bottom - tr.top;
                if (tw < 2 || th < 2) continue;

                if (i == g_slTmHoverIdx)
                    fill = UiBlendColor(RGB(255, 255, 255), fill, 55);
                UiDrawRoundedRect(dc, tr, 4, fill, bdr, (i == g_slTmHoverIdx) ? 2 : 1);

                if (tw >= 56 && th >= 22)
                {
                    char sz[32], lbl[320];
                    RECT lr = {tr.left + 5, tr.top + 3, tr.right - 4, tr.bottom - 3};
                    SlFormatBytes(g_slTmTiles[i].node->size, sz, sizeof(sz));
                    if (th >= 38)
                        snprintf(lbl, sizeof(lbl), "%.240s\n%s", g_slTmTiles[i].node->name, sz);
                    else
                        snprintf(lbl, sizeof(lbl), "%.240s (%s)", g_slTmTiles[i].node->name, sz);
                    SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                    SetTextColor(dc, RGB(255, 255, 255));
                    DrawTextA(dc, lbl, -1, &lr, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
                }
            }
        }

        if (dc != paint) BitBlt(paint, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

/* ------------------------------------------------------------------------- */
/* Tab 4: Hardware Benchmark & Stress Lab                                    */
/* ------------------------------------------------------------------------- */

static volatile uint64_t g_bmSink = 0;

static DWORD WINAPI SlBenchCpuWorker(LPVOID lp)
{
    int iters = (int)(intptr_t)lp;
    uint64_t h = 1469598103934665603ULL;
    double acc = 1.0001;
    int i;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (i = 0; i < iters; i++)
    {
        if ((i & 65535) == 0 && InterlockedCompareExchange(&g_slBenchCancel, 0, 0) != 0)
            break;
        h ^= (uint64_t)i * 0x9e3779b97f4a7c15ULL;
        h *= 1099511628211ULL;
        h ^= (h >> 33);
        acc = acc * 1.0000001 + (double)(h & 255u) * 0.00001;
        if (acc > 1e6) acc *= 0.001;
    }
    InterlockedExchangeAdd64((volatile LONG64 *)&g_bmSink, (LONG64)(h ^ (uint64_t)acc));
    return 0;
}

static void SlRunCpuBench(void)
{
    LARGE_INTEGER freq, t0, t1;
    const int kWork = 18000000;
    double sec1, secM;
    int threads = (numProcessadores >= 4) ? (numProcessadores - 1) : numProcessadores;
    HANDLE hs[64];
    int i;

    if (threads < 1) threads = 1;
    if (threads > 64) threads = 64;
    if (InterlockedCompareExchange(&g_slBenchCancel, 0, 0) != 0) return;

    QueryPerformanceFrequency(&freq);

    strcpy_s(g_slBench.phaseText, sizeof(g_slBench.phaseText), "Running CPU Single-Core Benchmark (Below Normal priority)...");
    if (g_hSlWnd) PostMessageA(g_hSlWnd, WM_SL_BM_UPDATE, 0, 0);

    QueryPerformanceCounter(&t0);
    SlBenchCpuWorker((LPVOID)(intptr_t)kWork);
    QueryPerformanceCounter(&t1);
    if (InterlockedCompareExchange(&g_slBenchCancel, 0, 0) != 0) return;
    sec1 = (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
    if (sec1 < 0.001) sec1 = 0.001;
    g_slBench.cpuSingleGops = ((double)kWork * 6.0 / 1e9) / sec1;
    g_slBench.cpuSinglePts  = 1000.0 / sec1;

    snprintf(g_slBench.phaseText, sizeof(g_slBench.phaseText),
             "Running CPU Multi-Core Benchmark (%d threads, reserving 1 core for UI)...", threads);
    if (g_hSlWnd) PostMessageA(g_hSlWnd, WM_SL_BM_UPDATE, 0, 0);

    QueryPerformanceCounter(&t0);
    for (i = 0; i < threads; i++)
        hs[i] = CreateThread(NULL, 0, SlBenchCpuWorker, (LPVOID)(intptr_t)kWork, 0, NULL);
    WaitForMultipleObjects((DWORD)threads, hs, TRUE, INFINITE);
    QueryPerformanceCounter(&t1);
    for (i = 0; i < threads; i++) if (hs[i]) CloseHandle(hs[i]);
    if (InterlockedCompareExchange(&g_slBenchCancel, 0, 0) != 0) return;

    secM = (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
    if (secM < 0.001) secM = 0.001;
    g_slBench.cpuMultiGops = ((double)kWork * (double)threads * 6.0 / 1e9) / secM;
    g_slBench.cpuMultiPts  = (1000.0 * (double)threads) / secM;
    g_slBench.hasCpu = 1;
}

static void SlRunRamBench(void)
{
    const size_t kBytes = 64 * 1024 * 1024; /* 64 MB */
    const int kPasses = 6;
    uint64_t *a = (uint64_t *)VirtualAlloc(NULL, kBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint64_t *b = (uint64_t *)VirtualAlloc(NULL, kBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    LARGE_INTEGER freq, t0, t1;
    size_t count = kBytes / sizeof(uint64_t);
    int p;
    size_t i;
    double sec;

    if (!a || !b)
    {
        if (a) VirtualFree(a, 0, MEM_RELEASE);
        if (b) VirtualFree(b, 0, MEM_RELEASE);
        return;
    }

    QueryPerformanceFrequency(&freq);
    strcpy_s(g_slBench.phaseText, sizeof(g_slBench.phaseText), "Running RAM Bandwidth Benchmark (64 MB x 6)...");
    if (g_hSlWnd) PostMessageA(g_hSlWnd, WM_SL_BM_UPDATE, 0, 0);

    /* Write */
    QueryPerformanceCounter(&t0);
    for (p = 0; p < kPasses; p++)
        memset(a, (p + 1) & 0xFF, kBytes);
    QueryPerformanceCounter(&t1);
    sec = (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
    g_slBench.ramWriteGBs = (sec > 0.0001) ? (((double)kBytes * kPasses) / 1e9) / sec : 0.0;

    /* Copy */
    QueryPerformanceCounter(&t0);
    for (p = 0; p < kPasses; p++)
        memcpy(b, a, kBytes);
    QueryPerformanceCounter(&t1);
    sec = (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
    g_slBench.ramCopyGBs = (sec > 0.0001) ? (((double)kBytes * 2.0 * kPasses) / 1e9) / sec : 0.0;

    /* Read */
    {
        uint64_t sum = 0;
        QueryPerformanceCounter(&t0);
        for (p = 0; p < kPasses; p++)
            for (i = 0; i < count; i += 4)
                sum += b[i] + b[i + 1] + b[i + 2] + b[i + 3];
        QueryPerformanceCounter(&t1);
        g_bmSink ^= sum;
        sec = (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
        g_slBench.ramReadGBs = (sec > 0.0001) ? (((double)kBytes * kPasses) / 1e9) / sec : 0.0;
    }

    VirtualFree(a, 0, MEM_RELEASE);
    VirtualFree(b, 0, MEM_RELEASE);
    g_slBench.hasRam = 1;
}

static void SlRunDiskBench(void)
{
    char tmpDir[MAX_PATH], tmpFile[MAX_PATH];
    const DWORD kChunk = 1024 * 1024; /* 1 MB */
    const int kChunks = 64;           /* 64 MB */
    BYTE *buf = (BYTE *)VirtualAlloc(NULL, kChunk, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    LARGE_INTEGER freq, t0, t1;
    HANDLE hf;
    DWORD rw = 0;
    int i;
    double sec;

    if (!buf) return;
    if (InterlockedCompareExchange(&g_slBenchCancel, 0, 0) != 0) { VirtualFree(buf, 0, MEM_RELEASE); return; }
    memset(buf, 0x5A, kChunk);
    GetTempPathA((DWORD)sizeof(tmpDir), tmpDir);

    /* Stability check: require >= 512 MB free on %TEMP% drive before writing 64 MB */
    {
        ULARGE_INTEGER avail = {0};
        if (GetDiskFreeSpaceExA(tmpDir, &avail, NULL, NULL) && avail.QuadPart < 536870912ULL)
        {
            strcpy_s(g_slBench.phaseText, sizeof(g_slBench.phaseText), "Disk benchmark skipped: < 512 MB free space on TEMP drive.");
            VirtualFree(buf, 0, MEM_RELEASE);
            return;
        }
    }

    snprintf(tmpFile, sizeof(tmpFile), "%swinmon_bench_%lu.tmp", tmpDir, (unsigned long)GetCurrentProcessId());
    QueryPerformanceFrequency(&freq);

    strcpy_s(g_slBench.phaseText, sizeof(g_slBench.phaseText), "Running Disk Sequential Write (64 MB)...");
    if (g_hSlWnd) PostMessageA(g_hSlWnd, WM_SL_BM_UPDATE, 0, 0);

    hf = CreateFileA(tmpFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                     FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_WRITE_THROUGH, NULL);
    if (hf != INVALID_HANDLE_VALUE)
    {
        QueryPerformanceCounter(&t0);
        for (i = 0; i < kChunks; i++)
            WriteFile(hf, buf, kChunk, &rw, NULL);
        FlushFileBuffers(hf);
        QueryPerformanceCounter(&t1);
        CloseHandle(hf);
        sec = (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
        g_slBench.diskSeqWriteMBs = (sec > 0.001) ? ((double)kChunks / sec) : 0.0;
    }

    strcpy_s(g_slBench.phaseText, sizeof(g_slBench.phaseText), "Running Disk Sequential Read & Random 4K...");
    if (g_hSlWnd) PostMessageA(g_hSlWnd, WM_SL_BM_UPDATE, 0, 0);

    hf = CreateFileA(tmpFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                     FILE_FLAG_NO_BUFFERING, NULL);
    if (hf == INVALID_HANDLE_VALUE)
        hf = CreateFileA(tmpFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE)
    {
        QueryPerformanceCounter(&t0);
        for (i = 0; i < kChunks; i++)
            ReadFile(hf, buf, kChunk, &rw, NULL);
        QueryPerformanceCounter(&t1);
        sec = (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
        g_slBench.diskSeqReadMBs = (sec > 0.001) ? ((double)kChunks / sec) : 0.0;

        /* Random 4K reads (512 ops) */
        {
            const int kOps = 512;
            uint32_t rng = 0x12345678u;
            QueryPerformanceCounter(&t0);
            for (i = 0; i < kOps; i++)
            {
                LARGE_INTEGER pos;
                rng = rng * 1664525u + 1013904223u;
                pos.QuadPart = (LONGLONG)((rng % (uint32_t)(kChunks * 256)) * 4096u);
                SetFilePointerEx(hf, pos, NULL, FILE_BEGIN);
                ReadFile(hf, buf, 4096, &rw, NULL);
            }
            QueryPerformanceCounter(&t1);
            sec = (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
            g_slBench.diskRand4kIops = (sec > 0.0005) ? ((double)kOps / sec) : 0.0;
        }
        CloseHandle(hf);
    }

    DeleteFileA(tmpFile);
    VirtualFree(buf, 0, MEM_RELEASE);
    g_slBench.hasDisk = 1;
}

static DWORD WINAPI SlBenchWorkerThread(LPVOID lp)
{
    int mode = (int)(intptr_t)lp;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    if ((mode == 0 || mode == 1) && InterlockedCompareExchange(&g_slBenchCancel, 0, 0) == 0) SlRunCpuBench();
    if ((mode == 0 || mode == 2) && InterlockedCompareExchange(&g_slBenchCancel, 0, 0) == 0) SlRunRamBench();
    if ((mode == 0 || mode == 3) && InterlockedCompareExchange(&g_slBenchCancel, 0, 0) == 0) SlRunDiskBench();
    strcpy_s(g_slBench.phaseText, sizeof(g_slBench.phaseText),
             InterlockedCompareExchange(&g_slBenchCancel, 0, 0) ? "Benchmark cancelled." : "Benchmark complete.");
    g_slBench.running = 0;
    if (g_hSlWnd && IsWindow(g_hSlWnd))
        PostMessageA(g_hSlWnd, WM_SL_BM_DONE, 0, 0);
    return 0;
}

static void SlBenchDrawRow(HDC dc, int x, int y, int w, const char *label, double val, double maxRef, const char *unit, COLORREF col)
{
    int barX = x + 190;
    int barW = w - 330;
    double frac = (maxRef > 0.0) ? (val / maxRef) : 0.0;
    char valStr[64];
    if (barW < 80) barW = 80;
    if (frac > 1.0) frac = 1.0;
    if (frac < 0.0) frac = 0.0;

    SelectObject(dc, g_fontBody ? g_fontBody : hFontUI);
    SetTextColor(dc, g_ui.textSecondary);
    {
        RECT lr = {x, y, barX - 8, y + 24};
        DrawTextA(dc, label, -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    {
        RECT bg = {barX, y + 5, barX + barW, y + 19};
        RECT fg = {barX, y + 5, barX + (int)(barW * frac), y + 19};
        UiDrawRoundedRect(dc, bg, 5, g_ui.bgWindow, g_ui.border, 1);
        if (fg.right > fg.left + 2)
            UiDrawRoundedRect(dc, fg, 5, col, col, 0);
    }

    SelectObject(dc, g_fontSubheading ? g_fontSubheading : hFontUI);
    SetTextColor(dc, g_ui.textPrimary);
    snprintf(valStr, sizeof(valStr), "%.1f %s", val, unit);
    {
        RECT vr = {barX + barW + 10, y, x + w, y + 24};
        DrawTextA(dc, valStr, -1, &vr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
}

static LRESULT CALLBACK SlBenchCanvasProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC dc;
        int w, h;

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        dc = UiBackBufferBegin(&g_slBenchBB, paint, w, h);
        if (!dc) dc = paint;

        UiDrawRoundedRect(dc, rc, 10, g_ui.bgCard, g_ui.border, 1);
        SetBkMode(dc, TRANSPARENT);

        SelectObject(dc, g_fontHeading ? g_fontHeading : hFontUI);
        SetTextColor(dc, g_ui.textPrimary);
        {
            RECT hdr = {18, 14, w - 18, 40};
            DrawTextA(dc, "Hardware Benchmark Scorecard", -1, &hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }

        {
            char tele[160];
            RECT tr = {18, 42, w - 18, 62};
            snprintf(tele, sizeof(tele),
                     "Live Telemetry:  CPU %.1f%% @ %.0f MHz   |   Temp %.1f C   |   RAM %.0f%%   |   Logical Cores: %d",
                     ultimoCpuPercent, ultimoCpuFreqMHz, ObterTemperaturaMaxima(), ultimoRamPercent, numProcessadores);
            SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, tele, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }

        if (!g_slBench.hasCpu && !g_slBench.hasRam && !g_slBench.hasDisk)
        {
            RECT empty = {20, 120, w - 20, 180};
            SelectObject(dc, g_fontBody ? g_fontBody : hFontUI);
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, g_slBench.running ? g_slBench.phaseText : "Click 'Run Full Suite' or choose CPU / RAM / Disk benchmark above.",
                      -1, &empty, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        else
        {
            int y = 78;
            if (g_slBench.hasCpu)
            {
                SlBenchDrawRow(dc, 18, y, w - 36, "CPU Single-Core", g_slBench.cpuSinglePts, 10000.0, "pts", RGB(59, 130, 246)); y += 34;
                SlBenchDrawRow(dc, 18, y, w - 36, "CPU Multi-Core",  g_slBench.cpuMultiPts,  80000.0, "pts", RGB(99, 102, 241)); y += 42;
            }
            if (g_slBench.hasRam)
            {
                SlBenchDrawRow(dc, 18, y, w - 36, "RAM Seq Write", g_slBench.ramWriteGBs, 60.0, "GB/s", RGB(167, 139, 250)); y += 34;
                SlBenchDrawRow(dc, 18, y, w - 36, "RAM Seq Read",  g_slBench.ramReadGBs,  60.0, "GB/s", RGB(139, 92, 246));  y += 34;
                SlBenchDrawRow(dc, 18, y, w - 36, "RAM Memory Copy", g_slBench.ramCopyGBs, 60.0, "GB/s", RGB(192, 132, 252)); y += 42;
            }
            if (g_slBench.hasDisk)
            {
                SlBenchDrawRow(dc, 18, y, w - 36, "Disk Seq Write", g_slBench.diskSeqWriteMBs, 3500.0, "MB/s", RGB(251, 146, 60)); y += 34;
                SlBenchDrawRow(dc, 18, y, w - 36, "Disk Seq Read",  g_slBench.diskSeqReadMBs,  5000.0, "MB/s", RGB(56, 189, 248)); y += 34;
                SlBenchDrawRow(dc, 18, y, w - 36, "Disk Random 4K", g_slBench.diskRand4kIops,  80000.0, "IOPS", RGB(16, 185, 129));
            }
        }

        if (dc != paint) BitBlt(paint, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static void SlExportBenchScorecard(HWND owner)
{
    char fname[96], path[MAX_PATH], msg[MAX_PATH + 80];
    SYSTEMTIME st;
    FILE *f = NULL;
    GetLocalTime(&st);
    snprintf(fname, sizeof(fname), "winmon_benchmark_%04u%02u%02u_%02u%02u%02u.txt",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(fname, path, sizeof(path));
    if (fopen_s(&f, path, "w") != 0 || !f) return;
    fprintf(f, "=== WinMon v9.0 Hardware Benchmark Scorecard ===\n");
    fprintf(f, "Date: %04u-%02u-%02u %02u:%02u:%02u | Cores: %d\n\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, numProcessadores);
    if (g_slBench.hasCpu)
        fprintf(f, "CPU Single-Core: %.1f pts (%.2f GOPS)\nCPU Multi-Core : %.1f pts (%.2f GOPS)\n\n",
                g_slBench.cpuSinglePts, g_slBench.cpuSingleGops, g_slBench.cpuMultiPts, g_slBench.cpuMultiGops);
    if (g_slBench.hasRam)
        fprintf(f, "RAM Write: %.2f GB/s\nRAM Read : %.2f GB/s\nRAM Copy : %.2f GB/s\n\n",
                g_slBench.ramWriteGBs, g_slBench.ramReadGBs, g_slBench.ramCopyGBs);
    if (g_slBench.hasDisk)
        fprintf(f, "Disk Seq Write: %.1f MB/s\nDisk Seq Read : %.1f MB/s\nDisk Rand 4K  : %.0f IOPS\n",
                g_slBench.diskSeqWriteMBs, g_slBench.diskSeqReadMBs, g_slBench.diskRand4kIops);
    fclose(f);
    snprintf(msg, sizeof(msg), "Benchmark scorecard exported to:\n%s", path);
    MessageBoxA(owner, msg, "SysLab Benchmark", MB_OK | MB_ICONINFORMATION);
}

/* ------------------------------------------------------------------------- */
/* SysLab Main Window Layout & Tab Visibility                                */
/* ------------------------------------------------------------------------- */

static void SlShowTab(int tab)
{
    int i;
    g_slTab = tab;
    for (i = 0; i < SL_TAB_COUNT; i++)
        if (g_hSlTabBtns[i]) InvalidateRect(g_hSlTabBtns[i], NULL, FALSE);

    /* Tab 0 */
    ShowWindow(g_hSlHealthCanvas, tab == 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlAnomLv,       tab == 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlHClear,       tab == 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlHExport,      tab == 0 ? SW_SHOW : SW_HIDE);

    /* Tab 1 */
    ShowWindow(g_hSlStLv, tab == 1 ? SW_SHOW : SW_HIDE);
    for (i = 0; i < 5; i++) ShowWindow(g_hSlStBtns[i], tab == 1 ? SW_SHOW : SW_HIDE);

    /* Tab 2 */
    ShowWindow(g_hSlEvLog,    tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlEvFilter, tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlEvSearch, tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlEvLoad,   tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlEvCsv,    tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlEvLv,     tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlEvDetail, tab == 2 ? SW_SHOW : SW_HIDE);

    /* Tab 3 */
    ShowWindow(g_hSlTmPath,     tab == 3 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlTmScan,     tab == 3 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlTmStop,     tab == 3 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlTmUp,       tab == 3 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlTmExplorer, tab == 3 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlTmStatus,   tab == 3 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlTmCanvas,   tab == 3 ? SW_SHOW : SW_HIDE);

    /* Tab 4 */
    for (i = 0; i < 6; i++) ShowWindow(g_hSlBmBtns[i], tab == 4 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlBmStatus, tab == 4 ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hSlBmCanvas, tab == 4 ? SW_SHOW : SW_HIDE);

    if (tab == 0) { SlRefreshAnomaliesLv(1); InvalidateRect(g_hSlHealthCanvas, NULL, FALSE); }
    if (tab == 1 && g_slStartupCount == 0) SlRefreshStartup();
    if (tab == 2 && g_slEventCount == 0)   SlLoadEventLog();
}

static void SlLayout(HWND hwnd)
{
    RECT rc;
    int w, h, i, tx = 14, top = 54;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 600) w = 600;
    if (h < 420) h = 420;

    {
        int bw = (w - 28 - (SL_TAB_COUNT - 1) * 6) / SL_TAB_COUNT;
        for (i = 0; i < SL_TAB_COUNT; i++)
        {
            if (g_hSlTabBtns[i]) MoveWindow(g_hSlTabBtns[i], tx, 12, bw, 32, TRUE);
            tx += bw + 6;
        }
    }

    /* Tab 0: Health */
    MoveWindow(g_hSlHealthCanvas, 14, top, w - 28, 206, TRUE);
    MoveWindow(g_hSlHClear,       14, top + 214, 130, 28, TRUE);
    MoveWindow(g_hSlHExport,     152, top + 214, 210, 28, TRUE);
    MoveWindow(g_hSlAnomLv,       14, top + 250, w - 28, h - (top + 250) - 14, TRUE);

    /* Tab 1: Startup */
    {
        int bx = 14;
        const int widths[5] = {96, 154, 124, 138, 120};
        for (i = 0; i < 5; i++) { MoveWindow(g_hSlStBtns[i], bx, top, widths[i], 28, TRUE); bx += widths[i] + 8; }
        MoveWindow(g_hSlStLv, 14, top + 36, w - 28, h - (top + 36) - 14, TRUE);
    }

    /* Tab 2: Events */
    MoveWindow(g_hSlEvLog,    14, top, 120, 160, TRUE);
    MoveWindow(g_hSlEvFilter, 142, top, 180, 180, TRUE);
    MoveWindow(g_hSlEvSearch, 330, top, 180, 26, TRUE);
    MoveWindow(g_hSlEvLoad,   518, top, 96, 26, TRUE);
    MoveWindow(g_hSlEvCsv,    622, top, 110, 26, TRUE);
    MoveWindow(g_hSlEvLv,     14, top + 34, w - 28, h - (top + 34) - 86, TRUE);
    MoveWindow(g_hSlEvDetail, 14, h - 78, w - 28, 64, TRUE);

    /* Tab 3: Treemap */
    MoveWindow(g_hSlTmPath,     14, top, w - 418, 26, TRUE);
    MoveWindow(g_hSlTmScan,     w - 396, top, 84, 26, TRUE);
    MoveWindow(g_hSlTmStop,     w - 306, top, 74, 26, TRUE);
    MoveWindow(g_hSlTmUp,       w - 226, top, 94, 26, TRUE);
    MoveWindow(g_hSlTmExplorer, w - 126, top, 112, 26, TRUE);
    MoveWindow(g_hSlTmStatus,   14, top + 32, w - 28, 20, TRUE);
    MoveWindow(g_hSlTmCanvas,   14, top + 56, w - 28, h - (top + 56) - 14, TRUE);

    /* Tab 4: Benchmarks */
    {
        int bx = 14;
        const int widths[6] = {126, 98, 98, 98, 76, 134};
        for (i = 0; i < 6; i++) { MoveWindow(g_hSlBmBtns[i], bx, top, widths[i], 28, TRUE); bx += widths[i] + 8; }
        MoveWindow(g_hSlBmStatus, 14, top + 34, w - 28, 20, TRUE);
        MoveWindow(g_hSlBmCanvas, 14, top + 58, w - 28, h - (top + 58) - 14, TRUE);
    }
}

static LRESULT CALLBACK SlWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandleA(NULL);
        LVCOLUMNA col;
        int i;
        const char *tabNames[SL_TAB_COUNT] = {
            "Health & Anomalies", "Startup Manager", "Event Forensics", "Disk Treemap", "Benchmark Lab"
        };

        for (i = 0; i < SL_TAB_COUNT; i++)
        {
            g_hSlTabBtns[i] = CreateWindowExA(0, "BUTTON", tabNames[i],
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                0, 0, 120, 32, hwnd, (HMENU)(UINT_PTR)(IDC_SL_TAB_0 + i), hi, NULL);
            UiEnableHoverButton(g_hSlTabBtns[i]);
        }

        /* Tab 0 */
        g_hSlHealthCanvas = CreateWindowExA(0, SL_HEALTH_CLS, "", WS_CHILD | WS_VISIBLE, 0, 0, 400, 200, hwnd, NULL, hi, NULL);
        g_hSlHClear  = CreateWindowExA(0, "BUTTON", "Clear Anomalies", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 130, 28, hwnd, (HMENU)IDC_SL_H_CLEAR, hi, NULL);
        g_hSlHExport = CreateWindowExA(0, "BUTTON", "Export HTML Diagnostic Report", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 210, 28, hwnd, (HMENU)IDC_SL_H_EXPORT, hi, NULL);
        UiEnableHoverButton(g_hSlHClear);
        UiEnableHoverButton(g_hSlHExport);
        g_hSlAnomLv = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "", WS_CHILD | LVS_REPORT | LVS_SINGLESEL, 0, 0, 400, 200, hwnd, (HMENU)IDC_SL_H_ANOM_LV, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hSlAnomLv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
        {
            const struct { const char *t; int w; } kC[7] = {
                {"Time", 78}, {"Sev", 56}, {"Metric", 90}, {"Value", 72}, {"Baseline", 76}, {"Z-Score", 86}, {"Culprit Process", 260}
            };
            ZeroMemory(&col, sizeof(col)); col.mask = LVCF_TEXT | LVCF_WIDTH;
            for (i = 0; i < 7; i++) { col.pszText = (LPSTR)kC[i].t; col.cx = kC[i].w; ListView_InsertColumn(g_hSlAnomLv, i, &col); }
        }
        UiApplyListViewTheme(g_hSlAnomLv);

        /* Tab 1 */
        {
            const struct { int id; const char *t; } kB[5] = {
                {IDC_SL_ST_REFRESH, "Refresh"}, {IDC_SL_ST_TOGGLE, "Enable / Disable"},
                {IDC_SL_ST_OPEN, "Open Location"}, {IDC_SL_ST_VERIFY, "Verify Signature"}, {IDC_SL_ST_COPY, "Copy Command"}
            };
            for (i = 0; i < 5; i++)
            {
                g_hSlStBtns[i] = CreateWindowExA(0, "BUTTON", kB[i].t, WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 110, 28, hwnd, (HMENU)(UINT_PTR)kB[i].id, hi, NULL);
                UiEnableHoverButton(g_hSlStBtns[i]);
            }
        }
        g_hSlStLv = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "", WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 0, 0, 400, 300, hwnd, (HMENU)IDC_SL_ST_LV, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hSlStLv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
        {
            const struct { const char *t; int w; } kC[5] = {
                {"State", 74}, {"Entry Name", 170}, {"Location", 136}, {"File", 64}, {"Command / Path", 420}
            };
            ZeroMemory(&col, sizeof(col)); col.mask = LVCF_TEXT | LVCF_WIDTH;
            for (i = 0; i < 5; i++) { col.pszText = (LPSTR)kC[i].t; col.cx = kC[i].w; ListView_InsertColumn(g_hSlStLv, i, &col); }
        }
        UiApplyListViewTheme(g_hSlStLv);

        /* Tab 2 */
        g_hSlEvLog = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 120, 120, hwnd, (HMENU)IDC_SL_EV_LOG, hi, NULL);
        SendMessageA(g_hSlEvLog, CB_ADDSTRING, 0, (LPARAM)"System");
        SendMessageA(g_hSlEvLog, CB_ADDSTRING, 0, (LPARAM)"Application");
        SendMessageA(g_hSlEvLog, CB_SETCURSEL, 0, 0);

        g_hSlEvFilter = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 180, 140, hwnd, (HMENU)IDC_SL_EV_FILTER, hi, NULL);
        SendMessageA(g_hSlEvFilter, CB_ADDSTRING, 0, (LPARAM)"Errors & Critical");
        SendMessageA(g_hSlEvFilter, CB_ADDSTRING, 0, (LPARAM)"BSOD / Crashes");
        SendMessageA(g_hSlEvFilter, CB_ADDSTRING, 0, (LPARAM)"Warnings & Errors");
        SendMessageA(g_hSlEvFilter, CB_ADDSTRING, 0, (LPARAM)"All Events");
        SendMessageA(g_hSlEvFilter, CB_SETCURSEL, 0, 0);

        g_hSlEvSearch = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 180, 26, hwnd, (HMENU)IDC_SL_EV_SEARCH, hi, NULL);
        SendMessageW(g_hSlEvSearch, 0x1501, TRUE, (LPARAM)L"Filter source / ID / text...");
        g_hSlEvLoad = CreateWindowExA(0, "BUTTON", "Load Log", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 96, 26, hwnd, (HMENU)IDC_SL_EV_LOAD, hi, NULL);
        g_hSlEvCsv  = CreateWindowExA(0, "BUTTON", "Export CSV", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 110, 26, hwnd, (HMENU)IDC_SL_EV_CSV, hi, NULL);
        UiEnableHoverButton(g_hSlEvLoad);
        UiEnableHoverButton(g_hSlEvCsv);

        g_hSlEvLv = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "", WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 0, 0, 400, 260, hwnd, (HMENU)IDC_SL_EV_LV, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hSlEvLv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
        {
            const struct { const char *t; int w; } kC[5] = {
                {"Time", 112}, {"Level", 66}, {"Event ID", 68}, {"Source", 160}, {"Summary / Message", 440}
            };
            ZeroMemory(&col, sizeof(col)); col.mask = LVCF_TEXT | LVCF_WIDTH;
            for (i = 0; i < 5; i++) { col.pszText = (LPSTR)kC[i].t; col.cx = kC[i].w; ListView_InsertColumn(g_hSlEvLv, i, &col); }
        }
        UiApplyListViewTheme(g_hSlEvLv);

        g_hSlEvDetail = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | ES_MULTILINE | ES_READONLY | WS_VSCROLL, 0, 0, 400, 64, hwnd, (HMENU)IDC_SL_EV_DETAIL, hi, NULL);

        /* Tab 3: Treemap */
        g_hSlTmPath     = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", g_slTmScanTarget, WS_CHILD | ES_AUTOHSCROLL, 0, 0, 300, 26, hwnd, (HMENU)IDC_SL_TM_PATH, hi, NULL);
        g_hSlTmScan     = CreateWindowExA(0, "BUTTON", "Scan", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 84, 26, hwnd, (HMENU)IDC_SL_TM_SCAN, hi, NULL);
        g_hSlTmStop     = CreateWindowExA(0, "BUTTON", "Stop", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 74, 26, hwnd, (HMENU)IDC_SL_TM_STOP, hi, NULL);
        g_hSlTmUp       = CreateWindowExA(0, "BUTTON", "Up Folder", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 94, 26, hwnd, (HMENU)IDC_SL_TM_UP, hi, NULL);
        g_hSlTmExplorer = CreateWindowExA(0, "BUTTON", "Open Folder", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 112, 26, hwnd, (HMENU)IDC_SL_TM_EXPLORER, hi, NULL);
        UiEnableHoverButton(g_hSlTmScan);
        UiEnableHoverButton(g_hSlTmStop);
        UiEnableHoverButton(g_hSlTmUp);
        UiEnableHoverButton(g_hSlTmExplorer);
        g_hSlTmStatus = CreateWindowExA(0, "STATIC", "Ready — enter any drive or folder and click Scan.", WS_CHILD | SS_LEFT | SS_CENTERIMAGE, 0, 0, 400, 20, hwnd, (HMENU)IDC_SL_TM_STATUS, hi, NULL);
        g_hSlTmCanvas = CreateWindowExA(0, SL_TREEMAP_CLS, "", WS_CHILD, 0, 0, 400, 300, hwnd, NULL, hi, NULL);

        /* Tab 4: Benchmarks */
        {
            const struct { int id; const char *t; } kB[6] = {
                {IDC_SL_BM_RUN_ALL, "Run Full Suite"}, {IDC_SL_BM_RUN_CPU, "CPU Bench"},
                {IDC_SL_BM_RUN_RAM, "RAM Bench"}, {IDC_SL_BM_RUN_DISK, "Disk Bench"},
                {IDC_SL_BM_STOP, "Stop"}, {IDC_SL_BM_EXPORT, "Export Scorecard"}
            };
            for (i = 0; i < 6; i++)
            {
                g_hSlBmBtns[i] = CreateWindowExA(0, "BUTTON", kB[i].t, WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 110, 28, hwnd, (HMENU)(UINT_PTR)kB[i].id, hi, NULL);
                UiEnableHoverButton(g_hSlBmBtns[i]);
            }
        }
        g_hSlBmStatus = CreateWindowExA(0, "STATIC", "Ready to benchmark CPU, RAM bandwidth & Disk 4K I/O.", WS_CHILD | SS_LEFT | SS_CENTERIMAGE, 0, 0, 400, 20, hwnd, (HMENU)IDC_SL_BM_STATUS, hi, NULL);
        g_hSlBmCanvas = CreateWindowExA(0, SL_BENCH_CLS, "", WS_CHILD, 0, 0, 400, 300, hwnd, NULL, hi, NULL);

        {
            HWND c = GetWindow(hwnd, GW_CHILD);
            while (c)
            {
                if (hFontUI) SendMessageA(c, WM_SETFONT, (WPARAM)hFontUI, TRUE);
                c = GetWindow(c, GW_HWNDNEXT);
            }
        }

        UiApplyWindowFrame(hwnd);
        SlLayout(hwnd);
        SlShowTab(g_slTab);
        SetTimer(hwnd, TIMER_SL_UI, 1000, NULL);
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

    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wParam, g_ui.bgInput);
        SetTextColor((HDC)wParam, g_ui.textPrimary);
        return (LRESULT)(g_brInput ? g_brInput : GetStockObject(NULL_BRUSH));

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int isAccent = (dis->CtlID >= IDC_SL_TAB_0 && dis->CtlID <= IDC_SL_TAB_4 &&
                            (int)(dis->CtlID - IDC_SL_TAB_0) == g_slTab) ||
                           (dis->CtlID == IDC_SL_BM_RUN_ALL) ||
                           (dis->CtlID == IDC_SL_TM_SCAN) ||
                           (dis->CtlID == IDC_SL_H_EXPORT);
            UiDrawToolbarButton(dis, isAccent);
            return TRUE;
        }
        break;
    }

    case WM_SIZE:
        SlLayout(hwnd);
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_SL_UI)
        {
            if (g_slTab == 0)
            {
                InvalidateRect(g_hSlHealthCanvas, NULL, FALSE);
                SlRefreshAnomaliesLv(0);
            }
            else if (g_slTab == 4)
            {
                InvalidateRect(g_hSlBmCanvas, NULL, FALSE);
            }
        }
        return 0;

    case WM_NOTIFY:
    {
        NMHDR *hdr = (NMHDR *)lParam;
        if (hdr && hdr->hwndFrom == g_hSlEvLv && hdr->code == LVN_ITEMCHANGED)
        {
            NMLISTVIEW *pnm = (NMLISTVIEW *)lParam;
            if ((pnm->uNewState & LVIS_SELECTED) && pnm->iItem >= 0 && pnm->iItem < g_slEventCount)
            {
                char det[512];
                SlEventItem *e = &g_slEvents[pnm->iItem];
                snprintf(det, sizeof(det), "[%s] %s | Event ID %lu | Source: %s\r\n%s",
                         e->timeStr, e->level, (unsigned long)e->eventId, e->source, e->message);
                SetWindowTextA(g_hSlEvDetail, det);
            }
        }
        break;
    }

    case WM_SL_TM_PROGRESS:
        if (g_hSlTmStatus)
        {
            char sz[32], txt[160];
            SlFormatBytes(g_slTmBytesScanned, sz, sizeof(sz));
            snprintf(txt, sizeof(txt), "Scanning... %ld files (%s)",
                     (long)InterlockedCompareExchange(&g_slTmFilesScanned, 0, 0), sz);
            SetWindowTextA(g_hSlTmStatus, txt);
        }
        return 0;

    case WM_SL_TM_DONE:
    {
        SlTmNode *newRoot = (SlTmNode *)lParam;
        if (g_slTmThread) { CloseHandle(g_slTmThread); g_slTmThread = NULL; }
        SlTmFreeTree(g_slTmRoot);
        g_slTmRoot = newRoot;
        g_slTmView = newRoot;
        SlTmRebuildTiles();
        if (g_hSlTmStatus && newRoot)
        {
            char sz[32], txt[384];
            SlFormatBytes(newRoot->size, sz, sizeof(sz));
            snprintf(txt, sizeof(txt), "Done: %.220s — Total %s (%ld files scanned). Click a folder tile to drill down.",
                     newRoot->fullPath, sz, (long)g_slTmFilesScanned);
            SetWindowTextA(g_hSlTmStatus, txt);
        }
        InvalidateRect(g_hSlTmCanvas, NULL, FALSE);
        return 0;
    }

    case WM_SL_BM_UPDATE:
        if (g_hSlBmStatus) SetWindowTextA(g_hSlBmStatus, g_slBench.phaseText);
        if (g_hSlBmCanvas) InvalidateRect(g_hSlBmCanvas, NULL, FALSE);
        return 0;

    case WM_SL_BM_DONE:
        if (g_slBenchThread) { CloseHandle(g_slBenchThread); g_slBenchThread = NULL; }
        if (g_hSlBmStatus) SetWindowTextA(g_hSlBmStatus, g_slBench.phaseText);
        if (g_hSlBmCanvas) InvalidateRect(g_hSlBmCanvas, NULL, FALSE);
        return 0;

    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        if (id >= IDC_SL_TAB_0 && id <= IDC_SL_TAB_4)
        {
            SlShowTab(id - IDC_SL_TAB_0);
            return 0;
        }
        if (id == IDC_SL_H_CLEAR)
        {
            HealthEngine_ClearAnomalies();
            SlRefreshAnomaliesLv(1);
            return 0;
        }
        if (id == IDC_SL_H_EXPORT)
        {
            SysLab_ExportHealthReport(hwnd);
            return 0;
        }
        if (id == IDC_SL_ST_REFRESH) { SlRefreshStartup(); return 0; }
        if (id == IDC_SL_ST_TOGGLE)  { SlToggleStartupSelected(hwnd); return 0; }
        if (id == IDC_SL_ST_OPEN || id == IDC_SL_ST_VERIFY || id == IDC_SL_ST_COPY)
        {
            int sel = g_hSlStLv ? ListView_GetNextItem(g_hSlStLv, -1, LVNI_SELECTED) : -1;
            if (sel >= 0 && sel < g_slStartupCount)
            {
                SlStartupItem *it = &g_slStartup[sel];
                if (id == IDC_SL_ST_COPY)
                    CopiarTextoClipboard(hwnd, it->command);
                else if (id == IDC_SL_ST_OPEN && it->exePath[0])
                {
                    char arg[MAX_PATH + 32];
                    snprintf(arg, sizeof(arg), "/select,\"%s\"", it->exePath);
                    ShellExecuteA(hwnd, "open", "explorer.exe", arg, NULL, SW_SHOWNORMAL);
                }
                else if (id == IDC_SL_ST_VERIFY)
                {
                    SecurityInspector_Open(hwnd, 1, 0, it->exePath[0] ? it->exePath : it->name);
                }
            }
            return 0;
        }
        if (id == IDC_SL_EV_LOAD) { SlLoadEventLog(); return 0; }
        if (id == IDC_SL_EV_CSV)  { SlExportEventsCsv(hwnd); return 0; }
        if (id == IDC_SL_TM_SCAN)
        {
            if (InterlockedCompareExchange(&g_slTmRunning, 1, 0) == 0)
            {
                InterlockedExchange(&g_slTmCancel, 0);
                if (g_hSlTmPath) GetWindowTextA(g_hSlTmPath, g_slTmScanTarget, (int)sizeof(g_slTmScanTarget));
                if (!g_slTmScanTarget[0]) strcpy_s(g_slTmScanTarget, sizeof(g_slTmScanTarget), "C:\\Users");
                if (g_hSlTmStatus) SetWindowTextA(g_hSlTmStatus, "Starting directory scan...");
                g_slTmThread = CreateThread(NULL, 0, SlTmWorkerThread, NULL, 0, NULL);
                InvalidateRect(g_hSlTmCanvas, NULL, FALSE);
            }
            return 0;
        }
        if (id == IDC_SL_TM_STOP)
        {
            InterlockedExchange(&g_slTmCancel, 1);
            return 0;
        }
        if (id == IDC_SL_TM_UP)
        {
            if (g_slTmView && g_slTmView->parent)
            {
                g_slTmView = g_slTmView->parent;
                if (g_hSlTmPath) SetWindowTextA(g_hSlTmPath, g_slTmView->fullPath);
                SlTmRebuildTiles();
                InvalidateRect(g_hSlTmCanvas, NULL, FALSE);
            }
            return 0;
        }
        if (id == IDC_SL_TM_EXPLORER)
        {
            char p[MAX_PATH] = {0};
            if (g_hSlTmPath) GetWindowTextA(g_hSlTmPath, p, (int)sizeof(p));
            if (p[0]) ShellExecuteA(hwnd, "open", "explorer.exe", p, NULL, SW_SHOWNORMAL);
            return 0;
        }
        if (id == IDC_SL_BM_RUN_ALL || id == IDC_SL_BM_RUN_CPU || id == IDC_SL_BM_RUN_RAM || id == IDC_SL_BM_RUN_DISK)
        {
            if (g_slBench.running) return 0;
            if (MessageBoxA(hwnd,
                            "Start hardware benchmark?\n\n"
                            "- Runs at Below Normal priority (reserving 1 core) so Windows stays responsive.\n"
                            "- Disk benchmark temporarily writes & deletes a 64 MB file in %TEMP%.\n"
                            "- You can click 'Stop' at any time.",
                            "WinMon SysLab — Confirm Benchmark",
                            MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 0;
            InterlockedExchange(&g_slBenchCancel, 0);
            g_slBench.running = 1;
            g_slBench.mode = (id == IDC_SL_BM_RUN_CPU) ? 1 : (id == IDC_SL_BM_RUN_RAM) ? 2 : (id == IDC_SL_BM_RUN_DISK) ? 3 : 0;
            g_slBenchThread = CreateThread(NULL, 0, SlBenchWorkerThread, (LPVOID)(intptr_t)g_slBench.mode, 0, NULL);
            return 0;
        }
        if (id == IDC_SL_BM_STOP)
        {
            InterlockedExchange(&g_slBenchCancel, 1);
            if (g_hSlBmStatus) SetWindowTextA(g_hSlBmStatus, "Stopping benchmark...");
            return 0;
        }
        if (id == IDC_SL_BM_EXPORT)
        {
            SlExportBenchScorecard(hwnd);
            return 0;
        }
        break;
    }

    case WM_CLOSE:
        KillTimer(hwnd, TIMER_SL_UI);
        InterlockedExchange(&g_slTmCancel, 1);
        InterlockedExchange(&g_slBenchCancel, 1);
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g_hSlWnd = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void SysLab_Open(HWND hwndParent, int initialTab)
{
    WNDCLASSEXA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);

    if (initialTab < 0 || initialTab >= SL_TAB_COUNT) initialTab = 0;

    if (g_hSlWnd && IsWindow(g_hSlWnd))
    {
        SlShowTab(initialTab);
        ShowWindow(g_hSlWnd, SW_RESTORE);
        SetForegroundWindow(g_hSlWnd);
        return;
    }

    g_slTab = initialTab;

    if (!GetClassInfoExA(hi, SL_HEALTH_CLS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SlHealthCanvasProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = SL_HEALTH_CLS;
        RegisterClassExA(&wc);
    }
    if (!GetClassInfoExA(hi, SL_TREEMAP_CLS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SlTmCanvasProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = SL_TREEMAP_CLS;
        RegisterClassExA(&wc);
    }
    if (!GetClassInfoExA(hi, SL_BENCH_CLS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SlBenchCanvasProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = SL_BENCH_CLS;
        RegisterClassExA(&wc);
    }
    if (!GetClassInfoExA(hi, SL_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SlWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(101));
        wc.lpszClassName = SL_WND_CLASS;
        RegisterClassExA(&wc);
    }

    g_hSlWnd = CreateWindowExA(
        0, SL_WND_CLASS, "WinMon SysLab — Health, Startup, Events, Treemap & Benchmarks",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 980, 640,
        hwndParent, NULL, hi, NULL);
}

void SysLab_Cleanup(void)
{
    InterlockedExchange(&g_slTmCancel, 1);
    InterlockedExchange(&g_slBenchCancel, 1);
    if (g_hSlWnd && IsWindow(g_hSlWnd))
        DestroyWindow(g_hSlWnd);
    g_hSlWnd = NULL;
    if (g_slTmThread)
    {
        WaitForSingleObject(g_slTmThread, 1500);
        CloseHandle(g_slTmThread);
        g_slTmThread = NULL;
    }
    if (g_slBenchThread)
    {
        WaitForSingleObject(g_slBenchThread, 1500);
        CloseHandle(g_slBenchThread);
        g_slBenchThread = NULL;
    }
    SlTmFreeTree(g_slTmRoot);
    g_slTmRoot = NULL;
    g_slTmView = NULL;
    UiBackBufferFree(&g_slHealthBB);
    UiBackBufferFree(&g_slTmBB);
    UiBackBufferFree(&g_slBenchBB);
}
