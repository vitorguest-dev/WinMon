#include "../winmon.h"

/* ========================================================================= */
/* 26_autopilot_rules.c — WinMon AutoPilot (Rules, ProBalance & Governance)  */
/*   - Rule-based automation engine with sustain duration & cooldown         */
/*   - Smart ProBalance (anti-stutter background CPU hog tamer)              */
/*   - Safe RAM Working Set Optimizer (EmptyWorkingSet)                      */
/*   - Dynamic powrprof.dll Power Plan switcher (Saver/Balanced/High Perf)   */
/*   - Persistent rules in winmon_rules.ini + Live Intervention Audit Log    */
/* ========================================================================= */

#define AP_WND_CLASS        "WinMonAutoPilotClass"
#define AP_ADD_DLG_CLASS    "WinMonAutoPilotAddRuleClass"
#define AP_MAX_RULES        32
#define AP_MAX_AUDIT        200
#define AP_MAX_RESTRAINED   32

#define IDC_AP_PROBAL       9201
#define IDC_AP_RAM_TRIM     9202
#define IDC_AP_PWR_SAVER    9203
#define IDC_AP_PWR_BAL      9204
#define IDC_AP_PWR_PERF     9205
#define IDC_AP_ADD          9206
#define IDC_AP_TOGGLE       9207
#define IDC_AP_DELETE       9208
#define IDC_AP_PRESETS      9209
#define IDC_AP_CLEAR_LOG    9210
#define IDC_AP_RULES_LV     9211
#define IDC_AP_AUDIT_LB     9212
#define IDC_AP_STATUS       9213
#define IDC_AP_SAFEMODE     9214

#define IDC_APR_NAME        9230
#define IDC_APR_TRIG        9231
#define IDC_APR_THRESH      9232
#define IDC_APR_PROC        9233
#define IDC_APR_SUSTAIN     9234
#define IDC_APR_COOLDOWN    9235
#define IDC_APR_ACT         9236
#define IDC_APR_OK          9237
#define IDC_APR_CANCEL      9238

#define TIMER_AP_REFRESH    71

typedef enum
{
    AP_TRIG_SYS_CPU = 0,
    AP_TRIG_SYS_RAM,
    AP_TRIG_SYS_TEMP,
    AP_TRIG_SYS_GPU,
    AP_TRIG_SYS_DISK,
    AP_TRIG_SYS_NET,
    AP_TRIG_SYS_PING,
    AP_TRIG_PROC_CPU,
    AP_TRIG_PROC_RAM,
    AP_TRIG_COUNT
} ApTriggerType;

typedef enum
{
    AP_ACT_LOWER_PRIO = 0,
    AP_ACT_BOOST_PRIO,
    AP_ACT_TRIM_RAM,
    AP_ACT_TERMINATE_SAFE,
    AP_ACT_PWR_SAVER,
    AP_ACT_PWR_BALANCED,
    AP_ACT_PWR_HIGHPERF,
    AP_ACT_NOTIFY_VOICE,
    AP_ACT_COUNT
} ApActionType;

static const char *kApTriggerNames[AP_TRIG_COUNT] = {
    "System CPU % >",
    "System RAM % >",
    "System Temp C >",
    "System GPU % >",
    "System Disk MB/s >",
    "System Net MB/s >",
    "Ping Latency ms >",
    "Process CPU % >",
    "Process RAM MB >"
};

static const char *kApActionNames[AP_ACT_COUNT] = {
    "Lower Process Priority",
    "Boost Process Priority",
    "Trim Working Set (RAM)",
    "Terminate Process (Safe)",
    "Power Plan: Power Saver",
    "Power Plan: Balanced",
    "Power Plan: High Perf",
    "Alert + Voice + Marker"
};

typedef struct
{
    int enabled;
    char name[64];
    int triggerType;
    double threshold;
    char targetProc[64]; /* optional for process triggers or action target; empty = top culprit */
    int sustainSec;
    int cooldownSec;
    int actionType;
    int hitCount;
    ULONGLONG condStartTick;
    ULONGLONG lastFireTick;
} ApRule;

typedef struct
{
    DWORD pid;
    char exeFile[MAX_PATH];
    DWORD origPriority;
    ULONGLONG restrainedAt;
    ULONGLONG calmSince;
} ApRestrainedProc;

static ApRule g_apRules[AP_MAX_RULES];
static int g_apRuleCount = 0;

static char g_apAudit[AP_MAX_AUDIT][200];
static int g_apAuditCount = 0;
static unsigned g_apAuditRev = 0;
static int g_apInterventions = 0;

static int g_apProBalance = 0;
static int g_apSafeMode   = 1; /* ON by default: never mutate system without explicit consent */
static double g_apProBalanceCpuPct = 28.0;
static ApRestrainedProc g_apRestrained[AP_MAX_RESTRAINED];
static int g_apRestrainedCount = 0;
static int g_apInitialized = 0;

static HWND g_hApWnd = NULL;
static HWND g_hApRulesLv = NULL;
static HWND g_hApAuditLb = NULL;
static HWND g_hApStatus = NULL;
static HWND g_hApBtnProBal = NULL;
static HWND g_hApBtnSafeMode = NULL;
static HWND g_hApBtnPwr[3] = {NULL, NULL, NULL};

/* ------------------------------------------------------------------------- */
/* Safety Blocklist & Audit Logging                                          */
/* ------------------------------------------------------------------------- */

static int ApIsCriticalProcess(const char *exe)
{
    static const char *kCritical[] = {
        "system", "registry", "idle", "smss.exe", "csrss.exe",
        "wininit.exe", "winlogon.exe", "services.exe", "lsass.exe",
        "svchost.exe", "dwm.exe", "explorer.exe", "winmon.exe",
        "audiodg.exe", "fontdrvhost.exe", "sihost.exe", "taskhostw.exe",
        "memory compression", "ntoskrnl.exe", "msmpeng.exe",
        "conhost.exe", "runtimebroker.exe", "spoolsv.exe", "wudfhost.exe",
        "dashost.exe", "dllhost.exe", "msiexec.exe", "tiworker.exe",
        "trustedinstaller.exe", "wuauclt.exe", "usoclient.exe",
        "securityhealthservice.exe", "smartscreen.exe", "ctfmon.exe",
        "textinputhost.exe", "shellexperiencehost.exe",
        "startmenuexperiencehost.exe", "searchhost.exe", "lockapp.exe",
        "nvcontainer.exe", "igfxem.exe", "radeonsoftware.exe"
    };
    char low[MAX_PATH];
    size_t i;
    if (!exe || !exe[0]) return 1;
    ParaMinusculas(low, sizeof(low), exe);
    for (i = 0; i < sizeof(kCritical) / sizeof(kCritical[0]); i++)
    {
        if (strcmp(low, kCritical[i]) == 0)
            return 1;
    }
    return 0;
}

static void ApLogAudit(const char *fmt, ...);

static void ApRestoreAllRestrained(void)
{
    int i;
    for (i = 0; i < g_apRestrainedCount; i++)
    {
        ProcDefinirPrioridade(g_apRestrained[i].pid, g_apRestrained[i].origPriority);
    }
    if (g_apRestrainedCount > 0)
    {
        ApLogAudit("Restored original priority for %d restrained process(es).", g_apRestrainedCount);
        g_apRestrainedCount = 0;
    }
}

static void ApLogAudit(const char *fmt, ...)
{
    SYSTEMTIME st;
    char body[160];
    char line[200];
    va_list ap;

    GetLocalTime(&st);
    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);

    snprintf(line, sizeof(line), "[%02u:%02u:%02u] %s",
             st.wHour, st.wMinute, st.wSecond, body);

    if (g_apAuditCount < AP_MAX_AUDIT)
    {
        strcpy_s(g_apAudit[g_apAuditCount++], sizeof(g_apAudit[0]), line);
    }
    else
    {
        memmove(&g_apAudit[0], &g_apAudit[1], (AP_MAX_AUDIT - 1) * sizeof(g_apAudit[0]));
        strcpy_s(g_apAudit[AP_MAX_AUDIT - 1], sizeof(g_apAudit[0]), line);
    }
    g_apAuditRev++;
}

/* ------------------------------------------------------------------------- */
/* Dynamic Power Plan Switcher (powrprof.dll)                                */
/* ------------------------------------------------------------------------- */

static const GUID kGuidPowerSaver =
    {0xa1841308, 0x3541, 0x4fab, {0xbc, 0x81, 0xf7, 0x15, 0x56, 0xf2, 0x0b, 0x4a}};
static const GUID kGuidBalanced =
    {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}};
static const GUID kGuidHighPerf =
    {0x8c5e7fda, 0xe8bf, 0x4a96, {0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c}};

typedef DWORD (WINAPI *PFN_PowerSetActiveScheme)(HKEY, const GUID *);
typedef DWORD (WINAPI *PFN_PowerGetActiveScheme)(HKEY, GUID **);

int AutoPilot_SetPowerPlan(int planIndex)
{
    HMODULE hPowr = LoadLibraryExA("powrprof.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const GUID *g = (planIndex == 0) ? &kGuidPowerSaver
                  : (planIndex == 2) ? &kGuidHighPerf
                                     : &kGuidBalanced;
    const char *names[3] = {"Power Saver", "Balanced", "High Performance"};
    int ok = 0;

    if (hPowr)
    {
        PFN_PowerSetActiveScheme pSet = (PFN_PowerSetActiveScheme)(void *)GetProcAddress(hPowr, "PowerSetActiveScheme");
        if (pSet && pSet(NULL, g) == ERROR_SUCCESS)
        {
            ok = 1;
            g_apInterventions++;
            ApLogAudit("Power Plan switched to %s", names[(planIndex >= 0 && planIndex < 3) ? planIndex : 1]);
        }
        FreeLibrary(hPowr);
    }
    return ok;
}

const char *AutoPilot_GetActivePowerPlanName(void)
{
    static char s_name[40] = "Balanced";
    HMODULE hPowr = LoadLibraryExA("powrprof.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (hPowr)
    {
        PFN_PowerGetActiveScheme pGet = (PFN_PowerGetActiveScheme)(void *)GetProcAddress(hPowr, "PowerGetActiveScheme");
        GUID *active = NULL;
        if (pGet && pGet(NULL, &active) == ERROR_SUCCESS && active)
        {
            if (memcmp(active, &kGuidPowerSaver, sizeof(GUID)) == 0)
                strcpy_s(s_name, sizeof(s_name), "Power Saver");
            else if (memcmp(active, &kGuidHighPerf, sizeof(GUID)) == 0)
                strcpy_s(s_name, sizeof(s_name), "High Performance");
            else if (memcmp(active, &kGuidBalanced, sizeof(GUID)) == 0)
                strcpy_s(s_name, sizeof(s_name), "Balanced");
            else
                strcpy_s(s_name, sizeof(s_name), "Custom Plan");
            LocalFree(active);
        }
        FreeLibrary(hPowr);
    }
    return s_name;
}

/* ------------------------------------------------------------------------- */
/* Safe RAM Optimizer (EmptyWorkingSet)                                      */
/* ------------------------------------------------------------------------- */

static double ApTrimSingleProcess(DWORD pid)
{
    HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_SET_QUOTA, FALSE, pid);
    PROCESS_MEMORY_COUNTERS pmcBefore, pmcAfter;
    double freedMB = 0.0;
    if (!h) return 0.0;

    ZeroMemory(&pmcBefore, sizeof(pmcBefore));
    ZeroMemory(&pmcAfter, sizeof(pmcAfter));
    if (GetProcessMemoryInfo(h, &pmcBefore, sizeof(pmcBefore)))
    {
        if (EmptyWorkingSet(h) || SetProcessWorkingSetSize(h, (SIZE_T)-1, (SIZE_T)-1))
        {
            if (GetProcessMemoryInfo(h, &pmcAfter, sizeof(pmcAfter)) &&
                pmcBefore.WorkingSetSize > pmcAfter.WorkingSetSize)
            {
                freedMB = (double)(pmcBefore.WorkingSetSize - pmcAfter.WorkingSetSize) / 1048576.0;
            }
        }
    }
    CloseHandle(h);
    return freedMB;
}

double AutoPilot_TrimIdleWorkingSets(void)
{
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    double totalFreed = 0.0;
    int trimmedCount = 0;
    int i;

    if (fg) GetWindowThreadProcessId(fg, &fgPid);

    for (i = 0; i < totalListaProcessos; i++)
    {
        DWORD pid = listaProcessos[i].pid;
        if (pid == 0 || pid == fgPid || pid == GetCurrentProcessId())
            continue;
        if (listaProcessos[i].memUsageMB < 40)
            continue;
        if (ApIsCriticalProcess(listaProcessos[i].exeFile))
            continue;

        {
            double f = ApTrimSingleProcess(pid);
            if (f > 0.2)
            {
                totalFreed += f;
                trimmedCount++;
            }
        }
    }

    g_apInterventions++;
    ApLogAudit("RAM Optimizer trimmed %d processes — reclaimed %.1f MB", trimmedCount, totalFreed);
    return totalFreed;
}

/* ------------------------------------------------------------------------- */
/* Persistence (winmon_rules.ini)                                            */
/* ------------------------------------------------------------------------- */

static void ApGetRulesPath(char *out, size_t n)
{
    CaminhoDados("winmon_rules.ini", out, n);
}

static void ApSaveRules(void)
{
    char path[MAX_PATH];
    char buf[32];
    int i;
    ApGetRulesPath(path, sizeof(path));

    snprintf(buf, sizeof(buf), "%d", g_apProBalance);
    WritePrivateProfileStringA("AutoPilot", "ProBalance", buf, path);
    snprintf(buf, sizeof(buf), "%d", g_apSafeMode);
    WritePrivateProfileStringA("AutoPilot", "SafeMode", buf, path);
    snprintf(buf, sizeof(buf), "%d", g_apRuleCount);
    WritePrivateProfileStringA("AutoPilot", "RuleCount", buf, path);

    for (i = 0; i < g_apRuleCount; i++)
    {
        char sec[32];
        snprintf(sec, sizeof(sec), "Rule%d", i);
        WritePrivateProfileStringA(sec, "Enabled", g_apRules[i].enabled ? "1" : "0", path);
        WritePrivateProfileStringA(sec, "Name", g_apRules[i].name, path);
        snprintf(buf, sizeof(buf), "%d", g_apRules[i].triggerType);
        WritePrivateProfileStringA(sec, "Trigger", buf, path);
        snprintf(buf, sizeof(buf), "%.2f", g_apRules[i].threshold);
        WritePrivateProfileStringA(sec, "Threshold", buf, path);
        WritePrivateProfileStringA(sec, "TargetProc", g_apRules[i].targetProc, path);
        snprintf(buf, sizeof(buf), "%d", g_apRules[i].sustainSec);
        WritePrivateProfileStringA(sec, "Sustain", buf, path);
        snprintf(buf, sizeof(buf), "%d", g_apRules[i].cooldownSec);
        WritePrivateProfileStringA(sec, "Cooldown", buf, path);
        snprintf(buf, sizeof(buf), "%d", g_apRules[i].actionType);
        WritePrivateProfileStringA(sec, "Action", buf, path);
    }
}

static void ApLoadDefaultPresets(int enableByDefault)
{
    g_apRuleCount = 0;

    /* Preset 1: Thermal Guard */
    {
        ApRule *r = &g_apRules[g_apRuleCount++];
        ZeroMemory(r, sizeof(*r));
        r->enabled = enableByDefault;
        strcpy_s(r->name, sizeof(r->name), "Thermal Guard (>88C -> Power Saver)");
        r->triggerType = AP_TRIG_SYS_TEMP;
        r->threshold = 88.0;
        r->sustainSec = 10;
        r->cooldownSec = 120;
        r->actionType = AP_ACT_PWR_SAVER;
    }
    /* Preset 2: RAM Pressure Relief */
    {
        ApRule *r = &g_apRules[g_apRuleCount++];
        ZeroMemory(r, sizeof(*r));
        r->enabled = enableByDefault;
        strcpy_s(r->name, sizeof(r->name), "RAM Relief (>88% -> Trim Idle RAM)");
        r->triggerType = AP_TRIG_SYS_RAM;
        r->threshold = 88.0;
        r->sustainSec = 8;
        r->cooldownSec = 90;
        r->actionType = AP_ACT_TRIM_RAM;
    }
    /* Preset 3: Runaway CPU Hog Alert */
    {
        ApRule *r = &g_apRules[g_apRuleCount++];
        ZeroMemory(r, sizeof(*r));
        r->enabled = enableByDefault;
        strcpy_s(r->name, sizeof(r->name), "CPU Hog Tamer (>92% -> Lower Top Hog)");
        r->triggerType = AP_TRIG_SYS_CPU;
        r->threshold = 92.0;
        r->sustainSec = 6;
        r->cooldownSec = 60;
        r->actionType = AP_ACT_LOWER_PRIO;
    }
    /* Preset 4: High Ping Spike Marker */
    {
        ApRule *r = &g_apRules[g_apRuleCount++];
        ZeroMemory(r, sizeof(*r));
        r->enabled = 0;
        strcpy_s(r->name, sizeof(r->name), "Latency Spike (>150ms -> Marker & Alert)");
        r->triggerType = AP_TRIG_SYS_PING;
        r->threshold = 150.0;
        r->sustainSec = 5;
        r->cooldownSec = 60;
        r->actionType = AP_ACT_NOTIFY_VOICE;
    }
}

void AutoPilot_Init(void)
{
    char path[MAX_PATH];
    char val[128];
    int count, i;

    if (g_apInitialized) return;
    g_apInitialized = 1;

    ApGetRulesPath(path, sizeof(path));
    g_apProBalance = GetPrivateProfileIntA("AutoPilot", "ProBalance", 0, path) != 0;
    g_apSafeMode   = GetPrivateProfileIntA("AutoPilot", "SafeMode", 1, path) != 0;
    count = GetPrivateProfileIntA("AutoPilot", "RuleCount", -1, path);

    if (count < 0)
    {
        ApLoadDefaultPresets(0);
        ApLogAudit("AutoPilot initialized with 4 starter presets (disabled by default).");
        return;
    }

    if (count > AP_MAX_RULES) count = AP_MAX_RULES;
    g_apRuleCount = 0;
    for (i = 0; i < count; i++)
    {
        char sec[32];
        ApRule *r = &g_apRules[g_apRuleCount];
        ZeroMemory(r, sizeof(*r));
        snprintf(sec, sizeof(sec), "Rule%d", i);
        r->enabled = GetPrivateProfileIntA(sec, "Enabled", 0, path) != 0;
        GetPrivateProfileStringA(sec, "Name", "Rule", r->name, sizeof(r->name), path);
        r->triggerType = GetPrivateProfileIntA(sec, "Trigger", 0, path);
        if (r->triggerType < 0 || r->triggerType >= AP_TRIG_COUNT) r->triggerType = 0;
        GetPrivateProfileStringA(sec, "Threshold", "80", val, sizeof(val), path);
        r->threshold = atof(val);
        GetPrivateProfileStringA(sec, "TargetProc", "", r->targetProc, sizeof(r->targetProc), path);
        r->sustainSec = GetPrivateProfileIntA(sec, "Sustain", 5, path);
        r->cooldownSec = GetPrivateProfileIntA(sec, "Cooldown", 60, path);
        r->actionType = GetPrivateProfileIntA(sec, "Action", 0, path);
        if (r->actionType < 0 || r->actionType >= AP_ACT_COUNT) r->actionType = 0;
        g_apRuleCount++;
    }
    ApLogAudit("AutoPilot loaded %d rules (ProBalance: %s).", g_apRuleCount, g_apProBalance ? "ON" : "OFF");
}

/* ------------------------------------------------------------------------- */
/* ProBalance & Rule Execution Tick                                          */
/* ------------------------------------------------------------------------- */

static void ApTickProBalance(ULONGLONG now)
{
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    int i, j;

    if (fg) GetWindowThreadProcessId(fg, &fgPid);

    /* 1. Check existing restrained processes for restoration */
    for (i = 0; i < g_apRestrainedCount; )
    {
        DWORD pid = g_apRestrained[i].pid;
        double curCpu = -1.0;
        for (j = 0; j < totalListaProcessos; j++)
        {
            if (listaProcessos[j].pid == pid)
            {
                curCpu = listaProcessos[j].cpuPercent;
                break;
            }
        }

        if (curCpu < 0.0)
        {
            /* Process exited */
            memmove(&g_apRestrained[i], &g_apRestrained[i + 1],
                    (size_t)(g_apRestrainedCount - 1 - i) * sizeof(ApRestrainedProc));
            g_apRestrainedCount--;
            continue;
        }

        if (pid == fgPid || curCpu < g_apProBalanceCpuPct * 0.5)
        {
            if (g_apRestrained[i].calmSince == 0)
                g_apRestrained[i].calmSince = now;
            if (pid == fgPid || (now - g_apRestrained[i].calmSince) >= 3000ULL)
            {
                ProcDefinirPrioridade(pid, g_apRestrained[i].origPriority);
                ApLogAudit("ProBalance restored %s (PID %lu) to normal priority",
                           g_apRestrained[i].exeFile, (unsigned long)pid);
                memmove(&g_apRestrained[i], &g_apRestrained[i + 1],
                        (size_t)(g_apRestrainedCount - 1 - i) * sizeof(ApRestrainedProc));
                g_apRestrainedCount--;
                continue;
            }
        }
        else
        {
            g_apRestrained[i].calmSince = 0;
        }
        i++;
    }

    if (!g_apProBalance || g_apSafeMode) return;

    /* 2. Restrain background CPU hogs */
    for (i = 0; i < totalListaProcessos && g_apRestrainedCount < AP_MAX_RESTRAINED; i++)
    {
        DWORD pid = listaProcessos[i].pid;
        int already = 0;
        if (pid <= 4 || pid == fgPid || pid == GetCurrentProcessId()) continue;
        if (listaProcessos[i].cpuPercent < g_apProBalanceCpuPct) continue;
        if (ApIsCriticalProcess(listaProcessos[i].exeFile)) continue;

        for (j = 0; j < g_apRestrainedCount; j++)
            if (g_apRestrained[j].pid == pid) { already = 1; break; }
        if (already) continue;

        {
            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_INFORMATION, FALSE, pid);
            if (h)
            {
                DWORD curPrio = GetPriorityClass(h);
                if (curPrio == NORMAL_PRIORITY_CLASS || curPrio == ABOVE_NORMAL_PRIORITY_CLASS)
                {
                    if (SetPriorityClass(h, BELOW_NORMAL_PRIORITY_CLASS))
                    {
                        ApRestrainedProc *rp = &g_apRestrained[g_apRestrainedCount++];
                        rp->pid = pid;
                        strncpy_s(rp->exeFile, sizeof(rp->exeFile), listaProcessos[i].exeFile, _TRUNCATE);
                        rp->origPriority = curPrio;
                        rp->restrainedAt = now;
                        rp->calmSince = 0;
                        g_apInterventions++;
                        ApLogAudit("ProBalance restrained %s (PID %lu, CPU %.1f%%) -> Below Normal",
                                   rp->exeFile, (unsigned long)pid, listaProcessos[i].cpuPercent);
                    }
                }
                CloseHandle(h);
            }
        }
    }
}

static DWORD ApFindTargetProcess(const ApRule *r, char *outExe, size_t outExeCap)
{
    int i;
    DWORD bestPid = 0;
    double bestMetric = -1.0;
    char filterLow[64] = {0};

    if (outExe && outExeCap > 0) outExe[0] = '\0';
    if (r->targetProc[0])
        ParaMinusculas(filterLow, sizeof(filterLow), r->targetProc);

    for (i = 0; i < totalListaProcessos; i++)
    {
        char exeLow[MAX_PATH];
        if (listaProcessos[i].pid == 0 || listaProcessos[i].pid == GetCurrentProcessId())
            continue;
        if (ApIsCriticalProcess(listaProcessos[i].exeFile))
            continue;

        ParaMinusculas(exeLow, sizeof(exeLow), listaProcessos[i].exeFile);
        if (filterLow[0] && strstr(exeLow, filterLow) == NULL)
            continue;

        {
            double score = (r->triggerType == AP_TRIG_PROC_RAM || r->triggerType == AP_TRIG_SYS_RAM)
                               ? (double)listaProcessos[i].memUsageMB
                               : listaProcessos[i].cpuPercent;
            if (score > bestMetric)
            {
                bestMetric = score;
                bestPid = listaProcessos[i].pid;
                if (outExe) strncpy_s(outExe, outExeCap, listaProcessos[i].exeFile, _TRUNCATE);
            }
        }
    }
    return bestPid;
}

static void ApExecuteRuleAction(ApRule *r, double observedVal, DWORD matchedPid, const char *matchedExe)
{
    char exe[MAX_PATH] = {0};
    DWORD pid = matchedPid;
    if (matchedExe && matchedExe[0])
        strncpy_s(exe, sizeof(exe), matchedExe, _TRUNCATE);
    if (pid == 0)
        pid = ApFindTargetProcess(r, exe, sizeof(exe));

    r->hitCount++;

    /* Safe Mode: NEVER mutate system state silently; only advise & notify the user */
    if (g_apSafeMode && r->actionType != AP_ACT_NOTIFY_VOICE)
    {
        char adv[192];
        snprintf(adv, sizeof(adv),
                 "[ADVISORY - Safe Mode ON] Rule '%s' matched (%.1f, target: %s). Action '%s' skipped until permitted.",
                 r->name, observedVal, exe[0] ? exe : "System", kApActionNames[r->actionType]);
        ApLogAudit("%s", adv);
        EnviarBalloon("WinMon AutoPilot (Safe Mode)", adv);
        return;
    }

    g_apInterventions++;

    switch (r->actionType)
    {
    case AP_ACT_LOWER_PRIO:
        if (pid && !ApIsCriticalProcess(exe))
        {
            if (ProcDefinirPrioridade(pid, BELOW_NORMAL_PRIORITY_CLASS))
                ApLogAudit("Rule '%s' fired (%.1f): Lowered %s (PID %lu) to Below Normal",
                           r->name, observedVal, exe, (unsigned long)pid);
        }
        break;
    case AP_ACT_BOOST_PRIO:
        if (pid)
        {
            if (ProcDefinirPrioridade(pid, HIGH_PRIORITY_CLASS))
                ApLogAudit("Rule '%s' fired (%.1f): Boosted %s (PID %lu) to High",
                           r->name, observedVal, exe, (unsigned long)pid);
        }
        break;
    case AP_ACT_TRIM_RAM:
        if (r->targetProc[0] && pid)
        {
            double freed = ApTrimSingleProcess(pid);
            ApLogAudit("Rule '%s' fired (%.1f): Trimmed %s (PID %lu), freed %.1f MB",
                       r->name, observedVal, exe, (unsigned long)pid, freed);
        }
        else
        {
            double freed = AutoPilot_TrimIdleWorkingSets();
            ApLogAudit("Rule '%s' fired (%.1f): Global idle RAM trim freed %.1f MB",
                       r->name, observedVal, freed);
        }
        break;
    case AP_ACT_TERMINATE_SAFE:
        if (pid && !ApIsCriticalProcess(exe))
        {
            HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
            if (h)
            {
                if (TerminateProcess(h, 1))
                    ApLogAudit("Rule '%s' fired (%.1f): Terminated %s (PID %lu)",
                               r->name, observedVal, exe, (unsigned long)pid);
                CloseHandle(h);
            }
        }
        break;
    case AP_ACT_PWR_SAVER:
        AutoPilot_SetPowerPlan(0);
        break;
    case AP_ACT_PWR_BALANCED:
        AutoPilot_SetPowerPlan(1);
        break;
    case AP_ACT_PWR_HIGHPERF:
        AutoPilot_SetPowerPlan(2);
        break;
    case AP_ACT_NOTIFY_VOICE:
    default:
    {
        char msg[160];
        snprintf(msg, sizeof(msg), "AutoPilot rule '%s' triggered (value: %.1f)", r->name, observedVal);
        EnviarBalloon("WinMon AutoPilot", msg);
        SessaoAdicionarMarcador(msg);
        TtsAnunciarAcao(msg);
        ApLogAudit("%s", msg);
        break;
    }
    }
}

void AutoPilot_Tick(void)
{
    ULONGLONG now = GetTickCount64();
    double temp = ObterTemperaturaMaxima();
    double diskMBs = (ultimoDiskRead + ultimoDiskWrite) / 1048576.0;
    double netMBs  = (ultimoNetDown + ultimoNetUp) / 1048576.0;
    double pingMs  = -1.0;
    int i;

    if (!g_apInitialized) AutoPilot_Init();

    {
        PingEstado pe;
        WifiEstado we;
        PingWifiObter(&pe, &we);
        if (pe.ativo && !pe.semGateway && pe.ultimoMs >= 0.0)
            pingMs = pe.ultimoMs;
    }

    ApTickProBalance(now);

    for (i = 0; i < g_apRuleCount; i++)
    {
        ApRule *r = &g_apRules[i];
        int met = 0;
        double val = 0.0;
        DWORD matchedPid = 0;
        char matchedExe[MAX_PATH] = {0};

        if (!r->enabled)
        {
            r->condStartTick = 0;
            continue;
        }

        switch (r->triggerType)
        {
        case AP_TRIG_SYS_CPU:  val = ultimoCpuPercent; met = (val > r->threshold); break;
        case AP_TRIG_SYS_RAM:  val = ultimoRamPercent; met = (val > r->threshold); break;
        case AP_TRIG_SYS_TEMP: val = temp; met = (val > 5.0 && val > r->threshold); break;
        case AP_TRIG_SYS_GPU:  val = ultimoGpuPercent; met = (val > r->threshold); break;
        case AP_TRIG_SYS_DISK: val = diskMBs; met = (val > r->threshold); break;
        case AP_TRIG_SYS_NET:  val = netMBs; met = (val > r->threshold); break;
        case AP_TRIG_SYS_PING: val = pingMs; met = (val >= 0.0 && val > r->threshold); break;
        case AP_TRIG_PROC_CPU:
        case AP_TRIG_PROC_RAM:
        {
            int j;
            char filtLow[64] = {0};
            if (r->targetProc[0]) ParaMinusculas(filtLow, sizeof(filtLow), r->targetProc);
            for (j = 0; j < totalListaProcessos; j++)
            {
                char exeLow[MAX_PATH];
                double pv = (r->triggerType == AP_TRIG_PROC_CPU)
                                ? listaProcessos[j].cpuPercent
                                : (double)listaProcessos[j].memUsageMB;
                if (listaProcessos[j].pid == 0 || listaProcessos[j].pid == GetCurrentProcessId())
                    continue;
                if (ApIsCriticalProcess(listaProcessos[j].exeFile))
                    continue;
                ParaMinusculas(exeLow, sizeof(exeLow), listaProcessos[j].exeFile);
                if (filtLow[0] && strstr(exeLow, filtLow) == NULL)
                    continue;
                if (pv > r->threshold && pv > val)
                {
                    val = pv;
                    matchedPid = listaProcessos[j].pid;
                    strncpy_s(matchedExe, sizeof(matchedExe), listaProcessos[j].exeFile, _TRUNCATE);
                    met = 1;
                }
            }
            break;
        }
        }

        if (!met)
        {
            r->condStartTick = 0;
            continue;
        }

        if (r->condStartTick == 0)
            r->condStartTick = now;

        if ((now - r->condStartTick) >= (ULONGLONG)(r->sustainSec > 0 ? r->sustainSec : 1) * 1000ULL)
        {
            ULONGLONG cdMs = (ULONGLONG)(r->cooldownSec > 0 ? r->cooldownSec : 10) * 1000ULL;
            if (r->lastFireTick == 0 || (now - r->lastFireTick) >= cdMs)
            {
                r->lastFireTick = now;
                r->condStartTick = 0;
                ApExecuteRuleAction(r, val, matchedPid, matchedExe);
            }
        }
    }
}

int AutoPilot_IsProBalanceOn(void) { return g_apProBalance; }
int AutoPilot_IsSafeModeOn(void)   { return g_apSafeMode; }

void AutoPilot_ToggleProBalance(void)
{
    if (!g_apInitialized) AutoPilot_Init();
    g_apProBalance = !g_apProBalance;
    if (!g_apProBalance)
        ApRestoreAllRestrained();
    ApSaveRules();
    ApLogAudit("Smart ProBalance %s (CPU threshold: %.0f%%)",
               g_apProBalance ? "ENABLED" : "DISABLED", g_apProBalanceCpuPct);
}

int AutoPilot_GetInterventionCount(void) { return g_apInterventions; }

/* ------------------------------------------------------------------------- */
/* Add Rule Modal Dialog                                                     */
/* ------------------------------------------------------------------------- */

typedef struct
{
    ApRule result;
    int accepted;
    volatile int done;
    HWND hName, hTrig, hThresh, hProc, hSust, hCool, hAct;
} ApAddState;

static LRESULT CALLBACK ApAddDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    ApAddState *st = (ApAddState *)GetWindowLongPtrA(hwnd, GWLP_USERDATA);

    switch (msg)
    {
    case WM_CREATE:
    {
        CREATESTRUCTA *cs = (CREATESTRUCTA *)lParam;
        HINSTANCE hi = GetModuleHandleA(NULL);
        int i;
        st = (ApAddState *)cs->lpCreateParams;
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)st);

        CreateWindowExA(0, "STATIC", "Rule Name:", WS_CHILD | WS_VISIBLE, 14, 16, 110, 20, hwnd, NULL, hi, NULL);
        st->hName = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "My Automation Rule", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 130, 14, 280, 24, hwnd, (HMENU)IDC_APR_NAME, hi, NULL);

        CreateWindowExA(0, "STATIC", "Trigger Condition:", WS_CHILD | WS_VISIBLE, 14, 48, 110, 20, hwnd, NULL, hi, NULL);
        st->hTrig = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 130, 46, 280, 220, hwnd, (HMENU)IDC_APR_TRIG, hi, NULL);
        for (i = 0; i < AP_TRIG_COUNT; i++)
            SendMessageA(st->hTrig, CB_ADDSTRING, 0, (LPARAM)kApTriggerNames[i]);
        SendMessageA(st->hTrig, CB_SETCURSEL, 0, 0);

        CreateWindowExA(0, "STATIC", "Threshold Value:", WS_CHILD | WS_VISIBLE, 14, 82, 110, 20, hwnd, NULL, hi, NULL);
        st->hThresh = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "85", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 130, 80, 100, 24, hwnd, (HMENU)IDC_APR_THRESH, hi, NULL);

        CreateWindowExA(0, "STATIC", "Process Filter:", WS_CHILD | WS_VISIBLE, 14, 114, 110, 20, hwnd, NULL, hi, NULL);
        st->hProc = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 130, 112, 280, 24, hwnd, (HMENU)IDC_APR_PROC, hi, NULL);
        SendMessageW(st->hProc, 0x1501, TRUE, (LPARAM)L"Optional (e.g. chrome.exe; blank = top culprit)");

        CreateWindowExA(0, "STATIC", "Sustain (sec):", WS_CHILD | WS_VISIBLE, 14, 146, 110, 20, hwnd, NULL, hi, NULL);
        st->hSust = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "5", WS_CHILD | WS_VISIBLE | ES_NUMBER, 130, 144, 70, 24, hwnd, (HMENU)IDC_APR_SUSTAIN, hi, NULL);

        CreateWindowExA(0, "STATIC", "Cooldown (sec):", WS_CHILD | WS_VISIBLE, 220, 146, 100, 20, hwnd, NULL, hi, NULL);
        st->hCool = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "60", WS_CHILD | WS_VISIBLE | ES_NUMBER, 330, 144, 80, 24, hwnd, (HMENU)IDC_APR_COOLDOWN, hi, NULL);

        CreateWindowExA(0, "STATIC", "Automated Action:", WS_CHILD | WS_VISIBLE, 14, 180, 110, 20, hwnd, NULL, hi, NULL);
        st->hAct = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 130, 178, 280, 220, hwnd, (HMENU)IDC_APR_ACT, hi, NULL);
        for (i = 0; i < AP_ACT_COUNT; i++)
            SendMessageA(st->hAct, CB_ADDSTRING, 0, (LPARAM)kApActionNames[i]);
        SendMessageA(st->hAct, CB_SETCURSEL, 0, 0);

        CreateWindowExA(0, "BUTTON", "Add Rule", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 220, 222, 92, 30, hwnd, (HMENU)IDC_APR_OK, hi, NULL);
        CreateWindowExA(0, "BUTTON", "Cancel",   WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,    318, 222, 92, 30, hwnd, (HMENU)IDC_APR_CANCEL, hi, NULL);

        {
            HWND c = GetWindow(hwnd, GW_CHILD);
            while (c)
            {
                if (hFontUI) SendMessageA(c, WM_SETFONT, (WPARAM)hFontUI, TRUE);
                c = GetWindow(c, GW_HWNDNEXT);
            }
        }
        return 0;
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_APR_OK && st)
        {
            char buf[64] = {0};
            ZeroMemory(&st->result, sizeof(st->result));
            st->result.enabled = 1;
            GetWindowTextA(st->hName, st->result.name, sizeof(st->result.name));
            if (!st->result.name[0]) strcpy_s(st->result.name, sizeof(st->result.name), "Custom Rule");
            st->result.triggerType = (int)SendMessageA(st->hTrig, CB_GETCURSEL, 0, 0);
            if (st->result.triggerType < 0) st->result.triggerType = 0;
            GetWindowTextA(st->hThresh, buf, sizeof(buf));
            st->result.threshold = atof(buf);
            GetWindowTextA(st->hProc, st->result.targetProc, sizeof(st->result.targetProc));
            GetWindowTextA(st->hSust, buf, sizeof(buf));
            st->result.sustainSec = atoi(buf);
            if (st->result.sustainSec < 1) st->result.sustainSec = 1;
            GetWindowTextA(st->hCool, buf, sizeof(buf));
            st->result.cooldownSec = atoi(buf);
            if (st->result.cooldownSec < 5) st->result.cooldownSec = 5;
            st->result.actionType = (int)SendMessageA(st->hAct, CB_GETCURSEL, 0, 0);
            if (st->result.actionType < 0) st->result.actionType = 0;
            st->accepted = 1;
            st->done = 1;
            return 0;
        }
        if (LOWORD(wParam) == IDC_APR_CANCEL && st)
        {
            st->accepted = 0;
            st->done = 1;
            return 0;
        }
        break;

    case WM_CLOSE:
        if (st) { st->accepted = 0; st->done = 1; }
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static int ApShowAddRuleDialog(HWND owner, ApRule *outRule)
{
    WNDCLASSEXA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);
    ApAddState st;
    HWND dlg;
    MSG msg;
    RECT ro;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;

    ZeroMemory(&st, sizeof(st));
    if (!GetClassInfoExA(hi, AP_ADD_DLG_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ApAddDlgProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = AP_ADD_DLG_CLASS;
        RegisterClassExA(&wc);
    }

    if (owner && GetWindowRect(owner, &ro))
    {
        x = ro.left + ((ro.right - ro.left) - 436) / 2;
        y = ro.top + ((ro.bottom - ro.top) - 296) / 2;
    }

    dlg = CreateWindowExA(WS_EX_DLGMODALFRAME, AP_ADD_DLG_CLASS, "Add AutoPilot Rule",
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                          x, y, 436, 296, owner, NULL, hi, &st);
    if (!dlg) return 0;

    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    while (!st.done)
    {
        BOOL r = GetMessageA(&msg, NULL, 0, 0);
        if (r == 0) { PostQuitMessage((int)msg.wParam); break; }
        if (r < 0) break;
        if (!IsDialogMessageA(dlg, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
    EnableWindow(owner, TRUE);
    DestroyWindow(dlg);
    SetForegroundWindow(owner);

    if (st.accepted && outRule)
    {
        *outRule = st.result;
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* AutoPilot Main Management Window                                          */
/* ------------------------------------------------------------------------- */

static unsigned g_apAuditRevShown = (unsigned)-1;

static void ApRefreshRulesList(void)
{
    int i;
    if (!g_hApRulesLv) return;
    ListView_DeleteAllItems(g_hApRulesLv);
    for (i = 0; i < g_apRuleCount; i++)
    {
        LVITEMA lvi;
        char buf[96];
        ZeroMemory(&lvi, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = i;
        lvi.pszText = g_apRules[i].enabled ? "ON" : "OFF";
        ListView_InsertItem(g_hApRulesLv, &lvi);

        ListView_SetItemText(g_hApRulesLv, i, 1, g_apRules[i].name);
        snprintf(buf, sizeof(buf), "%s %.1f%s%s",
                 kApTriggerNames[g_apRules[i].triggerType],
                 g_apRules[i].threshold,
                 g_apRules[i].targetProc[0] ? " [" : "",
                 g_apRules[i].targetProc[0] ? g_apRules[i].targetProc : "");
        if (g_apRules[i].targetProc[0]) strncat_s(buf, sizeof(buf), "]", _TRUNCATE);
        ListView_SetItemText(g_hApRulesLv, i, 2, buf);
        ListView_SetItemText(g_hApRulesLv, i, 3, (LPSTR)kApActionNames[g_apRules[i].actionType]);
        snprintf(buf, sizeof(buf), "%ds / %ds", g_apRules[i].sustainSec, g_apRules[i].cooldownSec);
        ListView_SetItemText(g_hApRulesLv, i, 4, buf);
        snprintf(buf, sizeof(buf), "%d", g_apRules[i].hitCount);
        ListView_SetItemText(g_hApRulesLv, i, 5, buf);
    }
}

static void ApRefreshAuditLog(void)
{
    int i;
    if (!g_hApAuditLb || g_apAuditRevShown == g_apAuditRev) return;
    SendMessageA(g_hApAuditLb, LB_RESETCONTENT, 0, 0);
    for (i = g_apAuditCount - 1; i >= 0; i--)
        SendMessageA(g_hApAuditLb, LB_ADDSTRING, 0, (LPARAM)g_apAudit[i]);
    g_apAuditRevShown = g_apAuditRev;
}

static void ApUpdateStatusText(void)
{
    char st[220];
    if (g_hApBtnSafeMode)
    {
        SetWindowTextA(g_hApBtnSafeMode, g_apSafeMode ? "Safe Mode: ON" : "Safe Mode: OFF");
        InvalidateRect(g_hApBtnSafeMode, NULL, FALSE);
    }
    if (g_hApBtnProBal)
    {
        SetWindowTextA(g_hApBtnProBal, g_apProBalance ? "ProBalance: ON" : "ProBalance: OFF");
        InvalidateRect(g_hApBtnProBal, NULL, FALSE);
    }
    if (g_hApStatus)
    {
        snprintf(st, sizeof(st),
                 "Mode: %s  |  ProBalance: %s (%d)  |  Power: %s  |  Rules: %d  |  Actions: %d",
                 g_apSafeMode ? "SAFE (Advisory Only)" : "AUTONOMOUS",
                 g_apProBalance ? "ACTIVE" : "OFF",
                 g_apRestrainedCount,
                 AutoPilot_GetActivePowerPlanName(),
                 g_apRuleCount,
                 g_apInterventions);
        SetWindowTextA(g_hApStatus, st);
    }
}

static void ApLayout(HWND hwnd)
{
    RECT rc;
    int w, h, rulesH;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 400) w = 400;
    if (h < 360) h = 360;

    if (g_hApBtnSafeMode) MoveWindow(g_hApBtnSafeMode, 14, 12, 118, 30, TRUE);
    if (g_hApBtnProBal)   MoveWindow(g_hApBtnProBal,  138, 12, 124, 30, TRUE);
    {
        HWND hTrim = GetDlgItem(hwnd, IDC_AP_RAM_TRIM);
        if (hTrim) MoveWindow(hTrim, 268, 12, 134, 30, TRUE);
    }
    if (g_hApBtnPwr[0]) MoveWindow(g_hApBtnPwr[0], w - 314, 12, 94, 30, TRUE);
    if (g_hApBtnPwr[1]) MoveWindow(g_hApBtnPwr[1], w - 214, 12, 94, 30, TRUE);
    if (g_hApBtnPwr[2]) MoveWindow(g_hApBtnPwr[2], w - 114, 12, 100, 30, TRUE);

    if (g_hApStatus) MoveWindow(g_hApStatus, 14, 48, w - 28, 22, TRUE);

    rulesH = (h - 170) * 55 / 100;
    if (rulesH < 120) rulesH = 120;
    if (g_hApRulesLv) MoveWindow(g_hApRulesLv, 14, 74, w - 28, rulesH, TRUE);

    {
        int btnY = 74 + rulesH + 8;
        HWND hAdd  = GetDlgItem(hwnd, IDC_AP_ADD);
        HWND hTog  = GetDlgItem(hwnd, IDC_AP_TOGGLE);
        HWND hDel  = GetDlgItem(hwnd, IDC_AP_DELETE);
        HWND hPre  = GetDlgItem(hwnd, IDC_AP_PRESETS);
        HWND hClr  = GetDlgItem(hwnd, IDC_AP_CLEAR_LOG);
        if (hAdd) MoveWindow(hAdd, 14,  btnY, 104, 28, TRUE);
        if (hTog) MoveWindow(hTog, 124, btnY, 124, 28, TRUE);
        if (hDel) MoveWindow(hDel, 254, btnY, 100, 28, TRUE);
        if (hPre) MoveWindow(hPre, 360, btnY, 150, 28, TRUE);
        if (hClr) MoveWindow(hClr, w - 118, btnY, 104, 28, TRUE);

        if (g_hApAuditLb)
            MoveWindow(g_hApAuditLb, 14, btnY + 36, w - 28, h - (btnY + 36) - 14, TRUE);
    }
}

static LRESULT CALLBACK ApWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandleA(NULL);
        LVCOLUMNA col;
        static const struct { const char *t; int w; } kCols[6] = {
            {"State", 56}, {"Rule Name", 210}, {"Trigger Condition", 210},
            {"Action", 170}, {"Sust / CD", 84}, {"Hits", 52}
        };
        int i;

        g_hApBtnSafeMode = CreateWindowExA(0, "BUTTON", "Safe Mode: ON",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
            0, 0, 118, 30, hwnd, (HMENU)IDC_AP_SAFEMODE, hi, NULL);
        UiEnableHoverButton(g_hApBtnSafeMode);

        g_hApBtnProBal = CreateWindowExA(0, "BUTTON", "ProBalance: OFF",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
            0, 0, 124, 30, hwnd, (HMENU)IDC_AP_PROBAL, hi, NULL);
        UiEnableHoverButton(g_hApBtnProBal);

        {
            HWND hTrim = CreateWindowExA(0, "BUTTON", "Optimize RAM Now",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                0, 0, 150, 30, hwnd, (HMENU)IDC_AP_RAM_TRIM, hi, NULL);
            UiEnableHoverButton(hTrim);
        }

        {
            const char *pNames[3] = {"Power Saver", "Balanced", "High Perf"};
            const int pIds[3] = {IDC_AP_PWR_SAVER, IDC_AP_PWR_BAL, IDC_AP_PWR_PERF};
            for (i = 0; i < 3; i++)
            {
                g_hApBtnPwr[i] = CreateWindowExA(0, "BUTTON", pNames[i],
                    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                    0, 0, 102, 30, hwnd, (HMENU)(UINT_PTR)pIds[i], hi, NULL);
                UiEnableHoverButton(g_hApBtnPwr[i]);
            }
        }

        g_hApStatus = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
                                      0, 0, 400, 22, hwnd, (HMENU)IDC_AP_STATUS, hi, NULL);
        if (g_hApStatus && g_fontSmall)
            SendMessageA(g_hApStatus, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

        g_hApRulesLv = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
            0, 0, 400, 200, hwnd, (HMENU)IDC_AP_RULES_LV, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hApRulesLv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
        ZeroMemory(&col, sizeof(col));
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        for (i = 0; i < 6; i++)
        {
            col.pszText = (LPSTR)kCols[i].t;
            col.cx = kCols[i].w;
            ListView_InsertColumn(g_hApRulesLv, i, &col);
        }
        UiApplyListViewTheme(g_hApRulesLv);

        {
            const struct { int id; const char *txt; } kBtns[5] = {
                {IDC_AP_ADD, "+ Add Rule"},
                {IDC_AP_TOGGLE, "Enable / Disable"},
                {IDC_AP_DELETE, "Delete Rule"},
                {IDC_AP_PRESETS, "Reset Presets"},
                {IDC_AP_CLEAR_LOG, "Clear Log"}
            };
            for (i = 0; i < 5; i++)
            {
                HWND b = CreateWindowExA(0, "BUTTON", kBtns[i].txt,
                    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                    0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)kBtns[i].id, hi, NULL);
                UiEnableHoverButton(b);
            }
        }

        g_hApAuditLb = CreateWindowExA(WS_EX_CLIENTEDGE, "LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOINTEGRALHEIGHT,
            0, 0, 400, 140, hwnd, (HMENU)IDC_AP_AUDIT_LB, hi, NULL);
        if (g_hApAuditLb && g_fontSmall)
            SendMessageA(g_hApAuditLb, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

        UiApplyWindowFrame(hwnd);
        ApLayout(hwnd);
        g_apAuditRevShown = (unsigned)-1;
        ApRefreshRulesList();
        ApRefreshAuditLog();
        ApUpdateStatusText();
        SetTimer(hwnd, TIMER_AP_REFRESH, 1000, NULL);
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

    case WM_CTLCOLORLISTBOX:
        SetBkColor((HDC)wParam, g_ui.bgInput);
        SetTextColor((HDC)wParam, g_ui.textPrimary);
        return (LRESULT)(g_brInput ? g_brInput : GetStockObject(NULL_BRUSH));

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int isAccent = (dis->CtlID == IDC_AP_SAFEMODE && g_apSafeMode) ||
                           (dis->CtlID == IDC_AP_PROBAL && g_apProBalance && !g_apSafeMode) ||
                           (dis->CtlID == IDC_AP_ADD);
            UiDrawToolbarButton(dis, isAccent);
            return TRUE;
        }
        break;
    }

    case WM_SIZE:
        ApLayout(hwnd);
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_AP_REFRESH)
        {
            ApRefreshAuditLog();
            ApUpdateStatusText();
        }
        return 0;

    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        if (id == IDC_AP_SAFEMODE)
        {
            if (g_apSafeMode)
            {
                if (MessageBoxA(hwnd,
                                "Disable Safe Mode and allow Autonomous Actions?\n\n"
                                "When Safe Mode is OFF, enabled AutoPilot rules and ProBalance may automatically "
                                "adjust non-critical process priorities, trim RAM, or switch Windows power plans.\n"
                                "Critical Windows processes are always protected.",
                                "WinMon AutoPilot — Permission Required",
                                MB_YESNO | MB_ICONWARNING) == IDYES)
                {
                    g_apSafeMode = 0;
                    ApSaveRules();
                    ApLogAudit("Safe Mode DISABLED by user — Autonomous mode active.");
                }
            }
            else
            {
                g_apSafeMode = 1;
                ApRestoreAllRestrained();
                ApSaveRules();
                ApLogAudit("Safe Mode ENABLED — all automatic system changes paused (Advisory only).");
            }
            ApUpdateStatusText();
            ApRefreshAuditLog();
            return 0;
        }
        if (id == IDC_AP_PROBAL)
        {
            if (!g_apProBalance)
            {
                if (MessageBoxA(hwnd,
                                "Enable Smart ProBalance?\n"
                                "Background non-critical processes using >28% CPU will be gently lowered to Below Normal "
                                "and automatically restored when idle or on exit.\n"
                                "(Note: Safe Mode must also be OFF for automatic priority changes.)",
                                "WinMon AutoPilot — Confirm ProBalance",
                                MB_YESNO | MB_ICONQUESTION) != IDYES)
                    return 0;
            }
            AutoPilot_ToggleProBalance();
            ApUpdateStatusText();
            ApRefreshAuditLog();
            return 0;
        }
        if (id == IDC_AP_RAM_TRIM)
        {
            if (MessageBoxA(hwnd,
                            "Trim unused working-set memory from idle background processes?\n"
                            "(Critical Windows processes and the active window are never touched.)",
                            "WinMon AutoPilot — Confirm RAM Optimization",
                            MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 0;
            {
                double freed = AutoPilot_TrimIdleWorkingSets();
                char msg[128];
                ApRefreshAuditLog();
                ApUpdateStatusText();
                snprintf(msg, sizeof(msg), "RAM Optimizer finished.\nWorking set reclaimed: %.1f MB", freed);
                MessageBoxA(hwnd, msg, "WinMon AutoPilot", MB_OK | MB_ICONINFORMATION);
            }
            return 0;
        }
        if (id == IDC_AP_PWR_SAVER || id == IDC_AP_PWR_BAL || id == IDC_AP_PWR_PERF)
        {
            const char *pNames[3] = {"Power Saver", "Balanced", "High Performance"};
            char q[128];
            int p = (id == IDC_AP_PWR_SAVER) ? 0 : (id == IDC_AP_PWR_PERF) ? 2 : 1;
            snprintf(q, sizeof(q), "Switch active Windows Power Plan to '%s'?", pNames[p]);
            if (MessageBoxA(hwnd, q, "WinMon AutoPilot — Confirm Power Plan", MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 0;
            if (!AutoPilot_SetPowerPlan(p))
                MessageBoxA(hwnd, "Could not switch Windows power plan on this system.", "AutoPilot", MB_OK | MB_ICONWARNING);
            ApUpdateStatusText();
            ApRefreshAuditLog();
            return 0;
        }
        if (id == IDC_AP_ADD)
        {
            if (g_apRuleCount >= AP_MAX_RULES)
            {
                MessageBoxA(hwnd, "Maximum number of rules reached (32).", "AutoPilot", MB_OK | MB_ICONWARNING);
                return 0;
            }
            {
                ApRule nr;
                if (ApShowAddRuleDialog(hwnd, &nr))
                {
                    g_apRules[g_apRuleCount++] = nr;
                    ApSaveRules();
                    ApLogAudit("Added rule: %s", nr.name);
                    ApRefreshRulesList();
                    ApRefreshAuditLog();
                    ApUpdateStatusText();
                }
            }
            return 0;
        }
        if (id == IDC_AP_TOGGLE)
        {
            int sel = ListView_GetNextItem(g_hApRulesLv, -1, LVNI_SELECTED);
            if (sel >= 0 && sel < g_apRuleCount)
            {
                if (!g_apRules[sel].enabled && g_apRules[sel].actionType == AP_ACT_TERMINATE_SAFE)
                {
                    if (MessageBoxA(hwnd,
                                    "This rule uses 'Terminate Process'.\n"
                                    "Terminating an application closes it immediately without saving unsaved work.\n"
                                    "Are you sure you want to enable this rule?",
                                    "WinMon AutoPilot — Confirm Destructive Rule",
                                    MB_YESNO | MB_ICONWARNING) != IDYES)
                        return 0;
                }
                g_apRules[sel].enabled = !g_apRules[sel].enabled;
                g_apRules[sel].condStartTick = 0;
                ApSaveRules();
                ApRefreshRulesList();
                ApUpdateStatusText();
            }
            return 0;
        }
        if (id == IDC_AP_DELETE)
        {
            int sel = ListView_GetNextItem(g_hApRulesLv, -1, LVNI_SELECTED);
            if (sel >= 0 && sel < g_apRuleCount)
            {
                ApLogAudit("Deleted rule: %s", g_apRules[sel].name);
                memmove(&g_apRules[sel], &g_apRules[sel + 1],
                        (size_t)(g_apRuleCount - 1 - sel) * sizeof(ApRule));
                g_apRuleCount--;
                ApSaveRules();
                ApRefreshRulesList();
                ApRefreshAuditLog();
                ApUpdateStatusText();
            }
            return 0;
        }
        if (id == IDC_AP_PRESETS)
        {
            if (MessageBoxA(hwnd, "Replace current rules with the 4 built-in presets (loaded disabled until you enable them)?", "AutoPilot", MB_YESNO | MB_ICONQUESTION) == IDYES)
            {
                ApLoadDefaultPresets(0);
                ApSaveRules();
                ApLogAudit("Loaded 4 default AutoPilot presets (disabled by default for safety).");
                ApRefreshRulesList();
                ApRefreshAuditLog();
                ApUpdateStatusText();
            }
            return 0;
        }
        if (id == IDC_AP_CLEAR_LOG)
        {
            g_apAuditCount = 0;
            g_apAuditRev++;
            ApRefreshAuditLog();
            return 0;
        }
        break;
    }

    case WM_CLOSE:
        KillTimer(hwnd, TIMER_AP_REFRESH);
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g_hApWnd = NULL;
        g_hApRulesLv = NULL;
        g_hApAuditLb = NULL;
        g_hApStatus = NULL;
        g_hApBtnProBal = NULL;
        g_hApBtnSafeMode = NULL;
        g_hApBtnPwr[0] = g_hApBtnPwr[1] = g_hApBtnPwr[2] = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void AutoPilot_Open(HWND hwndParent)
{
    WNDCLASSEXA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);

    if (!g_apInitialized) AutoPilot_Init();

    if (g_hApWnd && IsWindow(g_hApWnd))
    {
        ShowWindow(g_hApWnd, SW_RESTORE);
        SetForegroundWindow(g_hApWnd);
        return;
    }

    if (!GetClassInfoExA(hi, AP_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ApWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(101));
        wc.lpszClassName = AP_WND_CLASS;
        RegisterClassExA(&wc);
    }

    g_hApWnd = CreateWindowExA(
        0, AP_WND_CLASS, "WinMon AutoPilot — Automation Rules, ProBalance & Governance",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 860, 560,
        hwndParent, NULL, hi, NULL);
}

void AutoPilot_Cleanup(void)
{
    ApRestoreAllRestrained();
    if (g_hApWnd && IsWindow(g_hApWnd))
        DestroyWindow(g_hApWnd);
    g_hApWnd = NULL;
}
