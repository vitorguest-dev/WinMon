#include "../winmon.h"
#include <evntrace.h>
#include <evntcons.h>
#include <batclass.h>
#include <math.h>

/* ========================================================================= */
/* Module 33: Gaming, Power & Audio Lab (Ctrl+Y)                             */
/*   Tab 0: FPS & Frame-Time Monitor (ETW DXGI/D3D - zero DLL injection)     */
/*   Tab 1: Power & Battery Lab (Wattmeter, Wear/Cycles, Wake-Up Inspector)  */
/*   Tab 2: Audio Activity Radar (WASAPI VU per process) & HID Mouse Hz      */
/* ========================================================================= */

#define GP_TAB_FPS   0
#define GP_TAB_POWER 1
#define GP_TAB_AUDIO 2

#define IDC_GP_TAB_FPS      9301
#define IDC_GP_TAB_POWER    9302
#define IDC_GP_TAB_AUDIO    9303
#define IDC_GP_FPS_TOGGLE   9310
#define IDC_GP_FPS_EXPORT   9311
#define IDC_GP_PWR_WAKE     9320
#define IDC_GP_AUD_REFRESH  9330

#define GP_FT_RING   512
#define GP_WATT_RING 180
#define GP_MAX_AUDIO 32

/* ------------------------------------------------------------------------- */
/* 1. ETW DXGI/D3D FPS & Frame-Time Engine                                   */
/* ------------------------------------------------------------------------- */

/* {CA11C036-0102-4A2D-A6AD-F03CFED5D3C9} Microsoft-Windows-DXGI */
static const GUID kGuidDxgiProvider =
    {0xca11c036, 0x0102, 0x4a2d, {0xa6, 0xad, 0xf0, 0x3c, 0xfe, 0xd5, 0xd3, 0xc9}};
/* {783ACA0A-790E-4D7F-8451-AA850511C6B9} Microsoft-Windows-D3D9 */
static const GUID kGuidD3d9Provider =
    {0x783aca0a, 0x790e, 0x4d7f, {0x84, 0x51, 0xaa, 0x85, 0x05, 0x11, 0xc6, 0xb9}};

#define GP_ETW_SESSION_NAME "WinMonDxgiFpsSession"

static CRITICAL_SECTION g_gpLock;
static int g_gpLockReady = 0;

static volatile LONG g_fpsRunning = 0;
static HANDLE g_fpsThread = NULL;
static TRACEHANDLE g_fpsSession = 0;
static TRACEHANDLE g_fpsConsumer = INVALID_PROCESSTRACE_HANDLE;
static LARGE_INTEGER g_fpsQpcFreq = {{1, 0}};
static LONGLONG g_fpsLastQpc = 0;
static DWORD g_fpsFocusPid = 0;
static double g_fpsFtRing[GP_FT_RING];
static int g_fpsFtPos = 0;
static int g_fpsFtCount = 0;
static unsigned long g_fpsTotalFrames = 0;
static ULONGLONG g_fpsLastFrameTick = 0;
static GamingFpsSnapshot g_fpsSnap;

static void GpEnsureLock(void)
{
    if (!g_gpLockReady)
    {
        InitializeCriticalSection(&g_gpLock);
        QueryPerformanceFrequency(&g_fpsQpcFreq);
        if (g_fpsQpcFreq.QuadPart <= 0)
            g_fpsQpcFreq.QuadPart = 1;
        g_gpLockReady = 1;
    }
}

static int GpCmpDoubleDesc(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (y > x) - (y < x);
}

static void WINAPI GpEtwEventCallback(PEVENT_RECORD ev)
{
    USHORT id;
    LONGLONG ts;
    double dtMs;

    if (!ev || !g_fpsRunning)
        return;

    id = ev->EventHeader.EventDescriptor.Id;
    /* DXGI Present_Start = 42, PresentMPO_Start = 45; D3D9 Present_Start = 1 */
    if (IsEqualGUID(&ev->EventHeader.ProviderId, &kGuidDxgiProvider))
    {
        if (id != 42 && id != 45)
            return;
    }
    else if (IsEqualGUID(&ev->EventHeader.ProviderId, &kGuidD3d9Provider))
    {
        if (id != 1)
            return;
    }
    else
    {
        return;
    }

    /* Track foreground window's PID when possible to avoid desktop DWM noise */
    {
        HWND fg = GetForegroundWindow();
        DWORD fgPid = 0;
        if (fg)
            GetWindowThreadProcessId(fg, &fgPid);
        if (fgPid > 4 && ev->EventHeader.ProcessId != fgPid)
        {
            /* Allow if foreground has no frames yet and this isn't WinMon itself */
            if (ev->EventHeader.ProcessId == GetCurrentProcessId())
                return;
            if (g_fpsFocusPid == fgPid && (GetTickCount64() - g_fpsLastFrameTick) < 1500ULL)
                return;
        }
        g_fpsFocusPid = ev->EventHeader.ProcessId;
    }

    ts = ev->EventHeader.TimeStamp.QuadPart;
    EnterCriticalSection(&g_gpLock);
    if (g_fpsLastQpc != 0 && ts > g_fpsLastQpc)
    {
        /* ETW QPC timestamps when ClientContext == 1 are in QPC ticks */
        dtMs = ((double)(ts - g_fpsLastQpc) * 1000.0) / (double)g_fpsQpcFreq.QuadPart;
        if (dtMs >= 0.2 && dtMs <= 500.0)
        {
            g_fpsFtRing[g_fpsFtPos] = dtMs;
            g_fpsFtPos = (g_fpsFtPos + 1) % GP_FT_RING;
            if (g_fpsFtCount < GP_FT_RING)
                g_fpsFtCount++;
            g_fpsTotalFrames++;
            g_fpsLastFrameTick = GetTickCount64();
        }
    }
    g_fpsLastQpc = ts;
    LeaveCriticalSection(&g_gpLock);
}

static void GpRecomputeFpsStats(void)
{
    double sorted[GP_FT_RING];
    int n, i;
    double sum = 0.0;
    ULONGLONG now = GetTickCount64();

    GpEnsureLock();
    EnterCriticalSection(&g_gpLock);
    g_fpsSnap.active = (int)g_fpsRunning;
    g_fpsSnap.totalFrames = g_fpsTotalFrames;

    if (!g_fpsRunning || g_fpsFtCount < 2 || (now - g_fpsLastFrameTick) > 2500ULL)
    {
        g_fpsSnap.fps = 0.0;
        g_fpsSnap.fps1PctLow = 0.0;
        g_fpsSnap.fps01PctLow = 0.0;
        g_fpsSnap.frameTimeMs = 0.0;
        LeaveCriticalSection(&g_gpLock);
        return;
    }

    n = g_fpsFtCount;
    for (i = 0; i < n; i++)
    {
        sorted[i] = g_fpsFtRing[i];
        sum += sorted[i];
    }
    LeaveCriticalSection(&g_gpLock);

    if (sum > 0.0)
    {
        double avgFt = sum / (double)n;
        double ft1, ft01;
        int idx1, idx01;

        qsort(sorted, (size_t)n, sizeof(double), GpCmpDoubleDesc);
        idx1 = (n * 1) / 100;
        if (idx1 < 0) idx1 = 0;
        if (idx1 >= n) idx1 = n - 1;
        idx01 = (n * 1) / 1000;
        if (idx01 < 0) idx01 = 0;
        if (idx01 >= n) idx01 = n - 1;

        ft1 = sorted[idx1];
        ft01 = sorted[idx01];

        EnterCriticalSection(&g_gpLock);
        g_fpsSnap.frameTimeMs = avgFt;
        g_fpsSnap.fps = (avgFt > 0.0) ? (1000.0 / avgFt) : 0.0;
        g_fpsSnap.fps1PctLow = (ft1 > 0.0) ? (1000.0 / ft1) : 0.0;
        g_fpsSnap.fps01PctLow = (ft01 > 0.0) ? (1000.0 / ft01) : 0.0;
        LeaveCriticalSection(&g_gpLock);
    }
}

static DWORD WINAPI GpFpsEtwThread(LPVOID param)
{
    ULONG bufSz = (ULONG)(sizeof(EVENT_TRACE_PROPERTIES) + 256);
    EVENT_TRACE_PROPERTIES *props = (EVENT_TRACE_PROPERTIES *)calloc(1, bufSz);
    EVENT_TRACE_LOGFILEA logFile;
    ULONG st;

    (void)param;
    if (!props)
    {
        InterlockedExchange(&g_fpsRunning, 0);
        return 0;
    }

    /* Stop any stale session with the same name first */
    props->Wnode.BufferSize = bufSz;
    props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    ControlTraceA(0, GP_ETW_SESSION_NAME, props, EVENT_TRACE_CONTROL_STOP);

    ZeroMemory(props, bufSz);
    props->Wnode.BufferSize = bufSz;
    props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props->Wnode.ClientContext = 1; /* QPC clock */
    props->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    props->BufferSize = 64;
    props->MinimumBuffers = 4;
    props->MaximumBuffers = 16;
    props->FlushTimer = 1;

    st = StartTraceA(&g_fpsSession, GP_ETW_SESSION_NAME, props);
    if (st != ERROR_SUCCESS)
    {
        EnterCriticalSection(&g_gpLock);
        g_fpsSnap.elevatedOk = 0;
        if (st == ERROR_ACCESS_DENIED)
            strncpy_s(g_fpsSnap.status, sizeof(g_fpsSnap.status),
                      "Access Denied - Run WinMon as Administrator for ETW DXGI FPS capture", _TRUNCATE);
        else
            snprintf(g_fpsSnap.status, sizeof(g_fpsSnap.status),
                     "ETW StartTrace failed (error %lu)", (unsigned long)st);
        LeaveCriticalSection(&g_gpLock);
        free(props);
        InterlockedExchange(&g_fpsRunning, 0);
        return 0;
    }

    EnableTraceEx2(g_fpsSession, &kGuidDxgiProvider, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                   TRACE_LEVEL_INFORMATION, 0, 0, 0, NULL);
    EnableTraceEx2(g_fpsSession, &kGuidD3d9Provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                   TRACE_LEVEL_INFORMATION, 0, 0, 0, NULL);

    ZeroMemory(&logFile, sizeof(logFile));
    logFile.LoggerName = (LPSTR)GP_ETW_SESSION_NAME;
    logFile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    logFile.EventRecordCallback = GpEtwEventCallback;

    g_fpsConsumer = OpenTraceA(&logFile);
    if (g_fpsConsumer == INVALID_PROCESSTRACE_HANDLE)
    {
        ControlTraceA(g_fpsSession, GP_ETW_SESSION_NAME, props, EVENT_TRACE_CONTROL_STOP);
        g_fpsSession = 0;
        EnterCriticalSection(&g_gpLock);
        strncpy_s(g_fpsSnap.status, sizeof(g_fpsSnap.status),
                  "ETW OpenTrace failed", _TRUNCATE);
        LeaveCriticalSection(&g_gpLock);
        free(props);
        InterlockedExchange(&g_fpsRunning, 0);
        return 0;
    }

    EnterCriticalSection(&g_gpLock);
    g_fpsSnap.elevatedOk = 1;
    strncpy_s(g_fpsSnap.status, sizeof(g_fpsSnap.status),
              "LIVE - ETW DXGI/D3D capture active (zero DLL injection)", _TRUNCATE);
    LeaveCriticalSection(&g_gpLock);

    ProcessTrace(&g_fpsConsumer, 1, NULL, NULL);

    if (g_fpsConsumer != INVALID_PROCESSTRACE_HANDLE)
    {
        CloseTrace(g_fpsConsumer);
        g_fpsConsumer = INVALID_PROCESSTRACE_HANDLE;
    }
    if (g_fpsSession)
    {
        ZeroMemory(props, bufSz);
        props->Wnode.BufferSize = bufSz;
        props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        ControlTraceA(g_fpsSession, GP_ETW_SESSION_NAME, props, EVENT_TRACE_CONTROL_STOP);
        g_fpsSession = 0;
    }
    free(props);
    InterlockedExchange(&g_fpsRunning, 0);
    return 0;
}

static void GpStartFps(void)
{
    GpEnsureLock();
    if (g_fpsRunning)
        return;

    EnterCriticalSection(&g_gpLock);
    g_fpsFtPos = 0;
    g_fpsFtCount = 0;
    g_fpsTotalFrames = 0;
    g_fpsLastQpc = 0;
    g_fpsLastFrameTick = 0;
    strncpy_s(g_fpsSnap.status, sizeof(g_fpsSnap.status), "Starting ETW DXGI session...", _TRUNCATE);
    LeaveCriticalSection(&g_gpLock);

    InterlockedExchange(&g_fpsRunning, 1);
    g_fpsThread = CreateThread(NULL, 0, GpFpsEtwThread, NULL, 0, NULL);
    if (!g_fpsThread)
        InterlockedExchange(&g_fpsRunning, 0);
}

static void GpStopFps(void)
{
    if (!g_fpsRunning && !g_fpsThread)
        return;

    InterlockedExchange(&g_fpsRunning, 0);
    if (g_fpsSession)
    {
        ULONG bufSz = (ULONG)(sizeof(EVENT_TRACE_PROPERTIES) + 256);
        EVENT_TRACE_PROPERTIES *props = (EVENT_TRACE_PROPERTIES *)calloc(1, bufSz);
        if (props)
        {
            props->Wnode.BufferSize = bufSz;
            props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
            ControlTraceA(g_fpsSession, GP_ETW_SESSION_NAME, props, EVENT_TRACE_CONTROL_STOP);
            free(props);
        }
    }
    if (g_fpsThread)
    {
        WaitForSingleObject(g_fpsThread, 1200);
        CloseHandle(g_fpsThread);
        g_fpsThread = NULL;
    }
    GpEnsureLock();
    EnterCriticalSection(&g_gpLock);
    g_fpsSnap.active = 0;
    strncpy_s(g_fpsSnap.status, sizeof(g_fpsSnap.status), "Stopped - Click Start ETW FPS to monitor DXGI/D3D games", _TRUNCATE);
    LeaveCriticalSection(&g_gpLock);
}

int GamingPower_IsFpsActive(void)
{
    return (int)g_fpsRunning;
}

void GamingPower_ToggleFpsMonitor(void)
{
    if (g_fpsRunning)
        GpStopFps();
    else
        GpStartFps();
}

void GamingPower_GetFpsSnapshot(GamingFpsSnapshot *out)
{
    if (!out)
        return;
    GpEnsureLock();
    EnterCriticalSection(&g_gpLock);
    *out = g_fpsSnap;
    LeaveCriticalSection(&g_gpLock);
}

/* ------------------------------------------------------------------------- */
/* 2. Power & Battery Diagnostics Lab (IOCTL_BATTERY + Wake Inspector)       */
/* ------------------------------------------------------------------------- */

/* {72631E54-78A4-11D0-BCF7-00AA00B7B32A} GUID_DEVICE_BATTERY */
static const GUID kGuidDevBattery =
    {0x72631e54, 0x78a4, 0x11d0, {0xbc, 0xf7, 0x00, 0xaa, 0x00, 0xb7, 0xb3, 0x2a}};

typedef PVOID HDEVINFO_LOCAL;
typedef struct { DWORD cbSize; GUID InterfaceClassGuid; DWORD Flags; ULONG_PTR Reserved; } SP_DEV_IF_DATA_L;
typedef struct { DWORD cbSize; char DevicePath[1]; } SP_DEV_IF_DETAIL_A_L;

typedef HDEVINFO_LOCAL (WINAPI *PFN_SetupDiGetClassDevsA)(const GUID *, PCSTR, HWND, DWORD);
typedef BOOL (WINAPI *PFN_SetupDiEnumDeviceInterfaces)(HDEVINFO_LOCAL, PVOID, const GUID *, DWORD, SP_DEV_IF_DATA_L *);
typedef BOOL (WINAPI *PFN_SetupDiGetDeviceInterfaceDetailA)(HDEVINFO_LOCAL, SP_DEV_IF_DATA_L *, SP_DEV_IF_DETAIL_A_L *, DWORD, PDWORD, PVOID);
typedef BOOL (WINAPI *PFN_SetupDiDestroyDeviceInfoList)(HDEVINFO_LOCAL);

static PowerBatterySnapshot g_pwrSnap;
static double g_pwrWattRing[GP_WATT_RING];
static int g_pwrWattPos = 0;
static int g_pwrWattCount = 0;
static char g_pwrWakeText[4096] = "Click 'Inspect Wake & Power Requests' to query active sleep blockers and last wake source.";

static void GpPollBatteryIoctl(void)
{
    SYSTEM_POWER_STATUS sps;
    PowerBatterySnapshot snap;
    HMODULE hSetup;

    ZeroMemory(&snap, sizeof(snap));
    if (GetSystemPowerStatus(&sps))
    {
        snap.acOnline = (sps.ACLineStatus == 1);
        snap.hasBattery = (sps.BatteryFlag != 128 && sps.BatteryLifePercent <= 100);
        snap.percent = snap.hasBattery ? (int)sps.BatteryLifePercent : -1;
        snap.charging = (sps.BatteryFlag & 8) ? 1 : 0;
    }

    hSetup = LoadLibraryExA("setupapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (hSetup && snap.hasBattery)
    {
        PFN_SetupDiGetClassDevsA pGetDevs = (PFN_SetupDiGetClassDevsA)(void *)GetProcAddress(hSetup, "SetupDiGetClassDevsA");
        PFN_SetupDiEnumDeviceInterfaces pEnum = (PFN_SetupDiEnumDeviceInterfaces)(void *)GetProcAddress(hSetup, "SetupDiEnumDeviceInterfaces");
        PFN_SetupDiGetDeviceInterfaceDetailA pDetail = (PFN_SetupDiGetDeviceInterfaceDetailA)(void *)GetProcAddress(hSetup, "SetupDiGetDeviceInterfaceDetailA");
        PFN_SetupDiDestroyDeviceInfoList pDestroy = (PFN_SetupDiDestroyDeviceInfoList)(void *)GetProcAddress(hSetup, "SetupDiDestroyDeviceInfoList");

        if (pGetDevs && pEnum && pDetail && pDestroy)
        {
            /* DIGCF_PRESENT (0x2) | DIGCF_DEVICEINTERFACE (0x10) */
            HDEVINFO_LOCAL hDev = pGetDevs(&kGuidDevBattery, NULL, NULL, 0x12);
            if (hDev && hDev != INVALID_HANDLE_VALUE)
            {
                SP_DEV_IF_DATA_L ifData;
                ZeroMemory(&ifData, sizeof(ifData));
                ifData.cbSize = sizeof(ifData);
                if (pEnum(hDev, NULL, &kGuidDevBattery, 0, &ifData))
                {
                    DWORD req = 0;
                    pDetail(hDev, &ifData, NULL, 0, &req, NULL);
                    if (req > sizeof(DWORD) && req < 4096)
                    {
                        SP_DEV_IF_DETAIL_A_L *det = (SP_DEV_IF_DETAIL_A_L *)calloc(1, req);
                        if (det)
                        {
                            det->cbSize = sizeof(DWORD) + 1;
                            /* On x64, SP_DEVICE_INTERFACE_DETAIL_DATA_A.cbSize is 8; on x86 it is 5 */
                            det->cbSize = (sizeof(void *) == 8) ? 8 : 5;
                            if (pDetail(hDev, &ifData, det, req, NULL, NULL))
                            {
                                HANDLE hBat = CreateFileA(det->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                                          FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                                if (hBat != INVALID_HANDLE_VALUE)
                                {
                                    ULONG wait = 0, tag = 0, outSz = 0;
                                    if (DeviceIoControl(hBat, IOCTL_BATTERY_QUERY_TAG, &wait, sizeof(wait),
                                                        &tag, sizeof(tag), &outSz, NULL) && tag != 0)
                                    {
                                        BATTERY_QUERY_INFORMATION bqi;
                                        BATTERY_INFORMATION bi;
                                        BATTERY_WAIT_STATUS bws;
                                        BATTERY_STATUS bs;

                                        ZeroMemory(&bqi, sizeof(bqi));
                                        ZeroMemory(&bi, sizeof(bi));
                                        bqi.BatteryTag = tag;
                                        bqi.InformationLevel = BatteryInformation;
                                        if (DeviceIoControl(hBat, IOCTL_BATTERY_QUERY_INFORMATION, &bqi, sizeof(bqi),
                                                            &bi, sizeof(bi), &outSz, NULL))
                                        {
                                            snap.designWh = (double)bi.DesignedCapacity / 1000.0;
                                            snap.fullWh = (double)bi.FullChargedCapacity / 1000.0;
                                            snap.cycleCount = bi.CycleCount;
                                            memcpy(snap.chemistry, bi.Chemistry, 4);
                                            snap.chemistry[4] = '\0';
                                            if (snap.designWh > 0.1 && snap.fullWh > 0.0)
                                            {
                                                double w = (1.0 - (snap.fullWh / snap.designWh)) * 100.0;
                                                if (w < 0.0) w = 0.0;
                                                if (w > 100.0) w = 100.0;
                                                snap.wearPct = w;
                                            }
                                        }

                                        ZeroMemory(&bws, sizeof(bws));
                                        ZeroMemory(&bs, sizeof(bs));
                                        bws.BatteryTag = tag;
                                        if (DeviceIoControl(hBat, IOCTL_BATTERY_QUERY_STATUS, &bws, sizeof(bws),
                                                            &bs, sizeof(bs), &outSz, NULL))
                                        {
                                            if (bs.Rate != (LONG)BATTERY_UNKNOWN_RATE)
                                                snap.watts = (double)bs.Rate / 1000.0;
                                            if (bs.Voltage != BATTERY_UNKNOWN_VOLTAGE)
                                                snap.voltageV = (double)bs.Voltage / 1000.0;
                                            if (bs.Capacity != BATTERY_UNKNOWN_CAPACITY)
                                                snap.remainWh = (double)bs.Capacity / 1000.0;
                                            snap.charging = (bs.PowerState & BATTERY_CHARGING) ? 1 : 0;
                                        }
                                    }
                                    CloseHandle(hBat);
                                }
                            }
                            free(det);
                        }
                    }
                }
                pDestroy(hDev);
            }
        }
        FreeLibrary(hSetup);
    }

    GpEnsureLock();
    EnterCriticalSection(&g_gpLock);
    g_pwrSnap = snap;
    g_pwrWattRing[g_pwrWattPos] = fabs(snap.watts);
    g_pwrWattPos = (g_pwrWattPos + 1) % GP_WATT_RING;
    if (g_pwrWattCount < GP_WATT_RING)
        g_pwrWattCount++;
    LeaveCriticalSection(&g_gpLock);
}

void GamingPower_GetPowerSnapshot(PowerBatterySnapshot *out)
{
    if (!out)
        return;
    GpEnsureLock();
    EnterCriticalSection(&g_gpLock);
    *out = g_pwrSnap;
    LeaveCriticalSection(&g_gpLock);
}

static void GpRunPowerCfgCommand(const char *args, char *out, size_t outSz)
{
    SECURITY_ATTRIBUTES sa;
    HANDLE hRead = NULL, hWrite = NULL;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char cmd[256];
    DWORD total = 0;

    out[0] = '\0';
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0))
        return;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    snprintf(cmd, sizeof(cmd), "powercfg.exe %s", args);
    ZeroMemory(&pi, sizeof(pi));
    if (CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        DWORD got = 0;
        CloseHandle(hWrite);
        hWrite = NULL;
        while (total + 1 < outSz && ReadFile(hRead, out + total, (DWORD)(outSz - 1 - total), &got, NULL) && got > 0)
            total += got;
        out[total] = '\0';
        WaitForSingleObject(pi.hProcess, 3000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (hWrite) CloseHandle(hWrite);
    CloseHandle(hRead);
}

static void GpRefreshWakeInspector(void)
{
    char reqOut[1800], wakeOut[1200], timersOut[900];
    GpRunPowerCfgCommand("/requests", reqOut, sizeof(reqOut));
    GpRunPowerCfgCommand("/lastwake", wakeOut, sizeof(wakeOut));
    GpRunPowerCfgCommand("/waketimers", timersOut, sizeof(timersOut));

    snprintf(g_pwrWakeText, sizeof(g_pwrWakeText),
             "=== POWER REQUESTS (Sleep Blockers) ===\r\n%s\r\n"
             "=== LAST WAKE SOURCE ===\r\n%s\r\n"
             "=== ACTIVE WAKE TIMERS ===\r\n%s",
             reqOut[0] ? reqOut : "(Requires Administrator for full powercfg /requests)\r\n",
             wakeOut[0] ? wakeOut : "(Unavailable)\r\n",
             timersOut[0] ? timersOut : "(None)\r\n");
}

/* ------------------------------------------------------------------------- */
/* 3. Audio Activity Radar (WASAPI COM) & HID Mouse Polling Rate             */
/* ------------------------------------------------------------------------- */

/* Minimal C COM vtables for WASAPI (zero extra headers required) */
static const CLSID kClsidMMDeviceEnum =
    {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const IID kIidIMMDeviceEnum =
    {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const IID kIidIAudioSessionMgr2 =
    {0x77aa99a0, 0x1bd6, 0x484f, {0x8b, 0xc7, 0x2c, 0x65, 0x4c, 0x9a, 0x9b, 0x6f}};
static const IID kIidIAudioSessionCtrl2 =
    {0xbfb7ff88, 0x7239, 0x4fc9, {0x8f, 0xa2, 0x07, 0xc9, 0x50, 0xbe, 0x9c, 0x6d}};
static const IID kIidIAudioMeterInfo =
    {0xc02216f6, 0x8c67, 0x4b5b, {0x9d, 0x00, 0xd0, 0x08, 0xe7, 0x3e, 0x00, 0x64}};

typedef struct _WmImmDevEnum WmImmDevEnum;
typedef struct _WmImmDev WmImmDev;
typedef struct _WmAudMgr2 WmAudMgr2;
typedef struct _WmAudEnum WmAudEnum;
typedef struct _WmAudCtrl WmAudCtrl;
typedef struct _WmAudCtrl2 WmAudCtrl2;
typedef struct _WmAudMeter WmAudMeter;

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WmImmDevEnum *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WmImmDevEnum *);
    ULONG   (STDMETHODCALLTYPE *Release)(WmImmDevEnum *);
    HRESULT (STDMETHODCALLTYPE *EnumAudioEndpoints)(WmImmDevEnum *, int, DWORD, void **);
    HRESULT (STDMETHODCALLTYPE *GetDefaultAudioEndpoint)(WmImmDevEnum *, int, int, WmImmDev **);
} WmImmDevEnumVtbl;
struct _WmImmDevEnum { WmImmDevEnumVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WmImmDev *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WmImmDev *);
    ULONG   (STDMETHODCALLTYPE *Release)(WmImmDev *);
    HRESULT (STDMETHODCALLTYPE *Activate)(WmImmDev *, REFIID, DWORD, void *, void **);
} WmImmDevVtbl;
struct _WmImmDev { WmImmDevVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WmAudMgr2 *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WmAudMgr2 *);
    ULONG   (STDMETHODCALLTYPE *Release)(WmAudMgr2 *);
    HRESULT (STDMETHODCALLTYPE *GetAudioSessionControl)(WmAudMgr2 *, const GUID *, DWORD, void **);
    HRESULT (STDMETHODCALLTYPE *GetSimpleAudioVolume)(WmAudMgr2 *, const GUID *, DWORD, void **);
    HRESULT (STDMETHODCALLTYPE *GetSessionEnumerator)(WmAudMgr2 *, WmAudEnum **);
} WmAudMgr2Vtbl;
struct _WmAudMgr2 { WmAudMgr2Vtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WmAudEnum *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WmAudEnum *);
    ULONG   (STDMETHODCALLTYPE *Release)(WmAudEnum *);
    HRESULT (STDMETHODCALLTYPE *GetCount)(WmAudEnum *, int *);
    HRESULT (STDMETHODCALLTYPE *GetSession)(WmAudEnum *, int, WmAudCtrl **);
} WmAudEnumVtbl;
struct _WmAudEnum { WmAudEnumVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WmAudCtrl *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WmAudCtrl *);
    ULONG   (STDMETHODCALLTYPE *Release)(WmAudCtrl *);
    HRESULT (STDMETHODCALLTYPE *GetState)(WmAudCtrl *, int *);
} WmAudCtrlVtbl;
struct _WmAudCtrl { WmAudCtrlVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WmAudCtrl2 *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WmAudCtrl2 *);
    ULONG   (STDMETHODCALLTYPE *Release)(WmAudCtrl2 *);
    HRESULT (STDMETHODCALLTYPE *GetState)(WmAudCtrl2 *, int *);
    HRESULT (STDMETHODCALLTYPE *GetDisplayName)(WmAudCtrl2 *, LPWSTR *);
    HRESULT (STDMETHODCALLTYPE *SetDisplayName)(WmAudCtrl2 *, LPCWSTR, const GUID *);
    HRESULT (STDMETHODCALLTYPE *GetIconPath)(WmAudCtrl2 *, LPWSTR *);
    HRESULT (STDMETHODCALLTYPE *SetIconPath)(WmAudCtrl2 *, LPCWSTR, const GUID *);
    HRESULT (STDMETHODCALLTYPE *GetGroupingParam)(WmAudCtrl2 *, GUID *);
    HRESULT (STDMETHODCALLTYPE *SetGroupingParam)(WmAudCtrl2 *, const GUID *, const GUID *);
    HRESULT (STDMETHODCALLTYPE *RegisterAudioSessionNotification)(WmAudCtrl2 *, void *);
    HRESULT (STDMETHODCALLTYPE *UnregisterAudioSessionNotification)(WmAudCtrl2 *, void *);
    HRESULT (STDMETHODCALLTYPE *GetSessionIdentifier)(WmAudCtrl2 *, LPWSTR *);
    HRESULT (STDMETHODCALLTYPE *GetSessionInstanceIdentifier)(WmAudCtrl2 *, LPWSTR *);
    HRESULT (STDMETHODCALLTYPE *GetProcessId)(WmAudCtrl2 *, DWORD *);
} WmAudCtrl2Vtbl;
struct _WmAudCtrl2 { WmAudCtrl2Vtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WmAudMeter *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WmAudMeter *);
    ULONG   (STDMETHODCALLTYPE *Release)(WmAudMeter *);
    HRESULT (STDMETHODCALLTYPE *GetPeakValue)(WmAudMeter *, float *);
} WmAudMeterVtbl;
struct _WmAudMeter { WmAudMeterVtbl *lpVtbl; };

typedef struct
{
    DWORD pid;
    char procName[64];
    int state; /* 0=Inactive, 1=Active, 2=Expired */
    float peak;
    double db;
} AudioSessionItem;

static AudioSessionItem g_audItems[GP_MAX_AUDIO];
static int g_audCount = 0;

/* HID Mouse Polling Rate state */
static ULONGLONG g_hidCountWindow = 0;
static ULONGLONG g_hidWindowStartMs = 0;
static int g_hidCurrentHz = 0;
static int g_hidPeakHz = 0;

static void GpResolvePidName(DWORD pid, char *out, size_t outSz)
{
    int i;
    if (pid == 0)
    {
        strncpy_s(out, outSz, "System Sounds", _TRUNCATE);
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

static void GpPollWasapiAudio(void)
{
    HRESULT hrInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    WmImmDevEnum *pEnum = NULL;
    WmImmDev *pDev = NULL;
    WmAudMgr2 *pMgr = NULL;
    WmAudEnum *pSessEnum = NULL;
    int count = 0, i, outN = 0;

    if (SUCCEEDED(CoCreateInstance(&kClsidMMDeviceEnum, NULL, CLSCTX_ALL, &kIidIMMDeviceEnum, (void **)&pEnum)) && pEnum)
    {
        /* eRender = 0, eMultimedia = 1 */
        if (SUCCEEDED(pEnum->lpVtbl->GetDefaultAudioEndpoint(pEnum, 0, 1, &pDev)) && pDev)
        {
            if (SUCCEEDED(pDev->lpVtbl->Activate(pDev, &kIidIAudioSessionMgr2, CLSCTX_ALL, NULL, (void **)&pMgr)) && pMgr)
            {
                if (SUCCEEDED(pMgr->lpVtbl->GetSessionEnumerator(pMgr, &pSessEnum)) && pSessEnum)
                {
                    if (SUCCEEDED(pSessEnum->lpVtbl->GetCount(pSessEnum, &count)))
                    {
                        for (i = 0; i < count && outN < GP_MAX_AUDIO; i++)
                        {
                            WmAudCtrl *pCtrl = NULL;
                            if (SUCCEEDED(pSessEnum->lpVtbl->GetSession(pSessEnum, i, &pCtrl)) && pCtrl)
                            {
                                WmAudCtrl2 *pCtrl2 = NULL;
                                WmAudMeter *pMeter = NULL;
                                int st = 0;
                                DWORD pid = 0;
                                float peak = 0.0f;

                                pCtrl->lpVtbl->GetState(pCtrl, &st);
                                if (SUCCEEDED(pCtrl->lpVtbl->QueryInterface(pCtrl, &kIidIAudioSessionCtrl2, (void **)&pCtrl2)) && pCtrl2)
                                {
                                    pCtrl2->lpVtbl->GetProcessId(pCtrl2, &pid);
                                    pCtrl2->lpVtbl->Release(pCtrl2);
                                }
                                if (SUCCEEDED(pCtrl->lpVtbl->QueryInterface(pCtrl, &kIidIAudioMeterInfo, (void **)&pMeter)) && pMeter)
                                {
                                    pMeter->lpVtbl->GetPeakValue(pMeter, &peak);
                                    pMeter->lpVtbl->Release(pMeter);
                                }
                                pCtrl->lpVtbl->Release(pCtrl);

                                if (st != 2) /* skip expired */
                                {
                                    AudioSessionItem *it = &g_audItems[outN++];
                                    it->pid = pid;
                                    it->state = st;
                                    it->peak = peak;
                                    it->db = (peak > 0.0001f) ? (20.0 * log10((double)peak)) : -96.0;
                                    GpResolvePidName(pid, it->procName, sizeof(it->procName));
                                }
                            }
                        }
                    }
                    pSessEnum->lpVtbl->Release(pSessEnum);
                }
                pMgr->lpVtbl->Release(pMgr);
            }
            pDev->lpVtbl->Release(pDev);
        }
        pEnum->lpVtbl->Release(pEnum);
    }

    g_audCount = outN;
    if (SUCCEEDED(hrInit))
        CoUninitialize();
}

/* ------------------------------------------------------------------------- */
/* 4. Window UI (3-Tab Fluent GDI Suite)                                     */
/* ------------------------------------------------------------------------- */

static HWND g_hGpWnd = NULL;
static int g_gpTab = 0;
static HWND g_hGpTabBtn[3] = {NULL, NULL, NULL};
static HWND g_hGpFpsToggle = NULL;
static HWND g_hGpFpsExport = NULL;
static HWND g_hGpPwrWake = NULL;
static HWND g_hGpWakeEdit = NULL;
static HWND g_hGpAudRefresh = NULL;
static UiBackBuffer g_gpBB = {0};

static void GpSyncTabControls(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);

    ShowWindow(g_hGpFpsToggle, g_gpTab == GP_TAB_FPS ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hGpFpsExport, g_gpTab == GP_TAB_FPS ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hGpPwrWake, g_gpTab == GP_TAB_POWER ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hGpWakeEdit, g_gpTab == GP_TAB_POWER ? SW_SHOW : SW_HIDE);
    ShowWindow(g_hGpAudRefresh, g_gpTab == GP_TAB_AUDIO ? SW_SHOW : SW_HIDE);

    if (g_gpTab == GP_TAB_POWER && g_hGpWakeEdit)
        MoveWindow(g_hGpWakeEdit, 20, 340, rc.right - 40, rc.bottom - 360, TRUE);

    if (g_hGpFpsToggle)
        SetWindowTextA(g_hGpFpsToggle, g_fpsRunning ? "Stop ETW FPS" : "Start ETW FPS");

    InvalidateRect(hwnd, NULL, FALSE);
}

static void GpExportFpsCsv(HWND hwnd)
{
    char fname[128], path[MAX_PATH];
    SYSTEMTIME st;
    FILE *fp = NULL;
    int i, n;

    GetLocalTime(&st);
    snprintf(fname, sizeof(fname), "winmon_frametime_%04d%02d%02d_%02d%02d%02d.csv",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(fname, path, sizeof(path));
    if (fopen_s(&fp, path, "w") != 0 || !fp)
    {
        MessageBoxA(hwnd, "Could not export frame-time CSV.", "WinMon", MB_OK | MB_ICONERROR);
        return;
    }

    fprintf(fp, "frame_index,frametime_ms,instant_fps\n");
    GpEnsureLock();
    EnterCriticalSection(&g_gpLock);
    n = g_fpsFtCount;
    for (i = 0; i < n; i++)
    {
        int idx = (g_fpsFtPos - n + i + GP_FT_RING) % GP_FT_RING;
        double ft = g_fpsFtRing[idx];
        fprintf(fp, "%d,%.3f,%.1f\n", i + 1, ft, ft > 0.0 ? (1000.0 / ft) : 0.0);
    }
    LeaveCriticalSection(&g_gpLock);
    fclose(fp);

    {
        char msg[MAX_PATH + 64];
        snprintf(msg, sizeof(msg), "Exported %d frame-time samples to:\n%s", n, path);
        MessageBoxA(hwnd, msg, "WinMon Gaming Lab", MB_OK | MB_ICONINFORMATION);
    }
}

static void GpPaintFpsTab(HDC dc, RECT rc)
{
    GamingFpsSnapshot snap;
    double ring[GP_FT_RING];
    int n = 0, i;
    int cw = (rc.right - 40 - 36) / 4;
    const char *lbl[4] = {"CURRENT FPS", "1% LOW FPS", "0.1% LOW FPS", "AVG FRAME TIME"};
    char val[4][48];
    COLORREF acc[4] = {RGB(16, 185, 129), RGB(56, 189, 248), RGB(245, 158, 11), RGB(167, 139, 250)};
    RECT graphCard;

    GamingPower_GetFpsSnapshot(&snap);
    snprintf(val[0], sizeof(val[0]), snap.fps > 0.1 ? "%.1f" : "--", snap.fps);
    snprintf(val[1], sizeof(val[1]), snap.fps1PctLow > 0.1 ? "%.1f" : "--", snap.fps1PctLow);
    snprintf(val[2], sizeof(val[2]), snap.fps01PctLow > 0.1 ? "%.1f" : "--", snap.fps01PctLow);
    snprintf(val[3], sizeof(val[3]), snap.frameTimeMs > 0.01 ? "%.2f ms" : "-- ms", snap.frameTimeMs);

    /* Status banner */
    {
        RECT sr = {20, 98, rc.right - 20, 126};
        COLORREF bg = snap.active ? g_ui.okBg : g_ui.bgCard;
        COLORREF fg = snap.active ? g_ui.okText : g_ui.textSecondary;
        UiDrawRoundedRect(dc, sr, 8, bg, g_ui.border, 1);
        SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, fg);
        DrawTextA(dc, snap.status[0] ? snap.status : "Stopped - Click Start ETW FPS to capture DXGI/D3D frame times",
                  -1, &sr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    }

    /* 4 KPI Cards */
    for (i = 0; i < 4; i++)
    {
        RECT card = {20 + i * (cw + 12), 138, 20 + i * (cw + 12) + cw, 214};
        RECT r1 = {card.left + 12, card.top + 10, card.right - 12, card.top + 28};
        RECT r2 = {card.left + 12, card.top + 32, card.right - 12, card.bottom - 10};
        UiDrawElevatedCard(dc, card, 10, g_ui.bgCard, g_ui.border, 1);
        SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textSecondary);
        DrawTextA(dc, lbl[i], -1, &r1, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        SelectObject(dc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, acc[i]);
        DrawTextA(dc, val[i], -1, &r2, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }

    /* Frame-time waveform card */
    graphCard = (RECT){20, 228, rc.right - 20, rc.bottom - 20};
    UiDrawElevatedCard(dc, graphCard, 10, g_ui.bgCard, g_ui.border, 1);
    {
        RECT hdr = {graphCard.left + 14, graphCard.top + 10, graphCard.right - 14, graphCard.top + 30};
        SelectObject(dc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textPrimary);
        DrawTextA(dc, "Real-Time Frame-Time Waveform (ms) - Green = 60 FPS (16.6ms) | Blue = 120 FPS (8.3ms)",
                  -1, &hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }

    GpEnsureLock();
    EnterCriticalSection(&g_gpLock);
    n = g_fpsFtCount;
    for (i = 0; i < n; i++)
        ring[i] = g_fpsFtRing[(g_fpsFtPos - n + i + GP_FT_RING) % GP_FT_RING];
    LeaveCriticalSection(&g_gpLock);

    {
        RECT plot = {graphCard.left + 48, graphCard.top + 40, graphCard.right - 16, graphCard.bottom - 22};
        double maxMs = 33.3;
        int pw = plot.right - plot.left;
        int ph = plot.bottom - plot.top;

        for (i = 0; i < n; i++)
            if (ring[i] > maxMs) maxMs = ring[i] * 1.1;
        if (maxMs > 100.0) maxMs = 100.0;

        /* Reference lines: 16.6ms (60 FPS) & 8.3ms (120 FPS) */
        if (pw > 20 && ph > 20)
        {
            double refs[2] = {16.67, 8.33};
            COLORREF rcol[2] = {RGB(16, 185, 129), RGB(56, 189, 248)};
            const char *rtxt[2] = {"16.6ms", "8.3ms"};
            int r;
            SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            for (r = 0; r < 2; r++)
            {
                int y = plot.bottom - (int)((refs[r] / maxMs) * ph);
                if (y >= plot.top && y <= plot.bottom)
                {
                    HPEN pRef = CreatePen(PS_DOT, 1, rcol[r]);
                    HPEN op = (HPEN)SelectObject(dc, pRef);
                    RECT lr = {graphCard.left + 4, y - 8, plot.left - 4, y + 8};
                    MoveToEx(dc, plot.left, y, NULL);
                    LineTo(dc, plot.right, y);
                    SelectObject(dc, op);
                    DeleteObject(pRef);
                    SetTextColor(dc, rcol[r]);
                    DrawTextA(dc, rtxt[r], -1, &lr, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
                }
            }

            if (n >= 2)
            {
                HPEN pLine = CreatePen(PS_SOLID, 2, RGB(56, 189, 248));
                HPEN op = (HPEN)SelectObject(dc, pLine);
                for (i = 0; i < n; i++)
                {
                    int x = plot.left + (i * pw) / (n - 1);
                    double clamped = ring[i] > maxMs ? maxMs : ring[i];
                    int y = plot.bottom - (int)((clamped / maxMs) * ph);
                    if (i == 0) MoveToEx(dc, x, y, NULL);
                    else LineTo(dc, x, y);
                }
                SelectObject(dc, op);
                DeleteObject(pLine);
            }
            else
            {
                SetTextColor(dc, g_ui.textMuted);
                DrawTextA(dc, "Waiting for DXGI/D3D Present frames... (Launch a 3D app or game while ETW FPS is active)",
                          -1, &plot, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            }
        }
    }
}

static void GpPaintPowerTab(HDC dc, RECT rc)
{
    PowerBatterySnapshot p;
    double wRing[GP_WATT_RING];
    int wn = 0, i;
    int cw = (rc.right - 40 - 36) / 4;
    const char *lbl[4] = {"POWER RATE", "BATTERY HEALTH", "CAPACITY (FULL / DESIGN)", "CYCLES & VOLTAGE"};
    char val[4][64];
    COLORREF acc[4] = {RGB(245, 158, 11), RGB(16, 185, 129), RGB(56, 189, 248), RGB(167, 139, 250)};

    GamingPower_GetPowerSnapshot(&p);
    if (p.hasBattery)
    {
        snprintf(val[0], sizeof(val[0]), "%.2f W %s", fabs(p.watts),
                 p.charging ? "(Chg)" : (p.acOnline ? "(AC)" : "(Dis)"));
        snprintf(val[1], sizeof(val[1]), "%.1f%% (Wear %.1f%%)", 100.0 - p.wearPct, p.wearPct);
        snprintf(val[2], sizeof(val[2]), "%.1f / %.1f Wh", p.fullWh, p.designWh);
        snprintf(val[3], sizeof(val[3]), "%lu cyc | %.2f V", (unsigned long)p.cycleCount, p.voltageV);
    }
    else
    {
        strcpy_s(val[0], sizeof(val[0]), p.acOnline ? "AC Desktop" : "Unknown");
        strcpy_s(val[1], sizeof(val[1]), "No Battery");
        strcpy_s(val[2], sizeof(val[2]), "N/A");
        strcpy_s(val[3], sizeof(val[3]), "N/A");
    }

    for (i = 0; i < 4; i++)
    {
        RECT card = {20 + i * (cw + 12), 102, 20 + i * (cw + 12) + cw, 178};
        RECT r1 = {card.left + 12, card.top + 10, card.right - 12, card.top + 28};
        RECT r2 = {card.left + 12, card.top + 32, card.right - 12, card.bottom - 10};
        UiDrawElevatedCard(dc, card, 10, g_ui.bgCard, g_ui.border, 1);
        SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textSecondary);
        DrawTextA(dc, lbl[i], -1, &r1, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        SelectObject(dc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, acc[i]);
        DrawTextA(dc, val[i], -1, &r2, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }

    /* Live Wattage Curve */
    {
        RECT gCard = {20, 190, rc.right - 20, 326};
        RECT hdr = {gCard.left + 14, gCard.top + 8, gCard.right - 14, gCard.top + 26};
        RECT plot = {gCard.left + 44, gCard.top + 32, gCard.right - 16, gCard.bottom - 14};
        double maxW = 15.0;
        UiDrawElevatedCard(dc, gCard, 10, g_ui.bgCard, g_ui.border, 1);
        SelectObject(dc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textPrimary);
        DrawTextA(dc, "Live Battery Power Draw / Charge Curve (Watts)", -1, &hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

        GpEnsureLock();
        EnterCriticalSection(&g_gpLock);
        wn = g_pwrWattCount;
        for (i = 0; i < wn; i++)
            wRing[i] = g_pwrWattRing[(g_pwrWattPos - wn + i + GP_WATT_RING) % GP_WATT_RING];
        LeaveCriticalSection(&g_gpLock);

        for (i = 0; i < wn; i++)
            if (wRing[i] > maxW) maxW = wRing[i] * 1.15;

        if (wn >= 2 && p.hasBattery)
        {
            HPEN pen = CreatePen(PS_SOLID, 2, RGB(245, 158, 11));
            HPEN op = (HPEN)SelectObject(dc, pen);
            int pw = plot.right - plot.left, ph = plot.bottom - plot.top;
            for (i = 0; i < wn; i++)
            {
                int x = plot.left + (i * pw) / (wn - 1);
                int y = plot.bottom - (int)((wRing[i] / maxW) * ph);
                if (i == 0) MoveToEx(dc, x, y, NULL);
                else LineTo(dc, x, y);
            }
            SelectObject(dc, op);
            DeleteObject(pen);
        }
        else
        {
            SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, p.hasBattery ? "Collecting battery wattage samples..." : "Desktop / No ACPI Battery detected - Use Wake & Power Requests below.",
                      -1, &plot, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }
    }
}

static void GpPaintAudioTab(HDC dc, RECT rc)
{
    int i, y = 196;
    /* Top card: HID Mouse Polling Rate */
    {
        RECT hidCard = {20, 102, rc.right - 20, 178};
        char txt[160];
        RECT r1 = {hidCard.left + 16, hidCard.top + 10, hidCard.right - 16, hidCard.top + 30};
        RECT r2 = {hidCard.left + 16, hidCard.top + 36, hidCard.right - 16, hidCard.bottom - 10};
        UiDrawElevatedCard(dc, hidCard, 10, g_ui.bgCard, g_ui.border, 1);
        SelectObject(dc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.accent);
        DrawTextA(dc, "HID Mouse Polling Rate Tester (Move mouse rapidly anywhere to measure)", -1, &r1, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        snprintf(txt, sizeof(txt), "Current: %d Hz   |   Peak: %d Hz   |   Interval: %s",
                 g_hidCurrentHz, g_hidPeakHz,
                 g_hidCurrentHz > 0 ? (g_hidCurrentHz >= 900 ? "~1.0 ms (1000Hz Gaming)" : g_hidCurrentHz >= 450 ? "~2.0 ms (500Hz)" : "~4-8 ms (Standard)") : "Move mouse...");
        SelectObject(dc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textPrimary);
        DrawTextA(dc, txt, -1, &r2, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }

    /* WASAPI Audio Sessions VU Radar */
    {
        RECT aCard = {20, 190, rc.right - 20, rc.bottom - 20};
        RECT hdr = {aCard.left + 16, aCard.top + 10, aCard.right - 16, aCard.top + 32};
        UiDrawElevatedCard(dc, aCard, 10, g_ui.bgCard, g_ui.border, 1);
        SelectObject(dc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textPrimary);
        DrawTextA(dc, "WASAPI Audio Activity Radar (Live Per-Process VU Peak Meter)", -1, &hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

        y = aCard.top + 42;
        if (g_audCount == 0)
        {
            RECT em = {aCard.left + 16, y, aCard.right - 16, y + 30};
            SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, "No active WASAPI audio sessions detected on the default playback device.", -1, &em, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
        else
        {
            for (i = 0; i < g_audCount && y + 32 < aCard.bottom - 10; i++)
            {
                const AudioSessionItem *it = &g_audItems[i];
                char nm[96], dbTxt[32];
                RECT rNm = {aCard.left + 16, y, aCard.left + 260, y + 24};
                RECT rTrk = {aCard.left + 270, y + 5, aCard.right - 110, y + 19};
                RECT rFill = rTrk;
                RECT rDb = {aCard.right - 102, y, aCard.right - 16, y + 24};
                COLORREF barCol = (it->peak > 0.85f) ? RGB(239, 68, 68) : (it->peak > 0.5f ? RGB(245, 158, 11) : RGB(16, 185, 129));
                float p = it->peak;
                if (p < 0.0f) p = 0.0f;
                if (p > 1.0f) p = 1.0f;

                snprintf(nm, sizeof(nm), "%s (PID %lu)%s", it->procName, (unsigned long)it->pid,
                         it->state == 1 ? " [ACTIVE]" : "");
                SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, it->state == 1 ? g_ui.textPrimary : g_ui.textSecondary);
                DrawTextA(dc, nm, -1, &rNm, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

                UiDrawRoundedRect(dc, rTrk, 4, g_ui.bgWindow, g_ui.border, 1);
                rFill.right = rTrk.left + (int)((rTrk.right - rTrk.left) * p);
                if (rFill.right > rTrk.left + 2)
                    UiDrawRoundedRect(dc, rFill, 4, barCol, barCol, 0);

                if (it->peak > 0.0005f)
                    snprintf(dbTxt, sizeof(dbTxt), "%.1f dB", it->db);
                else
                    strcpy_s(dbTxt, sizeof(dbTxt), "-inf dB");
                SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, dbTxt, -1, &rDb, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
                y += 30;
            }
        }
    }
}

static LRESULT CALLBACK GamingPowerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandle(NULL);
        RAWINPUTDEVICE rid;

        g_hGpTabBtn[0] = CreateWindowExA(0, "BUTTON", "FPS & Frame-Time (ETW)",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         20, 52, 185, 32, hwnd, (HMENU)(UINT_PTR)IDC_GP_TAB_FPS, hi, NULL);
        g_hGpTabBtn[1] = CreateWindowExA(0, "BUTTON", "Power & Battery Lab",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         213, 52, 165, 32, hwnd, (HMENU)(UINT_PTR)IDC_GP_TAB_POWER, hi, NULL);
        g_hGpTabBtn[2] = CreateWindowExA(0, "BUTTON", "Audio Radar & HID Hz",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         386, 52, 175, 32, hwnd, (HMENU)(UINT_PTR)IDC_GP_TAB_AUDIO, hi, NULL);

        g_hGpFpsToggle = CreateWindowExA(0, "BUTTON", "Start ETW FPS",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         580, 52, 130, 32, hwnd, (HMENU)(UINT_PTR)IDC_GP_FPS_TOGGLE, hi, NULL);
        g_hGpFpsExport = CreateWindowExA(0, "BUTTON", "Export CSV",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         718, 52, 100, 32, hwnd, (HMENU)(UINT_PTR)IDC_GP_FPS_EXPORT, hi, NULL);

        g_hGpPwrWake = CreateWindowExA(0, "BUTTON", "Inspect Wake & Power Requests",
                                       WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                       580, 52, 238, 32, hwnd, (HMENU)(UINT_PTR)IDC_GP_PWR_WAKE, hi, NULL);
        g_hGpWakeEdit = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", g_pwrWakeText,
                                        WS_CHILD | ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_HSCROLL,
                                        20, 340, 820, 200, hwnd, NULL, hi, NULL);
        if (g_hGpWakeEdit && hFontMonitor)
            SendMessageA(g_hGpWakeEdit, WM_SETFONT, (WPARAM)hFontMonitor, TRUE);

        g_hGpAudRefresh = CreateWindowExA(0, "BUTTON", "Reset Peak Hz",
                                          WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                          580, 52, 130, 32, hwnd, (HMENU)(UINT_PTR)IDC_GP_AUD_REFRESH, hi, NULL);

        UiEnableHoverButton(g_hGpTabBtn[0]);
        UiEnableHoverButton(g_hGpTabBtn[1]);
        UiEnableHoverButton(g_hGpTabBtn[2]);
        UiEnableHoverButton(g_hGpFpsToggle);
        UiEnableHoverButton(g_hGpFpsExport);
        UiEnableHoverButton(g_hGpPwrWake);
        UiEnableHoverButton(g_hGpAudRefresh);

        /* Register Raw Input mouse for HID Polling Rate measurement */
        rid.usUsagePage = 0x01;
        rid.usUsage = 0x02; /* Mouse */
        rid.dwFlags = RIDEV_INPUTSINK;
        rid.hwndTarget = hwnd;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));

        g_hidWindowStartMs = GetTickCount64();
        g_hidCountWindow = 0;
        GpPollBatteryIoctl();
        GpPollWasapiAudio();
        GpSyncTabControls(hwnd);
        SetTimer(hwnd, 1, 200, NULL);
        return 0;
    }
    case WM_INPUT:
    {
        ULONGLONG now = GetTickCount64();
        g_hidCountWindow++;
        if (now - g_hidWindowStartMs >= 500ULL)
        {
            double sec = (double)(now - g_hidWindowStartMs) / 1000.0;
            g_hidCurrentHz = (sec > 0.05) ? (int)((double)g_hidCountWindow / sec) : 0;
            if (g_hidCurrentHz > g_hidPeakHz)
                g_hidPeakHz = g_hidCurrentHz;
            g_hidCountWindow = 0;
            g_hidWindowStartMs = now;
        }
        return 0;
    }
    case WM_TIMER:
    {
        static int s_div = 0;
        s_div++;
        if (g_gpTab == GP_TAB_FPS)
            GpRecomputeFpsStats();
        else if (g_gpTab == GP_TAB_AUDIO)
            GpPollWasapiAudio();
        else if (g_gpTab == GP_TAB_POWER && (s_div % 5) == 0)
            GpPollBatteryIoctl();

        if ((GetTickCount64() - g_hidWindowStartMs) > 1200ULL)
            g_hidCurrentHz = 0;

        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_SIZE:
        GpSyncTabControls(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lp;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int acc = (dis->CtlID == IDC_GP_TAB_FPS && g_gpTab == GP_TAB_FPS) ||
                      (dis->CtlID == IDC_GP_TAB_POWER && g_gpTab == GP_TAB_POWER) ||
                      (dis->CtlID == IDC_GP_TAB_AUDIO && g_gpTab == GP_TAB_AUDIO) ||
                      (dis->CtlID == IDC_GP_FPS_TOGGLE && g_fpsRunning);
            UiDrawToolbarButton(dis, acc);
            return TRUE;
        }
        break;
    }
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC dc;
        HBRUSH br;
        GetClientRect(hwnd, &rc);
        dc = UiBackBufferBegin(&g_gpBB, paint, rc.right, rc.bottom);
        if (!dc) dc = paint;

        br = CreateSolidBrush(g_ui.bgWindow);
        FillRect(dc, &rc, br);
        DeleteObject(br);
        SetBkMode(dc, TRANSPARENT);

        {
            RECT tr = {20, 12, rc.right - 20, 42};
            SelectObject(dc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(dc, g_ui.textPrimary);
            DrawTextA(dc, "WinMon Gaming, Power & Audio Lab", -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        if (g_gpTab == GP_TAB_FPS)
            GpPaintFpsTab(dc, rc);
        else if (g_gpTab == GP_TAB_POWER)
            GpPaintPowerTab(dc, rc);
        else
            GpPaintAudioTab(dc, rc);

        if (dc != paint)
            BitBlt(paint, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wp) == BN_CLICKED)
        {
            switch (LOWORD(wp))
            {
            case IDC_GP_TAB_FPS:
                g_gpTab = GP_TAB_FPS;
                GpSyncTabControls(hwnd);
                return 0;
            case IDC_GP_TAB_POWER:
                g_gpTab = GP_TAB_POWER;
                GpPollBatteryIoctl();
                GpSyncTabControls(hwnd);
                return 0;
            case IDC_GP_TAB_AUDIO:
                g_gpTab = GP_TAB_AUDIO;
                GpPollWasapiAudio();
                GpSyncTabControls(hwnd);
                return 0;
            case IDC_GP_FPS_TOGGLE:
                GamingPower_ToggleFpsMonitor();
                GpSyncTabControls(hwnd);
                return 0;
            case IDC_GP_FPS_EXPORT:
                GpExportFpsCsv(hwnd);
                return 0;
            case IDC_GP_PWR_WAKE:
                SetWindowTextA(g_hGpWakeEdit, "Querying powercfg /requests, /lastwake, /waketimers...");
                GpRefreshWakeInspector();
                SetWindowTextA(g_hGpWakeEdit, g_pwrWakeText);
                return 0;
            case IDC_GP_AUD_REFRESH:
                g_hidPeakHz = 0;
                g_hidCurrentHz = 0;
                GpPollWasapiAudio();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        break;
    case WM_CLOSE:
        KillTimer(hwnd, 1);
        DestroyWindow(hwnd);
        g_hGpWnd = NULL;
        return 0;
    case WM_DESTROY:
        UiBackBufferFree(&g_gpBB);
        g_hGpWnd = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void GamingPower_Init(void)
{
    GpEnsureLock();
    GpPollBatteryIoctl();
}

void GamingPower_Tick(void)
{
    static int s_tickDiv = 0;
    s_tickDiv++;
    if (g_fpsRunning)
        GpRecomputeFpsStats();
    if ((s_tickDiv % 5) == 0)
        GpPollBatteryIoctl();
}

void GamingPower_Open(HWND hwndParent, int initialTab)
{
    static int clsReg = 0;
    if (!clsReg)
    {
        WNDCLASSA wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = GamingPowerWndProc;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = "WinMonGamingPowerLabClass";
        if (RegisterClassA(&wc))
            clsReg = 1;
    }

    if (initialTab >= 0 && initialTab <= 2)
        g_gpTab = initialTab;

    if (g_hGpWnd && IsWindow(g_hGpWnd))
    {
        GpSyncTabControls(g_hGpWnd);
        ShowWindow(g_hGpWnd, SW_SHOW);
        SetForegroundWindow(g_hGpWnd);
        return;
    }

    g_hGpWnd = CreateWindowExA(
        0, "WinMonGamingPowerLabClass",
        "WinMon - Gaming, Power & Audio Lab (Ctrl+Y)",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 880, 600,
        hwndParent, NULL, GetModuleHandle(NULL), NULL);
    if (g_hGpWnd)
        UiApplyWindowFrame(g_hGpWnd);
}

void GamingPower_Cleanup(void)
{
    GpStopFps();
    if (g_hGpWnd && IsWindow(g_hGpWnd))
    {
        DestroyWindow(g_hGpWnd);
        g_hGpWnd = NULL;
    }
    if (g_gpLockReady)
    {
        DeleteCriticalSection(&g_gpLock);
        g_gpLockReady = 0;
    }
}
