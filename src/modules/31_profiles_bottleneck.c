#include "../exocet.h"

/* ========================================================================= */
/* 31_profiles_bottleneck.c                                                  */
/*   EXOCET: Smart Workload Profiles & Bottleneck Lab (Ctrl+B)               */
/*   - Workload Profiles: Balanced / Game Mode / Creator / Silent            */
/*   - Foreground app & fullscreen auto-detection (safe-by-default opt-in)   */
/*   - Live 5-Axis GDI Bottleneck Radar Chart (CPU/RAM/GPU/Disk/Net)         */
/*   - Bottleneck Verdict Engine + Actionable Tuning Recommendations         */
/*   - Per-App Live Session Profiler & Scorecard Export                      */
/* ========================================================================= */

#define PL_WND_CLASS        "ExocetProfilesLabClass"

#define PL_PROF_BALANCED    0
#define PL_PROF_GAME        1
#define PL_PROF_CREATOR     2
#define PL_PROF_SILENT      3
#define PL_PROF_COUNT       4

#define IDC_PL_PROF0        9400
#define IDC_PL_PROF1        9401
#define IDC_PL_PROF2        9402
#define IDC_PL_PROF3        9403
#define IDC_PL_AUTOSWITCH   9410
#define IDC_PL_PIN_APP      9411
#define IDC_PL_RESET_PROF   9412
#define IDC_PL_EXPORT_SC    9413

static const char *kPlProfileNames[PL_PROF_COUNT] = {
    "Balanced", "Game Mode", "Creator", "Silent / Eco"
};

static const char *kPlGameApps[] = {
    "cs2.exe", "valorant.exe", "eldenring.exe", "cyberpunk2077.exe",
    "fortniteclient-win64-shipping.exe", "gta5.exe", "r5apex.exe",
    "dota2.exe", "league of legends.exe", "minecraft.exe", "overwatch.exe"
};

static const char *kPlCreatorApps[] = {
    "blender.exe", "obs64.exe", "premiere.exe", "afterfx.exe",
    "resolve.exe", "photoshop.exe", "handbrake.exe", "ffmpeg.exe",
    "unity.exe", "unrealeditor.exe", "code.exe", "devenv.exe"
};

static int g_plActiveProfile = PL_PROF_BALANCED;
static int g_plAutoSwitch = 0; /* Safe-by-default OFF until user confirms */
static char g_plFgExe[64] = "Idle";
static int g_plFgFullscreen = 0;

/* Bottleneck state */
static double g_plAxes[5] = {0}; /* 0=CPU, 1=RAM, 2=GPU, 3=Disk, 4=Net/Lat */
static char g_plVerdict[64] = "Balanced";
static char g_plAdvice[220] = "All subsystems are operating within healthy headroom.";
static int g_plSeverity = 0; /* 0=OK, 1=WARN, 2=CRIT */

/* Per-App Session Profiler */
typedef struct
{
    char targetExe[64];
    int pinned;
    ULONGLONG startTick;
    int samples;
    double sumCpu, peakCpu;
    double sumRamMB, peakRamMB;
    double totalDiskMB;
    double totalNetMB;
} PlAppSession;

static PlAppSession g_plSess = {0};

static HWND g_hPlWnd = NULL;
static HWND g_hPlProfBtn[PL_PROF_COUNT] = {NULL};
static HWND g_hPlAutoChk = NULL;
static UiBackBuffer g_plBB = {0};

static void PlDetectForegroundApp(char *outExe, size_t outSz, int *outFull)
{
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    HANDLE hProc = NULL;
    RECT wr, mr;
    HMONITOR hMon;
    MONITORINFO mi;

    outExe[0] = '\0';
    *outFull = 0;
    if (!fg) return;

    GetWindowThreadProcessId(fg, &pid);
    if (pid > 4)
    {
        hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (hProc)
        {
            char fullPath[MAX_PATH] = {0};
            DWORD sz = (DWORD)sizeof(fullPath);
            if (QueryFullProcessImageNameA(hProc, 0, fullPath, &sz))
            {
                const char *slash = strrchr(fullPath, '\\');
                strncpy_s(outExe, outSz, slash ? (slash + 1) : fullPath, _TRUNCATE);
            }
            CloseHandle(hProc);
        }
    }

    if (GetWindowRect(fg, &wr))
    {
        hMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
        ZeroMemory(&mi, sizeof(mi));
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoA(hMon, &mi))
        {
            mr = mi.rcMonitor;
            if (wr.left <= mr.left && wr.top <= mr.top &&
                wr.right >= mr.right && wr.bottom >= mr.bottom &&
                _stricmp(outExe, "explorer.exe") != 0 &&
                _stricmp(outExe, "EXOCET.exe") != 0)
            {
                *outFull = 1;
            }
        }
    }
}

static int PlMatchesList(const char *exe, const char **list, int count)
{
    int i;
    if (!exe || !exe[0]) return 0;
    for (i = 0; i < count; i++)
        if (_stricmp(exe, list[i]) == 0) return 1;
    return 0;
}

static void PlEvaluateBottleneck(void)
{
    double cpu = ultimoCpuPercent;
    double ram = ultimoRamPercent;
    double gpu = ultimoGpuPercent;
    double diskMBs = (ultimoDiskRead + ultimoDiskWrite) / 1048576.0;
    double diskScore = (diskMBs / 250.0) * 100.0;
    double netMBs = (ultimoNetDown + ultimoNetUp) / 1048576.0;
    double netScore = (netMBs / 60.0) * 100.0;
    double temp = ObterTemperaturaMaxima();
    double vramPct = (g_vramTotalMB > 100.0 && ultimaVramUsadaMB > 0.0)
                         ? (ultimaVramUsadaMB * 100.0 / g_vramTotalMB) : 0.0;

    if (diskScore > 100.0) diskScore = 100.0;
    if (netScore > 100.0) netScore = 100.0;

    g_plAxes[0] = cpu;
    g_plAxes[1] = ram;
    g_plAxes[2] = gpu;
    g_plAxes[3] = diskScore;
    g_plAxes[4] = netScore;

    if (temp >= 88.0)
    {
        strcpy_s(g_plVerdict, sizeof(g_plVerdict), "Thermal Throttling Risk");
        snprintf(g_plAdvice, sizeof(g_plAdvice),
                 "Peak sensor at %.1f C. Check fan curve, airflow, or switch to Silent/Balanced profile.", temp);
        g_plSeverity = 2;
    }
    else if (vramPct >= 92.0)
    {
        strcpy_s(g_plVerdict, sizeof(g_plVerdict), "VRAM-Bound");
        snprintf(g_plAdvice, sizeof(g_plAdvice),
                 "GPU VRAM utilization is %.0f%% (%.0f / %.0f MB). Lower texture quality or close GPU-heavy browser tabs.",
                 vramPct, ultimaVramUsadaMB, g_vramTotalMB);
        g_plSeverity = 2;
    }
    else if (ram >= 88.0)
    {
        strcpy_s(g_plVerdict, sizeof(g_plVerdict), "RAM Pressure");
        snprintf(g_plAdvice, sizeof(g_plAdvice),
                 "Memory is at %.1f%% (top: %s). Run AutoPilot RAM Optimizer or close background apps.",
                 ram, g_topRamName[0] ? g_topRamName : "System");
        g_plSeverity = 2;
    }
    else if (cpu >= 85.0 && gpu < 65.0)
    {
        strcpy_s(g_plVerdict, sizeof(g_plVerdict), "CPU-Bound");
        snprintf(g_plAdvice, sizeof(g_plAdvice),
                 "CPU at %.1f%% while GPU is %.1f%% (top: %s). Enable ProBalance or reduce CPU-heavy background tasks.",
                 cpu, gpu, g_topCpuName[0] ? g_topCpuName : "System");
        g_plSeverity = 1;
    }
    else if (gpu >= 92.0 && cpu < 70.0)
    {
        strcpy_s(g_plVerdict, sizeof(g_plVerdict), "GPU-Bound");
        snprintf(g_plAdvice, sizeof(g_plAdvice),
                 "GPU 3D engine saturated at %.1f%% with ample CPU headroom (%.1f%%). Optimal for gaming/rendering.",
                 gpu, cpu);
        g_plSeverity = 1;
    }
    else if (diskScore >= 80.0)
    {
        strcpy_s(g_plVerdict, sizeof(g_plVerdict), "Disk I/O Saturation");
        snprintf(g_plAdvice, sizeof(g_plAdvice),
                 "Sustained storage throughput %.1f MB/s. Check active downloads, indexing, or antivirus scans.",
                 diskMBs);
        g_plSeverity = 1;
    }
    else
    {
        strcpy_s(g_plVerdict, sizeof(g_plVerdict), "Balanced");
        snprintf(g_plAdvice, sizeof(g_plAdvice),
                 "Healthy resource balance (CPU %.0f%%, RAM %.0f%%, GPU %.0f%%). No active bottleneck detected.",
                 cpu, ram, gpu);
        g_plSeverity = 0;
    }
}

static void PlUpdateAppSession(void)
{
    int i;
    double cpuSum = 0.0, ramSum = 0.0, diskSum = 0.0, netSum = 0.0;
    int found = 0;

    if (!g_plSess.pinned)
    {
        if (g_plFgExe[0] && _stricmp(g_plFgExe, "EXOCET.exe") != 0 &&
            _stricmp(g_plFgExe, g_plSess.targetExe) != 0)
        {
            ZeroMemory(&g_plSess, sizeof(g_plSess));
            strncpy_s(g_plSess.targetExe, sizeof(g_plSess.targetExe), g_plFgExe, _TRUNCATE);
            g_plSess.startTick = GetTickCount64();
        }
    }

    if (!g_plSess.targetExe[0])
        return;

    for (i = 0; i < totalListaProcessos; i++)
    {
        if (_stricmp(listaProcessos[i].exeFile, g_plSess.targetExe) == 0)
        {
            cpuSum += listaProcessos[i].cpuPercent;
            ramSum += (double)listaProcessos[i].memUsageMB;
            diskSum += (listaProcessos[i].diskReadBps + listaProcessos[i].diskWriteBps) / 1048576.0;
            netSum += (listaProcessos[i].netDownBps + listaProcessos[i].netUpBps) / 1048576.0;
            found = 1;
        }
    }

    if (found)
    {
        g_plSess.samples++;
        g_plSess.sumCpu += cpuSum;
        g_plSess.sumRamMB += ramSum;
        if (cpuSum > g_plSess.peakCpu) g_plSess.peakCpu = cpuSum;
        if (ramSum > g_plSess.peakRamMB) g_plSess.peakRamMB = ramSum;
        g_plSess.totalDiskMB += diskSum;
        g_plSess.totalNetMB += netSum;
    }
}

void ProfilesLab_Tick(void)
{
    char fg[64] = {0};
    int full = 0;

    PlDetectForegroundApp(fg, sizeof(fg), &full);
    if (fg[0])
        strncpy_s(g_plFgExe, sizeof(g_plFgExe), fg, _TRUNCATE);
    g_plFgFullscreen = full;

    if (g_plAutoSwitch)
    {
        int desired = PL_PROF_BALANCED;
        if (PlMatchesList(g_plFgExe, kPlGameApps, (int)(sizeof(kPlGameApps) / sizeof(kPlGameApps[0]))) || full)
            desired = PL_PROF_GAME;
        else if (PlMatchesList(g_plFgExe, kPlCreatorApps, (int)(sizeof(kPlCreatorApps) / sizeof(kPlCreatorApps[0]))))
            desired = PL_PROF_CREATOR;

        if (desired != g_plActiveProfile)
        {
            g_plActiveProfile = desired;
            if (g_hPlWnd && IsWindow(g_hPlWnd))
            {
                int i;
                for (i = 0; i < PL_PROF_COUNT; i++)
                    if (g_hPlProfBtn[i])
                        Button_SetCheck(g_hPlProfBtn[i], i == g_plActiveProfile ? BST_CHECKED : BST_UNCHECKED);
            }
        }
    }

    PlEvaluateBottleneck();
    PlUpdateAppSession();

    if (g_hPlWnd && IsWindow(g_hPlWnd))
        InvalidateRect(g_hPlWnd, NULL, FALSE);
}

void ProfilesLab_GetActiveProfileName(char *out, size_t outSz)
{
    if (!out || outSz == 0) return;
    strncpy_s(out, outSz, kPlProfileNames[g_plActiveProfile], _TRUNCATE);
}

void ProfilesLab_GetBottleneckSummary(char *out, size_t outSz, int *outSeverity)
{
    if (out && outSz > 0)
        strncpy_s(out, outSz, g_plVerdict, _TRUNCATE);
    if (outSeverity)
        *outSeverity = g_plSeverity;
}

/* ------------------------------------------------------------------------- */
/* Custom GDI Radar Chart & Window Painting                                  */
/* ------------------------------------------------------------------------- */

static void PlDrawRadar(HDC hdc, RECT card)
{
    static const char *axisLbl[5] = {"CPU", "RAM", "GPU", "Disk I/O", "Network"};
    int cx = (card.left + card.right) / 2;
    int cy = (card.top + card.bottom) / 2 + 12;
    int radius = ((card.right - card.left) < (card.bottom - card.top)
                      ? (card.right - card.left) : (card.bottom - card.top)) / 2 - 42;
    int ring, a;
    POINT poly[5];
    HPEN pen, oldPen;
    HBRUSH br, oldBr;
    const double pi2 = 6.283185307179586;

    UiDrawElevatedCard(hdc, card, 8, g_ui.bgCard, g_ui.border, 1);

    {
        RECT tr = {card.left + 14, card.top + 10, card.right - 14, card.top + 30};
        SelectObject(hdc, g_fontHeading ? g_fontHeading : g_fontBody);
        SetTextColor(hdc, g_ui.textPrimary);
        DrawTextA(hdc, "5-Axis Resource Balance Radar", -1, &tr, DT_LEFT | DT_SINGLELINE);
    }

    if (radius < 40) return;

    /* Concentric pentagon grid rings */
    pen = CreatePen(PS_SOLID, 1, g_ui.border);
    oldPen = (HPEN)SelectObject(hdc, pen);
    for (ring = 1; ring <= 4; ring++)
    {
        double r = (double)radius * (double)ring / 4.0;
        for (a = 0; a < 5; a++)
        {
            double ang = -1.57079632679 + (pi2 * a / 5.0);
            poly[a].x = cx + (int)(cos(ang) * r);
            poly[a].y = cy + (int)(sin(ang) * r);
        }
        MoveToEx(hdc, poly[0].x, poly[0].y, NULL);
        for (a = 1; a < 5; a++) LineTo(hdc, poly[a].x, poly[a].y);
        LineTo(hdc, poly[0].x, poly[0].y);
    }
    /* Spokes */
    for (a = 0; a < 5; a++)
    {
        double ang = -1.57079632679 + (pi2 * a / 5.0);
        int ex = cx + (int)(cos(ang) * radius);
        int ey = cy + (int)(sin(ang) * radius);
        MoveToEx(hdc, cx, cy, NULL);
        LineTo(hdc, ex, ey);

        /* Axis label */
        {
            int lx = cx + (int)(cos(ang) * (radius + 24));
            int ly = cy + (int)(sin(ang) * (radius + 18));
            char lb[32];
            RECT lr = {lx - 42, ly - 10, lx + 42, ly + 10};
            snprintf(lb, sizeof(lb), "%s %.0f%%", axisLbl[a], g_plAxes[a]);
            SelectObject(hdc, g_fontSmall ? g_fontSmall : g_fontBody);
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextA(hdc, lb, -1, &lr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }
    SelectObject(hdc, oldPen);
    DeleteObject(pen);

    /* Data polygon */
    for (a = 0; a < 5; a++)
    {
        double ang = -1.57079632679 + (pi2 * a / 5.0);
        double pct = g_plAxes[a] / 100.0;
        if (pct < 0.08) pct = 0.08;
        if (pct > 1.0) pct = 1.0;
        poly[a].x = cx + (int)(cos(ang) * radius * pct);
        poly[a].y = cy + (int)(sin(ang) * radius * pct);
    }

    {
        COLORREF fillCol = UiBlendColor(g_ui.accent, g_ui.bgCard, 85);
        COLORREF strokeCol = (g_plSeverity == 2) ? RGB(248, 113, 113)
                           : (g_plSeverity == 1) ? RGB(251, 191, 36) : g_ui.accent;
        pen = CreatePen(PS_SOLID, 2, strokeCol);
        br = CreateSolidBrush(fillCol);
        oldPen = (HPEN)SelectObject(hdc, pen);
        oldBr = (HBRUSH)SelectObject(hdc, br);
        Polygon(hdc, poly, 5);
        SelectObject(hdc, oldBr);
        SelectObject(hdc, oldPen);
        DeleteObject(br);
        DeleteObject(pen);

        /* Vertex dots */
        br = CreateSolidBrush(strokeCol);
        for (a = 0; a < 5; a++)
        {
            RECT dr = {poly[a].x - 3, poly[a].y - 3, poly[a].x + 4, poly[a].y + 4};
            FillRect(hdc, &dr, br);
        }
        DeleteObject(br);
    }
}

static void PlPaint(HWND hwnd, HDC target, RECT rc)
{
    HDC hdc = UiBackBufferBegin(&g_plBB, target, rc.right, rc.bottom);
    HBRUSH bg;
    int pad = 14;
    int topY = 54;
    int midX;
    RECT leftCard, topRight, botRight;

    (void)hwnd;
    if (!hdc) return;

    bg = CreateSolidBrush(g_ui.bgWindow);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);
    SetBkMode(hdc, TRANSPARENT);

    midX = (rc.right - pad * 2 - 12) / 2;
    leftCard.left = pad;
    leftCard.top = topY;
    leftCard.right = pad + midX;
    leftCard.bottom = rc.bottom - pad;

    topRight.left = leftCard.right + 12;
    topRight.top = topY;
    topRight.right = rc.right - pad;
    topRight.bottom = topY + (rc.bottom - topY - pad - 12) / 2;

    botRight.left = topRight.left;
    botRight.top = topRight.bottom + 12;
    botRight.right = topRight.right;
    botRight.bottom = rc.bottom - pad;

    PlDrawRadar(hdc, leftCard);

    /* Top Right: Bottleneck Verdict & Active Profile */
    UiDrawElevatedCard(hdc, topRight, 8, g_ui.bgCard, g_ui.border, 1);
    {
        int x = topRight.left + 14;
        int y = topRight.top + 10;
        int w = (topRight.right - topRight.left) - 28;
        RECT r1 = {x, y, x + w, y + 22};
        RECT r2 = {x, y + 28, x + w, y + 54};
        RECT r3 = {x, y + 60, x + w, y + 110};
        RECT r4 = {x, y + 118, x + w, y + 150};
        COLORREF vc = (g_plSeverity == 2) ? RGB(248, 113, 113)
                    : (g_plSeverity == 1) ? RGB(251, 191, 36) : RGB(52, 211, 153);
        char fgLine[140];

        SelectObject(hdc, g_fontHeading ? g_fontHeading : g_fontBody);
        SetTextColor(hdc, g_ui.textPrimary);
        DrawTextA(hdc, "Live Bottleneck Diagnosis", -1, &r1, DT_LEFT | DT_SINGLELINE);

        SelectObject(hdc, g_fontMetric ? g_fontMetric : g_fontHeading);
        SetTextColor(hdc, vc);
        DrawTextA(hdc, g_plVerdict, -1, &r2, DT_LEFT | DT_SINGLELINE);

        SelectObject(hdc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(hdc, g_ui.textSecondary);
        DrawTextA(hdc, g_plAdvice, -1, &r3, DT_LEFT | DT_WORDBREAK);

        snprintf(fgLine, sizeof(fgLine), "Active Profile: %s   |   Foreground: %s%s",
                 kPlProfileNames[g_plActiveProfile],
                 g_plFgExe[0] ? g_plFgExe : "Desktop",
                 g_plFgFullscreen ? " [FULLSCREEN]" : "");
        SelectObject(hdc, g_fontSmall ? g_fontSmall : g_fontBody);
        SetTextColor(hdc, g_ui.accent);
        DrawTextA(hdc, fgLine, -1, &r4, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    /* Bottom Right: Per-App Session Profiler */
    UiDrawElevatedCard(hdc, botRight, 8, g_ui.bgCard, g_ui.border, 1);
    {
        int x = botRight.left + 14;
        int y = botRight.top + 10;
        int w = (botRight.right - botRight.left) - 28;
        RECT rH = {x, y, x + w, y + 22};
        ULONGLONG durSec = g_plSess.startTick ? (GetTickCount64() - g_plSess.startTick) / 1000ULL : 0;
        double avgCpu = (g_plSess.samples > 0) ? (g_plSess.sumCpu / g_plSess.samples) : 0.0;
        double avgRam = (g_plSess.samples > 0) ? (g_plSess.sumRamMB / g_plSess.samples) : 0.0;
        char lines[5][128];
        int k;

        SelectObject(hdc, g_fontHeading ? g_fontHeading : g_fontBody);
        SetTextColor(hdc, g_ui.textPrimary);
        DrawTextA(hdc, "Per-App Session Profiler", -1, &rH, DT_LEFT | DT_SINGLELINE);
        y += 28;

        snprintf(lines[0], sizeof(lines[0]), "Target App : %s %s",
                 g_plSess.targetExe[0] ? g_plSess.targetExe : "(waiting for foreground app)",
                 g_plSess.pinned ? "[PINNED]" : "[AUTO-FOLLOW]");
        snprintf(lines[1], sizeof(lines[1]), "Session    : %llu min %02llu sec  (%d samples)",
                 (unsigned long long)(durSec / 60ULL), (unsigned long long)(durSec % 60ULL),
                 g_plSess.samples);
        snprintf(lines[2], sizeof(lines[2]), "CPU Usage  : Avg %.1f%%   |   Peak %.1f%%", avgCpu, g_plSess.peakCpu);
        snprintf(lines[3], sizeof(lines[3]), "RAM Usage  : Avg %.0f MB  |   Peak %.0f MB", avgRam, g_plSess.peakRamMB);
        snprintf(lines[4], sizeof(lines[4]), "Cumulative : Disk %.1f MB   |   Network %.2f MB",
                 g_plSess.totalDiskMB, g_plSess.totalNetMB);

        SelectObject(hdc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(hdc, g_ui.textSecondary);
        for (k = 0; k < 5; k++)
        {
            RECT lr = {x, y + k * 22, x + w, y + k * 22 + 20};
            DrawTextA(hdc, lines[k], -1, &lr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }

    BitBlt(target, 0, 0, rc.right, rc.bottom, hdc, 0, 0, SRCCOPY);
}

static void PlExportScorecard(HWND hwnd)
{
    SYSTEMTIME st;
    char base[64], fullPath[MAX_PATH];
    FILE *fp = NULL;
    ULONGLONG durSec = g_plSess.startTick ? (GetTickCount64() - g_plSess.startTick) / 1000ULL : 0;
    double avgCpu = (g_plSess.samples > 0) ? (g_plSess.sumCpu / g_plSess.samples) : 0.0;
    double avgRam = (g_plSess.samples > 0) ? (g_plSess.sumRamMB / g_plSess.samples) : 0.0;

    GetLocalTime(&st);
    snprintf(base, sizeof(base), "app_scorecard_%04d%02d%02d_%02d%02d%02d.txt",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(base, fullPath, sizeof(fullPath));

    if (fopen_s(&fp, fullPath, "wb") != 0 || !fp) return;
    fprintf(fp, "EXOCET App Session & Bottleneck Scorecard\r\n");
    fprintf(fp, "===================================================\r\n");
    fprintf(fp, "Target App      : %s\r\n", g_plSess.targetExe[0] ? g_plSess.targetExe : "None");
    fprintf(fp, "Active Profile  : %s\r\n", kPlProfileNames[g_plActiveProfile]);
    fprintf(fp, "Duration        : %llu s (%d samples)\r\n", (unsigned long long)durSec, g_plSess.samples);
    fprintf(fp, "CPU Avg / Peak  : %.1f%% / %.1f%%\r\n", avgCpu, g_plSess.peakCpu);
    fprintf(fp, "RAM Avg / Peak  : %.0f MB / %.0f MB\r\n", avgRam, g_plSess.peakRamMB);
    fprintf(fp, "Disk I/O Total  : %.1f MB\r\n", g_plSess.totalDiskMB);
    fprintf(fp, "Network Total   : %.2f MB\r\n", g_plSess.totalNetMB);
    fprintf(fp, "Bottleneck      : %s\r\n", g_plVerdict);
    fprintf(fp, "Recommendation  : %s\r\n", g_plAdvice);
    fclose(fp);

    {
        char msg[MAX_PATH + 64];
        snprintf(msg, sizeof(msg), "Scorecard exported to:\r\n%s", fullPath);
        MessageBoxA(hwnd, msg, "Profiles & Bottleneck Lab", MB_OK | MB_ICONINFORMATION);
    }
}

static LRESULT CALLBACK PlWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        int i, x = 14;
        HINSTANCE hi = GetModuleHandleA(NULL);
        for (i = 0; i < PL_PROF_COUNT; i++)
        {
            g_hPlProfBtn[i] = CreateWindowExA(0, "BUTTON", kPlProfileNames[i],
                WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | BS_PUSHLIKE | (i == 0 ? WS_GROUP : 0),
                x, 12, 102, 26, hwnd, (HMENU)(UINT_PTR)(IDC_PL_PROF0 + i), hi, NULL);
            if (g_fontSmall) SendMessageA(g_hPlProfBtn[i], WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            x += 108;
        }
        Button_SetCheck(g_hPlProfBtn[g_plActiveProfile], BST_CHECKED);

        g_hPlAutoChk = CreateWindowExA(0, "BUTTON", "Auto-Switch",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            x + 6, 14, 96, 22, hwnd, (HMENU)(UINT_PTR)IDC_PL_AUTOSWITCH, hi, NULL);
        if (g_fontSmall) SendMessageA(g_hPlAutoChk, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        Button_SetCheck(g_hPlAutoChk, g_plAutoSwitch ? BST_CHECKED : BST_UNCHECKED);
        x += 108;

        {
            HWND h1 = CreateWindowExA(0, "BUTTON", "Pin/Unpin App", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                x, 12, 98, 26, hwnd, (HMENU)(UINT_PTR)IDC_PL_PIN_APP, hi, NULL);
            HWND h2 = CreateWindowExA(0, "BUTTON", "Reset Session", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                x + 104, 12, 96, 26, hwnd, (HMENU)(UINT_PTR)IDC_PL_RESET_PROF, hi, NULL);
            HWND h3 = CreateWindowExA(0, "BUTTON", "Export TXT", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                x + 206, 12, 82, 26, hwnd, (HMENU)(UINT_PTR)IDC_PL_EXPORT_SC, hi, NULL);
            if (g_fontSmall)
            {
                SendMessageA(h1, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
                SendMessageA(h2, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
                SendMessageA(h3, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            }
        }
        UiApplyWindowFrame(hwnd);
        return 0;
    }
    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        if (id >= IDC_PL_PROF0 && id < IDC_PL_PROF0 + PL_PROF_COUNT)
        {
            g_plActiveProfile = id - IDC_PL_PROF0;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (id == IDC_PL_AUTOSWITCH)
        {
            int want = (Button_GetCheck(g_hPlAutoChk) == BST_CHECKED);
            if (want && !g_plAutoSwitch)
            {
                if (MessageBoxA(hwnd,
                    "Enable automatic Workload Profile switching when games or creator apps run in foreground?",
                    "EXOCET Profiles Lab", MB_YESNO | MB_ICONQUESTION) == IDYES)
                    g_plAutoSwitch = 1;
                else
                    Button_SetCheck(g_hPlAutoChk, BST_UNCHECKED);
            }
            else
            {
                g_plAutoSwitch = 0;
            }
            return 0;
        }
        if (id == IDC_PL_PIN_APP)
        {
            g_plSess.pinned = !g_plSess.pinned;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (id == IDC_PL_RESET_PROF)
        {
            char keep[64];
            int pin = g_plSess.pinned;
            strncpy_s(keep, sizeof(keep), g_plSess.targetExe, _TRUNCATE);
            ZeroMemory(&g_plSess, sizeof(g_plSess));
            strncpy_s(g_plSess.targetExe, sizeof(g_plSess.targetExe), keep, _TRUNCATE);
            g_plSess.pinned = pin;
            g_plSess.startTick = GetTickCount64();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (id == IDC_PL_EXPORT_SC)
        {
            PlExportScorecard(hwnd);
            return 0;
        }
        break;
    }
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wParam, g_ui.textPrimary);
        SetBkColor((HDC)wParam, g_ui.bgWindow);
        return (LRESULT)g_brWindow;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        RECT rc;
        HDC hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        PlPaint(hwnd, hdc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_hPlWnd = NULL;
        UiBackBufferFree(&g_plBB);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void ProfilesLab_Open(HWND hwndParent)
{
    WNDCLASSA wc;
    if (g_hPlWnd && IsWindow(g_hPlWnd))
    {
        ShowWindow(g_hPlWnd, SW_RESTORE);
        SetForegroundWindow(g_hPlWnd);
        return;
    }
    if (!GetClassInfoA(GetModuleHandleA(NULL), PL_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = PlWndProc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = PL_WND_CLASS;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        RegisterClassA(&wc);
    }
    g_hPlWnd = CreateWindowExA(0, PL_WND_CLASS,
                               "EXOCET Smart Workload Profiles & Bottleneck Lab",
                               WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
                               CW_USEDEFAULT, CW_USEDEFAULT, 920, 560,
                               hwndParent, NULL, GetModuleHandleA(NULL), NULL);
}

void ProfilesLab_Cleanup(void)
{
    if (g_hPlWnd && IsWindow(g_hPlWnd))
        DestroyWindow(g_hPlWnd);
    g_hPlWnd = NULL;
    UiBackBufferFree(&g_plBB);
}
