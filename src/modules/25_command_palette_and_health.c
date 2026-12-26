#include "../winmon.h"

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
                 "Optimal posture — all subsystems nominal (%d anomalies recorded)", g_anomalyCount);
    else if (overall >= 70)
        snprintf(g_healthSnap.summary, sizeof(g_healthSnap.summary),
                 "Moderate load — watch %s (CPU %.0f%%, RAM %.0f%%)",
                 (sCpu <= sRam) ? "CPU" : "Memory", ultimoCpuPercent, ultimoRamPercent);
    else
        snprintf(g_healthSnap.summary, sizeof(g_healthSnap.summary),
                 "Degraded health — high pressure detected (CPU %.0f%%, RAM %.0f%%, Temp %.0fC)",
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
/* Part 2: Universal Fuzzy-Search Command Palette (Ctrl+P)                   */
/* ------------------------------------------------------------------------- */

#define CP_WND_CLASS   "WinMonCommandPaletteClass"
#define IDC_CP_SEARCH  9101
#define CP_MAX_RESULTS 128

typedef enum
{
    CP_ACT_TAB = 0,
    CP_ACT_CMD,
    CP_ACT_NETPRO_TAB,
    CP_ACT_SYSLAB_TAB,
    CP_ACT_PROC_DETAIL,
    CP_ACT_SYSTEM_UTIL
} CpActionType;

typedef struct
{
    char title[96];
    char subtitle[128];
    char category[24];
    char shortcut[24];
    CpActionType type;
    int param1;
    DWORD pid;
    char exeName[MAX_PATH];
    int score;
} CpItem;

static HWND g_hCpWnd    = NULL;
static HWND g_hCpEdit   = NULL;
static WNDPROC g_cpOldEditProc = NULL;
static CpItem g_cpItems[CP_MAX_RESULTS];
static int g_cpCount    = 0;
static int g_cpSelected = 0;
static int g_cpScroll   = 0;
static int g_cpHover    = -1;
static UiBackBuffer g_cpBB = {0};

#define CP_VISIBLE_ROWS 10
#define CP_ROW_H        40
#define CP_TOP_LIST_Y   56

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
        char hl[160], nl[128];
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

static void CpAddIfMatch(const char *query, const char *title, const char *sub,
                         const char *cat, const char *shortcut,
                         CpActionType type, int p1, DWORD pid, const char *exe)
{
    char combined[384];
    int sc;
    if (g_cpCount >= CP_MAX_RESULTS) return;
    snprintf(combined, sizeof(combined), "%s %s %s", title, sub, cat);
    sc = FuzzyMatchScore(combined, query);
    if (sc <= 0) return;

    {
        CpItem *it = &g_cpItems[g_cpCount++];
        ZeroMemory(it, sizeof(*it));
        strncpy_s(it->title, sizeof(it->title), title, _TRUNCATE);
        strncpy_s(it->subtitle, sizeof(it->subtitle), sub, _TRUNCATE);
        strncpy_s(it->category, sizeof(it->category), cat, _TRUNCATE);
        strncpy_s(it->shortcut, sizeof(it->shortcut), shortcut ? shortcut : "", _TRUNCATE);
        it->type = type;
        it->param1 = p1;
        it->pid = pid;
        if (exe) strncpy_s(it->exeName, sizeof(it->exeName), exe, _TRUNCATE);
        it->score = sc;
    }
}

static void CpRebuildList(const char *query)
{
    static const char *kTabNames[NUM_ABAS] = {
        "Overview", "CPU", "Memory", "Temperature", "Disk", "Network", "GPU",
        "Processes", "Connections", "Settings", "Local Network", "Services",
        "Battery", "Fans", "System"
    };
    int i;
    g_cpCount = 0;

    /* 1. Flagship Suites */
    CpAddIfMatch(query, "WinMon SysLab — Health, Startup, Events, Treemap & Benchmarks",
                 "Open 5-tab Forensics & Hardware Benchmark Workstation", "SUITE", "Ctrl+F",
                 CP_ACT_SYSLAB_TAB, 0, 0, NULL);
    CpAddIfMatch(query, "WinMon AutoPilot — Automation Rules, ProBalance & RAM Optimizer",
                 "Automated process priority, working set trimmer & power plans", "SUITE", "Ctrl+G",
                 CP_ACT_CMD, ID_AUTOPILOT_SUITE, 0, NULL);
    CpAddIfMatch(query, "Latency Monitor — Real-Time Micro-Stutter & Scheduler Jitter",
                 "Detect OS scheduling spikes (>5ms) & real-time audio/gaming readiness", "SUITE", "Ctrl+J",
                 CP_ACT_CMD, ID_LATENCY_MONITOR, 0, NULL);
    CpAddIfMatch(query, "WinMon NetPro Suite — MTR, Sniffer, Wi-Fi, DNS, Waterfall, Speed",
                 "9 professional network engineering tools", "SUITE", "Ctrl+N",
                 CP_ACT_NETPRO_TAB, 0, 0, NULL);
    CpAddIfMatch(query, "Security & Privacy Inspector",
                 "Camera/Mic radar, Authenticode verifier, SHA-256 & File Lock Finder", "SUITE", "",
                 CP_ACT_CMD, ID_SECURITY_INSP, 0, NULL);
    CpAddIfMatch(query, "Remote Mobile Dashboard + QR Code",
                 "Live HTTP/SSE server to monitor & control from phone", "SUITE", "",
                 CP_ACT_CMD, ID_REMOTE_DASH, 0, NULL);

    /* 2. Direct SysLab & NetPro Deep-Links */
    CpAddIfMatch(query, "Health Score & Anomaly Radar",
                 "Live 0-100 health gauge, Z-score anomalies & memory leak detector", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 0, 0, NULL);
    CpAddIfMatch(query, "Startup & Persistence Manager (Autoruns)",
                 "Inspect and toggle HKCU/HKLM Run keys and Startup folders", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 1, 0, NULL);
    CpAddIfMatch(query, "Windows Event Log & Crash Forensics",
                 "Inspect System/Application errors, BSODs & app crashes", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 2, 0, NULL);
    CpAddIfMatch(query, "Interactive Disk Space Treemap",
                 "Visual WinDirStat-style storage analyzer for any drive or folder", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 3, 0, NULL);
    CpAddIfMatch(query, "Hardware Benchmark & Stress Lab",
                 "Benchmark CPU single/multi-core, RAM GB/s & Disk 4K IOPS", "SYSLAB", "",
                 CP_ACT_SYSLAB_TAB, 4, 0, NULL);
    CpAddIfMatch(query, "Live Packet Sniffer (.pcap)",
                 "Capture raw IPv4 packets and export Wireshark .pcap", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 1, 0, NULL);
    CpAddIfMatch(query, "Wi-Fi Spectrum Analyzer (2.4 / 5 GHz)",
                 "Channel congestion map & best-channel advisor", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 2, 0, NULL);
    CpAddIfMatch(query, "Bufferbloat Grade & Mini-iPerf LAN",
                 "Measure latency under load (A+ to F) and LAN throughput", "NETPRO", "",
                 CP_ACT_NETPRO_TAB, 5, 0, NULL);

    /* 3. Quick System Utilities */
    CpAddIfMatch(query, "Optimize RAM — Trim Idle Working Sets Now",
                 "Safely reclaim unused RAM from background processes", "ACTION", "",
                 CP_ACT_SYSTEM_UTIL, 1, 0, NULL);
    CpAddIfMatch(query, "Flush Windows DNS Resolver Cache",
                 "Runs ipconfig /flushdns silently", "ACTION", "",
                 CP_ACT_SYSTEM_UTIL, 2, 0, NULL);
    CpAddIfMatch(query, "Toggle Smart ProBalance (Anti-Stutter)",
                 "Automatically tame background CPU hogs", "ACTION", "",
                 CP_ACT_SYSTEM_UTIL, 3, 0, NULL);
    CpAddIfMatch(query, "Export Full HTML System Diagnostic Report",
                 "Health score, anomalies, memory leaks & hardware telemetry", "ACTION", "",
                 CP_ACT_SYSTEM_UTIL, 4, 0, NULL);

    /* 4. Core WinMon Actions */
    CpAddIfMatch(query, "Toggle On-Screen Overlay", "Show/hide always-on-top HUD", "ACTION", "Ctrl+Shift+O",
                 CP_ACT_CMD, ID_TOGGLE_OVERLAY, 0, NULL);
    CpAddIfMatch(query, "Toggle Compact Mini-Mode", "Switch to compact floating widget", "ACTION", "Ctrl+K",
                 CP_ACT_CMD, ID_TOGGLE_COMPACT, 0, NULL);
    CpAddIfMatch(query, "Cycle UI Theme (Dark / Light / OLED / System)", "Switch visual theme", "ACTION", "",
                 CP_ACT_CMD, ID_CYCLE_THEME, 0, NULL);
    CpAddIfMatch(query, "Toggle Voice Assistant (TTS)", "Enable/disable SAPI 5 voice", "ACTION", "Ctrl+Shift+V",
                 CP_ACT_CMD, ID_TOGGLE_VOICE, 0, NULL);
    CpAddIfMatch(query, "Voice: Read System Summary Now", "Speak live CPU/RAM/Temp/Net", "ACTION", "Ctrl+R",
                 CP_ACT_CMD, ID_VOICE_READ_NOW, 0, NULL);
    CpAddIfMatch(query, "Export System Snapshot (.txt)", "Save current snapshot to disk", "ACTION", "Ctrl+S",
                 CP_ACT_CMD, ID_EXPORT_SNAPSHOT, 0, NULL);
    CpAddIfMatch(query, "Export Session HTML Report", "Statistics, P95 percentiles & markers", "ACTION", "",
                 CP_ACT_CMD, ID_SESSION_EXPORT, 0, NULL);
    CpAddIfMatch(query, "Start / Stop CSV Telemetry Logging", "Continuous CSV recording", "ACTION", "Ctrl+L",
                 CP_ACT_CMD, ID_TOGGLE_LOG, 0, NULL);
    CpAddIfMatch(query, "Configure Alert Thresholds", "Set CPU, RAM & Disk alert limits", "ACTION", "Ctrl+A",
                 CP_ACT_CMD, ID_CONFIG_ALERTAS, 0, NULL);
    CpAddIfMatch(query, "Toggle World Map Geo-Radar", "Switch Connections tab to Geo-Radar map", "ACTION", "",
                 CP_ACT_CMD, IDC_CX_GEO_TOGGLE, 0, NULL);

    /* 5. All 15 Navigation Tabs */
    for (i = 0; i < NUM_ABAS; i++)
    {
        char title[96], sub[96];
        snprintf(title, sizeof(title), "Go to Tab: %s", kTabNames[i]);
        snprintf(sub, sizeof(sub), "Switch main view to %s", kTabNames[i]);
        CpAddIfMatch(query, title, sub, "TAB", "", CP_ACT_TAB, i, 0, NULL);
    }

    /* 6. Live Processes (when query is non-empty, allow jumping straight to any process!) */
    if (query && query[0])
    {
        int addedProcs = 0;
        for (i = 0; i < totalListaProcessos && addedProcs < 20; i++)
        {
            char title[128], sub[128];
            if (FuzzyMatchScore(listaProcessos[i].exeFile, query) <= 0)
                continue;
            snprintf(title, sizeof(title), "Process: %s (PID %lu)",
                     listaProcessos[i].exeFile, (unsigned long)listaProcessos[i].pid);
            snprintf(sub, sizeof(sub), "CPU %.1f%%  |  RAM %lu MB  —  Click to inspect history",
                     listaProcessos[i].cpuPercent, (unsigned long)listaProcessos[i].memUsageMB);
            CpAddIfMatch(query, title, sub, "PROC", "",
                         CP_ACT_PROC_DETAIL, 0, listaProcessos[i].pid, listaProcessos[i].exeFile);
            addedProcs++;
        }
    }

    if (query && query[0] && g_cpCount > 1)
        qsort(g_cpItems, (size_t)g_cpCount, sizeof(CpItem), CompareCpDesc);

    g_cpSelected = 0;
    g_cpScroll   = 0;
    g_cpHover    = -1;
}

static void CpExecuteItem(int idx)
{
    CpItem it;
    HWND parent = hMainWindow;
    if (idx < 0 || idx >= g_cpCount) return;
    it = g_cpItems[idx];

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
    case CP_ACT_PROC_DETAIL:
        AbrirDetalheProcesso(it.pid, it.exeName);
        break;
    case CP_ACT_SYSTEM_UTIL:
        if (it.param1 == 1)
        {
            if (MessageBoxA(parent,
                            "Trim unused working-set memory from idle background processes?\n"
                            "(Critical OS processes and the active window are never touched.)",
                            "WinMon — Confirm RAM Optimization",
                            MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                double freed = AutoPilot_TrimIdleWorkingSets();
                char msg[128];
                snprintf(msg, sizeof(msg), "RAM Optimizer finished.\nEstimated working set reclaimed: %.1f MB", freed);
                MessageBoxA(parent, msg, "WinMon RAM Optimizer", MB_OK | MB_ICONINFORMATION);
            }
        }
        else if (it.param1 == 2)
        {
            if (MessageBoxA(parent,
                            "Flush the Windows DNS resolver cache (ipconfig /flushdns)?",
                            "WinMon — Confirm DNS Flush",
                            MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                ShellExecuteA(parent, "open", "ipconfig.exe", "/flushdns", NULL, SW_HIDE);
                EnviarBalloon("WinMon", "Windows DNS resolver cache flushed.");
            }
        }
        else if (it.param1 == 3)
        {
            if (AutoPilot_IsProBalanceOn() ||
                MessageBoxA(parent,
                            "Enable Smart ProBalance (Anti-Stutter)?\n"
                            "Background non-critical processes exceeding 28% CPU will be gently lowered to Below Normal "
                            "and automatically restored when calm or when WinMon exits.",
                            "WinMon — Confirm ProBalance",
                            MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                AutoPilot_ToggleProBalance();
                EnviarBalloon("WinMon AutoPilot",
                              AutoPilot_IsProBalanceOn() ? "Smart ProBalance enabled." : "Smart ProBalance disabled.");
            }
        }
        else if (it.param1 == 4)
        {
            SysLab_ExportHealthReport(parent);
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
    }
    return CallWindowProcA(g_cpOldEditProc, hwnd, msg, wParam, lParam);
}

static COLORREF CpBadgeColor(const char *cat)
{
    if (strcmp(cat, "SUITE") == 0)  return RGB(99, 102, 241);
    if (strcmp(cat, "SYSLAB") == 0) return RGB(16, 185, 129);
    if (strcmp(cat, "NETPRO") == 0) return RGB(14, 165, 233);
    if (strcmp(cat, "PROC") == 0)   return RGB(245, 158, 11);
    if (strcmp(cat, "ACTION") == 0) return RGB(236, 72, 153);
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
        g_hCpEdit = CreateWindowExA(
            0, "EDIT", "",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            44, 14, rc.right - 64, 28,
            hwnd, (HMENU)(UINT_PTR)IDC_CP_SEARCH, GetModuleHandleA(NULL), NULL);
        if (g_hCpEdit)
        {
            SendMessageA(g_hCpEdit, WM_SETFONT, (WPARAM)(g_fontHeading ? g_fontHeading : hFontUI), TRUE);
            SendMessageW(g_hCpEdit, 0x1501 /* EM_SETCUEBANNER */, TRUE,
                         (LPARAM)L"Type a command, tab, tool, or running process...");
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
        int y = GET_Y_LPARAM(lParam);
        int row = (y >= CP_TOP_LIST_Y) ? (y - CP_TOP_LIST_Y) / CP_ROW_H : -1;
        int idx = (row >= 0 && row < CP_VISIBLE_ROWS) ? (g_cpScroll + row) : -1;
        if (idx >= 0 && idx < g_cpCount)
            CpExecuteItem(idx);
        return 0;
    }

    case WM_MOUSEWHEEL:
    {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (delta < 0 && g_cpScroll + CP_VISIBLE_ROWS < g_cpCount)
            g_cpScroll++;
        else if (delta > 0 && g_cpScroll > 0)
            g_cpScroll--;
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

        /* Magnifier / prompt icon */
        SetBkMode(dc, TRANSPARENT);
        oldFont = (HFONT)SelectObject(dc, g_fontHeading ? g_fontHeading : hFontUI);
        SetTextColor(dc, g_ui.accent);
        {
            RECT ic = {16, 10, 42, 46};
            DrawTextA(dc, ">", -1, &ic, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        /* Result rows */
        for (i = 0; i < CP_VISIBLE_ROWS; i++)
        {
            int idx = g_cpScroll + i;
            RECT rowRc = {10, CP_TOP_LIST_Y + i * CP_ROW_H, w - 10, CP_TOP_LIST_Y + (i + 1) * CP_ROW_H - 2};
            if (idx >= g_cpCount) break;

            if (idx == g_cpSelected)
                UiDrawRoundedRect(dc, rowRc, 6, g_ui.bgNavActive, g_ui.accent, 1);
            else if (idx == g_cpHover)
                UiDrawRoundedRect(dc, rowRc, 6, g_ui.bgNavHover, g_ui.border, 1);

            /* Category pill */
            {
                COLORREF bc = CpBadgeColor(g_cpItems[idx].category);
                RECT pill = {rowRc.left + 8, rowRc.top + 9, rowRc.left + 68, rowRc.top + 27};
                UiDrawRoundedRect(dc, pill, 5, bc, bc, 0);
                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, RGB(255, 255, 255));
                DrawTextA(dc, g_cpItems[idx].category, -1, &pill, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            /* Title */
            {
                RECT tr = {rowRc.left + 78, rowRc.top + 3, rowRc.right - 98, rowRc.top + 21};
                SelectObject(dc, g_fontSubheading ? g_fontSubheading : hFontUI);
                SetTextColor(dc, g_ui.textPrimary);
                DrawTextA(dc, g_cpItems[idx].title, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }

            /* Subtitle */
            {
                RECT sr = {rowRc.left + 78, rowRc.top + 20, rowRc.right - 98, rowRc.bottom - 2};
                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, g_ui.textMuted);
                DrawTextA(dc, g_cpItems[idx].subtitle, -1, &sr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }

            /* Shortcut */
            if (g_cpItems[idx].shortcut[0])
            {
                RECT kr = {rowRc.right - 94, rowRc.top + 8, rowRc.right - 10, rowRc.top + 28};
                UiDrawRoundedRect(dc, kr, 4, g_ui.bgWindow, g_ui.border, 1);
                SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, g_cpItems[idx].shortcut, -1, &kr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }

        if (g_cpCount == 0)
        {
            RECT empty = {20, CP_TOP_LIST_Y + 40, w - 20, CP_TOP_LIST_Y + 80};
            SelectObject(dc, g_fontBody ? g_fontBody : hFontUI);
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, "No matching commands or processes.", -1, &empty, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        /* Footer status bar with live Health Score */
        {
            char foot[160];
            RECT fr = {14, h - 28, w - 14, h - 6};
            snprintf(foot, sizeof(foot),
                     "Health: %d/100 (%s)   |   Up/Down: Select   Enter: Run   Esc: Close   |   %d matches",
                     g_healthSnap.overallScore, g_healthSnap.grade, g_cpCount);
            SelectObject(dc, g_fontSmall ? g_fontSmall : hFontUI);
            SetTextColor(dc, g_ui.textSecondary);
            DrawTextA(dc, foot, -1, &fr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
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
    int w = 640, h = CP_TOP_LIST_Y + CP_VISIBLE_ROWS * CP_ROW_H + 36;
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
        CP_WND_CLASS, "WinMon Command Palette",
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
