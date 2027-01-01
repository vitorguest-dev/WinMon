#include "../exocet.h"
#include <evntrace.h>
#include <evntcons.h>

/* ========================================================================= */
/* Module 34: Security & Forensics Pro Suite (Ctrl+I)                        */
/*   Tab 0: Live Process-to-Domain DNS Logger (ETW DNS-Client)               */
/*   Tab 1: System Baseline & Drift Detector (Drivers/Services/Run/Hosts)    */
/*   Tab 2: BSOD Minidump Analyzer (Kernel PAGEDU64 & User MDMP via dbghelp) */
/*   Tab 3: Global Handle Inspector (NtQuerySystemInformation)               */
/* ========================================================================= */

#define FP_TAB_DNS      0
#define FP_TAB_BASELINE 1
#define FP_TAB_MINIDUMP 2
#define FP_TAB_HANDLES  3

#define IDC_FP_TAB_DNS       9401
#define IDC_FP_TAB_BASE      9402
#define IDC_FP_TAB_DUMP      9403
#define IDC_FP_TAB_HANDLES   9404

#define IDC_FP_DNS_TOGGLE    9410
#define IDC_FP_DNS_CLEAR     9411
#define IDC_FP_DNS_EXPORT    9412
#define IDC_FP_DNS_FILTER    9413

#define IDC_FP_BASE_SAVE     9420
#define IDC_FP_BASE_DIFF     9421
#define IDC_FP_BASE_EXPORT   9422

#define IDC_FP_DUMP_SCAN     9430
#define IDC_FP_DUMP_OPEN     9431
#define IDC_FP_DUMP_EXPORT   9432

#define IDC_FP_HND_FILTER    9440
#define IDC_FP_HND_SCAN      9441

#define WM_FP_HND_DONE       (WM_APP + 72)

/* ------------------------------------------------------------------------- */
/* 1. Live Process-to-Domain DNS Logger (ETW Microsoft-Windows-DNS-Client)   */
/* ------------------------------------------------------------------------- */

/* {1C95126E-7EEA-49A9-A3FE-A378B03DDB4D} Microsoft-Windows-DNS-Client */
static const GUID kGuidDnsClient =
    {0x1c95126e, 0x7eea, 0x49a9, {0xa3, 0xfe, 0xa3, 0x78, 0xb0, 0x3d, 0xdb, 0x4d}};

#define FP_DNS_SESSION "ExocetDnsEtwSession"
#define FP_DNS_MAX     1024

typedef struct
{
    SYSTEMTIME ts;
    DWORD pid;
    char proc[48];
    char domain[160];
    USHORT eventId;
} DnsLogEntry;

static CRITICAL_SECTION g_fpLock;
static int g_fpLockReady = 0;
static volatile LONG g_dnsRunning = 0;
static HANDLE g_dnsThread = NULL;
static TRACEHANDLE g_dnsSession = 0;
static TRACEHANDLE g_dnsConsumer = INVALID_PROCESSTRACE_HANDLE;
static DnsLogEntry g_dnsRing[FP_DNS_MAX];
static int g_dnsPos = 0;
static int g_dnsCount = 0;
static unsigned long g_dnsRev = 0;
static char g_dnsStatus[128] = "Stopped - Click Start DNS Capture to log per-process DNS queries via ETW";

static void FpEnsureLock(void)
{
    if (!g_fpLockReady)
    {
        InitializeCriticalSection(&g_fpLock);
        g_fpLockReady = 1;
    }
}

static void FpResolveProcName(DWORD pid, char *out, size_t outSz)
{
    int i;
    if (pid <= 4)
    {
        strncpy_s(out, outSz, "System", _TRUNCATE);
        return;
    }
    for (i = 0; i < totalListaProcessos; i++)
    {
        if (listaProcessos[i].pid == pid)
        {
            strncpy_s(out, outSz, listaProcessos[i].exeFile, _TRUNCATE);
            return;
        }
    }
    {
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (hp)
        {
            char full[MAX_PATH] = "";
            DWORD sz = sizeof(full);
            if (QueryFullProcessImageNameA(hp, 0, full, &sz))
            {
                const char *bn = strrchr(full, '\\');
                strncpy_s(out, outSz, bn ? bn + 1 : full, _TRUNCATE);
                CloseHandle(hp);
                return;
            }
            CloseHandle(hp);
        }
    }
    snprintf(out, outSz, "PID %lu", (unsigned long)pid);
}

static void WINAPI FpDnsEtwCallback(PEVENT_RECORD ev)
{
    USHORT id;
    const wchar_t *ws;
    size_t maxChars, len = 0;
    char dom[160] = "";
    DnsLogEntry e;

    if (!ev || !g_dnsRunning)
        return;
    if (!IsEqualGUID(&ev->EventHeader.ProviderId, &kGuidDnsClient))
        return;

    id = ev->EventHeader.EventDescriptor.Id;
    /* 3006 = Query initiated, 3008 = Query completed, 3020 = Query response */
    if (id != 3006 && id != 3008 && id != 3020)
        return;
    if (!ev->UserData || ev->UserDataLength < 4)
        return;

    /* First field in DNS-Client 3006/3008/3020 UserData is null-terminated UTF-16 QueryName */
    ws = (const wchar_t *)ev->UserData;
    maxChars = ev->UserDataLength / sizeof(wchar_t);
    while (len < maxChars && len < 155 && ws[len] != L'\0')
        len++;
    if (len < 2 || len >= maxChars)
        return;

    WideCharToMultiByte(CP_UTF8, 0, ws, (int)len, dom, (int)sizeof(dom) - 1, NULL, NULL);
    dom[sizeof(dom) - 1] = '\0';
    if (!dom[0] || !strchr(dom, '.'))
        return;

    ZeroMemory(&e, sizeof(e));
    GetLocalTime(&e.ts);
    e.pid = ev->EventHeader.ProcessId;
    e.eventId = id;
    strncpy_s(e.domain, sizeof(e.domain), dom, _TRUNCATE);
    FpResolveProcName(e.pid, e.proc, sizeof(e.proc));

    EnterCriticalSection(&g_fpLock);
    /* Deduplicate immediate consecutive identical (pid, domain) within same second */
    if (g_dnsCount > 0)
    {
        int prev = (g_dnsPos - 1 + FP_DNS_MAX) % FP_DNS_MAX;
        if (g_dnsRing[prev].pid == e.pid &&
            _stricmp(g_dnsRing[prev].domain, e.domain) == 0 &&
            g_dnsRing[prev].ts.wSecond == e.ts.wSecond)
        {
            LeaveCriticalSection(&g_fpLock);
            return;
        }
    }
    g_dnsRing[g_dnsPos] = e;
    g_dnsPos = (g_dnsPos + 1) % FP_DNS_MAX;
    if (g_dnsCount < FP_DNS_MAX)
        g_dnsCount++;
    g_dnsRev++;
    LeaveCriticalSection(&g_fpLock);
}

static DWORD WINAPI FpDnsEtwThread(LPVOID param)
{
    ULONG bufSz = (ULONG)(sizeof(EVENT_TRACE_PROPERTIES) + 256);
    EVENT_TRACE_PROPERTIES *props = (EVENT_TRACE_PROPERTIES *)calloc(1, bufSz);
    EVENT_TRACE_LOGFILEA lf;
    ULONG st;

    (void)param;
    if (!props)
    {
        InterlockedExchange(&g_dnsRunning, 0);
        return 0;
    }

    props->Wnode.BufferSize = bufSz;
    props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    ControlTraceA(0, FP_DNS_SESSION, props, EVENT_TRACE_CONTROL_STOP);

    ZeroMemory(props, bufSz);
    props->Wnode.BufferSize = bufSz;
    props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props->Wnode.ClientContext = 1;
    props->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    props->BufferSize = 64;
    props->MinimumBuffers = 4;
    props->MaximumBuffers = 16;
    props->FlushTimer = 1;

    st = StartTraceA(&g_dnsSession, FP_DNS_SESSION, props);
    if (st != ERROR_SUCCESS)
    {
        EnterCriticalSection(&g_fpLock);
        if (st == ERROR_ACCESS_DENIED)
            strncpy_s(g_dnsStatus, sizeof(g_dnsStatus),
                      "Access Denied - Run EXOCET as Administrator for ETW DNS-Client capture", _TRUNCATE);
        else
            snprintf(g_dnsStatus, sizeof(g_dnsStatus), "ETW StartTrace failed (error %lu)", (unsigned long)st);
        LeaveCriticalSection(&g_fpLock);
        free(props);
        InterlockedExchange(&g_dnsRunning, 0);
        return 0;
    }

    EnableTraceEx2(g_dnsSession, &kGuidDnsClient, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                   TRACE_LEVEL_INFORMATION, 0, 0, 0, NULL);

    ZeroMemory(&lf, sizeof(lf));
    lf.LoggerName = (LPSTR)FP_DNS_SESSION;
    lf.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    lf.EventRecordCallback = FpDnsEtwCallback;

    g_dnsConsumer = OpenTraceA(&lf);
    if (g_dnsConsumer == INVALID_PROCESSTRACE_HANDLE)
    {
        ControlTraceA(g_dnsSession, FP_DNS_SESSION, props, EVENT_TRACE_CONTROL_STOP);
        g_dnsSession = 0;
        free(props);
        InterlockedExchange(&g_dnsRunning, 0);
        return 0;
    }

    EnterCriticalSection(&g_fpLock);
    strncpy_s(g_dnsStatus, sizeof(g_dnsStatus),
              "LIVE - Capturing real-time Process-to-Domain DNS queries via ETW", _TRUNCATE);
    LeaveCriticalSection(&g_fpLock);

    ProcessTrace(&g_dnsConsumer, 1, NULL, NULL);

    if (g_dnsConsumer != INVALID_PROCESSTRACE_HANDLE)
    {
        CloseTrace(g_dnsConsumer);
        g_dnsConsumer = INVALID_PROCESSTRACE_HANDLE;
    }
    if (g_dnsSession)
    {
        ZeroMemory(props, bufSz);
        props->Wnode.BufferSize = bufSz;
        props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        ControlTraceA(g_dnsSession, FP_DNS_SESSION, props, EVENT_TRACE_CONTROL_STOP);
        g_dnsSession = 0;
    }
    free(props);
    InterlockedExchange(&g_dnsRunning, 0);
    return 0;
}

static void FpStartDns(void)
{
    FpEnsureLock();
    if (g_dnsRunning) return;
    InterlockedExchange(&g_dnsRunning, 1);
    g_dnsThread = CreateThread(NULL, 0, FpDnsEtwThread, NULL, 0, NULL);
    if (!g_dnsThread)
        InterlockedExchange(&g_dnsRunning, 0);
}

static void FpStopDns(void)
{
    if (!g_dnsRunning && !g_dnsThread) return;
    InterlockedExchange(&g_dnsRunning, 0);
    if (g_dnsSession)
    {
        ULONG bufSz = (ULONG)(sizeof(EVENT_TRACE_PROPERTIES) + 256);
        EVENT_TRACE_PROPERTIES *props = (EVENT_TRACE_PROPERTIES *)calloc(1, bufSz);
        if (props)
        {
            props->Wnode.BufferSize = bufSz;
            props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
            ControlTraceA(g_dnsSession, FP_DNS_SESSION, props, EVENT_TRACE_CONTROL_STOP);
            free(props);
        }
    }
    if (g_dnsThread)
    {
        WaitForSingleObject(g_dnsThread, 1200);
        CloseHandle(g_dnsThread);
        g_dnsThread = NULL;
    }
    FpEnsureLock();
    EnterCriticalSection(&g_fpLock);
    strncpy_s(g_dnsStatus, sizeof(g_dnsStatus), "Stopped - Click Start DNS Capture to resume", _TRUNCATE);
    LeaveCriticalSection(&g_fpLock);
}

/* ------------------------------------------------------------------------- */
/* 2. System Baseline & Drift Detector ("System Diff")                       */
/* ------------------------------------------------------------------------- */

#define BASE_MAX_ITEMS 2048
typedef struct
{
    char key[192]; /* "DRV|name", "SVC|name", "RUN|hive\\name", "HOSTS|line" */
    char val[160];
} BaseEntry;

static int FpCollectSystemState(BaseEntry *arr, int maxItems)
{
    int count = 0;

    /* 1. Kernel Drivers */
    {
        LPVOID drv[512];
        DWORD needed = 0, n, i;
        if (EnumDeviceDrivers(drv, sizeof(drv), &needed))
        {
            n = needed / sizeof(LPVOID);
            if (n > 512) n = 512;
            for (i = 0; i < n && count < maxItems; i++)
            {
                char name[128] = "";
                if (GetDeviceDriverBaseNameA(drv[i], name, sizeof(name)) > 0)
                {
                    snprintf(arr[count].key, sizeof(arr[count].key), "DRV|%s", name);
                    strcpy_s(arr[count].val, sizeof(arr[count].val), "Loaded");
                    count++;
                }
            }
        }
    }

    /* 2. Windows Services */
    {
        SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
        if (scm)
        {
            DWORD needed = 0, returned = 0, resume = 0;
            EnumServicesStatusExA(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                  NULL, 0, &needed, &returned, &resume, NULL);
            if (needed > 0 && needed < 2 * 1024 * 1024)
            {
                BYTE *buf = (BYTE *)malloc(needed);
                if (buf)
                {
                    if (EnumServicesStatusExA(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                              buf, needed, &needed, &returned, &resume, NULL))
                    {
                        ENUM_SERVICE_STATUS_PROCESSA *svcs = (ENUM_SERVICE_STATUS_PROCESSA *)buf;
                        DWORD i;
                        for (i = 0; i < returned && count < maxItems; i++)
                        {
                            snprintf(arr[count].key, sizeof(arr[count].key), "SVC|%s", svcs[i].lpServiceName);
                            snprintf(arr[count].val, sizeof(arr[count].val), "state=%lu",
                                     (unsigned long)svcs[i].ServiceStatusProcess.dwCurrentState);
                            count++;
                        }
                    }
                    free(buf);
                }
            }
            CloseServiceHandle(scm);
        }
    }

    /* 3. Autoruns (HKCU & HKLM Run) */
    {
        HKEY roots[2] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
        const char *rNames[2] = {"HKCU", "HKLM"};
        int r;
        for (r = 0; r < 2; r++)
        {
            HKEY hk = NULL;
            if (RegOpenKeyExA(roots[r], "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hk) == ERROR_SUCCESS)
            {
                DWORD idx = 0;
                for (;;)
                {
                    char vName[128], vData[256];
                    DWORD vnSz = sizeof(vName), vdSz = sizeof(vData), type = 0;
                    if (RegEnumValueA(hk, idx++, vName, &vnSz, NULL, &type, (LPBYTE)vData, &vdSz) != ERROR_SUCCESS)
                        break;
                    if (count < maxItems && (type == REG_SZ || type == REG_EXPAND_SZ))
                    {
                        vData[sizeof(vData) - 1] = '\0';
                        snprintf(arr[count].key, sizeof(arr[count].key), "RUN|%s\\%s", rNames[r], vName);
                        strncpy_s(arr[count].val, sizeof(arr[count].val), vData, _TRUNCATE);
                        count++;
                    }
                }
                RegCloseKey(hk);
            }
        }
    }

    /* 4. Hosts file active entries */
    {
        char hPath[MAX_PATH];
        FILE *fp = NULL;
        ExpandEnvironmentStringsA("%SystemRoot%\\System32\\drivers\\etc\\hosts", hPath, sizeof(hPath));
        if (fopen_s(&fp, hPath, "r") == 0 && fp)
        {
            char line[256];
            while (fgets(line, sizeof(line), fp) && count < maxItems)
            {
                char *p = line;
                size_t l;
                while (*p == ' ' || *p == '\t') p++;
                if (*p == '#' || *p == '\0' || *p == '\r' || *p == '\n')
                    continue;
                l = strlen(p);
                while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == '\n' || p[l - 1] == ' '))
                    p[--l] = '\0';
                if (p[0])
                {
                    snprintf(arr[count].key, sizeof(arr[count].key), "HOSTS|%s", p);
                    strcpy_s(arr[count].val, sizeof(arr[count].val), "active");
                    count++;
                }
            }
            fclose(fp);
        }
    }

    return count;
}

static char g_baseReport[32768] =
    "Click 'Save Clean Baseline' to snapshot current Kernel Drivers, Services, Autoruns (HKCU/HKLM), and hosts file.\r\n"
    "Later, click 'Compare vs Baseline' to detect any [ADDED], [REMOVED], or [MODIFIED] persistence entries.";

static void FpBaselineSave(void)
{
    BaseEntry *cur = (BaseEntry *)calloc(BASE_MAX_ITEMS, sizeof(BaseEntry));
    char path[MAX_PATH];
    FILE *fp = NULL;
    SYSTEMTIME st;
    int n, i;

    if (!cur) return;
    n = FpCollectSystemState(cur, BASE_MAX_ITEMS);
    CaminhoDados("exocet_baseline.txt", path, sizeof(path));
    GetLocalTime(&st);

    if (fopen_s(&fp, path, "w") == 0 && fp)
    {
        fprintf(fp, "#EXOCET_BASELINE %04u-%02u-%02u %02u:%02u:%02u COUNT=%d\n",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, n);
        for (i = 0; i < n; i++)
            fprintf(fp, "%s\t%s\n", cur[i].key, cur[i].val);
        fclose(fp);
        snprintf(g_baseReport, sizeof(g_baseReport),
                 "Baseline saved successfully (%04u-%02u-%02u %02u:%02u:%02u)\r\n"
                 "File: %s\r\nTotal tracked items: %d (Drivers, Services, Autoruns, hosts)\r\n\r\n"
                 "You can now run 'Compare vs Baseline' anytime to detect system drift or new persistence.",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, path, n);
    }
    else
    {
        snprintf(g_baseReport, sizeof(g_baseReport), "Failed to save baseline to: %s", path);
    }
    free(cur);
}

static void FpBaselineDiff(void)
{
    BaseEntry *base = (BaseEntry *)calloc(BASE_MAX_ITEMS, sizeof(BaseEntry));
    BaseEntry *cur = (BaseEntry *)calloc(BASE_MAX_ITEMS, sizeof(BaseEntry));
    char path[MAX_PATH], headerLine[160] = "(unknown)";
    FILE *fp = NULL;
    int bn = 0, cn = 0, i, j;
    int added = 0, removed = 0, modified = 0;
    size_t off = 0;

    if (!base || !cur)
    {
        free(base);
        free(cur);
        return;
    }

    CaminhoDados("exocet_baseline.txt", path, sizeof(path));
    if (fopen_s(&fp, path, "r") != 0 || !fp)
    {
        snprintf(g_baseReport, sizeof(g_baseReport),
                 "No baseline found at %s.\r\nClick 'Save Clean Baseline' first.", path);
        free(base);
        free(cur);
        return;
    }

    {
        char line[512];
        while (fgets(line, sizeof(line), fp))
        {
            char *tab;
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\r' || line[l - 1] == '\n'))
                line[--l] = '\0';
            if (line[0] == '#')
            {
                strncpy_s(headerLine, sizeof(headerLine), line + 1, _TRUNCATE);
                continue;
            }
            tab = strchr(line, '\t');
            if (tab && bn < BASE_MAX_ITEMS)
            {
                *tab = '\0';
                strncpy_s(base[bn].key, sizeof(base[bn].key), line, _TRUNCATE);
                strncpy_s(base[bn].val, sizeof(base[bn].val), tab + 1, _TRUNCATE);
                bn++;
            }
        }
        fclose(fp);
    }

    cn = FpCollectSystemState(cur, BASE_MAX_ITEMS);

    off += (size_t)snprintf(g_baseReport + off, sizeof(g_baseReport) - off,
                            "=== EXOCET SYSTEM DRIFT & PERSISTENCE DIFF ===\r\n"
                            "Baseline: %s\r\nBaseline items: %d  |  Current items: %d\r\n\r\n",
                            headerLine, bn, cn);

    /* Find ADDED & MODIFIED */
    for (i = 0; i < cn && off < sizeof(g_baseReport) - 256; i++)
    {
        int found = 0;
        for (j = 0; j < bn; j++)
        {
            if (_stricmp(cur[i].key, base[j].key) == 0)
            {
                found = 1;
                if (strcmp(cur[i].val, base[j].val) != 0)
                {
                    modified++;
                    off += (size_t)snprintf(g_baseReport + off, sizeof(g_baseReport) - off,
                                            "[MODIFIED] %s  (%s -> %s)\r\n",
                                            cur[i].key, base[j].val, cur[i].val);
                }
                break;
            }
        }
        if (!found)
        {
            added++;
            off += (size_t)snprintf(g_baseReport + off, sizeof(g_baseReport) - off,
                                    "[ADDED]    %s  =  %s\r\n", cur[i].key, cur[i].val);
        }
    }

    /* Find REMOVED */
    for (j = 0; j < bn && off < sizeof(g_baseReport) - 256; j++)
    {
        int found = 0;
        for (i = 0; i < cn; i++)
        {
            if (_stricmp(cur[i].key, base[j].key) == 0)
            {
                found = 1;
                break;
            }
        }
        if (!found)
        {
            removed++;
            off += (size_t)snprintf(g_baseReport + off, sizeof(g_baseReport) - off,
                                    "[REMOVED]  %s  (was %s)\r\n", base[j].key, base[j].val);
        }
    }

    if (added == 0 && removed == 0 && modified == 0)
    {
        snprintf(g_baseReport + off, sizeof(g_baseReport) - off,
                 "[CLEAN] Zero drift detected! System matches saved baseline.\r\n");
    }
    else
    {
        snprintf(g_baseReport + off, sizeof(g_baseReport) - off,
                 "\r\nSummary: %d ADDED, %d REMOVED, %d MODIFIED.\r\n", added, removed, modified);
    }

    free(base);
    free(cur);
}

/* ------------------------------------------------------------------------- */
/* 3. BSOD Minidump Analyzer (Kernel PAGEDU64 & User MDMP via dbghelp.dll)   */
/* ------------------------------------------------------------------------- */

static char g_dumpReport[32768] =
    "Click 'Scan C:\\Windows\\Minidump' to inspect Windows BSOD crash dumps, or 'Open .dmp File...' to analyze any crash dump.";

static const char *FpBugCheckName(ULONG code)
{
    switch (code)
    {
    case 0x0000000A: return "IRQL_NOT_LESS_OR_EQUAL";
    case 0x0000001A: return "MEMORY_MANAGEMENT";
    case 0x0000001E: return "KMODE_EXCEPTION_NOT_HANDLED";
    case 0x00000024: return "NTFS_FILE_SYSTEM";
    case 0x0000003B: return "SYSTEM_SERVICE_EXCEPTION";
    case 0x00000050: return "PAGE_FAULT_IN_NONPAGED_AREA";
    case 0x0000007A: return "KERNEL_DATA_INPAGE_ERROR";
    case 0x0000007E: return "SYSTEM_THREAD_EXCEPTION_NOT_HANDLED";
    case 0x0000009F: return "DRIVER_POWER_STATE_FAILURE";
    case 0x000000D1: return "DRIVER_IRQL_NOT_LESS_OR_EQUAL";
    case 0x000000EF: return "CRITICAL_PROCESS_DIED";
    case 0x00000116: return "VIDEO_TDR_FAILURE (GPU Driver)";
    case 0x00000119: return "VIDEO_SCHEDULER_INTERNAL_ERROR";
    case 0x00000124: return "WHEA_UNCORRECTABLE_ERROR (Hardware)";
    case 0x00000133: return "DPC_WATCHDOG_VIOLATION";
    case 0x00000139: return "KERNEL_SECURITY_CHECK_FAILURE";
    default:         return "UNKNOWN_BUGCHECK";
    }
}

typedef BOOL (WINAPI *PFN_MiniDumpReadDumpStream)(PVOID, ULONG, PVOID *, PVOID *, ULONG *);

static void FpAnalyzeDumpFile(const char *path, char *out, size_t outSz, size_t *off)
{
    HANDLE hf, hMap;
    BYTE *base;
    LARGE_INTEGER fsz;

    hf = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE)
    {
        *off += (size_t)snprintf(out + *off, outSz - *off, "Cannot open %s (error %lu - try Run as Administrator)\r\n\r\n",
                                 path, (unsigned long)GetLastError());
        return;
    }
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart < 64)
    {
        CloseHandle(hf);
        return;
    }
    hMap = CreateFileMappingA(hf, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!hMap)
    {
        CloseHandle(hf);
        return;
    }
    base = (BYTE *)MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
    if (!base)
    {
        CloseHandle(hMap);
        CloseHandle(hf);
        return;
    }

    *off += (size_t)snprintf(out + *off, outSz - *off,
                             "------------------------------------------------------------\r\n"
                             "File: %s (%.1f KB)\r\n",
                             path, (double)fsz.QuadPart / 1024.0);

    if (memcmp(base, "PAGEDU64", 8) == 0 && fsz.QuadPart >= 0x80)
    {
        /* Windows x64 Kernel Minidump (DUMP_HEADER64) */
        ULONG major = *(const ULONG *)(base + 0x08);
        ULONG minor = *(const ULONG *)(base + 0x0C);
        ULONG bugCode = *(const ULONG *)(base + 0x38);
        ULONGLONG p1 = *(const ULONGLONG *)(base + 0x40);
        ULONGLONG p2 = *(const ULONGLONG *)(base + 0x48);
        ULONGLONG p3 = *(const ULONGLONG *)(base + 0x50);
        ULONGLONG p4 = *(const ULONGLONG *)(base + 0x58);
        *off += (size_t)snprintf(out + *off, outSz - *off,
                                 "Format: Windows x64 Kernel Minidump (PAGEDU64)\r\n"
                                 "OS Version: %lu.%lu\r\n"
                                 "BugCheck Code: 0x%08lX (%s)\r\n"
                                 "Parameters: P1=0x%016llX  P2=0x%016llX\r\n"
                                 "            P3=0x%016llX  P4=0x%016llX\r\n",
                                 (unsigned long)major, (unsigned long)minor,
                                 (unsigned long)bugCode, FpBugCheckName(bugCode),
                                 (unsigned long long)p1, (unsigned long long)p2,
                                 (unsigned long long)p3, (unsigned long long)p4);

        /* Scan printable .sys driver names near dump header/context for quick suspect hint */
        {
            LONGLONG scanLim = fsz.QuadPart < 262144 ? fsz.QuadPart : 262144;
            LONGLONG k;
            int shown = 0;
            *off += (size_t)snprintf(out + *off, outSz - *off, "Referenced Kernel Drivers (.sys): ");
            for (k = 0x100; k < scanLim - 12 && shown < 10; k++)
            {
                if (base[k] == '.' && (base[k + 1] == 's' || base[k + 1] == 'S') &&
                    (base[k + 2] == 'y' || base[k + 2] == 'Y') && (base[k + 3] == 's' || base[k + 3] == 'S'))
                {
                    LONGLONG s = k;
                    while (s > 0 && k - s < 32 && (isalnum((unsigned char)base[s - 1]) || base[s - 1] == '_' || base[s - 1] == '-'))
                        s--;
                    if (k - s >= 2 && *off < outSz - 128)
                    {
                        char drvName[48];
                        size_t dlen = (size_t)(k + 4 - s);
                        if (dlen < sizeof(drvName))
                        {
                            memcpy(drvName, base + s, dlen);
                            drvName[dlen] = '\0';
                            *off += (size_t)snprintf(out + *off, outSz - *off, "%s%s", shown > 0 ? ", " : "", drvName);
                            shown++;
                        }
                    }
                }
            }
            *off += (size_t)snprintf(out + *off, outSz - *off, "%s\r\n\r\n", shown == 0 ? "(none found in header)" : "");
        }
    }
    else if (memcmp(base, "MDMP", 4) == 0)
    {
        /* Standard User-Mode / Minidump Format via dbghelp.dll */
        HMODULE hDbg = LoadLibraryExA("dbghelp.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        *off += (size_t)snprintf(out + *off, outSz - *off, "Format: Standard Minidump (MDMP)\r\n");
        if (hDbg)
        {
            PFN_MiniDumpReadDumpStream pRead = (PFN_MiniDumpReadDumpStream)(void *)GetProcAddress(hDbg, "MiniDumpReadDumpStream");
            if (pRead)
            {
                PVOID streamPtr = NULL;
                ULONG streamSz = 0;
                ULONGLONG excAddr = 0;

                /* Stream 6 = ExceptionStream */
                if (pRead(base, 6, NULL, &streamPtr, &streamSz) && streamPtr && streamSz >= 32)
                {
                    const ULONG *u32 = (const ULONG *)streamPtr;
                    ULONG tid = u32[0];
                    ULONG excCode = u32[2];
                    excAddr = *(const ULONGLONG *)((const BYTE *)streamPtr + 24);
                    *off += (size_t)snprintf(out + *off, outSz - *off,
                                             "Thread ID: %lu  |  Exception Code: 0x%08lX  |  Address: 0x%016llX\r\n",
                                             (unsigned long)tid, (unsigned long)excCode, (unsigned long long)excAddr);
                }

                /* Stream 4 = ModuleListStream */
                if (pRead(base, 4, NULL, &streamPtr, &streamSz) && streamPtr && streamSz >= 4)
                {
                    ULONG modCount = *(const ULONG *)streamPtr;
                    const BYTE *mp = (const BYTE *)streamPtr + 4;
                    ULONG m;
                    *off += (size_t)snprintf(out + *off, outSz - *off, "Loaded Modules: %lu\r\n", (unsigned long)modCount);
                    for (m = 0; m < modCount && (size_t)(mp - (const BYTE *)streamPtr) + 108 <= streamSz; m++)
                    {
                        ULONGLONG mBase = *(const ULONGLONG *)(mp + 0);
                        ULONG mSize = *(const ULONG *)(mp + 8);
                        ULONG nameRva = *(const ULONG *)(mp + 20);
                        if (excAddr >= mBase && excAddr < mBase + mSize && nameRva + 4 < (ULONG)fsz.QuadPart)
                        {
                            ULONG nBytes = *(const ULONG *)(base + nameRva);
                            char mName[MAX_PATH] = "";
                            WideCharToMultiByte(CP_UTF8, 0, (const wchar_t *)(base + nameRva + 4),
                                                (int)(nBytes / 2), mName, sizeof(mName) - 1, NULL, NULL);
                            *off += (size_t)snprintf(out + *off, outSz - *off,
                                                     "  >>> SUSPECT FAULTING MODULE: %s (Base 0x%llX + 0x%llX)\r\n",
                                                     mName, (unsigned long long)mBase, (unsigned long long)(excAddr - mBase));
                        }
                        mp += 108; /* sizeof(MINIDUMP_MODULE) */
                    }
                }
            }
            FreeLibrary(hDbg);
        }
        *off += (size_t)snprintf(out + *off, outSz - *off, "\r\n");
    }
    else
    {
        *off += (size_t)snprintf(out + *off, outSz - *off, "Format: Unrecognized dump signature.\r\n\r\n");
    }

    UnmapViewOfFile(base);
    CloseHandle(hMap);
    CloseHandle(hf);
}

static void FpScanWindowsMinidumps(void)
{
    WIN32_FIND_DATAA fd;
    HANDLE hFind;
    char dir[MAX_PATH], pat[MAX_PATH + 16];
    size_t off = 0;
    int found = 0;

    ExpandEnvironmentStringsA("%SystemRoot%\\Minidump", dir, sizeof(dir));
    snprintf(pat, sizeof(pat), "%s\\*.dmp", dir);

    off += (size_t)snprintf(g_dumpReport + off, sizeof(g_dumpReport) - off,
                            "=== EXOCET BSOD & CRASH MINIDUMP ANALYZER ===\r\nDirectory: %s\r\n\r\n", dir);

    hFind = FindFirstFileA(pat, &fd);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && off < sizeof(g_dumpReport) - 1024)
            {
                char full[MAX_PATH * 2];
                snprintf(full, sizeof(full), "%s\\%s", dir, fd.cFileName);
                FpAnalyzeDumpFile(full, g_dumpReport, sizeof(g_dumpReport), &off);
                found++;
            }
        } while (FindNextFileA(hFind, &fd) && found < 12);
        FindClose(hFind);
    }

    if (found == 0)
    {
        snprintf(g_dumpReport + off, sizeof(g_dumpReport) - off,
                 "No .dmp files found in %s (great news - no recent BSOD minidumps recorded, or directory requires Admin).\r\n"
                 "You can also click 'Open .dmp File...' to inspect any user-mode or kernel crash dump.", dir);
    }
}

/* ------------------------------------------------------------------------- */
/* 4. Global Handle Inspector (NtQuerySystemInformation)                     */
/* ------------------------------------------------------------------------- */

typedef struct
{
    PVOID Object;
    ULONG_PTR UniqueProcessId;
    ULONG_PTR HandleValue;
    ULONG GrantedAccess;
    USHORT CreatorBackTraceIndex;
    USHORT ObjectTypeIndex;
    ULONG HandleAttributes;
    ULONG Reserved;
} WM_SYS_HANDLE_EX_ENTRY;

typedef struct
{
    ULONG_PTR NumberOfHandles;
    ULONG_PTR Reserved;
    WM_SYS_HANDLE_EX_ENTRY Handles[1];
} WM_SYS_HANDLE_EX_INFO;

typedef LONG (NTAPI *PFN_NtQuerySystemInformation)(ULONG, PVOID, ULONG, PULONG);

static volatile LONG g_hndRunning = 0;
static char g_hndFilter[128] = "";
static char g_hndReport[32768] =
    "Enter a filename, folder, or keyword (e.g. '.log', 'EXOCET', 'chrome') and click 'Search Open Handles'.\r\n"
    "Uses NtQuerySystemInformation (SystemExtendedHandleInformation) with non-blocking pipe protection.";

static HWND g_hFpWnd = NULL;

static DWORD WINAPI FpHandleScanThread(LPVOID param)
{
    HMODULE hNtdll = GetModuleHandleA("ntdll.dll");
    PFN_NtQuerySystemInformation pNtQsi = hNtdll ? (PFN_NtQuerySystemInformation)(void *)GetProcAddress(hNtdll, "NtQuerySystemInformation") : NULL;
    ULONG bufSz = 4 * 1024 * 1024;
    BYTE *buf = NULL;
    ULONG retLen = 0;
    LONG st = -1;
    size_t off = 0;
    int matches = 0, inspected = 0;
    char filterLow[128];

    (void)param;
    ParaMinusculas(filterLow, sizeof(filterLow), g_hndFilter);

    if (!pNtQsi)
    {
        strcpy_s(g_hndReport, sizeof(g_hndReport), "NtQuerySystemInformation unavailable.");
        InterlockedExchange(&g_hndRunning, 0);
        if (g_hFpWnd && IsWindow(g_hFpWnd)) PostMessageA(g_hFpWnd, WM_FP_HND_DONE, 0, 0);
        return 0;
    }

    while (bufSz <= 32 * 1024 * 1024)
    {
        buf = (BYTE *)malloc(bufSz);
        if (!buf) break;
        /* 64 = SystemExtendedHandleInformation */
        st = pNtQsi(64, buf, bufSz, &retLen);
        if (st == 0)
            break;
        free(buf);
        buf = NULL;
        if ((ULONG)st == 0xC0000004UL) /* STATUS_INFO_LENGTH_MISMATCH */
            bufSz = (retLen > bufSz) ? (retLen + 1024 * 1024) : (bufSz * 2);
        else
            break;
    }

    if (buf && st == 0)
    {
        WM_SYS_HANDLE_EX_INFO *info = (WM_SYS_HANDLE_EX_INFO *)buf;
        ULONG_PTR i;
        DWORD myPid = GetCurrentProcessId();
        HANDLE curProc = GetCurrentProcess();
        DWORD cachedPid = 0;
        HANDLE hCachedProc = NULL;
        char cachedName[64] = "";

        off += (size_t)snprintf(g_hndReport + off, sizeof(g_hndReport) - off,
                                "=== GLOBAL HANDLE INSPECTOR (Filter: '%s') ===\r\n"
                                "Total system handles enumerated: %llu\r\n\r\n",
                                g_hndFilter[0] ? g_hndFilter : "*",
                                (unsigned long long)info->NumberOfHandles);

        for (i = 0; i < info->NumberOfHandles && matches < 250 && off < sizeof(g_hndReport) - 320; i++)
        {
            DWORD pid = (DWORD)info->Handles[i].UniqueProcessId;
            HANDLE hDup = NULL;
            char fPath[MAX_PATH] = "";
            char fLow[MAX_PATH] = "";

            if (pid <= 4 || pid == myPid)
                continue;

            if (pid != cachedPid)
            {
                if (hCachedProc) CloseHandle(hCachedProc);
                cachedPid = pid;
                hCachedProc = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid);
                FpResolveProcName(pid, cachedName, sizeof(cachedName));
            }
            if (!hCachedProc)
                continue;

            if (!DuplicateHandle(hCachedProc, (HANDLE)info->Handles[i].HandleValue,
                                 curProc, &hDup, 0, FALSE, DUPLICATE_SAME_ACCESS))
                continue;

            /* Skip synchronous named pipes to prevent kernel deadlock */
            if (GetFileType(hDup) == FILE_TYPE_DISK)
            {
                inspected++;
                if (GetFinalPathNameByHandleA(hDup, fPath, sizeof(fPath), FILE_NAME_NORMALIZED) > 0)
                {
                    const char *clean = (strncmp(fPath, "\\\\?\\", 4) == 0) ? (fPath + 4) : fPath;
                    ParaMinusculas(fLow, sizeof(fLow), clean);
                    if (!filterLow[0] || strstr(fLow, filterLow) != NULL || strstr(cachedName, g_hndFilter) != NULL)
                    {
                        off += (size_t)snprintf(g_hndReport + off, sizeof(g_hndReport) - off,
                                                "PID %-6lu | %-22s | 0x%04llX | %s\r\n",
                                                (unsigned long)pid, cachedName,
                                                (unsigned long long)info->Handles[i].HandleValue, clean);
                        matches++;
                    }
                }
            }
            CloseHandle(hDup);
        }

        if (hCachedProc) CloseHandle(hCachedProc);
        snprintf(g_hndReport + off, sizeof(g_hndReport) - off,
                 "\r\nDone: %d matching file handle(s) found (%d disk handles inspected).", matches, inspected);
        free(buf);
    }
    else
    {
        snprintf(g_hndReport, sizeof(g_hndReport), "Could not query system handles (NTSTATUS 0x%08lX).", (unsigned long)st);
    }

    InterlockedExchange(&g_hndRunning, 0);
    if (g_hFpWnd && IsWindow(g_hFpWnd))
        PostMessageA(g_hFpWnd, WM_FP_HND_DONE, 0, 0);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* 5. Unified 4-Tab Fluent Window                                            */
/* ------------------------------------------------------------------------- */

static int g_fpTab = 0;
static HWND g_hFpTabBtn[4] = {NULL, NULL, NULL, NULL};
static HWND g_hFpDnsToggle = NULL, g_hFpDnsClear = NULL, g_hFpDnsExport = NULL, g_hFpDnsFilter = NULL;
static HWND g_hFpBaseSave = NULL, g_hFpBaseDiff = NULL, g_hFpBaseExport = NULL;
static HWND g_hFpDumpScan = NULL, g_hFpDumpOpen = NULL, g_hFpDumpExport = NULL;
static HWND g_hFpHndFilter = NULL, g_hFpHndScan = NULL;
static HWND g_hFpEdit = NULL;
static unsigned long g_fpLastDnsRev = 0;

static void FpRefreshEditContent(void)
{
    if (!g_hFpEdit) return;
    if (g_fpTab == FP_TAB_DNS)
    {
        static char dnsBuf[32768];
        char flt[96] = "", fltLow[96] = "";
        size_t off = 0;
        int i, n;
        if (g_hFpDnsFilter)
            GetWindowTextA(g_hFpDnsFilter, flt, (int)sizeof(flt));
        ParaMinusculas(fltLow, sizeof(fltLow), flt);

        FpEnsureLock();
        EnterCriticalSection(&g_fpLock);
        off += (size_t)snprintf(dnsBuf + off, sizeof(dnsBuf) - off,
                                "Status: %s  |  Captured: %d\r\n"
                                "Time       | PID    | Process                | Domain\r\n"
                                "----------------------------------------------------------------------------\r\n",
                                g_dnsStatus, g_dnsCount);
        n = g_dnsCount;
        for (i = n - 1; i >= 0 && off < sizeof(dnsBuf) - 256; i--)
        {
            int idx = (g_dnsPos - n + i + FP_DNS_MAX) % FP_DNS_MAX;
            const DnsLogEntry *e = &g_dnsRing[idx];
            if (fltLow[0])
            {
                char dLow[160], pLow[48];
                ParaMinusculas(dLow, sizeof(dLow), e->domain);
                ParaMinusculas(pLow, sizeof(pLow), e->proc);
                if (!strstr(dLow, fltLow) && !strstr(pLow, fltLow))
                    continue;
            }
            off += (size_t)snprintf(dnsBuf + off, sizeof(dnsBuf) - off,
                                    "%02u:%02u:%02u   | %-6lu | %-22s | %s\r\n",
                                    e->ts.wHour, e->ts.wMinute, e->ts.wSecond,
                                    (unsigned long)e->pid, e->proc, e->domain);
        }
        g_fpLastDnsRev = g_dnsRev;
        LeaveCriticalSection(&g_fpLock);
        SetWindowTextA(g_hFpEdit, dnsBuf);
    }
    else if (g_fpTab == FP_TAB_BASELINE)
    {
        SetWindowTextA(g_hFpEdit, g_baseReport);
    }
    else if (g_fpTab == FP_TAB_MINIDUMP)
    {
        SetWindowTextA(g_hFpEdit, g_dumpReport);
    }
    else
    {
        SetWindowTextA(g_hFpEdit, g_hndReport);
    }
}

static void FpSyncTab(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);

    ShowWindow(g_hFpDnsToggle, g_fpTab == FP_TAB_DNS ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hFpDnsClear,  g_fpTab == FP_TAB_DNS ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hFpDnsExport, g_fpTab == FP_TAB_DNS ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hFpDnsFilter, g_fpTab == FP_TAB_DNS ? SW_SHOW : SW_HIDE);

    ShowWindow(g_hFpBaseSave,   g_fpTab == FP_TAB_BASELINE ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hFpBaseDiff,   g_fpTab == FP_TAB_BASELINE ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hFpBaseExport, g_fpTab == FP_TAB_BASELINE ? SW_SHOW : SW_HIDE);

    ShowWindow(g_hFpDumpScan,   g_fpTab == FP_TAB_MINIDUMP ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hFpDumpOpen,   g_fpTab == FP_TAB_MINIDUMP ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hFpDumpExport, g_fpTab == FP_TAB_MINIDUMP ? SW_SHOW : SW_HIDE);

    ShowWindow(g_hFpHndFilter,  g_fpTab == FP_TAB_HANDLES ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hFpHndScan,    g_fpTab == FP_TAB_HANDLES ? SW_SHOW : SW_HIDE);

    if (g_hFpDnsToggle)
        SetWindowTextA(g_hFpDnsToggle, g_dnsRunning ? "Stop DNS Capture" : "Start DNS Capture");

    if (g_hFpEdit)
        MoveWindow(g_hFpEdit, 20, 134, rc.right - 40, rc.bottom - 154, TRUE);

    FpRefreshEditContent();
    InvalidateRect(hwnd, NULL, FALSE);
}

static void FpExportTextReport(HWND hwnd, const char *prefix, const char *text)
{
    char fname[128], path[MAX_PATH], msg[MAX_PATH + 64];
    SYSTEMTIME st;
    FILE *fp = NULL;
    GetLocalTime(&st);
    snprintf(fname, sizeof(fname), "exocet_%s_%04d%02d%02d_%02d%02d%02d.txt",
             prefix, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(fname, path, sizeof(path));
    if (fopen_s(&fp, path, "w") == 0 && fp)
    {
        fputs(text ? text : "", fp);
        fclose(fp);
        snprintf(msg, sizeof(msg), "Report exported to:\n%s", path);
        MessageBoxA(hwnd, msg, "EXOCET Forensics Pro", MB_OK | MB_ICONINFORMATION);
    }
}

static LRESULT CALLBACK ForensicsProWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandle(NULL);

        g_hFpTabBtn[0] = CreateWindowExA(0, "BUTTON", "Live DNS Logger (ETW)",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         20, 50, 180, 32, hwnd, (HMENU)(UINT_PTR)IDC_FP_TAB_DNS, hi, NULL);
        g_hFpTabBtn[1] = CreateWindowExA(0, "BUTTON", "Baseline & Drift Diff",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         208, 50, 175, 32, hwnd, (HMENU)(UINT_PTR)IDC_FP_TAB_BASE, hi, NULL);
        g_hFpTabBtn[2] = CreateWindowExA(0, "BUTTON", "BSOD Minidump Lab",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         391, 50, 170, 32, hwnd, (HMENU)(UINT_PTR)IDC_FP_TAB_DUMP, hi, NULL);
        g_hFpTabBtn[3] = CreateWindowExA(0, "BUTTON", "Global Handle Finder",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         569, 50, 170, 32, hwnd, (HMENU)(UINT_PTR)IDC_FP_TAB_HANDLES, hi, NULL);

        /* Tab 0 toolbar */
        g_hFpDnsToggle = CreateWindowExA(0, "BUTTON", "Start DNS Capture",
                                         WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         20, 92, 150, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_DNS_TOGGLE, hi, NULL);
        g_hFpDnsClear = CreateWindowExA(0, "BUTTON", "Clear",
                                        WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                        178, 92, 74, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_DNS_CLEAR, hi, NULL);
        g_hFpDnsExport = CreateWindowExA(0, "BUTTON", "Export TXT",
                                         WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         260, 92, 96, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_DNS_EXPORT, hi, NULL);
        g_hFpDnsFilter = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                         WS_CHILD | ES_AUTOHSCROLL,
                                         368, 95, 240, 24, hwnd, (HMENU)(UINT_PTR)IDC_FP_DNS_FILTER, hi, NULL);

        /* Tab 1 toolbar */
        g_hFpBaseSave = CreateWindowExA(0, "BUTTON", "Save Clean Baseline",
                                        WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                        20, 92, 165, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_BASE_SAVE, hi, NULL);
        g_hFpBaseDiff = CreateWindowExA(0, "BUTTON", "Compare vs Baseline",
                                        WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                        193, 92, 165, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_BASE_DIFF, hi, NULL);
        g_hFpBaseExport = CreateWindowExA(0, "BUTTON", "Export Diff",
                                          WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                          366, 92, 100, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_BASE_EXPORT, hi, NULL);

        /* Tab 2 toolbar */
        g_hFpDumpScan = CreateWindowExA(0, "BUTTON", "Scan C:\\Windows\\Minidump",
                                        WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                        20, 92, 195, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_DUMP_SCAN, hi, NULL);
        g_hFpDumpOpen = CreateWindowExA(0, "BUTTON", "Open .dmp File...",
                                        WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                        223, 92, 145, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_DUMP_OPEN, hi, NULL);
        g_hFpDumpExport = CreateWindowExA(0, "BUTTON", "Export Report",
                                          WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                          376, 92, 115, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_DUMP_EXPORT, hi, NULL);

        /* Tab 3 toolbar */
        g_hFpHndFilter = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                         WS_CHILD | ES_AUTOHSCROLL,
                                         20, 95, 280, 24, hwnd, (HMENU)(UINT_PTR)IDC_FP_HND_FILTER, hi, NULL);
        g_hFpHndScan = CreateWindowExA(0, "BUTTON", "Search Open Handles",
                                       WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                       310, 92, 175, 30, hwnd, (HMENU)(UINT_PTR)IDC_FP_HND_SCAN, hi, NULL);

        g_hFpEdit = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                    WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_HSCROLL,
                                    20, 134, 860, 420, hwnd, NULL, hi, NULL);
        if (g_hFpEdit && hFontMonitor)
            SendMessageA(g_hFpEdit, WM_SETFONT, (WPARAM)hFontMonitor, TRUE);

        UiEnableHoverButton(g_hFpTabBtn[0]);
        UiEnableHoverButton(g_hFpTabBtn[1]);
        UiEnableHoverButton(g_hFpTabBtn[2]);
        UiEnableHoverButton(g_hFpTabBtn[3]);
        UiEnableHoverButton(g_hFpDnsToggle);
        UiEnableHoverButton(g_hFpDnsClear);
        UiEnableHoverButton(g_hFpDnsExport);
        UiEnableHoverButton(g_hFpBaseSave);
        UiEnableHoverButton(g_hFpBaseDiff);
        UiEnableHoverButton(g_hFpBaseExport);
        UiEnableHoverButton(g_hFpDumpScan);
        UiEnableHoverButton(g_hFpDumpOpen);
        UiEnableHoverButton(g_hFpDumpExport);
        UiEnableHoverButton(g_hFpHndScan);

        FpSyncTab(hwnd);
        SetTimer(hwnd, 1, 750, NULL);
        return 0;
    }
    case WM_TIMER:
        if (g_fpTab == FP_TAB_DNS && g_fpLastDnsRev != g_dnsRev)
            FpRefreshEditContent();
        return 0;
    case WM_FP_HND_DONE:
        if (g_fpTab == FP_TAB_HANDLES)
            FpRefreshEditContent();
        return 0;
    case WM_SIZE:
        FpSyncTab(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lp;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int acc = (dis->CtlID == IDC_FP_TAB_DNS && g_fpTab == FP_TAB_DNS) ||
                      (dis->CtlID == IDC_FP_TAB_BASE && g_fpTab == FP_TAB_BASELINE) ||
                      (dis->CtlID == IDC_FP_TAB_DUMP && g_fpTab == FP_TAB_MINIDUMP) ||
                      (dis->CtlID == IDC_FP_TAB_HANDLES && g_fpTab == FP_TAB_HANDLES) ||
                      (dis->CtlID == IDC_FP_DNS_TOGGLE && g_dnsRunning);
            UiDrawToolbarButton(dis, acc);
            return TRUE;
        }
        break;
    }
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        HBRUSH br;
        GetClientRect(hwnd, &rc);
        br = CreateSolidBrush(g_ui.bgWindow);
        FillRect(dc, &rc, br);
        DeleteObject(br);
        SetBkMode(dc, TRANSPARENT);
        {
            RECT tr = {20, 12, rc.right - 20, 42};
            SelectObject(dc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(dc, g_ui.textPrimary);
            DrawTextA(dc, "EXOCET Security & Forensics Pro", -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_FP_DNS_FILTER && HIWORD(wp) == EN_CHANGE && g_fpTab == FP_TAB_DNS)
        {
            FpRefreshEditContent();
            return 0;
        }
        if (HIWORD(wp) == BN_CLICKED)
        {
            switch (LOWORD(wp))
            {
            case IDC_FP_TAB_DNS:     g_fpTab = FP_TAB_DNS;      FpSyncTab(hwnd); return 0;
            case IDC_FP_TAB_BASE:    g_fpTab = FP_TAB_BASELINE; FpSyncTab(hwnd); return 0;
            case IDC_FP_TAB_DUMP:    g_fpTab = FP_TAB_MINIDUMP; FpSyncTab(hwnd); return 0;
            case IDC_FP_TAB_HANDLES: g_fpTab = FP_TAB_HANDLES;  FpSyncTab(hwnd); return 0;
            case IDC_FP_DNS_TOGGLE:
                if (g_dnsRunning) FpStopDns();
                else FpStartDns();
                FpSyncTab(hwnd);
                return 0;
            case IDC_FP_DNS_CLEAR:
                FpEnsureLock();
                EnterCriticalSection(&g_fpLock);
                g_dnsCount = 0;
                g_dnsPos = 0;
                g_dnsRev++;
                LeaveCriticalSection(&g_fpLock);
                FpRefreshEditContent();
                return 0;
            case IDC_FP_DNS_EXPORT:
            {
                int len = GetWindowTextLengthA(g_hFpEdit);
                char *tmp = (char *)calloc((size_t)len + 2, 1);
                if (tmp)
                {
                    GetWindowTextA(g_hFpEdit, tmp, len + 1);
                    FpExportTextReport(hwnd, "dns_log", tmp);
                    free(tmp);
                }
                return 0;
            }
            case IDC_FP_BASE_SAVE:
                FpBaselineSave();
                FpRefreshEditContent();
                return 0;
            case IDC_FP_BASE_DIFF:
                FpBaselineDiff();
                FpRefreshEditContent();
                return 0;
            case IDC_FP_BASE_EXPORT:
                FpExportTextReport(hwnd, "baseline_diff", g_baseReport);
                return 0;
            case IDC_FP_DUMP_SCAN:
                FpScanWindowsMinidumps();
                FpRefreshEditContent();
                return 0;
            case IDC_FP_DUMP_OPEN:
            {
                OPENFILENAMEA ofn;
                char fpath[MAX_PATH] = "";
                ZeroMemory(&ofn, sizeof(ofn));
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFilter = "Crash Dumps (*.dmp)\0*.dmp\0All Files (*.*)\0*.*\0";
                ofn.lpstrFile = fpath;
                ofn.nMaxFile = sizeof(fpath);
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (GetOpenFileNameA(&ofn))
                {
                    size_t off = 0;
                    off += (size_t)snprintf(g_dumpReport, sizeof(g_dumpReport),
                                            "=== EXOCET MINIDUMP ANALYSIS ===\r\n\r\n");
                    FpAnalyzeDumpFile(fpath, g_dumpReport, sizeof(g_dumpReport), &off);
                    FpRefreshEditContent();
                }
                return 0;
            }
            case IDC_FP_DUMP_EXPORT:
                FpExportTextReport(hwnd, "minidump", g_dumpReport);
                return 0;
            case IDC_FP_HND_SCAN:
                if (InterlockedCompareExchange(&g_hndRunning, 1, 0) == 0)
                {
                    HANDLE th;
                    GetWindowTextA(g_hFpHndFilter, g_hndFilter, (int)sizeof(g_hndFilter));
                    strcpy_s(g_hndReport, sizeof(g_hndReport), "Scanning system file handles (skipping blocking pipes)...");
                    FpRefreshEditContent();
                    th = CreateThread(NULL, 0, FpHandleScanThread, NULL, 0, NULL);
                    if (th) CloseHandle(th);
                    else InterlockedExchange(&g_hndRunning, 0);
                }
                return 0;
            }
        }
        break;
    case WM_CLOSE:
        KillTimer(hwnd, 1);
        DestroyWindow(hwnd);
        g_hFpWnd = NULL;
        return 0;
    case WM_DESTROY:
        g_hFpWnd = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void ForensicsPro_Open(HWND hwndParent, int initialTab)
{
    static int clsReg = 0;
    if (!clsReg)
    {
        WNDCLASSA wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = ForensicsProWndProc;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = "ExocetForensicsProClass";
        if (RegisterClassA(&wc))
            clsReg = 1;
    }

    if (initialTab >= 0 && initialTab <= 3)
        g_fpTab = initialTab;

    if (g_hFpWnd && IsWindow(g_hFpWnd))
    {
        FpSyncTab(g_hFpWnd);
        ShowWindow(g_hFpWnd, SW_SHOW);
        SetForegroundWindow(g_hFpWnd);
        return;
    }

    g_hFpWnd = CreateWindowExA(
        0, "ExocetForensicsProClass",
        "EXOCET - Security & Forensics Pro (Ctrl+I)",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 920, 620,
        hwndParent, NULL, GetModuleHandle(NULL), NULL);
    if (g_hFpWnd)
        UiApplyWindowFrame(g_hFpWnd);
}

void ForensicsPro_Cleanup(void)
{
    FpStopDns();
    if (g_hFpWnd && IsWindow(g_hFpWnd))
    {
        DestroyWindow(g_hFpWnd);
        g_hFpWnd = NULL;
    }
    if (g_fpLockReady)
    {
        DeleteCriticalSection(&g_fpLock);
        g_fpLockReady = 0;
    }
}
