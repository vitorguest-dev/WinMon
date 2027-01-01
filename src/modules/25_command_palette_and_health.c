#include "../exocet.h"

/* ========================================================================= */
/* 25_command_palette_and_health.c                                           */
/*   1. Real-Time System Health Score & Welford Z-Score Anomaly Engine       */
/*   2. Linear-Regression Process Memory Leak Detector                       */
/*   3. Universal Fuzzy-Search Command Palette (Ctrl+P)                      */
/* ========================================================================= */

HWND hBtnCmdPalette = NULL;
HWND hBtnAutoPilot  = NULL;
HWND hBtnSysLab     = NULL;
HWND hBtnNetPro     = NULL;

/* ------------------------------------------------------------------------- */
/* Part 1: Welford Online Statistics & Health Engine                         */
/* ------------------------------------------------------------------------- */

typedef struct
{
    ULONGLONG n;
    double mean;
    double m2;
    ULONGLONG lastAnomalyTick;
} WelfordStat;

static WelfordStat g_statCpu  = {0};
static WelfordStat g_statRam  = {0};
static WelfordStat g_statTemp = {0};
static WelfordStat g_statDisk = {0};
static WelfordStat g_statNet  = {0};
static WelfordStat g_statPing = {0};

static HealthAnomalyEvent g_anomalies[HEALTH_MAX_ANOMALIES];
static int g_anomalyCount = 0;
static unsigned g_anomalyRev = 0;
static SystemHealthSnapshot g_healthSnap = {100, "A+", 100, 100, 100, 100, 100, 100, "Collecting baseline telemetry...", 0};

/* Process RAM tracking for linear-regression memory leak detection */
#define LEAK_TRACK_MAX     96
#define LEAK_SAMPLES_MAX   30

typedef struct
{
    DWORD pid;
    char exeFile[MAX_PATH];
    double ramMB[LEAK_SAMPLES_MAX];
    ULONGLONG tickMs[LEAK_SAMPLES_MAX];
    int count;
    int pos;
    ULONGLONG lastSeenTick;
} LeakTracker;

static LeakTracker g_leakTrackers[LEAK_TRACK_MAX];
static ULONGLONG g_lastLeakSampleTick = 0;

static void WelfordPush(WelfordStat *s, double x, double *outMean, double *outStd)
{
    double delta, delta2;
    double prevMean = s->mean;
    double prevStd = (s->n > 1) ? sqrt(s->m2 / (double)(s->n - 1)) : 0.0;
    if (outMean) *outMean = prevMean;
    if (outStd)  *outStd  = prevStd;

    s->n++;
    delta = x - s->mean;
    s->mean += delta / (double)s->n;
    delta2 = x - s->mean;
    s->m2 += delta * delta2;

    /* Exponential decay after 600 samples so baseline adapts to workload shifts */
    if (s->n > 600)
    {
        s->n = 300;
        s->m2 *= 0.5;
    }
}

static void HealthRecordAnomaly(const char *metric, double val, double mean,
                                double z, const char *severity, const char *culprit)
{
    HealthAnomalyEvent ev;
    ZeroMemory(&ev, sizeof(ev));
    GetLocalTime(&ev.timestamp);
    strncpy_s(ev.metric, sizeof(ev.metric), metric ? metric : "Metric", _TRUNCATE);
    ev.value = val;
    ev.baselineMean = mean;
    ev.zScore = z;
    strncpy_s(ev.severity, sizeof(ev.severity), severity ? severity : "WARN", _TRUNCATE);
    strncpy_s(ev.culprit, sizeof(ev.culprit), (culprit && culprit[0]) ? culprit : "System", _TRUNCATE);

    if (g_anomalyCount < HEALTH_MAX_ANOMALIES)
    {
        g_anomalies[g_anomalyCount++] = ev;
    }
    else
    {
        memmove(&g_anomalies[0], &g_anomalies[1],
                (HEALTH_MAX_ANOMALIES - 1) * sizeof(HealthAnomalyEvent));
        g_anomalies[HEALTH_MAX_ANOMALIES - 1] = ev;
    }
    g_anomalyRev++;
}

static void HealthCheckMetricAnomaly(WelfordStat *st, const char *name,
                                     double val, double minDelta,
                                     double minAbsFloor, const char *culprit)
{
    double mean = 0.0, std = 0.0;
    ULONGLONG now = GetTickCount64();
    if (isnan(val) || isinf(val))
        return;

    WelfordPush(st, val, &mean, &std);
    if (st->n < 15)
        return; /* warm-up baseline */

    if (std < 1.0)
        std = 1.0;

    if (val >= minAbsFloor && (val - mean) >= minDelta)
    {
        double z = (val - mean) / std;
        if (z >= 3.2 && (now - st->lastAnomalyTick) >= 15000ULL)
        {
            st->lastAnomalyTick = now;
            HealthRecordAnomaly(name, val, mean, z, (z >= 5.0) ? "CRIT" : "WARN", culprit);
        }
    }
}

static void HealthSampleLeaks(void)
{
    ULONGLONG now = GetTickCount64();
    int i, j;

    /* Sample every 5 seconds to span ~2.5 minutes across 30 samples */
    if (g_lastLeakSampleTick != 0 && (now - g_lastLeakSampleTick) < 5000ULL)
        return;
    g_lastLeakSampleTick = now;

    /* Track top RAM consumers (> 30 MB) */
    for (i = 0; i < totalListaProcessos; i++)
    {
        DWORD pid = listaProcessos[i].pid;
        double mb = (double)listaProcessos[i].memUsageMB;
        int slot = -1;
        int oldestSlot = 0;
        ULONGLONG oldestTick = (ULONGLONG)-1;

        if (pid == 0 || mb < 30.0)
            continue;

        for (j = 0; j < LEAK_TRACK_MAX; j++)
        {
            if (g_leakTrackers[j].pid == pid && g_leakTrackers[j].count > 0)
            {
                slot = j;
                break;
            }
            if (g_leakTrackers[j].count == 0 && slot < 0)
                slot = j;
            if (g_leakTrackers[j].lastSeenTick < oldestTick)
            {
                oldestTick = g_leakTrackers[j].lastSeenTick;
                oldestSlot = j;
            }
        }
        if (slot < 0)
        {
            slot = oldestSlot;
            g_leakTrackers[slot].count = 0;
            g_leakTrackers[slot].pos = 0;
        }

        if (g_leakTrackers[slot].pid != pid)
        {
            g_leakTrackers[slot].pid = pid;
            g_leakTrackers[slot].count = 0;
            g_leakTrackers[slot].pos = 0;
            strncpy_s(g_leakTrackers[slot].exeFile, sizeof(g_leakTrackers[slot].exeFile),
                      listaProcessos[i].exeFile, _TRUNCATE);
        }

        {
            int p = g_leakTrackers[slot].pos;
            g_leakTrackers[slot].ramMB[p] = mb;
            g_leakTrackers[slot].tickMs[p] = now;
            g_leakTrackers[slot].pos = (p + 1) % LEAK_SAMPLES_MAX;
            if (g_leakTrackers[slot].count < LEAK_SAMPLES_MAX)
                g_leakTrackers[slot].count++;
            g_leakTrackers[slot].lastSeenTick = now;
        }
    }

    /* Expire dead processes not seen in 20 seconds */
    for (j = 0; j < LEAK_TRACK_MAX; j++)
    {
        if (g_leakTrackers[j].count > 0 && (now - g_leakTrackers[j].lastSeenTick) > 20000ULL)
        {
            g_leakTrackers[j].pid = 0;
            g_leakTrackers[j].count = 0;
            g_leakTrackers[j].pos = 0;
        }
    }
}

static int ClampScore(double v)
{
    if (v < 0.0) return 0;
    if (v > 100.0) return 100;
    return (int)(v + 0.5);
}

void HealthEngine_Tick(void)
{
    double temp = ObterTemperaturaMaxima();
    double diskMBs = (ultimoDiskRead + ultimoDiskWrite) / 1048576.0;
    double netMBs  = (ultimoNetDown + ultimoNetUp) / 1048576.0;
    double pingMs  = NAN;
    int sCpu, sRam, sTemp, sDisk, sNet, sSec, overall;
    char culpritCpu[96], culpritRam[96], culpritNet[96];

    {
        PingEstado pe;
        WifiEstado we;
        PingWifiObter(&pe, &we);
        if (pe.ativo && !pe.semGateway && pe.ultimoMs >= 0.0)
            pingMs = pe.ultimoMs;
    }

    snprintf(culpritCpu, sizeof(culpritCpu), "%s (%.1f%%)",
             g_topCpuName[0] ? g_topCpuName : "System", g_topCpuVal);
    snprintf(culpritRam, sizeof(culpritRam), "%s (%.0f MB)",
             g_topRamName[0] ? g_topRamName : "System", g_topRamMB);
    snprintf(culpritNet, sizeof(culpritNet), "%s (%.1f KB/s)",
             g_topNetName[0] ? g_topNetName : "Network", g_topNetBps / 1024.0);

    HealthCheckMetricAnomaly(&g_statCpu,  "CPU %",       ultimoCpuPercent, 25.0, 65.0, culpritCpu);
    HealthCheckMetricAnomaly(&g_statRam,  "RAM %",       ultimoRamPercent, 10.0, 82.0, culpritRam);
    if (temp > 10.0)
        HealthCheckMetricAnomaly(&g_statTemp, "Temp C",  temp,             10.0, 78.0, culpritCpu);
    HealthCheckMetricAnomaly(&g_statDisk, "Disk MB/s",   diskMBs,          80.0, 120.0, culpritCpu);
    HealthCheckMetricAnomaly(&g_statNet,  "Net MB/s",    netMBs,           15.0, 20.0, culpritNet);
    if (!isnan(pingMs))
        HealthCheckMetricAnomaly(&g_statPing, "Ping ms", pingMs,           45.0, 90.0, "Gateway/WAN");

    HealthSampleLeaks();

    /* Compute subsystem scores (0..100) */
    if (ultimoCpuPercent <= 50.0)
        sCpu = 100 - (int)(ultimoCpuPercent * 0.25);
    else
        sCpu = ClampScore(87.5 - (ultimoCpuPercent - 50.0) * 1.55);

    if (ultimoRamPercent <= 65.0)
        sRam = 100 - (int)(ultimoRamPercent * 0.20);
    else
        sRam = ClampScore(87.0 - (ultimoRamPercent - 65.0) * 2.2);

    if (temp <= 1.0)
        sTemp = 95; /* sensor unavailable -> neutral */
    else if (temp <= 65.0)
        sTemp = 100;
    else if (temp <= 80.0)
        sTemp = ClampScore(100.0 - (temp - 65.0) * 1.8);
    else
        sTemp = ClampScore(73.0 - (temp - 80.0) * 3.5);

    {
        double dPen = 0.0;
        if (ultimoDiscoUsoPercent > 85.0)
            dPen += (ultimoDiscoUsoPercent - 85.0) * 3.0;
        if (diskMBs > 250.0)
            dPen += 12.0;
        sDisk = ClampScore(100.0 - dPen);
    }

    {
        double nPen = 0.0;
        if (!isnan(pingMs))
        {
            if (pingMs > 150.0) nPen += 35.0;
            else if (pingMs > 80.0) nPen += 18.0;
            else if (pingMs > 40.0) nPen += 6.0;
        }
        sNet = ClampScore(100.0 - nPen);
    }

    {
        int secPen = 0;
        if (alertaGlobalAtivo) secPen += 15;
        if (g_secCamActiveCount > 0) secPen += 5;
        if (g_secMicActiveCount > 0) secPen += 5;
        sSec = ClampScore(100.0 - (double)secPen);
    }

    overall = ClampScore(sCpu * 0.24 + sRam * 0.24 + sTemp * 0.20 +
                         sDisk * 0.12 + sNet * 0.10 + sSec * 0.10);

    g_healthSnap.overallScore = overall;
    g_healthSnap.cpuScore     = sCpu;
    g_healthSnap.ramScore     = sRam;
    g_healthSnap.thermalScore = sTemp;
    g_healthSnap.diskScore    = sDisk;
    g_healthSnap.netScore     = sNet;
    g_healthSnap.securityScore = sSec;
    g_healthSnap.samplesAnalyzed++;

    if (overall >= 95)      strcpy_s(g_healthSnap.grade, sizeof(g_healthSnap.grade), "A+");
    else if (overall >= 88) strcpy_s(g_healthSnap.grade, sizeof(g_healthSnap.grade), "A");
    else if (overall >= 78) strcpy_s(g_healthSnap.grade, sizeof(g_healthSnap.grade), "B");
    else if (overall >= 65) strcpy_s(g_healthSnap.grade, sizeof(g_healthSnap.grade), "C");
    else if (overall >= 50) strcpy_s(g_healthSnap.grade, sizeof(g_healthSnap.grade), "D");
    else                    strcpy_s(g_healthSnap.grade, sizeof(g_healthSnap.grade), "F");

    if (overall >= 88)
        snprintf(g_healthSnap.summary, sizeof(g_healthSnap.summary),
                 "Optimal posture, all subsystems nominal (%d anomalies recorded)", g_anomalyCount);
    else if (overall >= 70)
        snprintf(g_healthSnap.summary, sizeof(g_healthSnap.summary),
                 "Moderate load, watch %s (CPU %.0f%%, RAM %.0f%%)",
                 (sCpu <= sRam) ? "CPU" : "Memory", ultimoCpuPercent, ultimoRamPercent);
    else
        snprintf(g_healthSnap.summary, sizeof(g_healthSnap.summary),
                 "Degraded health, high pressure detected (CPU %.0f%%, RAM %.0f%%, Temp %.0fC)",
                 ultimoCpuPercent, ultimoRamPercent, temp);
}

void HealthEngine_GetSnapshot(SystemHealthSnapshot *out)
{
    if (out) *out = g_healthSnap;
}

int HealthEngine_GetAnomalies(HealthAnomalyEvent *out, int maxCount)
{
    int i, n;
    if (!out || maxCount <= 0) return 0;
    n = (g_anomalyCount < maxCount) ? g_anomalyCount : maxCount;
    for (i = 0; i < n; i++)
        out[i] = g_anomalies[g_anomalyCount - 1 - i]; /* newest first */
    return n;
}

unsigned HealthEngine_GetAnomalyRev(void)
{
    return g_anomalyRev;
}

void HealthEngine_ClearAnomalies(void)
{
    g_anomalyCount = 0;
    g_anomalyRev++;
}

static int CompareLeaksDesc(const void *a, const void *b)
{
    const HealthLeakSuspect *la = (const HealthLeakSuspect *)a;
    const HealthLeakSuspect *lb = (const HealthLeakSuspect *)b;
    return (lb->slopeMBPerMin > la->slopeMBPerMin) - (lb->slopeMBPerMin < la->slopeMBPerMin);
}

int HealthEngine_DetectMemoryLeaks(HealthLeakSuspect *out, int maxCount)
{
    int i, k, found = 0;
    if (!out || maxCount <= 0) return 0;

    for (i = 0; i < LEAK_TRACK_MAX; i++)
    {
        const LeakTracker *lt = &g_leakTrackers[i];
        int n = lt->count;
        int startIdx;
        double sumX = 0.0, sumY = 0.0, sumXY = 0.0, sumXX = 0.0;
        double t0;
        double denom, slopePerMin;
        double firstMB, lastMB;

        if (n < 6) continue; /* need at least ~30s of samples */

        startIdx = (lt->count < LEAK_SAMPLES_MAX) ? 0 : lt->pos;
        t0 = (double)lt->tickMs[startIdx];
        firstMB = lt->ramMB[startIdx];
        lastMB  = lt->ramMB[(startIdx + n - 1) % LEAK_SAMPLES_MAX];

        if (lastMB - firstMB < 4.0)
            continue; /* must have grown by at least 4 MB */

        for (k = 0; k < n; k++)
        {
            int idx = (startIdx + k) % LEAK_SAMPLES_MAX;
            double x = ((double)lt->tickMs[idx] - t0) / 60000.0; /* minutes */
            double y = lt->ramMB[idx];
            sumX  += x;
            sumY  += y;
            sumXY += x * y;
            sumXX += x * x;
        }
        denom = (double)n * sumXX - sumX * sumX;
        if (denom <= 1e-6) continue;
        slopePerMin = ((double)n * sumXY - sumX * sumY) / denom;

        if (slopePerMin >= 3.0) /* growing >= 3 MB/min */
        {
            HealthLeakSuspect ls;
            ls.pid = lt->pid;
            strncpy_s(ls.exeFile, sizeof(ls.exeFile), lt->exeFile, _TRUNCATE);
            ls.currentMB = lastMB;
            ls.slopeMBPerMin = slopePerMin;
            ls.samples = n;
            if (found < maxCount)
                out[found++] = ls;
        }
    }

    if (found > 1)
        qsort(out, (size_t)found, sizeof(HealthLeakSuspect), CompareLeaksDesc);
    return found;
}

/* ------------------------------------------------------------------------- */
/* Part 2: Universal Fuzzy-Search Command Palette (Ctrl+P) - Power Edition   */
/*   - 135+ integrated EXOCET, 3D Globe, NetPro, SysLab & Windows commands   */
/*   - Category filter pills (click or Tab key) + Recent command history     */
/*   - Inline calculator (= expr), unit converter (16gb, 1000mbps, 75c)      */
/*   - Quick action prefixes: kill/deep/sec/block <proc>, ping <host>        */
/* ------------------------------------------------------------------------- */

#define CP_WND_CLASS   "ExocetCommandPaletteClass"
#define IDC_CP_SEARCH  9101
#define CP_MAX_RESULTS 320
#define CP_MAX_RECENT  8

typedef enum
{
    CP_ACT_TAB = 0,
    CP_ACT_CMD,
    CP_ACT_NETPRO_TAB,
    CP_ACT_SYSLAB_TAB,
    CP_ACT_SEC_TAB,
    CP_ACT_GLOBE,
    CP_ACT_PROC_DETAIL,
    CP_ACT_PROC_DEEP,
    CP_ACT_PROC_SEC,
    CP_ACT_PROC_KILL,
    CP_ACT_PROC_BLOCK,
    CP_ACT_SYSTEM_UTIL,
    CP_ACT_SHELL,
    CP_ACT_COPY_TEXT,
    CP_ACT_PING_HOST
} CpActionType;

typedef struct
{
    char title[96];
    char subtitle[140];
    char category[20];
    char shortcut[24];
    CpActionType type;
    int param1;
    DWORD pid;
    char strArg[MAX_PATH];
    char strArg2[128];
    int score;
} CpItem;

static const char *kCpFilterCats[] = {
    "ALL", "RECENT", "SUITE", "NETPRO", "SYSLAB", "GLOBE", "SEC",
    "POWER", "NET", "THEME", "VOICE", "REPORT", "WIN", "TAB", "PROC"
};
#define CP_FILTER_COUNT ((int)(sizeof(kCpFilterCats) / sizeof(kCpFilterCats[0])))

static HWND g_hCpWnd    = NULL;
static HWND g_hCpEdit   = NULL;
static WNDPROC g_cpOldEditProc = NULL;
static CpItem g_cpItems[CP_MAX_RESULTS];
static int g_cpCount    = 0;
static int g_cpSelected = 0;
static int g_cpScroll   = 0;
static int g_cpHover    = -1;
static int g_cpCatFilter = 0; /* index into kCpFilterCats */
static RECT g_cpCatRects[CP_FILTER_COUNT];
static UiBackBuffer g_cpBB = {0};

/* Session Recent Command History */
static CpItem g_cpRecent[CP_MAX_RECENT];
static int g_cpRecentCount = 0;

#define CP_VISIBLE_ROWS 11
#define CP_ROW_H        38
#define CP_CAT_BAR_Y    54
#define CP_TOP_LIST_Y   84

static void CpPushRecent(const CpItem *it)
{
    int i;
    if (!it || it->type == CP_ACT_COPY_TEXT || it->type == CP_ACT_PROC_KILL)
        return;
    for (i = 0; i < g_cpRecentCount; i++)
    {
        if (strcmp(g_cpRecent[i].title, it->title) == 0)
        {
            if (i > 0)
            {
                CpItem tmp = g_cpRecent[i];
                memmove(&g_cpRecent[1], &g_cpRecent[0], (size_t)i * sizeof(CpItem));
                g_cpRecent[0] = tmp;
            }
            return;
        }
    }
    if (g_cpRecentCount < CP_MAX_RECENT)
    {
        memmove(&g_cpRecent[1], &g_cpRecent[0], (size_t)g_cpRecentCount * sizeof(CpItem));
        g_cpRecent[0] = *it;
        g_cpRecentCount++;
    }
    else
    {
        memmove(&g_cpRecent[1], &g_cpRecent[0], (size_t)(CP_MAX_RECENT - 1) * sizeof(CpItem));
        g_cpRecent[0] = *it;
    }
}

/* Safe recursive-descent math evaluator for "= <expr>" */
typedef struct { const char *p; int err; } CpCalcState;
static double CpCalcExpr(CpCalcState *s);

static void CpCalcSkip(CpCalcState *s)
{
    while (*s->p == ' ' || *s->p == '\t') s->p++;
}

static double CpCalcPrimary(CpCalcState *s)
{
    CpCalcSkip(s);
    if (*s->p == '(')
    {
        double v;
        s->p++;
        v = CpCalcExpr(s);
        CpCalcSkip(s);
        if (*s->p == ')') s->p++;
        else s->err = 1;
        return v;
    }
    if (*s->p == '-') { s->p++; return -CpCalcPrimary(s); }
    if (*s->p == '+') { s->p++; return CpCalcPrimary(s); }
    if ((*s->p >= '0' && *s->p <= '9') || *s->p == '.')
    {
        char *end = NULL;
        double v;
        if (s->p[0] == '0' && (s->p[1] == 'x' || s->p[1] == 'X'))
            v = (double)strtoull(s->p, &end, 16);
        else
            v = strtod(s->p, &end);
        if (end == s->p) { s->err = 1; return 0.0; }
        s->p = end;
        return v;
    }
    s->err = 1;
    return 0.0;
}

static double CpCalcTerm(CpCalcState *s)
{
    double v = CpCalcPrimary(s);
    for (;;)
    {
        CpCalcSkip(s);
        if (*s->p == '*') { s->p++; v *= CpCalcPrimary(s); }
        else if (*s->p == '/')
        {
            double d;
            s->p++;
            d = CpCalcPrimary(s);
            if (fabs(d) < 1e-12) { s->err = 1; return 0.0; }
            v /= d;
        }
        else if (*s->p == '%')
        {
            double d;
            s->p++;
            d = CpCalcPrimary(s);
            if (fabs(d) < 1e-12) { s->err = 1; return 0.0; }
            v = fmod(v, d);
        }
        else break;
    }
    return v;
}

static double CpCalcExpr(CpCalcState *s)
{
    double v = CpCalcTerm(s);
    for (;;)
    {
        CpCalcSkip(s);
        if (*s->p == '+') { s->p++; v += CpCalcTerm(s); }
        else if (*s->p == '-') { s->p++; v -= CpCalcTerm(s); }
        else break;
    }
    return v;
}

static int FuzzyMatchScore(const char *haystack, const char *needle)
{
    const char *h = haystack;
    const char *n = needle;
    int score = 0;
    int consecutive = 0;

    if (!needle || !needle[0]) return 100;
    if (!haystack || !haystack[0]) return 0;

    /* Fast substring check gets huge bonus */
    {
        char hl[220], nl[128];
        ParaMinusculas(hl, sizeof(hl), haystack);
        ParaMinusculas(nl, sizeof(nl), needle);
        if (strstr(hl, nl) != NULL)
        {
            if (strncmp(hl, nl, strlen(nl)) == 0)
                return 1000;
            return 600;
        }
    }

    while (*h && *n)
    {
        if (tolower((unsigned char)*h) == tolower((unsigned char)*n))
        {
            consecutive++;
            score += 15 + consecutive * 10;
            n++;
        }
        else
        {
            consecutive = 0;
        }
        h++;
    }
    return (*n == '\0') ? score : 0;
}

static int CompareCpDesc(const void *a, const void *b)
{
    const CpItem *ia = (const CpItem *)a;
    const CpItem *ib = (const CpItem *)b;
    return ib->score - ia->score;
}

static int CpPassesCatFilter(const char *cat)
{
    if (g_cpCatFilter <= 0 || g_cpCatFilter >= CP_FILTER_COUNT)
        return 1;
    if (strcmp(kCpFilterCats[g_cpCatFilter], "RECENT") == 0)
        return 0;
    return (_stricmp(cat, kCpFilterCats[g_cpCatFilter]) == 0);
}

static void CpAddRaw(const char *title, const char *sub, const char *cat, const char *shortcut,
                     CpActionType type, int p1, DWORD pid, const char *arg1, const char *arg2, int score)
{
    CpItem *it;
    if (g_cpCount >= CP_MAX_RESULTS) return;
    it = &g_cpItems[g_cpCount++];
    ZeroMemory(it, sizeof(*it));
    strncpy_s(it->title, sizeof(it->title), title, _TRUNCATE);
    strncpy_s(it->subtitle, sizeof(it->subtitle), sub, _TRUNCATE);
    strncpy_s(it->category, sizeof(it->category), cat, _TRUNCATE);
    strncpy_s(it->shortcut, sizeof(it->shortcut), shortcut ? shortcut : "", _TRUNCATE);
    it->type = type;
    it->param1 = p1;
    it->pid = pid;
    if (arg1) strncpy_s(it->strArg, sizeof(it->strArg), arg1, _TRUNCATE);
    if (arg2) strncpy_s(it->strArg2, sizeof(it->strArg2), arg2, _TRUNCATE);
    it->score = score;
}

static void CpAddIfMatch(const char *query, const char *title, const char *sub,
                         const char *cat, const char *shortcut,
                         CpActionType type, int p1, DWORD pid, const char *exe)
{
    char combined[420];
    int sc;
    if (g_cpCount >= CP_MAX_RESULTS) return;
    if (!CpPassesCatFilter(cat)) return;
    snprintf(combined, sizeof(combined), "%s %s %s", title, sub, cat);
    sc = FuzzyMatchScore(combined, query);
    if (sc <= 0) return;
    CpAddRaw(title, sub, cat, shortcut, type, p1, pid, exe, NULL, sc);
}

static void CpAddShellIfMatch(const char *query, const char *title, const char *sub,
                              const char *cat, const char *file, const char *params)
{
    char combined[420];
    int sc;
    if (g_cpCount >= CP_MAX_RESULTS) return;
    if (!CpPassesCatFilter(cat)) return;
    snprintf(combined, sizeof(combined), "%s %s %s %s", title, sub, cat, file ? file : "");
    sc = FuzzyMatchScore(combined, query);
    if (sc <= 0) return;
    CpAddRaw(title, sub, cat, "", CP_ACT_SHELL, 0, 0, file, params, sc);
}

static void CpTryInlineTools(const char *query)
{
    if (!query || !query[0]) return;

    /* 1. Inline Calculator: "= 1024 * 16" */
    if (query[0] == '=' && query[1] != '\0')
    {
        CpCalcState st = {query + 1, 0};
        double res = CpCalcExpr(&st);
        CpCalcSkip(&st);
        if (!st.err && *st.p == '\0' && !isnan(res) && !isinf(res))
        {
            char ttl[96], sub[140], valStr[64];
            if (fabs(res - floor(res + 0.5)) < 1e-9 && fabs(res) < 1e15)
                snprintf(valStr, sizeof(valStr), "%.0f", res);
            else
                snprintf(valStr, sizeof(valStr), "%.6g", res);
            snprintf(ttl, sizeof(ttl), "= %s", valStr);
            snprintf(sub, sizeof(sub), "Calculator result (Hex: 0x%llX) - Press Enter to copy",
                     (unsigned long long)(long long)res);
            CpAddRaw(ttl, sub, "CALC", "Copy", CP_ACT_COPY_TEXT, 0, 0, valStr, NULL, 2500);
        }
    }

    /* 2. Instant Unit Converter: e.g. "16gb", "4096mb", "1000mbps", "75c", "180f" */
    {
        char *end = NULL;
        double val = strtod(query, &end);
        if (end && end > query)
        {
            while (*end == ' ') end++;
            if (_stricmp(end, "gb") == 0)
            {
                char t[96], s[140], c[64];
                snprintf(c, sizeof(c), "%.2f MB", val * 1024.0);
                snprintf(t, sizeof(t), "%.2f GB = %.0f MB = %.4f TB", val, val * 1024.0, val / 1024.0);
                snprintf(s, sizeof(s), "Binary storage (%.0f MiB / %.2f GB decimal) - Enter to copy", val * 1024.0, val * 1.073741824);
                CpAddRaw(t, s, "CALC", "Copy", CP_ACT_COPY_TEXT, 0, 0, c, NULL, 2200);
            }
            else if (_stricmp(end, "mb") == 0)
            {
                char t[96], s[140], c[64];
                snprintf(c, sizeof(c), "%.3f GB", val / 1024.0);
                snprintf(t, sizeof(t), "%.0f MB = %.3f GB = %.0f KB", val, val / 1024.0, val * 1024.0);
                snprintf(s, sizeof(s), "Memory / Storage conversion - Press Enter to copy");
                CpAddRaw(t, s, "CALC", "Copy", CP_ACT_COPY_TEXT, 0, 0, c, NULL, 2200);
            }
            else if (_stricmp(end, "mbps") == 0)
            {
                char t[96], s[140], c[64];
                snprintf(c, sizeof(c), "%.2f MB/s", val / 8.0);
                snprintf(t, sizeof(t), "%.1f Mbps = %.2f MB/s (%.3f Gbps)", val, val / 8.0, val / 1000.0);
                snprintf(s, sizeof(s), "Network bandwidth conversion - Press Enter to copy");
                CpAddRaw(t, s, "CALC", "Copy", CP_ACT_COPY_TEXT, 0, 0, c, NULL, 2200);
            }
            else if (_stricmp(end, "c") == 0 || _stricmp(end, "degc") == 0)
            {
                char t[96], s[140], c[64];
                double f = val * 9.0 / 5.0 + 32.0;
                snprintf(c, sizeof(c), "%.1f F", f);
                snprintf(t, sizeof(t), "%.1f C = %.1f F = %.2f K", val, f, val + 273.15);
                snprintf(s, sizeof(s), "Temperature conversion - Press Enter to copy");
                CpAddRaw(t, s, "CALC", "Copy", CP_ACT_COPY_TEXT, 0, 0, c, NULL, 2200);
            }
            else if (_stricmp(end, "f") == 0)
            {
                char t[96], s[140], c[64];
                double cv = (val - 32.0) * 5.0 / 9.0;
                snprintf(c, sizeof(c), "%.1f C", cv);
                snprintf(t, sizeof(t), "%.1f F = %.1f C = %.2f K", val, cv, cv + 273.15);
                snprintf(s, sizeof(s), "Temperature conversion - Press Enter to copy");
                CpAddRaw(t, s, "CALC", "Copy", CP_ACT_COPY_TEXT, 0, 0, c, NULL, 2200);
            }
        }
    }

    /* 3. Quick Ping Prefix: "ping 1.1.1.1" or "ping google.com" */
    if (_strnicmp(query, "ping ", 5) == 0 && query[5] != '\0')
    {
        char host[72];
        char ttl[96], sub[140];
        strncpy_s(host, sizeof(host), query + 5, _TRUNCATE);
        snprintf(ttl, sizeof(ttl), "Ping Host Now: %s", host);
        snprintf(sub, sizeof(sub), "Send live ICMP echo probe to %s and display RTT", host);
        CpAddRaw(ttl, sub, "NET", "Enter", CP_ACT_PING_HOST, 0, 0, host, NULL, 2400);
    }

    /* 4. Quick Process Action Prefixes: kill / deep / sec / block <proc> */
    {
        CpActionType pAct = CP_ACT_PROC_DETAIL;
        const char *pPrefix = NULL;
        const char *pCat = "PROC";
        const char *pLabel = NULL;
        const char *needle = NULL;

        if (_strnicmp(query, "kill ", 5) == 0)       { pAct = CP_ACT_PROC_KILL;  pPrefix = "Terminate Process"; pCat = "POWER"; pLabel = "Kill (Confirm)"; needle = query + 5; }
        else if (_strnicmp(query, "deep ", 5) == 0)  { pAct = CP_ACT_PROC_DEEP;  pPrefix = "Deep Inspect";      pCat = "SEC";   pLabel = "Modules/Threads"; needle = query + 5; }
        else if (_strnicmp(query, "sec ", 4) == 0)   { pAct = CP_ACT_PROC_SEC;   pPrefix = "Security Verify";   pCat = "SEC";   pLabel = "SHA-256/Sign"; needle = query + 4; }
        else if (_strnicmp(query, "block ", 6) == 0) { pAct = CP_ACT_PROC_BLOCK; pPrefix = "Firewall Block";    pCat = "SEC";   pLabel = "1-Click FW"; needle = query + 6; }

        if (pPrefix && needle && needle[0])
        {
            int i, added = 0;
            for (i = 0; i < totalListaProcessos && added < 18; i++)
            {
                char t[128], s[140];
                if (listaProcessos[i].pid <= 4) continue;
                if (FuzzyMatchScore(listaProcessos[i].exeFile, needle) <= 0) continue;
                snprintf(t, sizeof(t), "%s: %s (PID %lu)", pPrefix, listaProcessos[i].exeFile, (unsigned long)listaProcessos[i].pid);
                snprintf(s, sizeof(s), "CPU %.1f%%  |  RAM %lu MB  |  %s",
                         listaProcessos[i].cpuPercent, (unsigned long)listaProcessos[i].memUsageMB, pLabel);
                CpAddRaw(t, s, pCat, "", pAct, 0, listaProcessos[i].pid, listaProcessos[i].exeFile, NULL, 2000 - added);
                added++;
            }
        }
    }
}

static void CpRebuildList(const char *rawQuery)
{
    static const char *kTabNames[NUM_ABAS] = {
        "Overview", "CPU", "Memory", "Temperature", "Disk", "Network", "GPU",
        "Processes", "Connections", "Settings", "Local Network", "Services",
        "Battery", "Fans", "System", "Topology"
    };
    char queryBuf[128] = "";
    const char *query = queryBuf;
    int savedCat = g_cpCatFilter;
    int i;

    g_cpCount = 0;
    if (rawQuery)
        strncpy_s(queryBuf, sizeof(queryBuf), rawQuery, _TRUNCATE);

    /* Allow "@net", "@win", "@power", "@globe", "@sec", "@theme" inline category prefix */
    if (queryBuf[0] == '@')
    {
        char tok[24] = "";
        int k = 0;
        const char *p = queryBuf + 1;
        while (*p && *p != ' ' && k < 20) tok[k++] = *p++;
        tok[k] = '\0';
        while (*p == ' ') p++;
        for (i = 0; i < CP_FILTER_COUNT; i++)
        {
            if (_strnicmp(kCpFilterCats[i], tok, strlen(tok)) == 0 && tok[0])
            {
                g_cpCatFilter = i;
                query = p;
                break;
            }
        }
    }

    /* Inline Calculator, Unit Converter & Quick Prefixes */
    CpTryInlineTools(query);

    /* RECENT category or top-of-list when empty */
    if (g_cpRecentCount > 0 &&
        ((g_cpCatFilter == 1) || (g_cpCatFilter == 0 && (!query || !query[0]))))
    {
        for (i = 0; i < g_cpRecentCount && g_cpCount < CP_MAX_RESULTS; i++)
        {
            CpItem rcIt = g_cpRecent[i];
            if (query && query[0] && FuzzyMatchScore(rcIt.title, query) <= 0)
                continue;
            strncpy_s(rcIt.category, sizeof(rcIt.category), "RECENT", _TRUNCATE);
            rcIt.score = 1500 - i;
            g_cpItems[g_cpCount++] = rcIt;
        }
        if (g_cpCatFilter == 1)
        {
            g_cpCatFilter = savedCat;
            g_cpSelected = 0;
            g_cpScroll = 0;
            g_cpHover = -1;
            return;
        }
    }

    /* ===================================================================== */
    /* 1. FLAGSHIP SUITES (8)                                                */
    /* ===================================================================== */
    CpAddIfMatch(query, "EXOCET SysLab - Health, Startup, Events, Treemap & Benchmarks",
                 "Open 5-tab Forensics & Hardware Benchmark Workstation", "SUITE", "Ctrl+F",
                 CP_ACT_SYSLAB_TAB, 0, 0, NULL);
    CpAddIfMatch(query, "EXOCET AutoPilot - Automation Rules, ProBalance & RAM Optimizer",
                 "Automated process priority, working set trimmer & power plans", "SUITE", "Ctrl+G",
                 CP_ACT_CMD, ID_AUTOPILOT_SUITE, 0, NULL);
    CpAddIfMatch(query, "EXOCET NetPro Suite - 9 Network Engineering Tools",
                 "MTR, Packet Sniffer, Wi-Fi Spectrum, DNS, HTTP Waterfall, Speed & ARP", "SUITE", "Ctrl+N",
                 CP_ACT_NETPRO_TAB, 0, 0, NULL);
    CpAddIfMatch(query, "Latency Monitor - Real-Time Micro-Stutter & Scheduler Jitter",
                 "Detect OS scheduling spikes (>5ms) & real-time audio/gaming readiness", "SUITE", "Ctrl+J",
                 CP_ACT_CMD, ID_LATENCY_MONITOR, 0, NULL);
    CpAddIfMatch(query, "Security & Privacy Inspector",
                 "Camera/Mic radar, Authenticode verifier, SHA-256 & File Lock Finder", "SUITE", "",
                 CP_ACT_CMD, ID_SECURITY_INSP, 0, NULL);
    CpAddIfMatch(query, "Remote Mobile Dashboard + QR Code + Prometheus /metrics",
                 "Live HTTP/SSE server, Prometheus /metrics & JSON API (/api/v1/*)", "SUITE", "",
                 CP_ACT_CMD, ID_REMOTE_DASH, 0, NULL);
    CpAddIfMatch(query, "Native Webhooks - Discord, Slack, ntfy & JSON Alerts",
                 "Configure WinHTTP remote alert notifications with cooldown", "SUITE", "",
                 CP_ACT_CMD, ID_WEBHOOK_CONFIG, 0, NULL);
    CpAddIfMatch(query, "Gaming, Power & Audio Lab - ETW FPS, Battery Watts & WASAPI VU",
                 "Anti-cheat safe DXGI FPS/1% Low, Battery Wear/Wake-Ups & HID Hz", "SUITE", "Ctrl+Y",
                 CP_ACT_CMD, ID_GAMING_POWER_LAB, 0, NULL);
    CpAddIfMatch(query, "Security & Forensics Pro - DNS ETW, Baseline Diff, BSOD & Handles",
                 "Process-to-Domain DNS logger, System Diff, Minidump & Handle Finder", "SUITE", "Ctrl+I",
                 CP_ACT_CMD, ID_FORENSICS_PRO, 0, NULL);
    CpAddIfMatch(query, "Window Manager & Multitasking - Switcher, Snap, Auto-Tile & Workspaces",
                 "Live window CPU/RAM switcher, multi-monitor snap, Pin Top (Ctrl+Shift+T) & layouts", "SUITE", "Ctrl+W",
                 CP_ACT_CMD, ID_WINDOW_MANAGER, 0, NULL);
    CpAddIfMatch(query, "Multitasking: Auto-Tile Visible Windows on Current Monitor",
                 "Arrange all open visible windows on this monitor into a clean grid", "WINDOW", "",
                 CP_ACT_CMD, ID_WM_AUTOTILE_CMD, 0, NULL);
    CpAddIfMatch(query, "Multitasking: Focus Mode (Solo Active Window)",
                 "Minimize all other visible windows except the active one", "WINDOW", "",
                 CP_ACT_CMD, ID_WM_SOLO_CMD, 0, NULL);
    CpAddIfMatch(query, "Pop Out: Detach Current EXOCET Tab into Floating Window",
                 "Keep a single EXOCET process while viewing tabs side-by-side", "POPOUT", "Ctrl+M",
                 CP_ACT_CMD, ID_POPOUT_CURRENT, 0, NULL);
    CpAddIfMatch(query, "Pop Out: Processes (Detachable Floating Window)",
                 "Open live Processes table in its own resizable window (single instance)", "POPOUT", "",
                 CP_ACT_CMD, ID_POPOUT_TAB_BASE + 7, 0, NULL);
    CpAddIfMatch(query, "Pop Out: GPU Graph (Detachable Floating Window)",
                 "Open live GPU monitor in its own resizable window (single instance)", "POPOUT", "",
                 CP_ACT_CMD, ID_POPOUT_TAB_BASE + 6, 0, NULL);
    CpAddIfMatch(query, "Pop Out: CPU Graph (Detachable Floating Window)",
                 "Open live CPU monitor in its own resizable window (single instance)", "POPOUT", "",
                 CP_ACT_CMD, ID_POPOUT_TAB_BASE + 1, 0, NULL);
    CpAddIfMatch(query, "Pop Out: Memory Graph (Detachable Floating Window)",
                 "Open live Memory monitor in its own resizable window (single instance)", "POPOUT", "",
                 CP_ACT_CMD, ID_POPOUT_TAB_BASE + 2, 0, NULL);
    CpAddIfMatch(query, "Pop Out: Connections & 3D World Map (Detachable Window)",
                 "Open live Connections / World Map in its own window (single instance)", "POPOUT", "",
                 CP_ACT_CMD, ID_POPOUT_TAB_BASE + 8, 0, NULL);
    CpAddIfMatch(query, "Pop Out: Re-Dock All Floating EXOCET Tabs",
                 "Return all detached EXOCET windows back into the main window", "POPOUT", "",
                 CP_ACT_CMD, ID_POPOUT_REDOCK_ALL, 0, NULL);
    CpAddIfMatch(query, "PC X-Ray - Animated Live Hardware Blueprint",
                 "Per-core CPU die heatmap, spinning GPU fans, DIMM RAM array, NVMe & NIC buses", "SUITE", "Ctrl+X",
                 CP_ACT_CMD, ID_PC_XRAY, 0, NULL);
    CpAddIfMatch(query, "Live Process Constellation - Interactive System Nervous System",
                 "Real-time visual graph linking CPU/RAM/Disk/Net hubs to active processes", "SUITE", "Ctrl+Q",
                 CP_ACT_CMD, ID_CONSTELLATION, 0, NULL);
    CpAddIfMatch(query, "Local Telemetry Copilot - Ollama AI & Offline Diagnostics",
                 "Ask natural-language questions backed by live EXOCET telemetry (100% local)", "SUITE", "Ctrl+Z",
                 CP_ACT_CMD, ID_LOCAL_COPILOT, 0, NULL);
    CpAddIfMatch(query, "Tactical Comms Console - Interactive Military Voice Officer",
                 "Live radio transcript, sitrep, threat check, RAM trim & natural commands", "SUITE", "",
                 CP_ACT_CMD, ID_VOICE_COMMS, 0, NULL);
    CpAddIfMatch(query, "Network Extras - Bandwidth, Port Scanner & Diagnostics",
                 "Open EXOCET Network Extras floating toolkit", "SUITE", "",
                 CP_ACT_CMD, ID_NET_EXTRAS, 0, NULL);
    CpAddIfMatch(query, "3D World Globe - Live Connections, Servers & Satellites",
                 "Open interactive 3D Earth with global servers, satellites & traceroute", "SUITE", "",
                 CP_ACT_GLOBE, 0, 0, NULL);

    /* ===================================================================== */
    /* 2. NETPRO SUITE - ALL 9 TABS + LAN (10)                               */
    /* ===================================================================== */
    CpAddIfMatch(query, "NetPro: Live MTR (Continuous Multi-Hop Traceroute)",
                 "Real-time hop-by-hop latency, packet loss, ECMP & CSV export", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 0, 0, NULL);
    CpAddIfMatch(query, "NetPro: Live Packet Sniffer (.pcap / Wireshark)",
                 "Capture raw IPv4 packets, inspect headers & export .pcap", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 1, 0, NULL);
    CpAddIfMatch(query, "NetPro: Wi-Fi Spectrum Analyzer (2.4 / 5 GHz)",
                 "Visual channel congestion map, RSSI dBm & best-channel advisor", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 2, 0, NULL);
    CpAddIfMatch(query, "NetPro: DNS Pro (Dig, Propagation & DNS-over-HTTPS)",
                 "Query A/AAAA/MX/TXT/NS records across global resolvers & DoH", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 3, 0, NULL);
    CpAddIfMatch(query, "NetPro: HTTP / TLS Waterfall & SSL Certificate Inspector",
                 "Measure DNS, TCP, TLS, TTFB timing breakdown & inspect certs", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 4, 0, NULL);
    CpAddIfMatch(query, "NetPro: Bufferbloat Grade (A+ to F) & Mini-iPerf LAN",
                 "Measure latency under load and local LAN TCP throughput", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 5, 0, NULL);
    CpAddIfMatch(query, "NetPro: ARP Guard & Rogue Device Spoof Detector",
                 "Monitor LAN ARP table for MITM spoofing and MAC changes", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 6, 0, NULL);
    CpAddIfMatch(query, "NetPro: Recon & Audit (RDAP / WHOIS / Banner Grab)",
                 "Inspect IP ownership, ASN registration & service banners", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 7, 0, NULL);
    CpAddIfMatch(query, "NetPro: CIDR / VLSM Subnet Calculator",
                 "Calculate IPv4 network masks, host ranges, broadcast & subnets", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 8, 0, NULL);
    CpAddIfMatch(query, "Local Network: Start Full LAN Device Scan",
                 "Discover all devices, MAC addresses & vendors on your local subnet", "NETPRO", "",
                 CP_ACT_SYSTEM_UTIL, 10, 0, NULL);

    /* ===================================================================== */
    /* 3. SYSLAB FORENSICS & HEALTH ENGINE (7)                               */
    /* ===================================================================== */
    CpAddIfMatch(query, "SysLab: Health Score & Z-Score Anomaly Radar",
                 "Live 0-100 health gauge, Welford anomalies & memory leak detector", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 0, 0, NULL);
    CpAddIfMatch(query, "SysLab: Startup & Persistence Manager (Autoruns)",
                 "Inspect and toggle HKCU/HKLM Run keys and Startup folders", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 1, 0, NULL);
    CpAddIfMatch(query, "SysLab: Windows Event Log & Crash Forensics",
                 "Inspect System/Application errors, BSODs & app crashes", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 2, 0, NULL);
    CpAddIfMatch(query, "SysLab: Interactive Disk Space Treemap",
                 "Visual WinDirStat-style storage analyzer for any drive or folder", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 3, 0, NULL);
    CpAddIfMatch(query, "SysLab: Hardware Benchmark & Stress Lab",
                 "Benchmark CPU single/multi-core, RAM GB/s & Disk 4K IOPS", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 4, 0, NULL);
    CpAddIfMatch(query, "Health: Detect Process Memory Leaks Now",
                 "Run linear-regression leak check and list growing processes", "SYSLAB", "",
                 CP_ACT_SYSTEM_UTIL, 11, 0, NULL);
    CpAddIfMatch(query, "Health: Clear Recorded Anomaly History",
                 "Reset all recorded Welford Z-score anomaly events", "SYSLAB", "",
                 CP_ACT_SYSTEM_UTIL, 12, 0, NULL);

    /* ===================================================================== */
    /* 4. 3D WORLD GLOBE CONTROLS (8)                                        */
    /* ===================================================================== */
    CpAddIfMatch(query, "World Map: Switch 3D Globe / 2D Flat Map",
                 "Toggle between 3D spherical Earth and 2D equirectangular view", "GLOBE", "V",
                 CP_ACT_GLOBE, 1, 0, NULL);
    CpAddIfMatch(query, "World Map: Toggle Major Global Servers & IXPs",
                 "Show/hide AWS, Azure, Google, Equinix & IXP hubs on map", "GLOBE", "S",
                 CP_ACT_GLOBE, 2, 0, NULL);
    CpAddIfMatch(query, "World Map: Toggle Live Orbiting Satellites",
                 "Show/hide ISS, Starlink, GPS, Galileo & GEO satellites", "GLOBE", "T",
                 CP_ACT_GLOBE, 3, 0, NULL);
    CpAddIfMatch(query, "World Map: Toggle Submarine Fiber-Optic Cables",
                 "Show/hide MAREA, EllaLink, 2Africa, SEA-ME-WE & trans-ocean cables", "GLOBE", "C",
                 CP_ACT_GLOBE, 4, 0, NULL);
    CpAddIfMatch(query, "World Map: Jump Camera to Europe",
                 "Center 3D Globe on European IXP & Cloud corridor", "GLOBE", "2",
                 CP_ACT_GLOBE, 5, 0, NULL);
    CpAddIfMatch(query, "World Map: Jump Camera to Americas",
                 "Center 3D Globe on North & South America backbone", "GLOBE", "3",
                 CP_ACT_GLOBE, 6, 0, NULL);
    CpAddIfMatch(query, "World Map: Jump Camera to Asia-Pacific",
                 "Center 3D Globe on Singapore, Tokyo, Hong Kong & Sydney", "GLOBE", "4",
                 CP_ACT_GLOBE, 7, 0, NULL);
    CpAddIfMatch(query, "World Map: Fit All Active Connections in View",
                 "Auto-zoom Globe to frame all active network endpoints", "GLOBE", "F",
                 CP_ACT_GLOBE, 9, 0, NULL);

    /* ===================================================================== */
    /* 5. SECURITY & PRIVACY (8)                                             */
    /* ===================================================================== */
    CpAddIfMatch(query, "Security: Camera & Microphone Privacy Radar",
                 "See which processes are actively accessing webcam or mic", "SEC", "",
                 CP_ACT_SEC_TAB, 0, 0, NULL);
    CpAddIfMatch(query, "Security: Authenticode Signature & SHA-256 Verifier",
                 "Verify digital signatures and cryptographic hashes of executables", "SEC", "",
                 CP_ACT_SEC_TAB, 1, 0, NULL);
    CpAddIfMatch(query, "Security: File Lock Finder (Who Locked My File?)",
                 "Find which process holds an open handle to any file", "SEC", "",
                 CP_ACT_SEC_TAB, 2, 0, NULL);
    CpAddIfMatch(query, "Security: Deep Inspect Top CPU Process",
                 "Inspect DLLs, threads, handles & command line of highest CPU app", "SEC", "",
                 CP_ACT_SYSTEM_UTIL, 13, 0, NULL);
    CpAddIfMatch(query, "Security: Deep Inspect Top RAM Process",
                 "Inspect DLLs, threads, handles & memory of highest RAM app", "SEC", "",
                 CP_ACT_SYSTEM_UTIL, 14, 0, NULL);
    CpAddShellIfMatch(query, "Windows Security Center (Defender)",
                      "Open Windows Defender virus & threat protection dashboard", "SEC", "windowsdefender://", NULL);
    CpAddShellIfMatch(query, "Windows Firewall with Advanced Security",
                      "Open wf.msc inbound/outbound firewall rule console", "SEC", "wf.msc", NULL);
    CpAddIfMatch(query, "Security: Active Connections & Unusual Ports Audit",
                 "Count listening ports and highlight unusual/risky remote endpoints", "SEC", "",
                 CP_ACT_SYSTEM_UTIL, 15, 0, NULL);

    /* ===================================================================== */
    /* 6. POWER, MEMORY & PERFORMANCE (12)                                   */
    /* ===================================================================== */
    CpAddIfMatch(query, "Power Plan: Switch to High Performance",
                 "Maximize CPU clocks & responsiveness for gaming/workloads", "POWER", "",
                 CP_ACT_SYSTEM_UTIL, 20, 0, NULL);
    CpAddIfMatch(query, "Power Plan: Switch to Balanced",
                 "Standard Windows adaptive performance & efficiency plan", "POWER", "",
                 CP_ACT_SYSTEM_UTIL, 21, 0, NULL);
    CpAddIfMatch(query, "Power Plan: Switch to Power Saver",
                 "Extend battery life and lower thermal output", "POWER", "",
                 CP_ACT_SYSTEM_UTIL, 22, 0, NULL);
    CpAddIfMatch(query, "Power: Show Active Plan & AutoPilot Stats",
                 "Display current Windows power plan & AutoPilot intervention count", "POWER", "",
                 CP_ACT_SYSTEM_UTIL, 23, 0, NULL);
    CpAddIfMatch(query, "Optimize RAM - Trim Idle Working Sets Now",
                 "Safely reclaim unused RAM from background processes", "POWER", "",
                 CP_ACT_SYSTEM_UTIL, 1, 0, NULL);
    CpAddIfMatch(query, "Toggle Smart ProBalance (Anti-Stutter)",
                 "Automatically tame background CPU hogs to prevent stutter", "POWER", "",
                 CP_ACT_SYSTEM_UTIL, 3, 0, NULL);
    CpAddIfMatch(query, "Cycle Telemetry Refresh Interval (0.5s / 1s / 2s / 5s)",
                 "Adjust EXOCET sampling speed and CPU overhead", "POWER", "",
                 CP_ACT_CMD, ID_CYCLE_INTERVAL, 0, NULL);
    CpAddIfMatch(query, "Maintenance: Clean User %TEMP% Folder",
                 "Safely remove temporary files from %TEMP% (with confirmation)", "POWER", "",
                 CP_ACT_SYSTEM_UTIL, 24, 0, NULL);
    CpAddIfMatch(query, "Maintenance: Empty Windows Recycle Bin",
                 "Permanently clear Recycle Bin across all drives (with confirmation)", "POWER", "",
                 CP_ACT_SYSTEM_UTIL, 25, 0, NULL);
    CpAddIfMatch(query, "Battery: Generate & Open Windows Energy Report",
                 "Runs powercfg /batteryreport and opens full HTML health report", "POWER", "",
                 CP_ACT_SYSTEM_UTIL, 26, 0, NULL);
    CpAddShellIfMatch(query, "Windows Disk Cleanup (cleanmgr)",
                      "Launch built-in Windows Disk Cleanup utility", "POWER", "cleanmgr.exe", NULL);
    CpAddShellIfMatch(query, "Windows Power Options (powercfg.cpl)",
                      "Open classic Windows Power Plan configuration", "POWER", "powercfg.cpl", NULL);

    /* ===================================================================== */
    /* 7. NETWORK UTILITIES (11)                                             */
    /* ===================================================================== */
    CpAddIfMatch(query, "Network: Flush Windows DNS Resolver Cache",
                 "Runs ipconfig /flushdns silently to clear stale DNS entries", "NET", "",
                 CP_ACT_SYSTEM_UTIL, 2, 0, NULL);
    CpAddIfMatch(query, "Network: Quick Ping 1.1.1.1 (Cloudflare DNS)",
                 "Instant ICMP latency probe to Cloudflare 1.1.1.1", "NET", "",
                 CP_ACT_PING_HOST, 0, 0, "1.1.1.1");
    CpAddIfMatch(query, "Network: Quick Ping 8.8.8.8 (Google DNS)",
                 "Instant ICMP latency probe to Google 8.8.8.8", "NET", "",
                 CP_ACT_PING_HOST, 0, 0, "8.8.8.8");
    CpAddIfMatch(query, "Network: Copy IP, Wi-Fi Signal & Gateway Ping Summary",
                 "Copy live network speed, Wi-Fi RSSI & gateway RTT to clipboard", "NET", "",
                 CP_ACT_SYSTEM_UTIL, 30, 0, NULL);
    CpAddIfMatch(query, "Network: Release & Renew DHCP IP Lease",
                 "Run ipconfig /release and ipconfig /renew (with confirmation)", "NET", "",
                 CP_ACT_SYSTEM_UTIL, 31, 0, NULL);
    CpAddIfMatch(query, "Network: Toggle Connections Table / World Map",
                 "Switch between Connections list view and 3D Geo-Radar", "NET", "",
                 CP_ACT_CMD, IDC_CX_GEO_TOGGLE, 0, NULL);
    CpAddShellIfMatch(query, "Windows Network Adapters (ncpa.cpl)",
                      "Open classic Network Connections & adapter settings", "NET", "ncpa.cpl", NULL);
    CpAddShellIfMatch(query, "Windows Proxy & VPN Settings",
                      "Open Windows Settings -> Network & Internet -> Proxy", "NET", "ms-settings:network-proxy", NULL);
    CpAddShellIfMatch(query, "Windows Wi-Fi & Hotspot Settings",
                      "Open Windows Settings -> Network & Internet -> Wi-Fi", "NET", "ms-settings:network-wifi", NULL);
    CpAddShellIfMatch(query, "Open Windows Hosts File Directory",
                      "Open C:\\Windows\\System32\\drivers\\etc in Explorer", "NET", "explorer.exe", "C:\\Windows\\System32\\drivers\\etc");
    CpAddShellIfMatch(query, "Network Diagnostics - Open ipconfig /all in CMD",
                      "Display full IPv4/IPv6, DNS, DHCP & MAC configuration", "NET", "cmd.exe", "/k ipconfig /all");

    /* ===================================================================== */
    /* 8. THEME, OVERLAY & UI (12)                                           */
    /* ===================================================================== */
    CpAddIfMatch(query, "Theme: Switch to Dark Mode",
                 "Apply modern dark slate EXOCET palette", "THEME", "",
                 CP_ACT_CMD, IDC_SETTINGS_THEME_DARK, 0, NULL);
    CpAddIfMatch(query, "Theme: Switch to Light Mode",
                 "Apply crisp daylight EXOCET palette", "THEME", "",
                 CP_ACT_CMD, IDC_SETTINGS_THEME_LIGHT, 0, NULL);
    CpAddIfMatch(query, "Theme: Switch to Pure OLED Black",
                 "Apply true-black high-contrast OLED palette", "THEME", "",
                 CP_ACT_CMD, IDC_SETTINGS_THEME_OLED, 0, NULL);
    CpAddIfMatch(query, "Theme: Follow Windows System Theme",
                 "Automatically match Windows light/dark preference", "THEME", "",
                 CP_ACT_CMD, IDC_SETTINGS_THEME_SYS, 0, NULL);
    CpAddIfMatch(query, "Theme: Cycle Next UI Theme",
                 "Cycle through Dark / Light / System / OLED themes", "THEME", "",
                 CP_ACT_CMD, ID_CYCLE_THEME, 0, NULL);
    CpAddIfMatch(query, "Overlay: Toggle On-Screen HUD",
                 "Show or hide always-on-top gaming/system overlay", "THEME", "Ctrl+Shift+O",
                 CP_ACT_CMD, ID_TOGGLE_OVERLAY, 0, NULL);
    CpAddIfMatch(query, "Overlay: Configure Profiles, Fonts & Opacity",
                 "Customize HUD metrics, colors, click-through & transparency", "THEME", "",
                 CP_ACT_CMD, ID_CONFIG_OVERLAY, 0, NULL);
    CpAddIfMatch(query, "Window: Toggle Compact Mini-Mode",
                 "Switch EXOCET into compact floating widget mode", "THEME", "Ctrl+K",
                 CP_ACT_CMD, ID_TOGGLE_COMPACT, 0, NULL);
    CpAddIfMatch(query, "Style: Customize Graph Colors & Line Thickness",
                 "Configure CPU/RAM/GPU/Net/Disk series colors & grid", "THEME", "",
                 CP_ACT_CMD, ID_CONFIG_ESTILO_MAIN, 0, NULL);
    CpAddIfMatch(query, "System Tray: Configure Tray Tooltip & Click Actions",
                 "Choose which live metrics appear in the system tray", "THEME", "",
                 CP_ACT_CMD, ID_CONFIG_TRAY, 0, NULL);
    CpAddIfMatch(query, "Preferences: Open EXOCET Settings Dialog",
                 "General preferences, startup & monitoring options", "THEME", "",
                 CP_ACT_CMD, ID_CONFIG_SETTINGS, 0, NULL);
    CpAddIfMatch(query, "Help: Show All Keyboard Shortcuts",
                 "View complete reference of EXOCET hotkeys", "THEME", "F1",
                 CP_ACT_CMD, ID_SETTINGS_HELP, 0, NULL);

    /* ===================================================================== */
    /* 8B. ADVANCED SUITES, CREDITS & EXTRA THEMES                           */
    /* ===================================================================== */
    CpAddIfMatch(query, "Suite: Time-Travel DVR & Black-Box Recorder",
                 "Interactive 4-lane flight recorder, scrubber, A/B diff, HTML incident report", "SUITE", "Ctrl+T",
                 CP_ACT_CMD, ID_TIMETRAVEL_DVR, 0, NULL);
    CpAddIfMatch(query, "DVR: Drop Manual Bookmark on Timeline Now",
                 "Mark current telemetry frame in Time-Travel DVR ring buffer", "SUITE", "",
                 CP_ACT_SYSTEM_UTIL, 70, 0, NULL);
    CpAddIfMatch(query, "Suite: Windows Internals Control Center",
                 "Kernel Drivers, Scheduled Tasks, USB/PnP Monitor, Security & Hosts Audit", "SUITE", "Ctrl+U",
                 CP_ACT_CMD, ID_CONTROL_CENTER, 0, NULL);
    CpAddIfMatch(query, "Suite: Kernel Drivers & Loaded Modules",
                 "Enumerate loaded kernel drivers, base addresses, 3rd-party paths", "SUITE", "",
                 CP_ACT_SYSTEM_UTIL, 71, 0, NULL);
    CpAddIfMatch(query, "Suite: Scheduled Tasks & Persistence Audit",
                 "Scan Windows Task Scheduler XML for encoded scripts and risky persistence", "SUITE", "",
                 CP_ACT_SYSTEM_UTIL, 72, 0, NULL);
    CpAddIfMatch(query, "Suite: USB, PnP & Live Hardware Monitor",
                 "Live hotplug event log, USB, PCI, Display hardware tree", "SUITE", "",
                 CP_ACT_SYSTEM_UTIL, 73, 0, NULL);
    CpAddIfMatch(query, "Suite: Security Posture, Hosts & Environment",
                 "Audit Secure Boot, VBS, UAC, Firewall, Defender, hosts file, env vars", "SUITE", "",
                 CP_ACT_SYSTEM_UTIL, 74, 0, NULL);
    CpAddIfMatch(query, "Suite: Smart Workload Profiles & Bottleneck Lab",
                 "5-axis GDI radar chart, Game/Creator/Silent profiles, Per-App Profiler", "SUITE", "Ctrl+B",
                 CP_ACT_CMD, ID_PROFILES_LAB, 0, NULL);
    CpAddIfMatch(query, "Suite: Live File Watcher & Storage Cleanup Lab",
                 "Real-time ReadDirectoryChangesW monitor, safe reclaimable cache cleaner", "SUITE", "Ctrl+H",
                 CP_ACT_CMD, ID_STORAGE_LAB, 0, NULL);
    CpAddIfMatch(query, "Theme: Cyberpunk Neon",
                 "Switch UI palette to high-contrast Cyberpunk Neon", "THEME", "",
                 CP_ACT_SYSTEM_UTIL, 75, 0, NULL);
    CpAddIfMatch(query, "Theme: Nord Frost",
                 "Switch UI palette to Arctic Nord Frost", "THEME", "",
                 CP_ACT_SYSTEM_UTIL, 76, 0, NULL);
    CpAddIfMatch(query, "Theme: Emerald Terminal",
                 "Switch UI palette to Emerald Terminal dark green", "THEME", "",
                 CP_ACT_SYSTEM_UTIL, 77, 0, NULL);
    CpAddIfMatch(query, "Theme: Solarized Slate",
                 "Switch UI palette to Solarized Dark Slate", "THEME", "",
                 CP_ACT_SYSTEM_UTIL, 78, 0, NULL);
    CpAddIfMatch(query, "About: Credits & Acknowledgements",
                 "View contributors, family and friends dedications", "THEME", "",
                 CP_ACT_CMD, IDC_SETTINGS_CREDITS, 0, NULL);

    /* ===================================================================== */
    /* 9. VOICE ASSISTANT / TTS (5)                                          */
    /* ===================================================================== */
    CpAddIfMatch(query, "Voice: Toggle SAPI 5 Voice Assistant (TTS)",
                 "Enable or mute spoken system alerts and announcements", "VOICE", "Ctrl+Shift+V",
                 CP_ACT_CMD, ID_TOGGLE_VOICE, 0, NULL);
    CpAddIfMatch(query, "Voice: Read Live System Summary Now",
                 "Speak current CPU, RAM, Temperature & Network status", "VOICE", "Ctrl+R",
                 CP_ACT_CMD, ID_VOICE_READ_NOW, 0, NULL);
    CpAddIfMatch(query, "Voice: Switch to Next Installed SAPI Voice",
                 "Cycle through available Windows TTS voices", "VOICE", "",
                 CP_ACT_CMD, ID_VOICE_NEXT, 0, NULL);
    CpAddIfMatch(query, "Voice: Configure Speed, Volume & Spoken Alerts",
                 "Open Voice Assistant settings dialog", "VOICE", "",
                 CP_ACT_CMD, ID_CONFIG_VOICE, 0, NULL);
    CpAddIfMatch(query, "Voice: Speak Live Health Score & Grade",
                 "Announce current 0-100 health score and subsystem status", "VOICE", "",
                 CP_ACT_SYSTEM_UTIL, 40, 0, NULL);

    /* ===================================================================== */
    /* 10. REPORTS, EXPORT & SESSION (10)                                    */
    /* ===================================================================== */
    CpAddIfMatch(query, "Export: Full HTML System Health & Forensics Report",
                 "Health score, Z-score anomalies, memory leaks & telemetry", "REPORT", "",
                 CP_ACT_SYSTEM_UTIL, 4, 0, NULL);
    CpAddIfMatch(query, "Export: Session HTML Report (P95 & Markers)",
                 "Detailed session statistics, percentiles & timeline markers", "REPORT", "",
                 CP_ACT_CMD, ID_SESSION_EXPORT, 0, NULL);
    CpAddIfMatch(query, "Export: System Telemetry Snapshot (.txt)",
                 "Save full plain-text hardware & process snapshot to disk", "REPORT", "Ctrl+S",
                 CP_ACT_CMD, ID_EXPORT_SNAPSHOT, 0, NULL);
    CpAddIfMatch(query, "Export: Save Current Graph as PNG Image",
                 "Capture high-DPI PNG screenshot of active chart", "REPORT", "",
                 CP_ACT_CMD, ID_EXPORT_GRAPH_PNG, 0, NULL);
    CpAddIfMatch(query, "Logging: Start / Stop Continuous CSV Recording",
                 "Log CPU, RAM, Disk, Net & Temp continuously to CSV", "REPORT", "Ctrl+L",
                 CP_ACT_CMD, ID_TOGGLE_LOG, 0, NULL);
    CpAddIfMatch(query, "Session: Add Timestamped Timeline Marker",
                 "Drop a named benchmark/event marker on the session timeline", "REPORT", "Ctrl+Shift+M",
                 CP_ACT_SYSTEM_UTIL, 50, 0, NULL);
    CpAddIfMatch(query, "Session: Reset Session Statistics & History",
                 "Clear current session samples and start fresh", "REPORT", "",
                 CP_ACT_CMD, ID_SESSION_RESET, 0, NULL);
    CpAddIfMatch(query, "Copy: Live Telemetry Summary to Clipboard",
                 "Copy CPU, RAM, GPU, Temp, Disk, Net & Health Score text", "REPORT", "",
                 CP_ACT_SYSTEM_UTIL, 51, 0, NULL);
    CpAddIfMatch(query, "Copy: Top 10 CPU & RAM Processes to Clipboard",
                 "Copy formatted table of top resource-consuming processes", "REPORT", "",
                 CP_ACT_SYSTEM_UTIL, 52, 0, NULL);
    CpAddIfMatch(query, "Alerts: Configure CPU, RAM & Disk Thresholds",
                 "Set warning thresholds and quiet-hours alert schedules", "REPORT", "Ctrl+A",
                 CP_ACT_CMD, ID_CONFIG_ALERTAS, 0, NULL);

    /* ===================================================================== */
    /* 11. PROCESS VIEWS & QUICK INSPECTORS (5)                              */
    /* ===================================================================== */
    CpAddIfMatch(query, "Processes: Toggle Grouping by Executable Name",
                 "Group multi-process apps (Chrome, Edge, Code) into single rows", "PROC", "",
                 CP_ACT_SYSTEM_UTIL, 60, 0, NULL);
    CpAddIfMatch(query, "Processes: Toggle Parent-Child Tree View",
                 "Display process hierarchy tree by parent PID", "PROC", "",
                 CP_ACT_SYSTEM_UTIL, 61, 0, NULL);
    CpAddIfMatch(query, "Processes: Inspect Top CPU Consumer History",
                 "Open live CPU/RAM history chart for current #1 CPU process", "PROC", "",
                 CP_ACT_SYSTEM_UTIL, 62, 0, NULL);
    CpAddIfMatch(query, "Processes: Inspect Top RAM Consumer History",
                 "Open live CPU/RAM history chart for current #1 RAM process", "PROC", "",
                 CP_ACT_SYSTEM_UTIL, 63, 0, NULL);
    CpAddIfMatch(query, "Processes: Inspect Top Network Consumer History",
                 "Open live history chart for current #1 Network process", "PROC", "",
                 CP_ACT_SYSTEM_UTIL, 64, 0, NULL);

    /* ===================================================================== */
    /* 12. WINDOWS ADMIN, DIAGNOSTICS & SETTINGS (24)                        */
    /* ===================================================================== */
    CpAddShellIfMatch(query, "Windows Task Manager", "Launch taskmgr.exe", "WIN", "taskmgr.exe", NULL);
    CpAddShellIfMatch(query, "Windows Resource Monitor", "Launch resmon.exe (CPU, Disk, Network & Memory handles)", "WIN", "resmon.exe", NULL);
    CpAddShellIfMatch(query, "Windows Performance Monitor", "Launch perfmon.exe real-time PDH counters", "WIN", "perfmon.exe", NULL);
    CpAddShellIfMatch(query, "Windows Reliability Monitor", "View historical crashes, driver installs & stability index", "WIN", "perfmon.exe", "/rel");
    CpAddShellIfMatch(query, "Device Manager", "Inspect hardware drivers, PCIe, USB & GPU devices", "WIN", "devmgmt.msc", NULL);
    CpAddShellIfMatch(query, "Disk Management", "Manage partitions, volumes, NVMe & drive letters", "WIN", "diskmgmt.msc", NULL);
    CpAddShellIfMatch(query, "Windows Services Console (services.msc)", "Native Windows Services MMC snap-in", "WIN", "services.msc", NULL);
    CpAddShellIfMatch(query, "Windows Event Viewer (eventvwr.msc)", "Browse Windows System, Security & Application logs", "WIN", "eventvwr.msc", NULL);
    CpAddShellIfMatch(query, "Registry Editor (regedit)", "Open Windows Registry Editor", "WIN", "regedit.exe", NULL);
    CpAddShellIfMatch(query, "System Configuration (msconfig)", "Manage boot options, safe boot & startup services", "WIN", "msconfig.exe", NULL);
    CpAddShellIfMatch(query, "System Information (msinfo32)", "Full BIOS, motherboard, IRQ & driver inventory", "WIN", "msinfo32.exe", NULL);
    CpAddShellIfMatch(query, "DirectX Diagnostic Tool (dxdiag)", "Inspect DirectX, GPU drivers, display & audio", "WIN", "dxdiag.exe", NULL);
    CpAddShellIfMatch(query, "Computer Management (compmgmt.msc)", "Users, shared folders, storage & event logs", "WIN", "compmgmt.msc", NULL);
    CpAddShellIfMatch(query, "Task Scheduler (taskschd.msc)", "Inspect & manage scheduled Windows background tasks", "WIN", "taskschd.msc", NULL);
    CpAddShellIfMatch(query, "Windows PowerShell", "Open interactive PowerShell console", "WIN", "powershell.exe", NULL);
    CpAddShellIfMatch(query, "Command Prompt (cmd.exe)", "Open classic Windows Command Prompt", "WIN", "cmd.exe", NULL);
    CpAddShellIfMatch(query, "Classic Control Panel", "Open Windows Control Panel", "WIN", "control.exe", NULL);
    CpAddShellIfMatch(query, "Windows Settings: Windows Update", "Check for Windows updates & driver patches", "WIN", "ms-settings:windowsupdate", NULL);
    CpAddShellIfMatch(query, "Windows Settings: Display & Refresh Rate", "Configure monitors, scaling, HDR & Hz", "WIN", "ms-settings:display", NULL);
    CpAddShellIfMatch(query, "Windows Settings: Sound & Audio Devices", "Manage speakers, microphones & volume mixer", "WIN", "ms-settings:sound", NULL);
    CpAddShellIfMatch(query, "Windows Settings: Storage Sense", "Manage disk space, temp files & cleanup rules", "WIN", "ms-settings:storagesense", NULL);
    CpAddShellIfMatch(query, "Windows Settings: Startup Apps", "Enable/disable user login startup applications", "WIN", "ms-settings:startupapps", NULL);
    CpAddShellIfMatch(query, "Windows Settings: Installed Apps", "Manage and uninstall installed applications", "WIN", "ms-settings:appsfeatures", NULL);
    CpAddShellIfMatch(query, "Windows Settings: Bluetooth & Devices", "Manage Bluetooth, mouse, keyboard & USB devices", "WIN", "ms-settings:bluetooth", NULL);

    /* ===================================================================== */
    /* 13. ALL 15 MAIN NAVIGATION TABS (15)                                  */
    /* ===================================================================== */
    for (i = 0; i < NUM_ABAS; i++)
    {
        char title[96], sub[96];
        snprintf(title, sizeof(title), "Go to Tab: %s", kTabNames[i]);
        snprintf(sub, sizeof(sub), "Switch main view to %s", kTabNames[i]);
        CpAddIfMatch(query, title, sub, "TAB", "", CP_ACT_TAB, i, 0, NULL);
    }

    /* ===================================================================== */
    /* 14. LIVE RUNNING PROCESSES (when searching or PROC filter active)     */
    /* ===================================================================== */
    if ((query && query[0]) || (g_cpCatFilter > 0 && strcmp(kCpFilterCats[g_cpCatFilter], "PROC") == 0))
    {
        int addedProcs = 0;
        for (i = 0; i < totalListaProcessos && addedProcs < 25; i++)
        {
            char title[128], sub[140];
            if (query && query[0] && FuzzyMatchScore(listaProcessos[i].exeFile, query) <= 0)
                continue;
            snprintf(title, sizeof(title), "Process: %s (PID %lu)",
                     listaProcessos[i].exeFile, (unsigned long)listaProcessos[i].pid);
            snprintf(sub, sizeof(sub), "CPU %.1f%%  |  RAM %lu MB  -  Enter: History  (tip: 'kill', 'deep', 'sec', 'block')",
                     listaProcessos[i].cpuPercent, (unsigned long)listaProcessos[i].memUsageMB);
            CpAddIfMatch(query, title, sub, "PROC", "",
                         CP_ACT_PROC_DETAIL, 0, listaProcessos[i].pid, listaProcessos[i].exeFile);
            addedProcs++;
        }
    }

    g_cpCatFilter = savedCat;

    if (query && query[0] && g_cpCount > 1)
        qsort(g_cpItems, (size_t)g_cpCount, sizeof(CpItem), CompareCpDesc);

    g_cpSelected = 0;
    g_cpScroll   = 0;
    g_cpHover    = -1;
}

static int CpFindTopProcess(int mode) /* 0=CPU, 1=RAM, 2=NET */
{
    int i, best = -1;
    double bestVal = -1.0;
    for (i = 0; i < totalListaProcessos; i++)
    {
        double v;
        if (listaProcessos[i].pid <= 4) continue;
        v = (mode == 0) ? listaProcessos[i].cpuPercent
          : (mode == 1) ? (double)listaProcessos[i].memUsageMB
                        : (listaProcessos[i].netDownBps + listaProcessos[i].netUpBps);
        if (v > bestVal) { bestVal = v; best = i; }
    }
    return best;
}

static void CpQuickPingHost(HWND parent, const char *host)
{
    struct addrinfo hints, *res = NULL;
    struct sockaddr_in *sin;
    HANDLE hIcmp;
    char ipStr[64] = "";
    char msg[384];

    ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res)
    {
        snprintf(msg, sizeof(msg), "Could not resolve host '%s'.", host);
        MessageBoxA(parent, msg, "EXOCET Quick Ping", MB_OK | MB_ICONWARNING);
        return;
    }
    sin = (struct sockaddr_in *)res->ai_addr;
    InetNtopA(AF_INET, &sin->sin_addr, ipStr, sizeof(ipStr));

    hIcmp = IcmpCreateFile();
    if (hIcmp != INVALID_HANDLE_VALUE)
    {
        char sendData[16] = "ExocetCmdPing!";
        BYTE replyBuf[sizeof(ICMP_ECHO_REPLY) + 64];
        DWORD ret = IcmpSendEcho(hIcmp, sin->sin_addr.S_un.S_addr, sendData, sizeof(sendData),
                                 NULL, replyBuf, sizeof(replyBuf), 1500);
        if (ret > 0)
        {
            const ICMP_ECHO_REPLY *rep = (const ICMP_ECHO_REPLY *)replyBuf;
            if (rep->Status == IP_SUCCESS)
                snprintf(msg, sizeof(msg), "Ping %s (%s)\n\nStatus: Online\nRTT: %lu ms\nTTL: %u",
                         host, ipStr, (unsigned long)rep->RoundTripTime, (unsigned)rep->Options.Ttl);
            else
                snprintf(msg, sizeof(msg), "Ping %s (%s)\n\nICMP Status Code: %lu",
                         host, ipStr, (unsigned long)rep->Status);
        }
        else
        {
            snprintf(msg, sizeof(msg), "Ping %s (%s)\n\nRequest timed out (no ICMP reply).", host, ipStr);
        }
        IcmpCloseHandle(hIcmp);
    }
    else
    {
        snprintf(msg, sizeof(msg), "Failed to initialize ICMP handle.");
    }
    freeaddrinfo(res);
    MessageBoxA(parent, msg, "EXOCET Quick Ping", MB_OK | MB_ICONINFORMATION);
}

static void CpExecuteItem(int idx)
{
    CpItem it;
    HWND parent = hMainWindow;
    if (idx < 0 || idx >= g_cpCount) return;
    it = g_cpItems[idx];
    CpPushRecent(&it);

    if (g_hCpWnd && IsWindow(g_hCpWnd))
        DestroyWindow(g_hCpWnd);

    switch (it.type)
    {
    case CP_ACT_TAB:
        if (hTab) TabCtrl_SetCurSel(hTab, it.param1);
        MostrarAba(it.param1);
        break;
    case CP_ACT_CMD:
        if (parent) PostMessageA(parent, WM_COMMAND, MAKEWPARAM(it.param1, BN_CLICKED), 0);
        break;
    case CP_ACT_NETPRO_TAB:
        NetPro_Open(parent, it.param1);
        break;
    case CP_ACT_SYSLAB_TAB:
        SysLab_Open(parent, it.param1);
        break;
    case CP_ACT_SEC_TAB:
        SecurityInspector_Open(parent, it.param1, 0, NULL);
        break;
    case CP_ACT_GLOBE:
        GeoRadar_PaletteAction(it.param1);
        break;
    case CP_ACT_PROC_DETAIL:
        AbrirDetalheProcesso(it.pid, it.strArg);
        break;
    case CP_ACT_PROC_DEEP:
        DeepProcInspector_Open(parent, it.pid, it.strArg);
        break;
    case CP_ACT_PROC_SEC:
        SecurityInspector_Open(parent, 1, it.pid, it.strArg);
        break;
    case CP_ACT_PROC_BLOCK:
        FwToggleProcessBlock(parent, it.pid, it.strArg);
        break;
    case CP_ACT_PROC_KILL:
    {
        char msg[320];
        snprintf(msg, sizeof(msg), "Terminate process %s (PID %lu)?", it.strArg, (unsigned long)it.pid);
        if (it.pid > 4 && MessageBoxA(parent, msg, "EXOCET - Terminate Process", MB_YESNO | MB_ICONWARNING) == IDYES)
        {
            HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, it.pid);
            if (hp)
            {
                TerminateProcess(hp, 0);
                CloseHandle(hp);
                EnviarBalloon("EXOCET", "Process terminated.");
            }
            else
            {
                MessageBoxA(parent, "Access denied (may require Administrator privileges).", "EXOCET", MB_OK | MB_ICONERROR);
            }
        }
        break;
    }
    case CP_ACT_SHELL:
        ShellExecuteA(parent, "open", it.strArg, it.strArg2[0] ? it.strArg2 : NULL, NULL, SW_SHOWNORMAL);
        break;
    case CP_ACT_COPY_TEXT:
        CopiarTextoClipboard(parent, it.strArg);
        EnviarBalloon("EXOCET Clipboard", it.strArg);
        break;
    case CP_ACT_PING_HOST:
        CpQuickPingHost(parent, it.strArg);
        break;
    case CP_ACT_SYSTEM_UTIL:
        switch (it.param1)
        {
        case 1:
            if (MessageBoxA(parent,
                            "Trim unused working-set memory from idle background processes?\n"
                            "(Critical OS processes and the active window are never touched.)",
                            "EXOCET, Confirm RAM Optimization",
                            MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                double freed = AutoPilot_TrimIdleWorkingSets();
                char msg[128];
                snprintf(msg, sizeof(msg), "RAM Optimizer finished.\nEstimated working set reclaimed: %.1f MB", freed);
                MessageBoxA(parent, msg, "EXOCET RAM Optimizer", MB_OK | MB_ICONINFORMATION);
            }
            break;
        case 2:
            if (MessageBoxA(parent,
                            "Flush the Windows DNS resolver cache (ipconfig /flushdns)?",
                            "EXOCET, Confirm DNS Flush",
                            MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                ShellExecuteA(parent, "open", "ipconfig.exe", "/flushdns", NULL, SW_HIDE);
                EnviarBalloon("EXOCET", "Windows DNS resolver cache flushed.");
            }
            break;
        case 3:
            if (AutoPilot_IsProBalanceOn() ||
                MessageBoxA(parent,
                            "Enable Smart ProBalance (Anti-Stutter)?\n"
                            "Background non-critical processes exceeding 28% CPU will be gently lowered to Below Normal "
                            "and automatically restored when calm or when EXOCET exits.",
                            "EXOCET, Confirm ProBalance",
                            MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                AutoPilot_ToggleProBalance();
                EnviarBalloon("EXOCET AutoPilot",
                              AutoPilot_IsProBalanceOn() ? "Smart ProBalance enabled." : "Smart ProBalance disabled.");
            }
            break;
        case 4:
            SysLab_ExportHealthReport(parent);
            break;
        case 10: /* LAN Scan */
            if (hTab) TabCtrl_SetCurSel(hTab, 10);
            MostrarAba(10);
            LanIniciarPesquisa(parent);
            break;
        case 11: /* Memory leak report */
        {
            HealthLeakSuspect leaks[8];
            int n = HealthEngine_DetectMemoryLeaks(leaks, 8);
            if (n == 0)
            {
                MessageBoxA(parent, "No memory leak suspects detected (>= 3 MB/min growth).\nKeep EXOCET running for at least 30s for baseline.",
                            "EXOCET Leak Detector", MB_OK | MB_ICONINFORMATION);
            }
            else
            {
                char buf[1024];
                int off = snprintf(buf, sizeof(buf), "Detected %d growing process(es):\n\n", n);
                int k;
                for (k = 0; k < n && off < (int)sizeof(buf) - 100; k++)
                    off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                                    "- %s (PID %lu): %.0f MB (+%.1f MB/min)\n",
                                    leaks[k].exeFile, (unsigned long)leaks[k].pid,
                                    leaks[k].currentMB, leaks[k].slopeMBPerMin);
                MessageBoxA(parent, buf, "EXOCET Leak Detector", MB_OK | MB_ICONWARNING);
            }
            break;
        }
        case 12: /* Clear anomalies */
            HealthEngine_ClearAnomalies();
            EnviarBalloon("EXOCET Health", "Recorded anomaly history cleared.");
            break;
        case 70: /* DVR Bookmark */
            Dvr_AddBookmark("Command Palette Bookmark");
            EnviarBalloon("Time-Travel DVR", "Manual bookmark recorded on DVR timeline.");
            break;
        case 71: ControlCenter_Open(parent, 0); break;
        case 72: ControlCenter_Open(parent, 1); break;
        case 73: ControlCenter_Open(parent, 2); break;
        case 74: ControlCenter_Open(parent, 3); break;
        case 75:
        case 76:
        case 77:
        case 78:
        {
            static const int Themes[4] = {
                UI_THEME_CYBERPUNK, UI_THEME_NORD, UI_THEME_EMERALD, UI_THEME_SOLARIZED
            };
            UiSetPaletteFromMode(Themes[it.param1 - 75], 1);
            GravarConfigVisual();
            AplicarEstiloJanelaPrincipal();
            AtualizarDefinicoesVisibilidade();
            break;
        }
        case 13: /* Deep inspect top CPU */
        case 14: /* Deep inspect top RAM */
        {
            int bi = CpFindTopProcess(it.param1 == 13 ? 0 : 1);
            if (bi >= 0)
                DeepProcInspector_Open(parent, listaProcessos[bi].pid, listaProcessos[bi].exeFile);
            break;
        }
        case 15: /* Active connections / ports audit */
        {
            int k, tcpEst = 0, udpN = 0, riskN = 0;
            char msg[256];
            for (k = 0; k < g_conexoesTotal; k++)
            {
                if (g_conexoes[k].udp) udpN++;
                else if (g_conexoes[k].estabelecida) tcpEst++;
                if (g_conexoes[k].portaIncomum) riskN++;
            }
            snprintf(msg, sizeof(msg),
                     "Active Connections Audit\n\nTotal Sockets: %d\nTCP Established: %d\nUDP Endpoints: %d\nUnusual/High-Risk Ports: %d",
                     g_conexoesTotal, tcpEst, udpN, riskN);
            MessageBoxA(parent, msg, "EXOCET Security Audit", MB_OK | (riskN > 0 ? MB_ICONWARNING : MB_ICONINFORMATION));
            break;
        }
        case 20: /* High Perf */
            AutoPilot_SetPowerPlan(2);
            EnviarBalloon("EXOCET Power", "Power Plan switched to High Performance.");
            break;
        case 21: /* Balanced */
            AutoPilot_SetPowerPlan(1);
            EnviarBalloon("EXOCET Power", "Power Plan switched to Balanced.");
            break;
        case 22: /* Power Saver */
            AutoPilot_SetPowerPlan(0);
            EnviarBalloon("EXOCET Power", "Power Plan switched to Power Saver.");
            break;
        case 23: /* Active Power Plan & AutoPilot Info */
        {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "Active Power Plan: %s\nSmart ProBalance: %s\nSafe Mode: %s\nAutoPilot Interventions: %d",
                     AutoPilot_GetActivePowerPlanName(),
                     AutoPilot_IsProBalanceOn() ? "ON" : "OFF",
                     AutoPilot_IsSafeModeOn() ? "ON" : "OFF",
                     AutoPilot_GetInterventionCount());
            MessageBoxA(parent, msg, "EXOCET Power & AutoPilot", MB_OK | MB_ICONINFORMATION);
            break;
        }
        case 24: /* Safe %TEMP% cleanup */
        {
            if (MessageBoxA(parent, "Delete unlocked temporary files from your user %TEMP% folder?",
                            "EXOCET, Clean %TEMP%", MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                char tmpDir[MAX_PATH], pat[MAX_PATH + 8];
                WIN32_FIND_DATAA fd;
                HANDLE hf;
                int delCount = 0;
                ULONGLONG freedBytes = 0;
                if (GetTempPathA(sizeof(tmpDir), tmpDir))
                {
                    snprintf(pat, sizeof(pat), "%s*", tmpDir);
                    hf = FindFirstFileA(pat, &fd);
                    if (hf != INVALID_HANDLE_VALUE)
                    {
                        do {
                            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                            {
                                char full[MAX_PATH * 2];
                                snprintf(full, sizeof(full), "%s%s", tmpDir, fd.cFileName);
                                if (DeleteFileA(full))
                                {
                                    delCount++;
                                    freedBytes += ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                                }
                            }
                        } while (FindNextFileA(hf, &fd));
                        FindClose(hf);
                    }
                }
                {
                    char msg[160];
                    snprintf(msg, sizeof(msg), "Removed %d temporary files (%.2f MB freed).",
                             delCount, (double)freedBytes / 1048576.0);
                    MessageBoxA(parent, msg, "EXOCET Maintenance", MB_OK | MB_ICONINFORMATION);
                }
            }
            break;
        }
        case 25: /* Empty Recycle Bin */
            if (MessageBoxA(parent, "Permanently empty the Windows Recycle Bin?",
                            "EXOCET, Empty Recycle Bin", MB_YESNO | MB_ICONWARNING) == IDYES)
            {
                SHEmptyRecycleBinA(parent, NULL, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
                EnviarBalloon("EXOCET Maintenance", "Recycle Bin emptied.");
            }
            break;
        case 26: /* Battery Report */
        {
            char tmpDir[MAX_PATH], outHtml[MAX_PATH + 32], params[MAX_PATH + 64];
            if (GetTempPathA(sizeof(tmpDir), tmpDir))
            {
                SHELLEXECUTEINFOA sei;
                snprintf(outHtml, sizeof(outHtml), "%sexocet_battery_report.html", tmpDir);
                snprintf(params, sizeof(params), "/batteryreport /output \"%s\"", outHtml);
                ZeroMemory(&sei, sizeof(sei));
                sei.cbSize = sizeof(sei);
                sei.fMask = SEE_MASK_NOCLOSEPROCESS;
                sei.hwnd = parent;
                sei.lpVerb = "open";
                sei.lpFile = "powercfg.exe";
                sei.lpParameters = params;
                sei.nShow = SW_HIDE;
                if (ShellExecuteExA(&sei))
                {
                    if (sei.hProcess)
                    {
                        WaitForSingleObject(sei.hProcess, 5000);
                        CloseHandle(sei.hProcess);
                    }
                    if (GetFileAttributesA(outHtml) != INVALID_FILE_ATTRIBUTES)
                        ShellExecuteA(parent, "open", outHtml, NULL, NULL, SW_SHOWNORMAL);
                    else
                        MessageBoxA(parent, "Battery report could not be generated (desktop PC without battery?).",
                                    "EXOCET Battery Report", MB_OK | MB_ICONINFORMATION);
                }
            }
            break;
        }
        case 30: /* Copy Net/Wi-Fi/Ping summary */
        {
            PingEstado pe;
            WifiEstado we;
            char buf[384];
            PingWifiObter(&pe, &we);
            snprintf(buf, sizeof(buf),
                     "EXOCET Network Summary\r\nDownload: %.1f KB/s | Upload: %.1f KB/s\r\n"
                     "Gateway Ping: %.1f ms | Wi-Fi: %s (%d%%)\r\nActive Sockets: %d",
                     ultimoNetDown / 1024.0, ultimoNetUp / 1024.0,
                     (pe.ativo && !pe.semGateway) ? pe.ultimoMs : -1.0,
                     (we.ligado && we.ssid[0]) ? we.ssid : "Ethernet/Off",
                     we.ligado ? we.qualidade : 0,
                     g_conexoesTotal);
            CopiarTextoClipboard(parent, buf);
            EnviarBalloon("EXOCET Clipboard", "Network summary copied to clipboard.");
            break;
        }
        case 31: /* DHCP Release/Renew */
            if (MessageBoxA(parent, "Release and renew your DHCP IP address? (Brief network disconnect)",
                            "EXOCET DHCP Renew", MB_YESNO | MB_ICONWARNING) == IDYES)
            {
                ShellExecuteA(parent, "open", "cmd.exe", "/c ipconfig /release & ipconfig /renew", NULL, SW_HIDE);
                EnviarBalloon("EXOCET Network", "Renewing DHCP IP lease...");
            }
            break;
        case 40: /* Speak Health Score */
        {
            char msg[160];
            snprintf(msg, sizeof(msg), "System health score is %d out of 100, grade %s. CPU %.0f percent, RAM %.0f percent.",
                     g_healthSnap.overallScore, g_healthSnap.grade, ultimoCpuPercent, ultimoRamPercent);
            TtsAnunciarAcao(msg);
            break;
        }
        case 50: /* Add session marker */
            SessaoAdicionarMarcador("Command Palette Marker");
            EnviarBalloon("EXOCET Session", "Timeline marker added.");
            break;
        case 51: /* Copy live telemetry */
        {
            char buf[512];
            snprintf(buf, sizeof(buf),
                     "EXOCET Live Telemetry\r\n"
                     "Health: %d/100 (%s)\r\n"
                     "CPU: %.1f%% (%.0f MHz) | RAM: %.1f%% | GPU: %.1f%%\r\n"
                     "Temp Max: %.1f C | Disk: %.1f%% (R %.1f / W %.1f MB/s)\r\n"
                     "Net: Down %.1f KB/s | Up %.1f KB/s",
                     g_healthSnap.overallScore, g_healthSnap.grade,
                     ultimoCpuPercent, ultimoCpuFreqMHz, ultimoRamPercent, ultimoGpuPercent,
                     ObterTemperaturaMaxima(), ultimoDiscoUsoPercent,
                     ultimoDiskRead / 1048576.0, ultimoDiskWrite / 1048576.0,
                     ultimoNetDown / 1024.0, ultimoNetUp / 1024.0);
            CopiarTextoClipboard(parent, buf);
            EnviarBalloon("EXOCET Clipboard", "Live telemetry copied to clipboard.");
            break;
        }
        case 52: /* Copy Top 10 processes */
        {
            char buf[2048];
            int off = snprintf(buf, sizeof(buf), "EXOCET Top Processes (PID | CPU%% | RAM MB | Name)\r\n");
            int k, lim = (totalListaProcessos < 10) ? totalListaProcessos : 10;
            for (k = 0; k < lim && off < (int)sizeof(buf) - 100; k++)
                off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%5lu | %5.1f%% | %6lu MB | %s\r\n",
                                (unsigned long)listaProcessos[k].pid, listaProcessos[k].cpuPercent,
                                (unsigned long)listaProcessos[k].memUsageMB, listaProcessos[k].exeFile);
            CopiarTextoClipboard(parent, buf);
            EnviarBalloon("EXOCET Clipboard", "Top processes copied to clipboard.");
            break;
        }
        case 60: /* Toggle Process Grouping */
            DefinirAgrupamentoProcessos(!g_lvAgrupar, 1);
            EnviarBalloon("EXOCET Processes", g_lvAgrupar ? "Process grouping enabled." : "Process grouping disabled.");
            break;
        case 61: /* Toggle Process Tree */
            DefinirArvoreProcessos(!g_lvArvore, 1);
            EnviarBalloon("EXOCET Processes", g_lvArvore ? "Process tree view enabled." : "Process tree view disabled.");
            break;
        case 62: /* Top CPU history */
        case 63: /* Top RAM history */
        case 64: /* Top Net history */
        {
            int bi = CpFindTopProcess(it.param1 - 62);
            if (bi >= 0)
                AbrirDetalheProcesso(listaProcessos[bi].pid, listaProcessos[bi].exeFile);
            break;
        }
        }
        break;
    }
}

static LRESULT CALLBACK CpEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_KEYDOWN)
    {
        if (wParam == VK_ESCAPE)
        {
            if (g_hCpWnd) DestroyWindow(g_hCpWnd);
            return 0;
        }
        if (wParam == VK_RETURN)
        {
            CpExecuteItem(g_cpSelected);
            return 0;
        }
        if (wParam == VK_TAB)
        {
            int dir = (GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1;
            char q[128] = {0};
            g_cpCatFilter = (g_cpCatFilter + dir + CP_FILTER_COUNT) % CP_FILTER_COUNT;
            GetWindowTextA(hwnd, q, (int)sizeof(q));
            CpRebuildList(q);
            if (g_hCpWnd) InvalidateRect(g_hCpWnd, NULL, FALSE);
            return 0;
        }
        if (wParam == VK_DOWN)
        {
            if (g_cpSelected + 1 < g_cpCount)
            {
                g_cpSelected++;
                if (g_cpSelected >= g_cpScroll + CP_VISIBLE_ROWS)
                    g_cpScroll = g_cpSelected - CP_VISIBLE_ROWS + 1;
                if (g_hCpWnd) InvalidateRect(g_hCpWnd, NULL, FALSE);
            }
            return 0;
        }
        if (wParam == VK_UP)
        {
            if (g_cpSelected > 0)
            {
                g_cpSelected--;
                if (g_cpSelected < g_cpScroll)
                    g_cpScroll = g_cpSelected;
                if (g_hCpWnd) InvalidateRect(g_hCpWnd, NULL, FALSE);
            }
            return 0;
        }
        if (wParam == VK_NEXT) /* PageDown */
        {
            if (g_cpCount > 0)
            {
                g_cpSelected += CP_VISIBLE_ROWS;
                if (g_cpSelected >= g_cpCount) g_cpSelected = g_cpCount - 1;
                if (g_cpSelected >= g_cpScroll + CP_VISIBLE_ROWS)
                    g_cpScroll = g_cpSelected - CP_VISIBLE_ROWS + 1;
                if (g_hCpWnd) InvalidateRect(g_hCpWnd, NULL, FALSE);
            }
            return 0;
        }
        if (wParam == VK_PRIOR) /* PageUp */
        {
            if (g_cpCount > 0)
            {
                g_cpSelected -= CP_VISIBLE_ROWS;
                if (g_cpSelected < 0) g_cpSelected = 0;
                if (g_cpSelected < g_cpScroll) g_cpScroll = g_cpSelected;
                if (g_hCpWnd) InvalidateRect(g_hCpWnd, NULL, FALSE);
            }
            return 0;
        }
    }
    return CallWindowProcA(g_cpOldEditProc, hwnd, msg, wParam, lParam);
}

static COLORREF CpBadgeColor(const char *cat)
{
    if (strcmp(cat, "SUITE") == 0)  return RGB(99, 102, 241);
    if (strcmp(cat, "SYSLAB") == 0) return RGB(16, 185, 129);
    if (strcmp(cat, "NETPRO") == 0) return RGB(14, 165, 233);
    if (strcmp(cat, "GLOBE") == 0)  return RGB(6, 182, 212);
    if (strcmp(cat, "SEC") == 0)    return RGB(220, 38, 38);
    if (strcmp(cat, "POWER") == 0)  return RGB(234, 88, 12);
    if (strcmp(cat, "NET") == 0)    return RGB(37, 99, 235);
    if (strcmp(cat, "THEME") == 0)  return RGB(168, 85, 247);
    if (strcmp(cat, "VOICE") == 0)  return RGB(219, 39, 119);
    if (strcmp(cat, "REPORT") == 0) return RGB(13, 148, 136);
    if (strcmp(cat, "WIN") == 0)    return RGB(71, 85, 105);
    if (strcmp(cat, "PROC") == 0)   return RGB(245, 158, 11);
    if (strcmp(cat, "CALC") == 0)   return RGB(16, 185, 129);
    if (strcmp(cat, "RECENT") == 0) return RGB(124, 58, 237);
    return RGB(100, 116, 139);
}

static LRESULT CALLBACK CpWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        g_cpCatFilter = 0;
        g_hCpEdit = CreateWindowExA(
            0, "EDIT", "",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            44, 14, rc.right - 64, 28,
            hwnd, (HMENU)(UINT_PTR)IDC_CP_SEARCH, GetModuleHandleA(NULL), NULL);
        if (g_hCpEdit)
        {
            SendMessageA(g_hCpEdit, WM_SETFONT, (WPARAM)(g_fontHeading ? g_fontHeading : hFontUI), TRUE);
            SendMessageW(g_hCpEdit, 0x1501 /* EM_SETCUEBANNER */, TRUE,
                         (LPARAM)L"Search 135+ commands, processes, '= 2+2', '16gb', 'ping 1.1.1.1', 'kill/deep/block <app>'...");
            g_cpOldEditProc = (WNDPROC)SetWindowLongPtrA(g_hCpEdit, GWLP_WNDPROC, (LONG_PTR)CpEditSubclassProc);
            SetFocus(g_hCpEdit);
        }
        CpRebuildList("");
        return 0;
    }

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE)
        {
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;

    case WM_CTLCOLOREDIT:
    {
        HDC dc = (HDC)wParam;
        SetBkColor(dc, g_ui.bgInput);
        SetTextColor(dc, g_ui.textPrimary);
        return (LRESULT)(g_brInput ? g_brInput : GetStockObject(NULL_BRUSH));
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_CP_SEARCH && HIWORD(wParam) == EN_CHANGE)
        {
            char q[128] = {0};
            GetWindowTextA(g_hCpEdit, q, (int)sizeof(q));
            CpRebuildList(q);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;

    case WM_MOUSEMOVE:
    {
        int y = GET_Y_LPARAM(lParam);
        int row = (y >= CP_TOP_LIST_Y) ? (y - CP_TOP_LIST_Y) / CP_ROW_H : -1;
        int idx = (row >= 0 && row < CP_VISIBLE_ROWS) ? (g_cpScroll + row) : -1;
        if (idx >= g_cpCount) idx = -1;
        if (idx != g_cpHover)
        {
            g_cpHover = idx;
            if (idx >= 0) g_cpSelected = idx;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int i;
        /* Check category filter pills first */
        for (i = 0; i < CP_FILTER_COUNT; i++)
        {
            if (PtInRect(&g_cpCatRects[i], pt))
            {
                char q[128] = {0};
                g_cpCatFilter = i;
                if (g_hCpEdit)
                {
                    GetWindowTextA(g_hCpEdit, q, (int)sizeof(q));
                    SetFocus(g_hCpEdit);
                }
                CpRebuildList(q);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        {
            int row = (pt.y >= CP_TOP_LIST_Y) ? (pt.y - CP_TOP_LIST_Y) / CP_ROW_H : -1;
            int idx = (row >= 0 && row < CP_VISIBLE_ROWS) ? (g_cpScroll + row) : -1;
            if (idx >= 0 && idx < g_cpCount)
                CpExecuteItem(idx);
        }
        return 0;
    }

    case WM_MOUSEWHEEL:
    {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        int step = 3;
        if (delta < 0)
        {
            g_cpScroll += step;
            if (g_cpScroll > g_cpCount - CP_VISIBLE_ROWS)
                g_cpScroll = g_cpCount - CP_VISIBLE_ROWS;
            if (g_cpScroll < 0) g_cpScroll = 0;
        }
        else if (delta > 0)
        {
            g_cpScroll -= step;
            if (g_cpScroll < 0) g_cpScroll = 0;
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC dc;
        int w, h, i;
        HFONT oldFont;

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        dc = UiBackBufferBegin(&g_cpBB, paint, w, h);
        if (!dc) dc = paint;

        UiDrawRoundedRect(dc, rc, 10, g_ui.bgCard, g_ui.accent, 2);

        /* Search bar area */
        {
            RECT searchBox = {10, 8, w - 10, 48};
            UiDrawRoundedRect(dc, searchBox, 8, g_ui.bgInput, g_ui.border, 1);
        }

        /* Prompt chevron icon */
        SetBkMode(dc, TRANSPARENT);
        oldFont = (HFONT)SelectObject(dc, g_fontHeading ? g_fontHeading : hFontUI);
        SetTextColor(dc, g_ui.accent);
        {
            RECT ic = {16, 10, 42, 46};
            DrawTextA(dc, ">", -1, &ic, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        /* Interactive Category Filter Pills Bar */
        SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
        {
            int px = 10;
            for (i = 0; i < CP_FILTER_COUNT; i++)
            {
                SIZE sz = {0, 0};
                int pw;
                int active = (i == g_cpCatFilter);
                COLORREF bc = (i == 0) ? g_ui.accent : CpBadgeColor(kCpFilterCats[i]);

                GetTextExtentPoint32A(dc, kCpFilterCats[i], (int)strlen(kCpFilterCats[i]), &sz);
                pw = sz.cx + 10;
                if (px + pw > w - 10)
                {
                    SetRectEmpty(&g_cpCatRects[i]);
                    continue;
                }
                SetRect(&g_cpCatRects[i], px, CP_CAT_BAR_Y, px + pw, CP_CAT_BAR_Y + 22);
                UiDrawRoundedRect(dc, g_cpCatRects[i], 5,
                                  active ? bc : g_ui.bgWindow,
                                  active ? bc : g_ui.border, 1);
                SetTextColor(dc, active ? RGB(255, 255, 255) : g_ui.textSecondary);
                DrawTextA(dc, kCpFilterCats[i], -1, &g_cpCatRects[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                px += pw + 4;
            }
        }

        /* Result rows */
        for (i = 0; i < CP_VISIBLE_ROWS; i++)
        {
            int idx = g_cpScroll + i;
            RECT rowRc = {10, CP_TOP_LIST_Y + i * CP_ROW_H, w - 18, CP_TOP_LIST_Y + (i + 1) * CP_ROW_H - 2};
            if (idx >= g_cpCount) break;

            if (idx == g_cpSelected)
                UiDrawRoundedRect(dc, rowRc, 6, g_ui.bgNavActive, g_ui.accent, 1);
            else if (idx == g_cpHover)
                UiDrawRoundedRect(dc, rowRc, 6, g_ui.bgNavHover, g_ui.border, 1);

            /* Category pill */
            {
                COLORREF bc = CpBadgeColor(g_cpItems[idx].category);
                RECT pill = {rowRc.left + 8, rowRc.top + 8, rowRc.left + 66, rowRc.top + 26};
                UiDrawRoundedRect(dc, pill, 5, bc, bc, 0);
                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, RGB(255, 255, 255));
                DrawTextA(dc, g_cpItems[idx].category, -1, &pill, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            /* Title */
            {
                RECT tr = {rowRc.left + 76, rowRc.top + 2, rowRc.right - 98, rowRc.top + 20};
                SelectObject(dc, g_fontSubheading ? g_fontSubheading : hFontUI);
                SetTextColor(dc, g_ui.textPrimary);
                DrawTextA(dc, g_cpItems[idx].title, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }

            /* Subtitle */
            {
                RECT sr = {rowRc.left + 76, rowRc.top + 19, rowRc.right - 98, rowRc.bottom - 2};
                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, g_ui.textMuted);
                DrawTextA(dc, g_cpItems[idx].subtitle, -1, &sr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }

            /* Shortcut */
            if (g_cpItems[idx].shortcut[0])
            {
                RECT kr = {rowRc.right - 94, rowRc.top + 7, rowRc.right - 8, rowRc.top + 27};
                UiDrawRoundedRect(dc, kr, 4, g_ui.bgWindow, g_ui.border, 1);
                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, g_cpItems[idx].shortcut, -1, &kr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }

        /* Subtle right-edge scrollbar when list exceeds visible rows */
        if (g_cpCount > CP_VISIBLE_ROWS)
        {
            int trackTop = CP_TOP_LIST_Y;
            int trackH = CP_VISIBLE_ROWS * CP_ROW_H - 4;
            int thumbH = (trackH * CP_VISIBLE_ROWS) / g_cpCount;
            int maxScroll = g_cpCount - CP_VISIBLE_ROWS;
            int thumbY;
            RECT trk = {w - 13, trackTop, w - 8, trackTop + trackH};
            RECT thm;
            if (thumbH < 24) thumbH = 24;
            thumbY = trackTop + ((trackH - thumbH) * g_cpScroll) / (maxScroll > 0 ? maxScroll : 1);
            SetRect(&thm, w - 13, thumbY, w - 8, thumbY + thumbH);
            UiDrawRoundedRect(dc, trk, 3, g_ui.bgWindow, g_ui.border, 0);
            UiDrawRoundedRect(dc, thm, 3, g_ui.accent, g_ui.accent, 0);
        }

        if (g_cpCount == 0)
        {
            RECT empty = {20, CP_TOP_LIST_Y + 40, w - 20, CP_TOP_LIST_Y + 80};
            SelectObject(dc, g_fontBody ? g_fontBody : hFontUI);
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, "No matching commands or processes. Try '= 2+2', '16gb', 'ping 1.1.1.1', or press Tab.", -1, &empty, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        /* Footer status bar with live Health Score, CPU/RAM & hints */
        {
            char foot[220];
            RECT fr = {14, h - 28, w - 14, h - 6};
            snprintf(foot, sizeof(foot),
                     "Health: %d/100 (%s)  |  CPU %.0f%%  RAM %.0f%%  |  Tab: Category  PgUp/Dn: Scroll  Enter: Run  |  %d matches",
                     g_healthSnap.overallScore, g_healthSnap.grade,
                     ultimoCpuPercent, ultimoRamPercent, g_cpCount);
            SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
            SetTextColor(dc, g_ui.textSecondary);
            DrawTextA(dc, foot, -1, &fr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        SelectObject(dc, oldFont);
        if (dc != paint)
            BitBlt(paint, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DESTROY:
        g_hCpWnd = NULL;
        g_hCpEdit = NULL;
        g_cpOldEditProc = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void CommandPalette_Open(HWND hwndParent)
{
    WNDCLASSEXA wc;
    HINSTANCE hInst = GetModuleHandleA(NULL);
    RECT pr;
    int w = 740, h = CP_TOP_LIST_Y + CP_VISIBLE_ROWS * CP_ROW_H + 36;
    int x, y;

    if (g_hCpWnd && IsWindow(g_hCpWnd))
    {
        DestroyWindow(g_hCpWnd);
        return;
    }

    if (!GetClassInfoExA(hInst, CP_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = CpWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = CP_WND_CLASS;
        RegisterClassExA(&wc);
    }

    if (hwndParent && GetWindowRect(hwndParent, &pr))
    {
        x = pr.left + ((pr.right - pr.left) - w) / 2;
        y = pr.top + 74;
    }
    else
    {
        x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
        y = 140;
    }

    g_hCpWnd = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        CP_WND_CLASS, "EXOCET Command Palette",
        WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN,
        x, y, w, h,
        hwndParent, NULL, hInst, NULL);
    if (g_hCpWnd)
    {
        SetForegroundWindow(g_hCpWnd);
        if (g_hCpEdit) SetFocus(g_hCpEdit);
    }
}

void CommandPalette_Cleanup(void)
{
    if (g_hCpWnd && IsWindow(g_hCpWnd))
        DestroyWindow(g_hCpWnd);
    g_hCpWnd = NULL;
    UiBackBufferFree(&g_cpBB);
}
