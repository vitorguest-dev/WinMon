#include "../winmon.h"

/* ========================================================================= */
/* 29_timetravel_dvr.c                                                       */
/*   WinMon: Time-Travel DVR & Black-Box Flight Recorder (Ctrl+T)            */
/*   - Always-on 3600-frame ring buffer (1 full hour at 1s interval)         */
/*   - Interactive GDI 4-lane timeline scrubber + playback (1x/2x/5x/10x)    */
/*   - Anomaly & manual bookmark jump navigation                             */
/*   - Side-by-side Frame A vs Frame B forensic delta diff                   */
/*   - Export/Import .wmdvr CSV & self-contained HTML Incident Bundle        */
/* ========================================================================= */

#define DVR_MAX_FRAMES   3600
#define DVR_TOP_PROCS    4
#define DVR_WND_CLASS    "WinMonTimeTravelDvrClass"
#define DVR_TIMER_PLAY   9201

#define IDC_DVR_REC      9210
#define IDC_DVR_PLAY     9211
#define IDC_DVR_SPEED    9212
#define IDC_DVR_PREV_AN  9213
#define IDC_DVR_NEXT_AN  9214
#define IDC_DVR_BOOKMARK 9215
#define IDC_DVR_PIN_A    9216
#define IDC_DVR_PIN_B    9217
#define IDC_DVR_EXPORT   9218
#define IDC_DVR_LOAD     9219
#define IDC_DVR_HTML     9220
#define IDC_DVR_CLEAR    9221

typedef struct
{
    char exe[32];
    DWORD pid;
    float cpu;
    float ramMB;
} DvrProcEntry;

typedef struct
{
    SYSTEMTIME ts;
    ULONGLONG tickMs;
    float cpu;
    float ram;
    float temp;
    float gpu;
    float vramMB;
    float diskReadMBs;
    float diskWriteMBs;
    float netDownMBs;
    float netUpMBs;
    float pingMs;
    int healthScore;
    int alertActive;
    int isAnomaly;
    int isBookmark;
    char marker[48];
    int procCount;
    DvrProcEntry procs[DVR_TOP_PROCS];
} DvrFrame;

static DvrFrame *g_dvrRing = NULL;
static int g_dvrCap = 0;    /* allocated frame capacity (grows lazily up to DVR_MAX_FRAMES) */
static int g_dvrHead = 0;   /* next write index */
static int g_dvrCount = 0;  /* number of valid frames (<= DVR_MAX_FRAMES) */
static int g_dvrRecording = 1;
static int g_dvrPrevAlert = 0;

static HWND g_hDvrWnd = NULL;
static UiBackBuffer g_dvrBB = {0};
static int g_dvrSelIdx = -1;     /* logical index 0..g_dvrCount-1; -1 = follow live */
static int g_dvrPinA = -1;
static int g_dvrPinB = -1;
static int g_dvrPlaying = 0;
static int g_dvrSpeedIdx = 0;    /* 0=1x, 1=2x, 2=5x, 3=10x */
static int g_dvrDragging = 0;
static RECT g_dvrTimelineRc = {0};

static HWND g_hDvrBtnRec = NULL;
static HWND g_hDvrBtnPlay = NULL;
static HWND g_hDvrBtnSpeed = NULL;

static const int kDvrSpeeds[4] = {1, 2, 5, 10};

static int DvrEnsureCap(int needed)
{
    int newCap;
    DvrFrame *grown;
    if (needed <= 0) needed = 1;
    if (needed > DVR_MAX_FRAMES) needed = DVR_MAX_FRAMES;
    if (g_dvrRing && g_dvrCap >= needed)
        return 1;
    newCap = (g_dvrCap > 0) ? g_dvrCap : 256;
    while (newCap < needed)
        newCap *= 2;
    if (newCap > DVR_MAX_FRAMES)
        newCap = DVR_MAX_FRAMES;
    grown = (DvrFrame *)realloc(g_dvrRing, (size_t)newCap * sizeof(DvrFrame));
    if (!grown)
        return 0;
    g_dvrRing = grown;
    g_dvrCap = newCap;
    return 1;
}

static int DvrEnsureAlloc(void)
{
    return DvrEnsureCap(g_dvrCount + 1);
}

/* Returns pointer to logical frame idx (0 = oldest, g_dvrCount-1 = newest) */
static const DvrFrame *DvrGetFrame(int idx)
{
    int phys;
    if (!g_dvrRing || idx < 0 || idx >= g_dvrCount)
        return NULL;
    if (g_dvrCount < DVR_MAX_FRAMES)
        phys = idx;
    else
        phys = (g_dvrHead + idx) % DVR_MAX_FRAMES;
    return &g_dvrRing[phys];
}

static DvrFrame *DvrGetFrameMut(int idx)
{
    int phys;
    if (!g_dvrRing || idx < 0 || idx >= g_dvrCount)
        return NULL;
    if (g_dvrCount < DVR_MAX_FRAMES)
        phys = idx;
    else
        phys = (g_dvrHead + idx) % DVR_MAX_FRAMES;
    return &g_dvrRing[phys];
}

int Dvr_IsRecording(void)
{
    return g_dvrRecording;
}

void Dvr_SetRecording(int enabled)
{
    g_dvrRecording = enabled ? 1 : 0;
    if (g_hDvrBtnRec && IsWindow(g_hDvrBtnRec))
        SetWindowTextA(g_hDvrBtnRec, g_dvrRecording ? "REC: ON" : "REC: PAUSED");
}

int Dvr_GetFrameCount(void)
{
    return g_dvrCount;
}

void Dvr_AddBookmark(const char *label)
{
    DvrFrame *f;
    if (!g_dvrRing || g_dvrCount <= 0)
        return;
    f = DvrGetFrameMut(g_dvrCount - 1);
    if (!f)
        return;
    f->isBookmark = 1;
    strncpy_s(f->marker, sizeof(f->marker),
              (label && label[0]) ? label : "Manual Bookmark", _TRUNCATE);
    if (g_hDvrWnd && IsWindow(g_hDvrWnd))
        InvalidateRect(g_hDvrWnd, NULL, FALSE);
}

static void DvrCollectTopProcs(DvrFrame *f)
{
    int used[DVR_TOP_PROCS];
    int k, i;
    f->procCount = 0;
    for (k = 0; k < DVR_TOP_PROCS; k++)
        used[k] = -1;

    for (k = 0; k < DVR_TOP_PROCS && k < totalListaProcessos; k++)
    {
        int best = -1;
        double bestScore = -1.0;
        for (i = 0; i < totalListaProcessos; i++)
        {
            int dup = 0, j;
            double sc;
            for (j = 0; j < k; j++)
            {
                if (used[j] == i) { dup = 1; break; }
            }
            if (dup) continue;
            sc = listaProcessos[i].cpuPercent * 10.0 + (double)listaProcessos[i].memUsageMB * 0.02;
            if (sc > bestScore)
            {
                bestScore = sc;
                best = i;
            }
        }
        if (best < 0) break;
        used[k] = best;
        strncpy_s(f->procs[f->procCount].exe, sizeof(f->procs[f->procCount].exe),
                  listaProcessos[best].exeFile, _TRUNCATE);
        f->procs[f->procCount].pid = listaProcessos[best].pid;
        f->procs[f->procCount].cpu = (float)listaProcessos[best].cpuPercent;
        f->procs[f->procCount].ramMB = (float)listaProcessos[best].memUsageMB;
        f->procCount++;
    }
}

void Dvr_Tick(void)
{
    DvrFrame f;
    SystemHealthSnapshot hs;
    PingEstado pe;
    WifiEstado we;

    if (!g_dvrRecording)
        return;
    if (!DvrEnsureAlloc())
        return;

    ZeroMemory(&f, sizeof(f));
    GetLocalTime(&f.ts);
    f.tickMs = GetTickCount64();
    f.cpu = (float)ultimoCpuPercent;
    f.ram = (float)ultimoRamPercent;
    f.temp = (float)ObterTemperaturaMaxima();
    f.gpu = (float)ultimoGpuPercent;
    f.vramMB = (float)(ultimaVramUsadaMB > 0.0 ? ultimaVramUsadaMB : 0.0);
    f.diskReadMBs = (float)(ultimoDiskRead / 1048576.0);
    f.diskWriteMBs = (float)(ultimoDiskWrite / 1048576.0);
    f.netDownMBs = (float)(ultimoNetDown / 1048576.0);
    f.netUpMBs = (float)(ultimoNetUp / 1048576.0);

    PingWifiObter(&pe, &we);
    f.pingMs = (pe.ativo && !pe.semGateway && pe.ultimoMs >= 0.0) ? (float)pe.ultimoMs : -1.0f;

    HealthEngine_GetSnapshot(&hs);
    f.healthScore = hs.overallScore;
    f.alertActive = alertaGlobalAtivo ? 1 : 0;

    if (f.cpu >= 85.0f || f.ram >= 88.0f || f.healthScore < 70 ||
        (f.alertActive && !g_dvrPrevAlert))
    {
        f.isAnomaly = 1;
        if (f.cpu >= 85.0f)
            snprintf(f.marker, sizeof(f.marker), "CPU Spike %.0f%%", f.cpu);
        else if (f.ram >= 88.0f)
            snprintf(f.marker, sizeof(f.marker), "RAM Pressure %.0f%%", f.ram);
        else if (f.alertActive)
            strncpy_s(f.marker, sizeof(f.marker), "System Alert", _TRUNCATE);
        else
            snprintf(f.marker, sizeof(f.marker), "Low Health (%d)", f.healthScore);
    }
    g_dvrPrevAlert = f.alertActive;

    DvrCollectTopProcs(&f);

    if (g_dvrCount < DVR_MAX_FRAMES)
    {
        g_dvrRing[g_dvrCount++] = f;
        g_dvrHead = g_dvrCount % DVR_MAX_FRAMES;
    }
    else
    {
        g_dvrRing[g_dvrHead] = f;
        g_dvrHead = (g_dvrHead + 1) % DVR_MAX_FRAMES;
        if (g_dvrSelIdx > 0) g_dvrSelIdx--;
        if (g_dvrPinA > 0) g_dvrPinA--; else if (g_dvrPinA == 0) g_dvrPinA = -1;
        if (g_dvrPinB > 0) g_dvrPinB--; else if (g_dvrPinB == 0) g_dvrPinB = -1;
    }

    if (g_hDvrWnd && IsWindow(g_hDvrWnd) && !g_dvrPlaying)
        InvalidateRect(g_hDvrWnd, NULL, FALSE);
}

/* ------------------------------------------------------------------------- */
/* Export / Import .wmdvr CSV & HTML Incident Report                         */
/* ------------------------------------------------------------------------- */

static void DvrExportCsv(HWND hwnd)
{
    OPENFILENAMEA ofn;
    char path[MAX_PATH] = "winmon_flight_recorder.wmdvr.csv";
    FILE *fp = NULL;
    int i;

    if (g_dvrCount <= 0)
    {
        MessageBoxA(hwnd, "No DVR frames recorded yet.", "Time-Travel DVR", MB_OK | MB_ICONINFORMATION);
        return;
    }

    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrFilter = "WinMon DVR CSV (*.csv)\0*.csv\0All Files (*.*)\0*.*\0";
    ofn.lpstrDefExt = "csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameA(&ofn))
        return;

    if (fopen_s(&fp, path, "wb") != 0 || !fp)
    {
        MessageBoxA(hwnd, "Could not create DVR export file.", "Time-Travel DVR", MB_OK | MB_ICONERROR);
        return;
    }

    fprintf(fp, "Timestamp,CPU_Pct,RAM_Pct,Temp_C,GPU_Pct,VRAM_MB,DiskR_MBs,DiskW_MBs,NetD_MBs,NetU_MBs,Ping_ms,Health,Anomaly,Bookmark,TopProc,TopCPU,Marker\r\n");
    for (i = 0; i < g_dvrCount; i++)
    {
        const DvrFrame *f = DvrGetFrame(i);
        if (!f) continue;
        fprintf(fp, "%04d-%02d-%02d %02d:%02d:%02d,%.2f,%.2f,%.1f,%.2f,%.1f,%.2f,%.2f,%.2f,%.2f,%.1f,%d,%d,%d,\"%s\",%.1f,\"%s\"\r\n",
                f->ts.wYear, f->ts.wMonth, f->ts.wDay,
                f->ts.wHour, f->ts.wMinute, f->ts.wSecond,
                f->cpu, f->ram, f->temp, f->gpu, f->vramMB,
                f->diskReadMBs, f->diskWriteMBs, f->netDownMBs, f->netUpMBs,
                f->pingMs, f->healthScore, f->isAnomaly, f->isBookmark,
                f->procCount > 0 ? f->procs[0].exe : "",
                f->procCount > 0 ? f->procs[0].cpu : 0.0f,
                f->marker);
    }
    fclose(fp);
    MessageBoxA(hwnd, "DVR timeline exported successfully.", "Time-Travel DVR", MB_OK | MB_ICONINFORMATION);
}

static void DvrLoadCsv(HWND hwnd)
{
    OPENFILENAMEA ofn;
    char path[MAX_PATH] = {0};
    FILE *fp = NULL;
    char line[512];
    int loaded = 0;

    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrFilter = "WinMon DVR CSV (*.csv)\0*.csv\0All Files (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameA(&ofn))
        return;

    if (!DvrEnsureAlloc())
        return;
    if (fopen_s(&fp, path, "rb") != 0 || !fp)
    {
        MessageBoxA(hwnd, "Could not open DVR CSV file.", "Time-Travel DVR", MB_OK | MB_ICONERROR);
        return;
    }

    /* Pause live recording when loading an archive */
    Dvr_SetRecording(0);
    g_dvrCount = 0;
    g_dvrHead = 0;
    g_dvrSelIdx = 0;
    g_dvrPinA = -1;
    g_dvrPinB = -1;

    /* Skip header */
    if (!fgets(line, sizeof(line), fp))
    {
        fclose(fp);
        return;
    }

    while (fgets(line, sizeof(line), fp) && loaded < DVR_MAX_FRAMES)
    {
        DvrFrame f;
        int yr = 2026, mo = 1, dy = 1, hr = 0, mn = 0, sc = 0;
        char topProc[64] = {0};
        char marker[64] = {0};
        float topCpu = 0.0f;
        ZeroMemory(&f, sizeof(f));

        if (sscanf(line, "%d-%d-%d %d:%d:%d,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%d,%d,%d,\"%63[^\"]\",%f,\"%63[^\"]\"",
                   &yr, &mo, &dy, &hr, &mn, &sc,
                   &f.cpu, &f.ram, &f.temp, &f.gpu, &f.vramMB,
                   &f.diskReadMBs, &f.diskWriteMBs, &f.netDownMBs, &f.netUpMBs,
                   &f.pingMs, &f.healthScore, &f.isAnomaly, &f.isBookmark,
                   topProc, &topCpu, marker) >= 12)
        {
            f.ts.wYear = (WORD)yr; f.ts.wMonth = (WORD)mo; f.ts.wDay = (WORD)dy;
            f.ts.wHour = (WORD)hr; f.ts.wMinute = (WORD)mn; f.ts.wSecond = (WORD)sc;
            if (topProc[0])
            {
                strncpy_s(f.procs[0].exe, sizeof(f.procs[0].exe), topProc, _TRUNCATE);
                f.procs[0].cpu = topCpu;
                f.procCount = 1;
            }
            strncpy_s(f.marker, sizeof(f.marker), marker, _TRUNCATE);
            if (!DvrEnsureCap(loaded + 1))
                break;
            g_dvrRing[loaded++] = f;
        }
    }
    fclose(fp);

    g_dvrCount = loaded;
    g_dvrHead = loaded % DVR_MAX_FRAMES;
    g_dvrSelIdx = (loaded > 0) ? 0 : -1;
    InvalidateRect(hwnd, NULL, FALSE);

    {
        char msg[128];
        snprintf(msg, sizeof(msg), "Loaded %d DVR frames (live recording paused).", loaded);
        MessageBoxA(hwnd, msg, "Time-Travel DVR", MB_OK | MB_ICONINFORMATION);
    }
}

static void DvrExportHtmlReport(HWND hwnd)
{
    SYSTEMTIME st;
    char base[64], fullPath[MAX_PATH];
    FILE *fp = NULL;
    int startIdx = 0, endIdx = g_dvrCount - 1;
    int i, anomalies = 0;
    double sumCpu = 0, maxCpu = 0, sumRam = 0, maxRam = 0, maxGpu = 0, maxTemp = 0;

    if (g_dvrCount <= 0)
    {
        MessageBoxA(hwnd, "No DVR frames recorded yet.", "Time-Travel DVR", MB_OK | MB_ICONINFORMATION);
        return;
    }

    if (g_dvrPinA >= 0 && g_dvrPinB >= 0 && g_dvrPinA < g_dvrCount && g_dvrPinB < g_dvrCount)
    {
        startIdx = (g_dvrPinA < g_dvrPinB) ? g_dvrPinA : g_dvrPinB;
        endIdx   = (g_dvrPinA < g_dvrPinB) ? g_dvrPinB : g_dvrPinA;
    }

    GetLocalTime(&st);
    snprintf(base, sizeof(base), "dvr_incident_%04d%02d%02d_%02d%02d%02d.html",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(base, fullPath, sizeof(fullPath));

    if (fopen_s(&fp, fullPath, "wb") != 0 || !fp)
    {
        MessageBoxA(hwnd, "Could not write HTML incident report.", "Time-Travel DVR", MB_OK | MB_ICONERROR);
        return;
    }

    for (i = startIdx; i <= endIdx; i++)
    {
        const DvrFrame *f = DvrGetFrame(i);
        if (!f) continue;
        sumCpu += f->cpu;
        sumRam += f->ram;
        if (f->cpu > maxCpu) maxCpu = f->cpu;
        if (f->ram > maxRam) maxRam = f->ram;
        if (f->gpu > maxGpu) maxGpu = f->gpu;
        if (f->temp > maxTemp) maxTemp = f->temp;
        if (f->isAnomaly || f->isBookmark) anomalies++;
    }
    {
        int n = (endIdx - startIdx + 1);
        if (n < 1) n = 1;
        fprintf(fp,
            "<!DOCTYPE html><html><head><meta charset='utf-8'>"
            "<title>WinMon DVR Incident Report</title>"
            "<style>body{font-family:'Segoe UI',sans-serif;background:#0f141c;color:#e2e8f0;margin:28px;}"
            "h1{color:#60a5fa;margin-bottom:4px;} .sub{color:#94a3b8;margin-bottom:20px;}"
            ".cards{display:flex;gap:14px;flex-wrap:wrap;margin-bottom:22px;}"
            ".card{background:#18202c;border:1px solid #2b3648;border-radius:10px;padding:14px 18px;min-width:150px;}"
            ".lbl{font-size:12px;color:#94a3b8;text-transform:uppercase;} .val{font-size:22px;font-weight:700;margin-top:4px;}"
            "table{width:100%%;border-collapse:collapse;background:#18202c;border-radius:8px;overflow:hidden;}"
            "th,td{padding:8px 10px;border-bottom:1px solid #263040;text-align:left;font-size:13px;}"
            "th{background:#1f2937;color:#93c5fd;} .anom{color:#f87171;font-weight:600;} .bm{color:#38bdf8;font-weight:600;}"
            "</style></head><body>"
            "<h1>WinMon Time-Travel DVR Incident Bundle</h1>"
            "<div class='sub'>Frames #%d to #%d (%d samples) &bull; Generated %04d-%02d-%02d %02d:%02d:%02d</div>"
            "<div class='cards'>"
            "<div class='card'><div class='lbl'>Avg / Peak CPU</div><div class='val'>%.1f%% / %.1f%%</div></div>"
            "<div class='card'><div class='lbl'>Avg / Peak RAM</div><div class='val'>%.1f%% / %.1f%%</div></div>"
            "<div class='card'><div class='lbl'>Peak GPU</div><div class='val'>%.1f%%</div></div>"
            "<div class='card'><div class='lbl'>Peak Temp</div><div class='val'>%.1f &deg;C</div></div>"
            "<div class='card'><div class='lbl'>Flagged Events</div><div class='val'>%d</div></div>"
            "</div>"
            "<h2>Flagged Anomalies &amp; Bookmarks</h2>"
            "<table><tr><th>Time</th><th>Tag</th><th>CPU</th><th>RAM</th><th>GPU</th><th>Health</th><th>Top Process</th></tr>",
            startIdx + 1, endIdx + 1, n,
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            sumCpu / n, maxCpu, sumRam / n, maxRam, maxGpu, maxTemp, anomalies);
    }

    for (i = startIdx; i <= endIdx; i++)
    {
        const DvrFrame *f = DvrGetFrame(i);
        if (!f || (!f->isAnomaly && !f->isBookmark)) continue;
        fprintf(fp,
            "<tr><td>%02d:%02d:%02d</td><td class='%s'>%s</td>"
            "<td>%.1f%%</td><td>%.1f%%</td><td>%.1f%%</td><td>%d</td><td>%s (%.1f%%)</td></tr>",
            f->ts.wHour, f->ts.wMinute, f->ts.wSecond,
            f->isAnomaly ? "anom" : "bm",
            f->marker[0] ? f->marker : (f->isAnomaly ? "Anomaly" : "Bookmark"),
            f->cpu, f->ram, f->gpu, f->healthScore,
            f->procCount > 0 ? f->procs[0].exe : "-",
            f->procCount > 0 ? f->procs[0].cpu : 0.0f);
    }

    fprintf(fp, "</table></body></html>");
    fclose(fp);

    ShellExecuteA(hwnd, "open", fullPath, NULL, NULL, SW_SHOWNORMAL);
}

/* ------------------------------------------------------------------------- */
/* Custom GDI Painting                                                       */
/* ------------------------------------------------------------------------- */

static int DvrActiveIdx(void)
{
    if (g_dvrCount <= 0) return -1;
    if (g_dvrSelIdx < 0 || g_dvrSelIdx >= g_dvrCount)
        return g_dvrCount - 1;
    return g_dvrSelIdx;
}

static void DvrDrawLane(HDC hdc, RECT rc, const char *label, COLORREF col,
                        int laneKind, int activeIdx)
{
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int plotL = rc.left + 84;
    int plotR = rc.right - 12;
    int plotW = plotR - plotL;
    int i;
    HPEN pen, oldPen;

    UiDrawRoundedRect(hdc, rc, 6, g_ui.bgCard, g_ui.border, 1);

    /* Lane title on left */
    {
        RECT lr = {rc.left + 10, rc.top + 4, rc.left + 80, rc.bottom - 4};
        SetTextColor(hdc, col);
        SelectObject(hdc, g_fontSubheading ? g_fontSubheading : g_fontBody);
        DrawTextA(hdc, label, -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    if (g_dvrCount < 2 || plotW < 10)
        return;

    /* Subtle horizontal midline */
    pen = CreatePen(PS_DOT, 1, g_ui.border);
    oldPen = (HPEN)SelectObject(hdc, pen);
    MoveToEx(hdc, plotL, rc.top + h / 2, NULL);
    LineTo(hdc, plotR, rc.top + h / 2);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);

    /* Plot line */
    pen = CreatePen(PS_SOLID, 2, col);
    oldPen = (HPEN)SelectObject(hdc, pen);
    for (i = 0; i < g_dvrCount; i++)
    {
        const DvrFrame *f = DvrGetFrame(i);
        double v = 0.0;
        int x, y;
        if (!f) continue;
        if (laneKind == 0) v = f->cpu / 100.0;
        else if (laneKind == 1) v = f->ram / 100.0;
        else if (laneKind == 2) v = f->gpu / 100.0;
        else v = (f->diskReadMBs + f->diskWriteMBs + f->netDownMBs + f->netUpMBs) / 200.0;
        if (v < 0.0) v = 0.0;
        if (v > 1.0) v = 1.0;

        x = plotL + (int)((double)i * (double)plotW / (double)(g_dvrCount - 1));
        y = rc.bottom - 5 - (int)(v * (double)(h - 10));
        if (i == 0) MoveToEx(hdc, x, y, NULL);
        else LineTo(hdc, x, y);

        /* Anomaly & Bookmark pins on CPU lane */
        if (laneKind == 0 && (f->isAnomaly || f->isBookmark))
        {
            COLORREF pinCol = f->isAnomaly ? RGB(239, 68, 68) : RGB(56, 189, 248);
            HBRUSH br = CreateSolidBrush(pinCol);
            RECT pr = {x - 2, rc.top + 3, x + 3, rc.top + 9};
            FillRect(hdc, &pr, br);
            DeleteObject(br);
        }
    }
    SelectObject(hdc, oldPen);
    DeleteObject(pen);

    /* Pin A & Pin B vertical lines */
    if (g_dvrPinA >= 0 && g_dvrPinA < g_dvrCount)
    {
        int ax = plotL + (int)((double)g_dvrPinA * (double)plotW / (double)(g_dvrCount - 1));
        pen = CreatePen(PS_DASH, 1, RGB(52, 211, 153));
        oldPen = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, ax, rc.top + 2, NULL);
        LineTo(hdc, ax, rc.bottom - 2);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
    }
    if (g_dvrPinB >= 0 && g_dvrPinB < g_dvrCount)
    {
        int bx = plotL + (int)((double)g_dvrPinB * (double)plotW / (double)(g_dvrCount - 1));
        pen = CreatePen(PS_DASH, 1, RGB(251, 146, 60));
        oldPen = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, bx, rc.top + 2, NULL);
        LineTo(hdc, bx, rc.bottom - 2);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
    }

    /* Active playhead cursor */
    if (activeIdx >= 0 && activeIdx < g_dvrCount)
    {
        int px = plotL + (int)((double)activeIdx * (double)plotW / (double)(g_dvrCount - 1));
        pen = CreatePen(PS_SOLID, 2, g_ui.accent);
        oldPen = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, px, rc.top + 1, NULL);
        LineTo(hdc, px, rc.bottom - 1);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
    }
    (void)w;
}

static void DvrDrawDeltaRow(HDC hdc, int x, int y, int w, const char *label,
                            double a, double b, const char *unit, int higherIsBad)
{
    double d = b - a;
    char txt[128];
    COLORREF c = g_ui.textSecondary;
    RECT rr = {x, y, x + w, y + 20};
    if (fabs(d) >= 0.5)
    {
        if (higherIsBad)
            c = (d > 0) ? RGB(248, 113, 113) : RGB(52, 211, 153);
        else
            c = (d > 0) ? RGB(52, 211, 153) : RGB(248, 113, 113);
    }
    snprintf(txt, sizeof(txt), "%-10s  A: %6.1f%s   ->   B: %6.1f%s   (%+.1f%s)",
             label, a, unit, b, unit, d, unit);
    SetTextColor(hdc, c);
    DrawTextA(hdc, txt, -1, &rr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
}

static void DvrPaint(HWND hwnd, HDC target, RECT rc)
{
    HDC hdc = UiBackBufferBegin(&g_dvrBB, target, rc.right, rc.bottom);
    HBRUSH bg;
    int activeIdx = DvrActiveIdx();
    const DvrFrame *cur = DvrGetFrame(activeIdx);
    int y = 52;
    int laneH = 52;
    int gap = 6;
    int pad = 14;
    RECT bottomL, bottomR;

    if (!hdc) return;

    bg = CreateSolidBrush(g_ui.bgWindow);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);
    SetBkMode(hdc, TRANSPARENT);

    /* Status strip on top right */
    {
        char st[160];
        RECT sr = {pad, 36, rc.right - pad, 50};
        SelectObject(hdc, g_fontSmall ? g_fontSmall : g_fontBody);
        SetTextColor(hdc, g_ui.textSecondary);
        snprintf(st, sizeof(st),
                 "Buffer: %d / %d frames  |  Mode: %s  |  Playhead: %s  |  Click or drag timeline to scrub",
                 g_dvrCount, DVR_MAX_FRAMES,
                 g_dvrRecording ? "RECORDING LIVE" : "PAUSED",
                 (g_dvrSelIdx < 0) ? "LIVE" : "SCRUBBED");
        DrawTextA(hdc, st, -1, &sr, DT_LEFT | DT_SINGLELINE);
    }

    /* 4 Multi-Lane Timelines */
    g_dvrTimelineRc.left = pad + 84;
    g_dvrTimelineRc.top = y;
    g_dvrTimelineRc.right = rc.right - pad - 12;
    g_dvrTimelineRc.bottom = y + laneH * 4 + gap * 3;

    {
        RECT r0 = {pad, y, rc.right - pad, y + laneH};
        RECT r1 = {pad, y + (laneH + gap), rc.right - pad, y + (laneH + gap) + laneH};
        RECT r2 = {pad, y + 2 * (laneH + gap), rc.right - pad, y + 2 * (laneH + gap) + laneH};
        RECT r3 = {pad, y + 3 * (laneH + gap), rc.right - pad, y + 3 * (laneH + gap) + laneH};
        DvrDrawLane(hdc, r0, "CPU %", g_mainConfig.corGraficoCpu, 0, activeIdx);
        DvrDrawLane(hdc, r1, "RAM %", g_mainConfig.corGraficoRam, 1, activeIdx);
        DvrDrawLane(hdc, r2, "GPU %", g_mainConfig.corGraficoGpu, 2, activeIdx);
        DvrDrawLane(hdc, r3, "I/O+NET", g_mainConfig.corGraficoNetDown, 3, activeIdx);
    }

    y = g_dvrTimelineRc.bottom + 12;

    /* Bottom Split: Left = Frame Inspector, Right = A vs B Forensic Diff */
    {
        int mid = (rc.right - pad * 2 - 12) / 2;
        bottomL.left = pad;
        bottomL.top = y;
        bottomL.right = pad + mid;
        bottomL.bottom = rc.bottom - pad;

        bottomR.left = bottomL.right + 12;
        bottomR.top = y;
        bottomR.right = rc.right - pad;
        bottomR.bottom = rc.bottom - pad;
    }

    UiDrawElevatedCard(hdc, bottomL, 8, g_ui.bgCard, g_ui.border, 1);
    UiDrawElevatedCard(hdc, bottomR, 8, g_ui.bgCard, g_ui.border, 1);

    /* Left Card: Frame Inspector */
    {
        int lx = bottomL.left + 14;
        int ly = bottomL.top + 10;
        int lw = (bottomL.right - bottomL.left) - 28;
        RECT hr = {lx, ly, lx + lw, ly + 22};

        SelectObject(hdc, g_fontHeading ? g_fontHeading : g_fontBody);
        SetTextColor(hdc, g_ui.textPrimary);
        if (cur)
        {
            char hdr[128];
            snprintf(hdr, sizeof(hdr), "Frame #%d, %02d:%02d:%02d (Health %d/100)",
                     activeIdx + 1, cur->ts.wHour, cur->ts.wMinute, cur->ts.wSecond,
                     cur->healthScore);
            DrawTextA(hdc, hdr, -1, &hr, DT_LEFT | DT_SINGLELINE);
            ly += 26;

            SelectObject(hdc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            if (cur->marker[0])
            {
                RECT mr = {lx, ly, lx + lw, ly + 20};
                SetTextColor(hdc, cur->isAnomaly ? RGB(248, 113, 113) : RGB(56, 189, 248));
                snprintf(hdr, sizeof(hdr), "TAG: %s", cur->marker);
                DrawTextA(hdc, hdr, -1, &mr, DT_LEFT | DT_SINGLELINE);
                ly += 22;
            }

            {
                char line1[160], line2[160], line3[160];
                RECT r1 = {lx, ly, lx + lw, ly + 20};
                RECT r2 = {lx, ly + 21, lx + lw, ly + 41};
                RECT r3 = {lx, ly + 42, lx + lw, ly + 62};
                SetTextColor(hdc, g_ui.textPrimary);
                snprintf(line1, sizeof(line1), "CPU: %.1f%%   |   RAM: %.1f%%   |   Temp: %.1f C",
                         cur->cpu, cur->ram, cur->temp);
                snprintf(line2, sizeof(line2), "GPU: %.1f%%   |   VRAM: %.0f MB   |   Ping: %s",
                         cur->gpu, cur->vramMB,
                         cur->pingMs >= 0 ? "" : "N/A");
                if (cur->pingMs >= 0)
                    snprintf(line2, sizeof(line2), "GPU: %.1f%%   |   VRAM: %.0f MB   |   Ping: %.0f ms",
                             cur->gpu, cur->vramMB, cur->pingMs);
                snprintf(line3, sizeof(line3), "Disk R/W: %.1f / %.1f MB/s   |   Net D/U: %.2f / %.2f MB/s",
                         cur->diskReadMBs, cur->diskWriteMBs, cur->netDownMBs, cur->netUpMBs);
                DrawTextA(hdc, line1, -1, &r1, DT_LEFT | DT_SINGLELINE);
                DrawTextA(hdc, line2, -1, &r2, DT_LEFT | DT_SINGLELINE);
                DrawTextA(hdc, line3, -1, &r3, DT_LEFT | DT_SINGLELINE);
                ly += 70;
            }

            {
                RECT th = {lx, ly, lx + lw, ly + 20};
                int k;
                SelectObject(hdc, g_fontSubheading ? g_fontSubheading : g_fontBody);
                SetTextColor(hdc, g_ui.accent);
                DrawTextA(hdc, "Top Culprit Processes at this Timestamp:", -1, &th, DT_LEFT | DT_SINGLELINE);
                ly += 22;
                SelectObject(hdc, g_fontSmall ? g_fontSmall : g_fontBody);
                SetTextColor(hdc, g_ui.textSecondary);
                for (k = 0; k < cur->procCount && ly + 18 < bottomL.bottom - 8; k++)
                {
                    char pl[128];
                    RECT pr = {lx, ly, lx + lw, ly + 18};
                    snprintf(pl, sizeof(pl), "%d. %-24s  PID %-6lu  CPU %5.1f%%   RAM %.0f MB",
                             k + 1, cur->procs[k].exe, (unsigned long)cur->procs[k].pid,
                             cur->procs[k].cpu, cur->procs[k].ramMB);
                    DrawTextA(hdc, pl, -1, &pr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                    ly += 19;
                }
            }
        }
        else
        {
            DrawTextA(hdc, "Waiting for DVR telemetry frames...", -1, &hr, DT_LEFT | DT_SINGLELINE);
        }
    }

    /* Right Card: Frame A vs Frame B Forensic Diff */
    {
        int rx = bottomR.left + 14;
        int ry = bottomR.top + 10;
        int rw = (bottomR.right - bottomR.left) - 28;
        RECT hr = {rx, ry, rx + rw, ry + 22};
        const DvrFrame *fa = DvrGetFrame(g_dvrPinA);
        const DvrFrame *fb = DvrGetFrame(g_dvrPinB);

        SelectObject(hdc, g_fontHeading ? g_fontHeading : g_fontBody);
        SetTextColor(hdc, g_ui.textPrimary);
        DrawTextA(hdc, "Forensic Diff  (Pin A vs Pin B)", -1, &hr, DT_LEFT | DT_SINGLELINE);
        ry += 26;

        SelectObject(hdc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        if (fa && fb)
        {
            char sub[128];
            RECT sr = {rx, ry, rx + rw, ry + 20};
            SetTextColor(hdc, g_ui.textMuted);
            snprintf(sub, sizeof(sub), "A: #%d (%02d:%02d:%02d)   vs   B: #%d (%02d:%02d:%02d)",
                     g_dvrPinA + 1, fa->ts.wHour, fa->ts.wMinute, fa->ts.wSecond,
                     g_dvrPinB + 1, fb->ts.wHour, fb->ts.wMinute, fb->ts.wSecond);
            DrawTextA(hdc, sub, -1, &sr, DT_LEFT | DT_SINGLELINE);
            ry += 26;

            DvrDrawDeltaRow(hdc, rx, ry, rw, "CPU", fa->cpu, fb->cpu, "%", 1); ry += 22;
            DvrDrawDeltaRow(hdc, rx, ry, rw, "RAM", fa->ram, fb->ram, "%", 1); ry += 22;
            DvrDrawDeltaRow(hdc, rx, ry, rw, "GPU", fa->gpu, fb->gpu, "%", 1); ry += 22;
            DvrDrawDeltaRow(hdc, rx, ry, rw, "Temp", fa->temp, fb->temp, "C", 1); ry += 22;
            DvrDrawDeltaRow(hdc, rx, ry, rw, "Disk I/O",
                            fa->diskReadMBs + fa->diskWriteMBs,
                            fb->diskReadMBs + fb->diskWriteMBs, "MB/s", 1); ry += 22;
            DvrDrawDeltaRow(hdc, rx, ry, rw, "Net I/O",
                            fa->netDownMBs + fa->netUpMBs,
                            fb->netDownMBs + fb->netUpMBs, "MB/s", 0); ry += 22;
            DvrDrawDeltaRow(hdc, rx, ry, rw, "Health",
                            (double)fa->healthScore, (double)fb->healthScore, "", 0);
        }
        else
        {
            RECT ir = {rx, ry, rx + rw, ry + 80};
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextA(hdc,
                      "Scrub to any timestamp and click [Pin A] (green), then scrub to another "
                      "timestamp and click [Pin B] (orange) to compare exact before-and-after "
                      "resource deltas and export a targeted HTML Incident Bundle.",
                      -1, &ir, DT_LEFT | DT_WORDBREAK);
        }
    }

    BitBlt(target, 0, 0, rc.right, rc.bottom, hdc, 0, 0, SRCCOPY);
}

static void DvrScrubFromX(int mx)
{
    int plotW = g_dvrTimelineRc.right - g_dvrTimelineRc.left;
    double ratio;
    int idx;
    if (g_dvrCount <= 1 || plotW <= 0)
        return;
    ratio = (double)(mx - g_dvrTimelineRc.left) / (double)plotW;
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    idx = (int)(ratio * (double)(g_dvrCount - 1) + 0.5);
    if (idx < 0) idx = 0;
    if (idx >= g_dvrCount) idx = g_dvrCount - 1;
    g_dvrSelIdx = (idx == g_dvrCount - 1) ? -1 : idx;
}

static void DvrJumpAnomaly(int dir)
{
    int cur = DvrActiveIdx();
    int i;
    if (cur < 0 || g_dvrCount <= 0) return;
    if (dir < 0)
    {
        for (i = cur - 1; i >= 0; i--)
        {
            const DvrFrame *f = DvrGetFrame(i);
            if (f && (f->isAnomaly || f->isBookmark)) { g_dvrSelIdx = i; return; }
        }
    }
    else
    {
        for (i = cur + 1; i < g_dvrCount; i++)
        {
            const DvrFrame *f = DvrGetFrame(i);
            if (f && (f->isAnomaly || f->isBookmark)) { g_dvrSelIdx = i; return; }
        }
    }
}

static HWND DvrBtn(HWND parent, const char *txt, int x, int w, int id)
{
    HWND h = CreateWindowExA(0, "BUTTON", txt,
                             WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                             x, 6, w, 24, parent, (HMENU)(UINT_PTR)id,
                             GetModuleHandleA(NULL), NULL);
    if (h && g_fontSmall)
        SendMessageA(h, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
    return h;
}

static LRESULT CALLBACK DvrWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        int x = 14;
        g_hDvrBtnRec = DvrBtn(hwnd, g_dvrRecording ? "REC: ON" : "REC: PAUSED", x, 86, IDC_DVR_REC); x += 92;
        g_hDvrBtnPlay = DvrBtn(hwnd, "Play", x, 58, IDC_DVR_PLAY); x += 64;
        g_hDvrBtnSpeed = DvrBtn(hwnd, "1x", x, 42, IDC_DVR_SPEED); x += 48;
        DvrBtn(hwnd, "< Anomaly", x, 78, IDC_DVR_PREV_AN); x += 84;
        DvrBtn(hwnd, "Anomaly >", x, 78, IDC_DVR_NEXT_AN); x += 84;
        DvrBtn(hwnd, "Bookmark", x, 74, IDC_DVR_BOOKMARK); x += 80;
        DvrBtn(hwnd, "Pin A", x, 54, IDC_DVR_PIN_A); x += 60;
        DvrBtn(hwnd, "Pin B", x, 54, IDC_DVR_PIN_B); x += 60;
        DvrBtn(hwnd, "Export CSV", x, 80, IDC_DVR_EXPORT); x += 86;
        DvrBtn(hwnd, "Load CSV", x, 74, IDC_DVR_LOAD); x += 80;
        DvrBtn(hwnd, "Incident HTML", x, 96, IDC_DVR_HTML); x += 102;
        DvrBtn(hwnd, "Clear", x, 54, IDC_DVR_CLEAR);
        UiApplyWindowFrame(hwnd);
        return 0;
    }
    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        if (id == IDC_DVR_REC)
        {
            Dvr_SetRecording(!g_dvrRecording);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        else if (id == IDC_DVR_PLAY)
        {
            g_dvrPlaying = !g_dvrPlaying;
            if (g_dvrPlaying)
            {
                if (g_dvrSelIdx < 0 || g_dvrSelIdx >= g_dvrCount - 1)
                    g_dvrSelIdx = 0;
                SetTimer(hwnd, DVR_TIMER_PLAY, 1000 / kDvrSpeeds[g_dvrSpeedIdx], NULL);
                SetWindowTextA(g_hDvrBtnPlay, "Pause");
            }
            else
            {
                KillTimer(hwnd, DVR_TIMER_PLAY);
                SetWindowTextA(g_hDvrBtnPlay, "Play");
            }
        }
        else if (id == IDC_DVR_SPEED)
        {
            char sp[16];
            g_dvrSpeedIdx = (g_dvrSpeedIdx + 1) % 4;
            snprintf(sp, sizeof(sp), "%dx", kDvrSpeeds[g_dvrSpeedIdx]);
            SetWindowTextA(g_hDvrBtnSpeed, sp);
            if (g_dvrPlaying)
                SetTimer(hwnd, DVR_TIMER_PLAY, 1000 / kDvrSpeeds[g_dvrSpeedIdx], NULL);
        }
        else if (id == IDC_DVR_PREV_AN)
        {
            DvrJumpAnomaly(-1);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        else if (id == IDC_DVR_NEXT_AN)
        {
            DvrJumpAnomaly(1);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        else if (id == IDC_DVR_BOOKMARK)
        {
            int cur = DvrActiveIdx();
            DvrFrame *f = DvrGetFrameMut(cur);
            if (f)
            {
                f->isBookmark = 1;
                strncpy_s(f->marker, sizeof(f->marker), "Manual Bookmark", _TRUNCATE);
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        else if (id == IDC_DVR_PIN_A)
        {
            g_dvrPinA = DvrActiveIdx();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        else if (id == IDC_DVR_PIN_B)
        {
            g_dvrPinB = DvrActiveIdx();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        else if (id == IDC_DVR_EXPORT)
        {
            DvrExportCsv(hwnd);
        }
        else if (id == IDC_DVR_LOAD)
        {
            DvrLoadCsv(hwnd);
        }
        else if (id == IDC_DVR_HTML)
        {
            DvrExportHtmlReport(hwnd);
        }
        else if (id == IDC_DVR_CLEAR)
        {
            if (MessageBoxA(hwnd, "Clear all recorded DVR frames from RAM?",
                            "Time-Travel DVR", MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                g_dvrCount = 0;
                g_dvrHead = 0;
                g_dvrSelIdx = -1;
                g_dvrPinA = -1;
                g_dvrPinB = -1;
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == DVR_TIMER_PLAY)
        {
            if (g_dvrSelIdx < 0) g_dvrSelIdx = 0;
            g_dvrSelIdx++;
            if (g_dvrSelIdx >= g_dvrCount - 1)
            {
                g_dvrSelIdx = -1;
                g_dvrPlaying = 0;
                KillTimer(hwnd, DVR_TIMER_PLAY);
                if (g_hDvrBtnPlay) SetWindowTextA(g_hDvrBtnPlay, "Play");
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
    {
        int mx = GET_X_LPARAM(lParam);
        int my = GET_Y_LPARAM(lParam);
        if (my >= g_dvrTimelineRc.top && my <= g_dvrTimelineRc.bottom &&
            mx >= g_dvrTimelineRc.left && mx <= g_dvrTimelineRc.right)
        {
            g_dvrDragging = 1;
            SetCapture(hwnd);
            DvrScrubFromX(mx);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_dvrDragging)
        {
            DvrScrubFromX(GET_X_LPARAM(lParam));
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g_dvrDragging)
        {
            g_dvrDragging = 0;
            ReleaseCapture();
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        RECT rc;
        HDC hdc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        DvrPaint(hwnd, hdc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_CLOSE:
        KillTimer(hwnd, DVR_TIMER_PLAY);
        g_dvrPlaying = 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_hDvrWnd = NULL;
        g_hDvrBtnRec = NULL;
        g_hDvrBtnPlay = NULL;
        g_hDvrBtnSpeed = NULL;
        UiBackBufferFree(&g_dvrBB);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void Dvr_Open(HWND hwndParent)
{
    WNDCLASSA wc;
    if (g_hDvrWnd && IsWindow(g_hDvrWnd))
    {
        ShowWindow(g_hDvrWnd, SW_RESTORE);
        SetForegroundWindow(g_hDvrWnd);
        return;
    }
    if (!GetClassInfoA(GetModuleHandleA(NULL), DVR_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = DvrWndProc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = DVR_WND_CLASS;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        RegisterClassA(&wc);
    }
    g_hDvrWnd = CreateWindowExA(0, DVR_WND_CLASS,
                                "WinMon Time-Travel DVR & Black-Box Flight Recorder",
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 1020, 620,
                                hwndParent, NULL, GetModuleHandleA(NULL), NULL);
}

void Dvr_Cleanup(void)
{
    if (g_hDvrWnd && IsWindow(g_hDvrWnd))
        DestroyWindow(g_hDvrWnd);
    g_hDvrWnd = NULL;
    UiBackBufferFree(&g_dvrBB);
    if (g_dvrRing)
    {
        free(g_dvrRing);
        g_dvrRing = NULL;
    }
    g_dvrCap = 0;
    g_dvrCount = 0;
    g_dvrHead = 0;
}
