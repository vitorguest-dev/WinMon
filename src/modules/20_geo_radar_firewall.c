#include "../winmon.h"


#define TIMER_ID_GEO_ANIM   41
#define GEO_CACHE_MAX       512
#define GEO_NODES_MAX       128
#define GEO_RTT_CACHE_MAX   128
#define FW_BLOCKED_MAX      64
#define GEO_PI              3.14159265358979323846
#define GEO_MIN_LAT         (-58.0)
#define GEO_MAX_LAT         (82.0)

/* ------------------------------------------------------------------------- */
/* 1-Click Windows Firewall Block / Unblock (Process & Remote IP + Sync)     */
/* ------------------------------------------------------------------------- */
static char g_fwBlockedExes[FW_BLOCKED_MAX][64];
static int g_fwBlockedCount = 0;
static char g_fwBlockedIps[FW_BLOCKED_MAX][64];
static int g_fwBlockedIpCount = 0;
static volatile LONG g_fwSyncRunning = 0;
static int g_fwSyncStarted = 0;
static void GeoEnsureLock(void);
static CRITICAL_SECTION g_geoLock;

int FwIsProcessBlocked(const char *exeName)
{
    int i, found = 0;
    if (!exeName || !exeName[0])
        return 0;
    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    for (i = 0; i < g_fwBlockedCount; i++)
    {
        if (_stricmp(g_fwBlockedExes[i], exeName) == 0)
        {
            found = 1;
            break;
        }
    }
    LeaveCriticalSection(&g_geoLock);
    return found;
}

static void FwMarkBlocked(const char *exeName, int blocked)
{
    int i;
    if (!exeName || !exeName[0])
        return;
    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    for (i = 0; i < g_fwBlockedCount; i++)
    {
        if (_stricmp(g_fwBlockedExes[i], exeName) == 0)
        {
            if (!blocked)
            {
                memmove(&g_fwBlockedExes[i], &g_fwBlockedExes[i + 1],
                        (size_t)(g_fwBlockedCount - 1 - i) * sizeof(g_fwBlockedExes[0]));
                g_fwBlockedCount--;
            }
            LeaveCriticalSection(&g_geoLock);
            return;
        }
    }
    if (blocked && g_fwBlockedCount < FW_BLOCKED_MAX)
        strncpy_s(g_fwBlockedExes[g_fwBlockedCount++], sizeof(g_fwBlockedExes[0]), exeName, _TRUNCATE);
    LeaveCriticalSection(&g_geoLock);
}

int FwIsIpBlocked(const char *ip)
{
    int i, found = 0;
    if (!ip || !ip[0])
        return 0;
    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    for (i = 0; i < g_fwBlockedIpCount; i++)
    {
        if (_stricmp(g_fwBlockedIps[i], ip) == 0)
        {
            found = 1;
            break;
        }
    }
    LeaveCriticalSection(&g_geoLock);
    return found;
}

static void FwMarkIpBlocked(const char *ip, int blocked)
{
    int i;
    if (!ip || !ip[0])
        return;
    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    for (i = 0; i < g_fwBlockedIpCount; i++)
    {
        if (_stricmp(g_fwBlockedIps[i], ip) == 0)
        {
            if (!blocked)
            {
                memmove(&g_fwBlockedIps[i], &g_fwBlockedIps[i + 1],
                        (size_t)(g_fwBlockedIpCount - 1 - i) * sizeof(g_fwBlockedIps[0]));
                g_fwBlockedIpCount--;
            }
            LeaveCriticalSection(&g_geoLock);
            return;
        }
    }
    if (blocked && g_fwBlockedIpCount < FW_BLOCKED_MAX)
        strncpy_s(g_fwBlockedIps[g_fwBlockedIpCount++], sizeof(g_fwBlockedIps[0]), ip, _TRUNCATE);
    LeaveCriticalSection(&g_geoLock);
}

static int FwIsSafeIp(const char *ip)
{
    const unsigned char *p = (const unsigned char *)ip;
    int len = 0;
    if (!ip || !ip[0])
        return 0;
    while (*p)
    {
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F') ||
              *p == '.' || *p == ':'))
            return 0;
        p++;
        len++;
        if (len > 45)
            return 0;
    }
    return (len >= 3);
}

static int FwIsElevated(void)
{
    HANDLE tok = NULL;
    TOKEN_ELEVATION elev;
    DWORD sz = sizeof(elev);
    int res = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
    {
        if (GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &sz))
            res = elev.TokenIsElevated ? 1 : 0;
        CloseHandle(tok);
    }
    return res;
}

static int FwIsSafePath(const char *path)
{
    const unsigned char *p = (const unsigned char *)path;
    if (!path || !path[0])
        return 0;
    while (*p)
    {
        if (*p < 0x20 || *p == '"' || *p == '\r' || *p == '\n')
            return 0;
        p++;
    }
    return 1;
}

/* Executes netsh.exe directly from System32 using -f <script> (no cmd.exe shell) */
static int FwRunNetshScript(HWND hwnd, const char *scriptBody)
{
    char tmpDir[MAX_PATH], tmpFile[MAX_PATH], sysDir[MAX_PATH], netshPath[MAX_PATH + 16];
    char params[MAX_PATH + 16];
    SHELLEXECUTEINFOA sei;
    FILE *fp;
    int ok = 0;

    if (!GetTempPathA(sizeof(tmpDir), tmpDir) || !GetTempFileNameA(tmpDir, "wmf", 0, tmpFile))
        return 0;

    fp = fopen(tmpFile, "wb");
    if (!fp)
    {
        DeleteFileA(tmpFile);
        return 0;
    }
    fwrite(scriptBody, 1, strlen(scriptBody), fp);
    fclose(fp);

    if (GetSystemDirectoryA(sysDir, sizeof(sysDir)))
        snprintf(netshPath, sizeof(netshPath), "%s\\netsh.exe", sysDir);
    else
        strncpy_s(netshPath, sizeof(netshPath), "netsh.exe", _TRUNCATE);

    snprintf(params, sizeof(params), "-f \"%s\"", tmpFile);
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = hwnd;
    sei.lpVerb = FwIsElevated() ? "open" : "runas";
    sei.lpFile = netshPath;
    sei.lpParameters = params;
    sei.nShow = SW_HIDE;

    if (ShellExecuteExA(&sei))
    {
        if (sei.hProcess)
        {
            DWORD exitCode = 1;
            WaitForSingleObject(sei.hProcess, 8000);
            GetExitCodeProcess(sei.hProcess, &exitCode);
            CloseHandle(sei.hProcess);
            ok = (exitCode == 0);
        }
        else
            ok = 1;
    }

    DeleteFileA(tmpFile);
    return ok;
}

int FwGetExePath(DWORD pid, const char *exeName, char *outPath, size_t outSz)
{
    HANDLE hp;
    DWORD sz = (DWORD)outSz;
    int i;

    outPath[0] = '\0';
    if (pid > 4)
    {
        hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (hp)
        {
            if (QueryFullProcessImageNameA(hp, 0, outPath, &sz) && outPath[0])
            {
                CloseHandle(hp);
                return 1;
            }
            CloseHandle(hp);
        }
    }

    if (exeName && exeName[0])
    {
        for (i = 0; i < totalListaProcessos; i++)
        {
            if (listaProcessos[i].pid > 4 && _stricmp(listaProcessos[i].exeFile, exeName) == 0)
            {
                sz = (DWORD)outSz;
                hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, listaProcessos[i].pid);
                if (hp)
                {
                    if (QueryFullProcessImageNameA(hp, 0, outPath, &sz) && outPath[0])
                    {
                        CloseHandle(hp);
                        return 1;
                    }
                    CloseHandle(hp);
                }
            }
        }
    }
    return 0;
}

void FwToggleProcessBlock(HWND hwnd, DWORD pid, const char *exeName)
{
    char safeName[64];
    char exePath[MAX_PATH];
    char cmd[1400];
    char msg[512];
    int currentlyBlocked;

    if (!exeName || !exeName[0] || pid <= 4)
    {
        MessageBoxA(hwnd, "Cannot apply firewall rules to this system process.", "WinMon Firewall", MB_OK | MB_ICONWARNING);
        return;
    }

    strncpy_s(safeName, sizeof(safeName), exeName, _TRUNCATE);
    {
        unsigned char *p;
        for (p = (unsigned char *)safeName; *p; p++)
            if (*p < 0x20 || *p == '"' || *p == '&' || *p == '|' || *p == ';' || *p == '\r' || *p == '\n')
                *p = '_';
    }

    currentlyBlocked = FwIsProcessBlocked(safeName);
    if (!currentlyBlocked)
    {
        if (!FwGetExePath(pid, safeName, exePath, sizeof(exePath)) || !FwIsSafePath(exePath))
        {
            MessageBoxA(hwnd, "Could not resolve a valid executable path (may require Administrator privileges).",
                        "WinMon Firewall", MB_OK | MB_ICONWARNING);
            return;
        }
        snprintf(msg, sizeof(msg),
                 "Block all inbound & outbound internet traffic for:\n\n%s\n(%s)\n\nProceed?",
                 safeName, exePath);
        if (MessageBoxA(hwnd, msg, "WinMon - 1-Click Firewall", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;

        snprintf(cmd, sizeof(cmd),
                 "advfirewall firewall delete rule name=\"WinMon Block: %s\"\r\n"
                 "advfirewall firewall add rule name=\"WinMon Block: %s\" dir=out action=block program=\"%s\" enable=yes\r\n"
                 "advfirewall firewall add rule name=\"WinMon Block: %s\" dir=in action=block program=\"%s\" enable=yes\r\n",
                 safeName, safeName, exePath, safeName, exePath);

        if (FwRunNetshScript(hwnd, cmd))
        {
            FwMarkBlocked(safeName, 1);
            snprintf(msg, sizeof(msg), "Blocked %s in Windows Firewall.", safeName);
            TtsAnunciarAcao(msg);
        }
        else
        {
            MessageBoxA(hwnd, "Firewall rule could not be added (UAC cancelled or access denied).",
                        "WinMon Firewall", MB_OK | MB_ICONERROR);
        }
    }
    else
    {
        snprintf(cmd, sizeof(cmd),
                 "advfirewall firewall delete rule name=\"WinMon Block: %s\"\r\n",
                 safeName);
        if (FwRunNetshScript(hwnd, cmd))
        {
            FwMarkBlocked(safeName, 0);
            snprintf(msg, sizeof(msg), "Unblocked %s in Windows Firewall.", safeName);
            TtsAnunciarAcao(msg);
        }
        else
        {
            MessageBoxA(hwnd, "Could not remove firewall rule (UAC cancelled or access denied).",
                        "WinMon Firewall", MB_OK | MB_ICONERROR);
        }
    }
}

void FwToggleIpBlock(HWND hwnd, const char *ip)
{
    char cmd[1024];
    char msg[384];
    int currentlyBlocked;

    if (!FwIsSafeIp(ip))
    {
        MessageBoxA(hwnd, "Invalid remote IP address for firewall rule.", "WinMon Firewall", MB_OK | MB_ICONWARNING);
        return;
    }

    currentlyBlocked = FwIsIpBlocked(ip);
    if (!currentlyBlocked)
    {
        snprintf(msg, sizeof(msg),
                 "Block all inbound & outbound traffic to/from remote IP:\n\n%s\n\nProceed?",
                 ip);
        if (MessageBoxA(hwnd, msg, "WinMon - IP Firewall Block", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;

        snprintf(cmd, sizeof(cmd),
                 "advfirewall firewall delete rule name=\"WinMon IP Block: %s\"\r\n"
                 "advfirewall firewall add rule name=\"WinMon IP Block: %s\" dir=out action=block remoteip=%s enable=yes\r\n"
                 "advfirewall firewall add rule name=\"WinMon IP Block: %s\" dir=in action=block remoteip=%s enable=yes\r\n",
                 ip, ip, ip, ip, ip);

        if (FwRunNetshScript(hwnd, cmd))
        {
            FwMarkIpBlocked(ip, 1);
            snprintf(msg, sizeof(msg), "Blocked IP %s in Windows Firewall.", ip);
            TtsAnunciarAcao(msg);
        }
        else
        {
            MessageBoxA(hwnd, "IP firewall rule could not be added (UAC cancelled or access denied).",
                        "WinMon Firewall", MB_OK | MB_ICONERROR);
        }
    }
    else
    {
        snprintf(cmd, sizeof(cmd),
                 "advfirewall firewall delete rule name=\"WinMon IP Block: %s\"\r\n",
                 ip);
        if (FwRunNetshScript(hwnd, cmd))
        {
            FwMarkIpBlocked(ip, 0);
            snprintf(msg, sizeof(msg), "Unblocked IP %s in Windows Firewall.", ip);
            TtsAnunciarAcao(msg);
        }
        else
        {
            MessageBoxA(hwnd, "Could not remove IP firewall rule (UAC cancelled or access denied).",
                        "WinMon Firewall", MB_OK | MB_ICONERROR);
        }
    }
}

/* Reads existing WinMon firewall rules on startup so blocked state persists across restarts */
static DWORD WINAPI FwLoadRulesThread(LPVOID param)
{
    SECURITY_ATTRIBUTES sa;
    HANDLE hRead = NULL, hWrite = NULL;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char sysDir[MAX_PATH], cmdLine[MAX_PATH + 96];
    char buf[4096], line[512];
    size_t lineLen = 0;
    DWORD bytesRead = 0;
    (void)param;

    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0))
    {
        InterlockedExchange(&g_fwSyncRunning, 0);
        return 0;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    if (GetSystemDirectoryA(sysDir, sizeof(sysDir)))
        snprintf(cmdLine, sizeof(cmdLine), "\"%s\\netsh.exe\" advfirewall firewall show rule name=all", sysDir);
    else
        strncpy_s(cmdLine, sizeof(cmdLine), "netsh.exe advfirewall firewall show rule name=all", _TRUNCATE);

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));

    if (CreateProcessA(NULL, cmdLine, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        CloseHandle(hWrite);
        hWrite = NULL;

        while (ReadFile(hRead, buf, sizeof(buf), &bytesRead, NULL) && bytesRead > 0)
        {
            DWORD k;
            for (k = 0; k < bytesRead; k++)
            {
                char ch = buf[k];
                if (ch == '\r' || ch == '\n')
                {
                    if (lineLen > 0)
                    {
                        const char *p;
                        line[lineLen] = '\0';
                        if ((p = strstr(line, "WinMon IP Block: ")) != NULL)
                        {
                            char val[64];
                            size_t n;
                            p += 17;
                            strncpy_s(val, sizeof(val), p, _TRUNCATE);
                            n = strlen(val);
                            while (n > 0 && (val[n - 1] == ' ' || val[n - 1] == '\t')) val[--n] = '\0';
                            if (FwIsSafeIp(val))
                                FwMarkIpBlocked(val, 1);
                        }
                        else if ((p = strstr(line, "WinMon Block: ")) != NULL)
                        {
                            char val[64];
                            size_t n;
                            p += 14;
                            strncpy_s(val, sizeof(val), p, _TRUNCATE);
                            n = strlen(val);
                            while (n > 0 && (val[n - 1] == ' ' || val[n - 1] == '\t')) val[--n] = '\0';
                            if (val[0])
                                FwMarkBlocked(val, 1);
                        }
                        lineLen = 0;
                    }
                }
                else if (lineLen + 1 < sizeof(line))
                {
                    line[lineLen++] = ch;
                }
            }
        }
        WaitForSingleObject(pi.hProcess, 2000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    if (hWrite) CloseHandle(hWrite);
    if (hRead) CloseHandle(hRead);
    InterlockedExchange(&g_fwSyncRunning, 0);
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel) && g_geoMapMode)
        InvalidateRect(hGeoRadarPanel, NULL, FALSE);
    return 0;
}

static void FwSyncExistingRulesAsync(void)
{
    HANDLE th;
    if (g_fwSyncStarted)
        return;
    g_fwSyncStarted = 1;
    if (InterlockedCompareExchange(&g_fwSyncRunning, 1, 0) != 0)
        return;
    th = CreateThread(NULL, 0, FwLoadRulesThread, NULL, 0, NULL);
    if (th)
        CloseHandle(th);
    else
        InterlockedExchange(&g_fwSyncRunning, 0);
}

/* ------------------------------------------------------------------------- */
/* GeoIP Cache, Async Batch Resolver & Async ICMP Ping RTT                   */
/* ------------------------------------------------------------------------- */
typedef struct
{
    char ip[64];
    double lat;
    double lon;
    char country[40];
    char cc[8];
    char city[40];
    char isp[56];
    char org[56];
    char asn[48];
    int isProxy;
    int isHosting;
    long long updatedAt;
    int state; /* 0 = pending, 1 = resolved, -1 = failed */
} GeoCacheEntry;

typedef struct
{
    char ip[64];
    int rttMs; /* -2 = pinging, -1 = timeout/error, >=0 = ms */
} GeoRttEntry;

typedef struct
{
    char ip[64];
    char proc[64];
    DWORD pid;
    char remoto[72];
    char proto[8];
    char ports[48];
    int highRisk;
    int blocked;
    int ipBlocked;
    int isProxy;
    int isHosting;
    double lat;
    double lon;
    char country[40];
    char cc[8];
    char city[40];
    char isp[56];
    char org[56];
    char asn[48];
    int connCount;
    int distKm;
    int rttMs; /* -3 = unmeasured, -2 = pinging, -1 = timeout, >=0 = ms */
    double kbps;
    int anchorX;
    int anchorY;
    int screenX;
    int screenY;
    int spiderfied;
    int visible;
} GeoMapNode;

typedef struct
{
    char cc[8];
    char country[40];
    int nodeCount;
    int connTotal;
    int riskCount;
    double sumLat;
    double sumLon;
    RECT barRc;
} GeoCountryStat;

enum
{
    GEO_FILTER_ALL = 0,
    GEO_FILTER_RISK = 1,
    GEO_FILTER_BLOCKED = 2
};

enum
{
    GEO_SORT_CONNS = 0,
    GEO_SORT_KBPS  = 1,
    GEO_SORT_RTT   = 2,
    GEO_SORT_RISK  = 3
};

HWND hBtnGeoToggle = NULL;
HWND hGeoRadarPanel = NULL;
int g_geoMapMode = 0;

static int g_geoLockReady = 0;
static GeoCacheEntry g_geoCache[GEO_CACHE_MAX];
static int g_geoCacheCount = 0;
static volatile LONG g_geoWorkerRunning = 0;
static volatile LONG g_geoClosing = 0;
static int g_geoDiskLoaded = 0;
static long long g_geoHomeUpdatedAt = 0;

static GeoRttEntry g_geoRttCache[GEO_RTT_CACHE_MAX];
static int g_geoRttCount = 0;
static volatile LONG g_geoPingThreads = 0;
static volatile LONG g_geoPingAllRunning = 0;

static int g_geoHomeReady = 0;
static double g_geoHomeLat = 38.72;
static double g_geoHomeLon = -9.14;
static char g_geoHomeLabel[64] = "Local PC";

static GeoMapNode g_geoNodes[GEO_NODES_MAX];
static int g_geoNodeCount = 0;
static int g_geoHoverIdx = -1;
static int g_geoSelectIdx = -1;
static float g_geoAnimPhase = 0.0f;

/* Interactive camera, filters, layers & side drawer state */
static int g_geoMode3D = 1;
static double g_geoZoom = 1.0;
static double g_geoCenterLon = -10.0;
static double g_geoCenterLat = 26.0;
static int g_geoDragging = 0;
static int g_geoDraggedMoved = 0;
static POINT g_geoDragStart = {0, 0};
static double g_geoDragStartLon = 0.0;
static double g_geoDragStartLat = 26.0;
static int g_geoMouseInside = 0;
static POINT g_geoMousePos = {0, 0};
static double g_geoCursorLat = 0.0;
static double g_geoCursorLon = 0.0;
static int g_geoCursorInMap = 0;
static int g_geoHoverCountryIdx = -1;
static int g_geoHoverServerIdx = -1;
static int g_geoHoverSatIdx = -1;
static int g_geoHoverHopIdx = -1;

/* Cached static base-map bitmap so 25 FPS animation stays ultra-fast */
static UiBackBuffer g_geoBaseBB = {0};
static int g_geoBaseValid = 0;
static int g_geoBaseW = 0;
static int g_geoBaseH = 0;
static double g_geoBaseZoom = 0.0;
static double g_geoBaseCLon = 0.0;
static double g_geoBaseCLat = 0.0;
static int g_geoBaseDark = -1;
static int g_geoBaseNight = -1;
static int g_geoBaseMode3D = -1;
static int g_geoBaseCables = -1;
static int g_geoBaseHoverC = -2;
static char g_geoBaseFilterC[8] = "";
static unsigned int g_geoBaseActiveHash = 0;
static int g_geoBaseUtcMin = -1;
static POINT g_geoPolyPts[2048];

static int g_geoFilterMode = GEO_FILTER_ALL;
static char g_geoFilterCountry[8] = "";
static int g_geoShowArcs = 1;
static int g_geoShowServers = 1;
static int g_geoShowSats = 1;
static int g_geoShowCables = 1;
static int g_geoShowLabels = 0;
static int g_geoShowHeat = 0;
static int g_geoShowNight = 1;
static int g_geoShowRings = 0;
static int g_geoShowPanel = 1;
static int g_geoPanelScroll = 0;
static int g_geoSortMode = GEO_SORT_CONNS;
static int g_geoHoverHitHand = 0;
static char *g_geoMapJsonCache = NULL;
static size_t g_geoMapJsonLen = 0;

/* Asynchronous multi-hop traceroute state (for showing exact connection path) */
#define GEO_TRACE_MAX_HOPS 20
typedef struct
{
    int ttl;
    char ip[64];
    int rttMs;
    int geoState; /* 0 = pending, 1 = resolved, -1 = private/failed */
    double lat;
    double lon;
    char city[40];
    char country[40];
    char cc[8];
    char isp[56];
    int screenX;
    int screenY;
    int visible;
} GeoTraceHop;

static char g_geoTraceIp[64] = "";
static GeoTraceHop g_geoTraceHops[GEO_TRACE_MAX_HOPS];
static int g_geoTraceHopCount = 0;
static volatile LONG g_geoTraceGen = 0;
static volatile LONG g_geoTraceRunning = 0;
static int g_geoTraceDone = 0;

/* Cached screen positions for interactive hover on servers & satellites */
static POINT g_geoServerPts[64];
static unsigned char g_geoServerVis[64];
static POINT g_geoSatPts[32];
static unsigned char g_geoSatVis[32];
static double g_geoSatLat[32];
static double g_geoSatLon[32];

/* Cached UI hit-test rectangles (updated on paint) */
static RECT g_geoMapRc = {0, 0, 0, 0};
static RECT g_geoMiniMapRc = {0, 0, 0, 0};
static RECT g_geoPanelRc = {0, 0, 0, 0};
static RECT g_geoBtnZoomIn = {0, 0, 0, 0};
static RECT g_geoBtnZoomOut = {0, 0, 0, 0};
static RECT g_geoBtnFit = {0, 0, 0, 0};
static RECT g_geoBtnReset = {0, 0, 0, 0};

static RECT g_geoTog3D = {0, 0, 0, 0};
static RECT g_geoChipAll = {0, 0, 0, 0};
static RECT g_geoChipRisk = {0, 0, 0, 0};
static RECT g_geoChipBlocked = {0, 0, 0, 0};
static RECT g_geoChipCountry = {0, 0, 0, 0};

static RECT g_geoTogArcs = {0, 0, 0, 0};
static RECT g_geoTogServers = {0, 0, 0, 0};
static RECT g_geoTogSats = {0, 0, 0, 0};
static RECT g_geoTogCables = {0, 0, 0, 0};
static RECT g_geoTogLabels = {0, 0, 0, 0};
static RECT g_geoTogHeat = {0, 0, 0, 0};
static RECT g_geoTogNight = {0, 0, 0, 0};
static RECT g_geoTogRings = {0, 0, 0, 0};
static RECT g_geoTogPanel = {0, 0, 0, 0};

static RECT g_geoBtnBlockRc = {0, 0, 0, 0};
static RECT g_geoBtnBlockIpRc = {0, 0, 0, 0};
static RECT g_geoBtnInspectRc = {0, 0, 0, 0};
static RECT g_geoBtnTraceRc = {0, 0, 0, 0};
static RECT g_geoBtnPingRc = {0, 0, 0, 0};
static RECT g_geoBtnFilterRc = {0, 0, 0, 0};
static RECT g_geoBtnKillRc = {0, 0, 0, 0};
static RECT g_geoBtnClearRc = {0, 0, 0, 0};

static RECT g_geoBtnPingAllRc = {0, 0, 0, 0};
static RECT g_geoSortConnsRc = {0, 0, 0, 0};
static RECT g_geoSortKbpsRc = {0, 0, 0, 0};
static RECT g_geoSortRttRc = {0, 0, 0, 0};
static RECT g_geoSortRiskRc = {0, 0, 0, 0};

static GeoCountryStat g_geoCountries[16];
static int g_geoCountryCount = 0;
static RECT g_geoListRowRc[GEO_NODES_MAX];
static int g_geoListRowNodeIdx[GEO_NODES_MAX];
static int g_geoListRowCount = 0;

static void GeoEnsureLock(void)
{
    if (!g_geoLockReady)
    {
        InitializeCriticalSection(&g_geoLock);
        g_geoLockReady = 1;
    }
}

static int GeoIsPrivateIp(const char *ip)
{
    if (!ip || !ip[0] || strcmp(ip, "*") == 0)
        return 1;
    if (strncmp(ip, "127.", 4) == 0 || strncmp(ip, "10.", 3) == 0 ||
        strncmp(ip, "192.168.", 8) == 0 || strncmp(ip, "169.254.", 8) == 0 ||
        strncmp(ip, "0.", 2) == 0 || strcmp(ip, "::1") == 0 || strcmp(ip, "::") == 0 ||
        strncmp(ip, "fe80:", 5) == 0 || strncmp(ip, "fc", 2) == 0 || strncmp(ip, "fd", 2) == 0)
        return 1;
    if (strncmp(ip, "172.", 4) == 0)
    {
        int second = atoi(ip + 4);
        if (second >= 16 && second <= 31)
            return 1;
    }
    return 0;
}

static int GeoHaversineKm(double lat1, double lon1, double lat2, double lon2)
{
    double r1 = lat1 * GEO_PI / 180.0;
    double r2 = lat2 * GEO_PI / 180.0;
    double dlat = (lat2 - lat1) * GEO_PI / 180.0;
    double dlon = (lon2 - lon1) * GEO_PI / 180.0;
    double s1 = sin(dlat * 0.5);
    double s2 = sin(dlon * 0.5);
    double a = s1 * s1 + cos(r1) * cos(r2) * s2 * s2;
    double c;
    if (a < 0.0) a = 0.0;
    if (a > 1.0) a = 1.0;
    c = 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
    return (int)(6371.0 * c + 0.5);
}

static int GeoRttLookup(const char *ip)
{
    int i, res = -3;
    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    for (i = 0; i < g_geoRttCount; i++)
    {
        if (strcmp(g_geoRttCache[i].ip, ip) == 0)
        {
            res = g_geoRttCache[i].rttMs;
            break;
        }
    }
    LeaveCriticalSection(&g_geoLock);
    return res;
}

static DWORD WINAPI GeoPingThread(LPVOID param)
{
    char *ipCopy = (char *)param;
    struct in_addr addr;
    int rtt = -1;
    int i;

    if (ipCopy && InetPtonA(AF_INET, ipCopy, &addr) == 1)
    {
        HANDLE hIcmp = IcmpCreateFile();
        if (hIcmp != INVALID_HANDLE_VALUE)
        {
            char sendData[16] = "WinMonGeoPing!";
            BYTE replyBuf[sizeof(ICMP_ECHO_REPLY) + 64];
            DWORD ret = IcmpSendEcho(hIcmp, addr.S_un.S_addr, sendData, sizeof(sendData),
                                     NULL, replyBuf, sizeof(replyBuf), 1200);
            if (ret > 0)
            {
                const ICMP_ECHO_REPLY *rep = (const ICMP_ECHO_REPLY *)replyBuf;
                if (rep->Status == IP_SUCCESS)
                    rtt = (int)rep->RoundTripTime;
            }
            IcmpCloseHandle(hIcmp);
        }
    }

    if (ipCopy)
    {
        GeoEnsureLock();
        EnterCriticalSection(&g_geoLock);
        for (i = 0; i < g_geoRttCount; i++)
        {
            if (strcmp(g_geoRttCache[i].ip, ipCopy) == 0)
            {
                g_geoRttCache[i].rttMs = rtt;
                break;
            }
        }
        LeaveCriticalSection(&g_geoLock);

        for (i = 0; i < g_geoNodeCount; i++)
        {
            if (strcmp(g_geoNodes[i].ip, ipCopy) == 0)
                g_geoNodes[i].rttMs = rtt;
        }
        free(ipCopy);
    }

    InterlockedDecrement(&g_geoPingThreads);
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel) && g_geoMapMode)
        InvalidateRect(hGeoRadarPanel, NULL, FALSE);
    return 0;
}

static void GeoTriggerPing(const char *ip, int forceRefresh)
{
    int i, slot = -1;
    char *ipCopy;
    HANDLE th;

    if (!ip || !ip[0] || strchr(ip, ':') != NULL)
        return; /* ICMPv4 ping only */

    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    for (i = 0; i < g_geoRttCount; i++)
    {
        if (strcmp(g_geoRttCache[i].ip, ip) == 0)
        {
            slot = i;
            break;
        }
    }
    if (slot >= 0)
    {
        if (!forceRefresh && g_geoRttCache[slot].rttMs != -3)
        {
            LeaveCriticalSection(&g_geoLock);
            return;
        }
        if (g_geoRttCache[slot].rttMs == -2)
        {
            LeaveCriticalSection(&g_geoLock);
            return;
        }
        g_geoRttCache[slot].rttMs = -2;
    }
    else
    {
        if (g_geoRttCount < GEO_RTT_CACHE_MAX)
            slot = g_geoRttCount++;
        else
            slot = 0;
        strncpy_s(g_geoRttCache[slot].ip, sizeof(g_geoRttCache[slot].ip), ip, _TRUNCATE);
        g_geoRttCache[slot].rttMs = -2;
    }
    LeaveCriticalSection(&g_geoLock);

    for (i = 0; i < g_geoNodeCount; i++)
        if (strcmp(g_geoNodes[i].ip, ip) == 0)
            g_geoNodes[i].rttMs = -2;

    ipCopy = (char *)malloc(64);
    if (!ipCopy)
        return;
    strncpy_s(ipCopy, 64, ip, _TRUNCATE);
    InterlockedIncrement(&g_geoPingThreads);
    th = CreateThread(NULL, 0, GeoPingThread, ipCopy, 0, NULL);
    if (th)
        CloseHandle(th);
    else
    {
        InterlockedDecrement(&g_geoPingThreads);
        free(ipCopy);
    }
}

static int GeoJsonExtractStr(const char *obj, const char *key, char *out, size_t outSz)
{
    char pat[48];
    const char *p, *q;
    size_t i = 0;

    out[0] = '\0';
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    p = strstr(obj, pat);
    if (!p)
        return 0;
    p += strlen(pat);
    q = p;
    while (*q && *q != '"' && i + 1 < outSz)
    {
        if (*q == '\\' && q[1])
            q++;
        out[i++] = *q++;
    }
    out[i] = '\0';
    return 1;
}

static int GeoJsonExtractDouble(const char *obj, const char *key, double *outVal)
{
    char pat[48];
    const char *p;

    snprintf(pat, sizeof(pat), "\"%s\":", key);
    p = strstr(obj, pat);
    if (!p)
        return 0;
    p += strlen(pat);
    while (*p == ' ')
        p++;
    if (!(*p == '-' || (*p >= '0' && *p <= '9')))
        return 0;
    *outVal = strtod(p, NULL);
    return 1;
}

static int GeoJsonExtractBool(const char *obj, const char *key, int *outVal)
{
    char pat[48];
    const char *p;

    snprintf(pat, sizeof(pat), "\"%s\":", key);
    p = strstr(obj, pat);
    if (!p)
        return 0;
    p += strlen(pat);
    while (*p == ' ')
        p++;
    if (strncmp(p, "true", 4) == 0)
    {
        *outVal = 1;
        return 1;
    }
    if (strncmp(p, "false", 5) == 0)
    {
        *outVal = 0;
        return 1;
    }
    return 0;
}

static long long GeoNowUnixSec(void)
{
    FILETIME ft;
    ULARGE_INTEGER ui;
    GetSystemTimeAsFileTime(&ft);
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    return (long long)((ui.QuadPart - 116444736000000000ULL) / 10000000ULL);
}

static int GeoGetCacheFilePath(char *out, size_t outSz)
{
    char baseDir[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", baseDir, (DWORD)sizeof(baseDir));
    if (n > 0 && n < MAX_PATH - 40)
    {
        char appDir[MAX_PATH];
        snprintf(appDir, sizeof(appDir), "%.219s\\WinMon", baseDir);
        CreateDirectoryA(appDir, NULL);
        snprintf(out, outSz, "%.228s\\geoip_cache.tsv", appDir);
        return 1;
    }
    n = GetTempPathA((DWORD)sizeof(baseDir), baseDir);
    if (n > 0 && n < MAX_PATH - 32)
    {
        snprintf(out, outSz, "%.228swinmon_geoip_cache.tsv", baseDir);
        return 1;
    }
    out[0] = '\0';
    return 0;
}

static void GeoSanitizeTsv(const char *src, char *dst, size_t dstSz)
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

static void GeoCacheLoadFromDisk(void)
{
    char path[MAX_PATH];
    FILE *fp;
    char line[1024];
    long long nowSec = GeoNowUnixSec();
    const long long kEntryTtlSec = 7LL * 86400LL;
    const long long kHomeTtlSec  = 86400LL;

    if (g_geoDiskLoaded)
        return;
    g_geoDiskLoaded = 1;

    if (!GeoGetCacheFilePath(path, sizeof(path)))
        return;
    fp = fopen(path, "rb");
    if (!fp)
        return;

    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    while (fgets(line, sizeof(line), fp) != NULL)
    {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n'))
            line[--len] = '\0';
        if (len == 0 || line[0] == '#')
            continue;

        if (strncmp(line, "HOME\t", 5) == 0)
        {
            char *f[6] = {0};
            int nf = 0;
            char *p = line;
            while (nf < 6 && p)
            {
                f[nf++] = p;
                p = strchr(p, '\t');
                if (p) *p++ = '\0';
            }
            if (nf >= 5)
            {
                long long ts = _strtoi64(f[4], NULL, 10);
                if (ts > 0 && (nowSec - ts) <= kHomeTtlSec && (nowSec - ts) >= -3600)
                {
                    g_geoHomeLat = strtod(f[1], NULL);
                    g_geoHomeLon = strtod(f[2], NULL);
                    strncpy_s(g_geoHomeLabel, sizeof(g_geoHomeLabel), f[3], _TRUNCATE);
                    g_geoHomeUpdatedAt = ts;
                    g_geoHomeReady = 1;
                }
            }
        }
        else if (strncmp(line, "IP\t", 3) == 0 && g_geoCacheCount < GEO_CACHE_MAX)
        {
            char *f[14] = {0};
            int nf = 0;
            char *p = line;
            while (nf < 14 && p)
            {
                f[nf++] = p;
                p = strchr(p, '\t');
                if (p) *p++ = '\0';
            }
            if (nf >= 13)
            {
                long long ts = _strtoi64(f[12], NULL, 10);
                if (ts > 0 && (nowSec - ts) <= kEntryTtlSec && (nowSec - ts) >= -3600 && f[1][0])
                {
                    int k, dup = 0;
                    for (k = 0; k < g_geoCacheCount; k++)
                    {
                        if (strcmp(g_geoCache[k].ip, f[1]) == 0) { dup = 1; break; }
                    }
                    if (!dup)
                    {
                        GeoCacheEntry *ce = &g_geoCache[g_geoCacheCount++];
                        ZeroMemory(ce, sizeof(*ce));
                        strncpy_s(ce->ip, sizeof(ce->ip), f[1], _TRUNCATE);
                        ce->lat = strtod(f[2], NULL);
                        ce->lon = strtod(f[3], NULL);
                        strncpy_s(ce->cc, sizeof(ce->cc), f[4], _TRUNCATE);
                        strncpy_s(ce->country, sizeof(ce->country), f[5], _TRUNCATE);
                        strncpy_s(ce->city, sizeof(ce->city), f[6], _TRUNCATE);
                        strncpy_s(ce->isp, sizeof(ce->isp), f[7], _TRUNCATE);
                        strncpy_s(ce->org, sizeof(ce->org), f[8], _TRUNCATE);
                        strncpy_s(ce->asn, sizeof(ce->asn), f[9], _TRUNCATE);
                        ce->isProxy = atoi(f[10]) ? 1 : 0;
                        ce->isHosting = atoi(f[11]) ? 1 : 0;
                        ce->updatedAt = ts;
                        ce->state = 1;
                    }
                }
            }
        }
    }
    LeaveCriticalSection(&g_geoLock);
    fclose(fp);
}

static void GeoCacheSaveToDisk(void)
{
    char path[MAX_PATH], tmpPath[MAX_PATH + 8];
    FILE *fp;
    int i;
    long long nowSec = GeoNowUnixSec();

    if (!GeoGetCacheFilePath(path, sizeof(path)))
        return;
    snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", path);
    fp = fopen(tmpPath, "wb");
    if (!fp)
        return;

    fprintf(fp, "#WINMON_GEO_V1\r\n");

    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    if (g_geoHomeReady)
    {
        char lbl[64];
        GeoSanitizeTsv(g_geoHomeLabel, lbl, sizeof(lbl));
        fprintf(fp, "HOME\t%.5f\t%.5f\t%s\t%lld\r\n",
                g_geoHomeLat, g_geoHomeLon, lbl,
                g_geoHomeUpdatedAt > 0 ? g_geoHomeUpdatedAt : nowSec);
    }
    for (i = 0; i < g_geoCacheCount; i++)
    {
        const GeoCacheEntry *ce = &g_geoCache[i];
        char cc[8], co[40], ci[40], isp[56], org[56], asn[48];
        if (ce->state != 1)
            continue;
        GeoSanitizeTsv(ce->cc, cc, sizeof(cc));
        GeoSanitizeTsv(ce->country, co, sizeof(co));
        GeoSanitizeTsv(ce->city, ci, sizeof(ci));
        GeoSanitizeTsv(ce->isp, isp, sizeof(isp));
        GeoSanitizeTsv(ce->org, org, sizeof(org));
        GeoSanitizeTsv(ce->asn, asn, sizeof(asn));
        fprintf(fp, "IP\t%s\t%.5f\t%.5f\t%s\t%s\t%s\t%s\t%s\t%s\t%d\t%d\t%lld\r\n",
                ce->ip, ce->lat, ce->lon, cc, co, ci, isp, org, asn,
                ce->isProxy ? 1 : 0, ce->isHosting ? 1 : 0,
                ce->updatedAt > 0 ? ce->updatedAt : nowSec);
    }
    LeaveCriticalSection(&g_geoLock);

    fclose(fp);
    MoveFileExA(tmpPath, path, MOVEFILE_REPLACE_EXISTING);
}

typedef struct
{
    char ips[48][64];
    int count;
} GeoPingAllList;

static DWORD WINAPI GeoPingAllThread(LPVOID param)
{
    GeoPingAllList *lst = (GeoPingAllList *)param;
    HANDLE hIcmp;
    int i, j;

    if (!lst)
    {
        InterlockedExchange(&g_geoPingAllRunning, 0);
        return 0;
    }

    hIcmp = IcmpCreateFile();
    if (hIcmp != INVALID_HANDLE_VALUE)
    {
        char sendData[16] = "WinMonGeoPing!";
        BYTE replyBuf[sizeof(ICMP_ECHO_REPLY) + 64];

        for (i = 0; i < lst->count; i++)
        {
            struct in_addr addr;
            int rtt = -1;

            if (InterlockedCompareExchange(&g_geoClosing, 0, 0) != 0)
                break;

            if (InetPtonA(AF_INET, lst->ips[i], &addr) == 1)
            {
                DWORD ret = IcmpSendEcho(hIcmp, addr.S_un.S_addr, sendData, sizeof(sendData),
                                         NULL, replyBuf, sizeof(replyBuf), 650);
                if (ret > 0)
                {
                    const ICMP_ECHO_REPLY *rep = (const ICMP_ECHO_REPLY *)replyBuf;
                    if (rep->Status == IP_SUCCESS)
                        rtt = (int)rep->RoundTripTime;
                }
            }

            GeoEnsureLock();
            EnterCriticalSection(&g_geoLock);
            {
                int slot = -1;
                for (j = 0; j < g_geoRttCount; j++)
                {
                    if (strcmp(g_geoRttCache[j].ip, lst->ips[i]) == 0)
                    {
                        slot = j;
                        break;
                    }
                }
                if (slot < 0)
                {
                    slot = (g_geoRttCount < GEO_RTT_CACHE_MAX) ? g_geoRttCount++ : 0;
                    strncpy_s(g_geoRttCache[slot].ip, sizeof(g_geoRttCache[slot].ip), lst->ips[i], _TRUNCATE);
                }
                g_geoRttCache[slot].rttMs = rtt;
            }
            LeaveCriticalSection(&g_geoLock);

            for (j = 0; j < g_geoNodeCount; j++)
            {
                if (strcmp(g_geoNodes[j].ip, lst->ips[i]) == 0)
                    g_geoNodes[j].rttMs = rtt;
            }

            if ((i % 2) == 1 && hGeoRadarPanel && IsWindow(hGeoRadarPanel) && g_geoMapMode)
                InvalidateRect(hGeoRadarPanel, NULL, FALSE);
        }
        IcmpCloseHandle(hIcmp);
    }

    free(lst);
    InterlockedExchange(&g_geoPingAllRunning, 0);
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel) && g_geoMapMode)
        InvalidateRect(hGeoRadarPanel, NULL, FALSE);
    return 0;
}

static void GeoTriggerPingAll(void)
{
    GeoPingAllList *lst;
    HANDLE th;
    int i, k;

    if (InterlockedCompareExchange(&g_geoPingAllRunning, 1, 0) != 0)
        return;

    lst = (GeoPingAllList *)calloc(1, sizeof(GeoPingAllList));
    if (!lst)
    {
        InterlockedExchange(&g_geoPingAllRunning, 0);
        return;
    }

    for (i = 0; i < g_geoNodeCount && lst->count < 48; i++)
    {
        int dup = 0;
        if (!g_geoNodes[i].visible)
            continue;
        if (strchr(g_geoNodes[i].ip, ':') != NULL)
            continue; /* ICMPv4 only */
        for (k = 0; k < lst->count; k++)
            if (strcmp(lst->ips[k], g_geoNodes[i].ip) == 0) { dup = 1; break; }
        if (!dup)
        {
            strncpy_s(lst->ips[lst->count++], sizeof(lst->ips[0]), g_geoNodes[i].ip, _TRUNCATE);
            g_geoNodes[i].rttMs = -2;
        }
    }

    if (lst->count == 0)
    {
        free(lst);
        InterlockedExchange(&g_geoPingAllRunning, 0);
        return;
    }

    th = CreateThread(NULL, 0, GeoPingAllThread, lst, 0, NULL);
    if (th)
        CloseHandle(th);
    else
    {
        free(lst);
        InterlockedExchange(&g_geoPingAllRunning, 0);
    }
}

static int GeoHttpRequest(const wchar_t *method, const wchar_t *path,
                          const char *postBody, char *respOut, size_t respSz)
{
    HINTERNET hSess = NULL, hConn = NULL, hReq = NULL;
    DWORD bodyLen = postBody ? (DWORD)strlen(postBody) : 0;
    size_t total = 0;
    int ok = 0;

    respOut[0] = '\0';
    hSess = WinHttpOpen(L"WinMon-GeoRadar/2.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess)
        return 0;
    WinHttpSetTimeouts(hSess, 3500, 3500, 4000, 5000);

    hConn = WinHttpConnect(hSess, L"ip-api.com", INTERNET_DEFAULT_HTTP_PORT, 0);
    if (!hConn)
        goto done;

    hReq = WinHttpOpenRequest(hConn, method, path, NULL, WINHTTP_NO_REFERER,
                              WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hReq)
        goto done;

    if (postBody)
        WinHttpAddRequestHeaders(hReq, L"Content-Type: application/json\r\n", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);

    if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            (LPVOID)postBody, bodyLen, bodyLen, 0))
        goto done;

    if (!WinHttpReceiveResponse(hReq, NULL))
        goto done;

    for (;;)
    {
        DWORD avail = 0, read = 0;
        if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0)
            break;
        if (total + avail >= respSz)
            avail = (DWORD)(respSz - 1 - total);
        if (avail == 0)
            break;
        if (!WinHttpReadData(hReq, respOut + total, avail, &read) || read == 0)
            break;
        total += read;
    }
    respOut[total] = '\0';
    ok = (total > 2);

done:
    if (hReq) WinHttpCloseHandle(hReq);
    if (hConn) WinHttpCloseHandle(hConn);
    if (hSess) WinHttpCloseHandle(hSess);
    return ok;
}

static DWORD WINAPI GeoResolveThread(LPVOID param)
{
    const size_t respCap = 65536;
    char *resp = (char *)malloc(respCap);
    char pendingIps[48][64];
    int pendingN = 0;
    int dirtyDisk = 0;
    int i;
    (void)param;

    if (!resp)
    {
        InterlockedExchange(&g_geoWorkerRunning, 0);
        return 0;
    }

    if (!g_geoHomeReady)
    {
        if (GeoHttpRequest(L"GET", L"/json/?fields=status,country,countryCode,city,lat,lon", NULL, resp, respCap))
        {
            char status[16] = "", city[40] = "", cc[8] = "";
            double lat = 0, lon = 0;
            if (GeoJsonExtractStr(resp, "status", status, sizeof(status)) && strcmp(status, "success") == 0 &&
                GeoJsonExtractDouble(resp, "lat", &lat) && GeoJsonExtractDouble(resp, "lon", &lon))
            {
                GeoJsonExtractStr(resp, "city", city, sizeof(city));
                GeoJsonExtractStr(resp, "countryCode", cc, sizeof(cc));
                GeoEnsureLock();
                EnterCriticalSection(&g_geoLock);
                g_geoHomeLat = lat;
                g_geoHomeLon = lon;
                if (city[0] && cc[0])
                    snprintf(g_geoHomeLabel, sizeof(g_geoHomeLabel), "You (%s, %s)", city, cc);
                g_geoHomeUpdatedAt = GeoNowUnixSec();
                g_geoHomeReady = 1;
                dirtyDisk = 1;
                LeaveCriticalSection(&g_geoLock);
            }
        }
    }

    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    for (i = 0; i < g_geoCacheCount && pendingN < 48; i++)
    {
        if (g_geoCache[i].state == 0)
            strncpy_s(pendingIps[pendingN++], sizeof(pendingIps[0]), g_geoCache[i].ip, _TRUNCATE);
    }
    LeaveCriticalSection(&g_geoLock);

    if (pendingN > 0)
    {
        char body[4096];
        int off = 0;
        off += snprintf(body + off, sizeof(body) - (size_t)off, "[");
        for (i = 0; i < pendingN && off < (int)sizeof(body) - 80; i++)
            off += snprintf(body + off, sizeof(body) - (size_t)off, "%s\"%s\"", i > 0 ? "," : "", pendingIps[i]);
        snprintf(body + off, sizeof(body) - (size_t)off, "]");

        if (GeoHttpRequest(L"POST", L"/batch?fields=query,status,country,countryCode,city,lat,lon,isp,org,as,proxy,hosting",
                           body, resp, respCap))
        {
            const char *cur = resp;
            long long nowSec = GeoNowUnixSec();
            while ((cur = strchr(cur, '{')) != NULL)
            {
                const char *end = strchr(cur, '}');
                char obj[1024];
                size_t len;
                char qip[64] = "", status[16] = "", country[40] = "", cc[8] = "", city[40] = "";
                char isp[56] = "", org[56] = "", asn[48] = "";
                int isProxy = 0, isHosting = 0;
                double lat = 0, lon = 0;

                if (!end)
                    break;
                len = (size_t)(end - cur + 1);
                if (len >= sizeof(obj))
                    len = sizeof(obj) - 1;
                memcpy(obj, cur, len);
                obj[len] = '\0';
                cur = end + 1;

                if (!GeoJsonExtractStr(obj, "query", qip, sizeof(qip)))
                    continue;
                GeoJsonExtractStr(obj, "status", status, sizeof(status));

                EnterCriticalSection(&g_geoLock);
                for (i = 0; i < g_geoCacheCount; i++)
                {
                    if (strcmp(g_geoCache[i].ip, qip) == 0)
                    {
                        if (strcmp(status, "success") == 0 &&
                            GeoJsonExtractDouble(obj, "lat", &lat) &&
                            GeoJsonExtractDouble(obj, "lon", &lon))
                        {
                            GeoJsonExtractStr(obj, "country", country, sizeof(country));
                            GeoJsonExtractStr(obj, "countryCode", cc, sizeof(cc));
                            GeoJsonExtractStr(obj, "city", city, sizeof(city));
                            GeoJsonExtractStr(obj, "isp", isp, sizeof(isp));
                            GeoJsonExtractStr(obj, "org", org, sizeof(org));
                            GeoJsonExtractStr(obj, "as", asn, sizeof(asn));
                            GeoJsonExtractBool(obj, "proxy", &isProxy);
                            GeoJsonExtractBool(obj, "hosting", &isHosting);
                            g_geoCache[i].lat = lat;
                            g_geoCache[i].lon = lon;
                            strncpy_s(g_geoCache[i].country, sizeof(g_geoCache[i].country), country, _TRUNCATE);
                            strncpy_s(g_geoCache[i].cc, sizeof(g_geoCache[i].cc), cc, _TRUNCATE);
                            strncpy_s(g_geoCache[i].city, sizeof(g_geoCache[i].city), city, _TRUNCATE);
                            strncpy_s(g_geoCache[i].isp, sizeof(g_geoCache[i].isp), isp, _TRUNCATE);
                            strncpy_s(g_geoCache[i].org, sizeof(g_geoCache[i].org), org, _TRUNCATE);
                            strncpy_s(g_geoCache[i].asn, sizeof(g_geoCache[i].asn), asn, _TRUNCATE);
                            g_geoCache[i].isProxy = isProxy;
                            g_geoCache[i].isHosting = isHosting;
                            g_geoCache[i].updatedAt = nowSec;
                            g_geoCache[i].state = 1;
                            dirtyDisk = 1;
                        }
                        else
                        {
                            g_geoCache[i].state = -1;
                        }
                        break;
                    }
                }
                LeaveCriticalSection(&g_geoLock);
            }
        }
        else
        {
            EnterCriticalSection(&g_geoLock);
            for (i = 0; i < pendingN; i++)
            {
                int k;
                for (k = 0; k < g_geoCacheCount; k++)
                    if (strcmp(g_geoCache[k].ip, pendingIps[i]) == 0 && g_geoCache[k].state == 0)
                        g_geoCache[k].state = -1;
            }
            LeaveCriticalSection(&g_geoLock);
        }
    }

    free(resp);
    if (dirtyDisk && InterlockedCompareExchange(&g_geoClosing, 0, 0) == 0)
        GeoCacheSaveToDisk();

    InterlockedExchange(&g_geoWorkerRunning, 0);
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel) && g_geoMapMode)
        InvalidateRect(hGeoRadarPanel, NULL, FALSE);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Async Multi-Hop ICMP Traceroute + GeoIP Path Discovery                    */
/* ------------------------------------------------------------------------- */
typedef struct
{
    char ip[64];
    LONG gen;
} GeoTraceParam;

static DWORD WINAPI GeoTraceThread(LPVOID param)
{
    GeoTraceParam *tp = (GeoTraceParam *)param;
    struct in_addr destAddr;
    HANDLE hIcmp;
    int ttl, consecFail = 0;
    GeoTraceHop localHops[GEO_TRACE_MAX_HOPS];
    int hopN = 0;
    int i;

    if (!tp)
    {
        InterlockedExchange(&g_geoTraceRunning, 0);
        return 0;
    }

    if (InetPtonA(AF_INET, tp->ip, &destAddr) == 1)
    {
        hIcmp = IcmpCreateFile();
        if (hIcmp != INVALID_HANDLE_VALUE)
        {
            char sendData[16] = "WinMonTraceHop!";
            BYTE replyBuf[sizeof(ICMP_ECHO_REPLY) + 64];

            for (ttl = 1; ttl <= 18 && hopN < GEO_TRACE_MAX_HOPS; ttl++)
            {
                IP_OPTION_INFORMATION opt;
                DWORD ret;

                if (InterlockedCompareExchange(&g_geoTraceGen, 0, 0) != tp->gen)
                    break;

                ZeroMemory(&opt, sizeof(opt));
                opt.Ttl = (UCHAR)ttl;
                ret = IcmpSendEcho(hIcmp, destAddr.S_un.S_addr, sendData, sizeof(sendData),
                                   &opt, replyBuf, sizeof(replyBuf), 550);
                if (ret > 0)
                {
                    const ICMP_ECHO_REPLY *rep = (const ICMP_ECHO_REPLY *)replyBuf;
                    struct in_addr hopAddr;
                    char hopIp[64] = "";

                    hopAddr.S_un.S_addr = rep->Address;
                    if (InetNtopA(AF_INET, &hopAddr, hopIp, sizeof(hopIp)) && hopIp[0])
                    {
                        int dup = (hopN > 0 && strcmp(localHops[hopN - 1].ip, hopIp) == 0);
                        consecFail = 0;
                        if (!dup)
                        {
                            GeoTraceHop *h = &localHops[hopN++];
                            ZeroMemory(h, sizeof(*h));
                            h->ttl = ttl;
                            strncpy_s(h->ip, sizeof(h->ip), hopIp, _TRUNCATE);
                            h->rttMs = (int)rep->RoundTripTime;
                            h->geoState = GeoIsPrivateIp(hopIp) ? -1 : 0;
                        }
                        if (rep->Address == destAddr.S_un.S_addr || rep->Status == IP_SUCCESS)
                            break;
                    }
                }
                else
                {
                    consecFail++;
                    if (consecFail >= 4 && hopN > 0)
                        break;
                }
            }
            IcmpCloseHandle(hIcmp);
        }
    }

    /* Batch-geolocate all public intermediate hops */
    if (InterlockedCompareExchange(&g_geoTraceGen, 0, 0) == tp->gen && hopN > 0)
    {
        char body[2048];
        char resp[16384];
        int off = 0, pubCount = 0;

        off += snprintf(body + off, sizeof(body) - (size_t)off, "[");
        for (i = 0; i < hopN && off < (int)sizeof(body) - 80; i++)
        {
            if (localHops[i].geoState == 0)
            {
                off += snprintf(body + off, sizeof(body) - (size_t)off, "%s\"%s\"",
                                pubCount > 0 ? "," : "", localHops[i].ip);
                pubCount++;
            }
        }
        snprintf(body + off, sizeof(body) - (size_t)off, "]");

        if (pubCount > 0 &&
            GeoHttpRequest(L"POST", L"/batch?fields=query,status,country,countryCode,city,lat,lon,isp",
                           body, resp, sizeof(resp)))
        {
            const char *cur = resp;
            while ((cur = strchr(cur, '{')) != NULL)
            {
                const char *end = strchr(cur, '}');
                char obj[512];
                size_t len;
                char qip[64] = "", status[16] = "", country[40] = "", cc[8] = "", city[40] = "", isp[56] = "";
                double lat = 0, lon = 0;

                if (!end) break;
                len = (size_t)(end - cur + 1);
                if (len >= sizeof(obj)) len = sizeof(obj) - 1;
                memcpy(obj, cur, len);
                obj[len] = '\0';
                cur = end + 1;

                if (!GeoJsonExtractStr(obj, "query", qip, sizeof(qip)))
                    continue;
                GeoJsonExtractStr(obj, "status", status, sizeof(status));
                if (strcmp(status, "success") == 0 &&
                    GeoJsonExtractDouble(obj, "lat", &lat) &&
                    GeoJsonExtractDouble(obj, "lon", &lon))
                {
                    GeoJsonExtractStr(obj, "country", country, sizeof(country));
                    GeoJsonExtractStr(obj, "countryCode", cc, sizeof(cc));
                    GeoJsonExtractStr(obj, "city", city, sizeof(city));
                    GeoJsonExtractStr(obj, "isp", isp, sizeof(isp));
                    for (i = 0; i < hopN; i++)
                    {
                        if (strcmp(localHops[i].ip, qip) == 0)
                        {
                            localHops[i].lat = lat;
                            localHops[i].lon = lon;
                            strncpy_s(localHops[i].country, sizeof(localHops[i].country), country, _TRUNCATE);
                            strncpy_s(localHops[i].cc, sizeof(localHops[i].cc), cc, _TRUNCATE);
                            strncpy_s(localHops[i].city, sizeof(localHops[i].city), city, _TRUNCATE);
                            strncpy_s(localHops[i].isp, sizeof(localHops[i].isp), isp, _TRUNCATE);
                            localHops[i].geoState = 1;
                        }
                    }
                }
            }
        }
    }

    if (InterlockedCompareExchange(&g_geoTraceGen, 0, 0) == tp->gen)
    {
        GeoEnsureLock();
        EnterCriticalSection(&g_geoLock);
        memcpy(g_geoTraceHops, localHops, (size_t)hopN * sizeof(GeoTraceHop));
        g_geoTraceHopCount = hopN;
        g_geoTraceDone = 1;
        LeaveCriticalSection(&g_geoLock);
    }

    free(tp);
    InterlockedExchange(&g_geoTraceRunning, 0);
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel) && g_geoMapMode)
        InvalidateRect(hGeoRadarPanel, NULL, FALSE);
    return 0;
}

static void GeoTriggerTrace(const char *ip, int forceRefresh)
{
    GeoTraceParam *tp;
    HANDLE th;
    LONG gen;

    if (!ip || !ip[0] || strchr(ip, ':') != NULL)
        return;

    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    if (!forceRefresh && strcmp(g_geoTraceIp, ip) == 0 && (g_geoTraceDone || g_geoTraceRunning))
    {
        LeaveCriticalSection(&g_geoLock);
        return;
    }
    strncpy_s(g_geoTraceIp, sizeof(g_geoTraceIp), ip, _TRUNCATE);
    g_geoTraceHopCount = 0;
    g_geoTraceDone = 0;
    LeaveCriticalSection(&g_geoLock);

    gen = InterlockedIncrement(&g_geoTraceGen);
    tp = (GeoTraceParam *)malloc(sizeof(GeoTraceParam));
    if (!tp)
        return;
    strncpy_s(tp->ip, sizeof(tp->ip), ip, _TRUNCATE);
    tp->gen = gen;
    InterlockedExchange(&g_geoTraceRunning, 1);
    th = CreateThread(NULL, 0, GeoTraceThread, tp, 0, NULL);
    if (th)
        CloseHandle(th);
    else
    {
        InterlockedExchange(&g_geoTraceRunning, 0);
        free(tp);
    }
}

static void GeoAppendPort(char *portsBuf, size_t bufSz, const char *remoto)
{
    const char *colon = strrchr(remoto, ':');
    char tok[16];
    if (!colon || !colon[1])
        return;
    snprintf(tok, sizeof(tok), ":%s", colon + 1);
    if (strstr(portsBuf, tok) != NULL)
        return;
    if (portsBuf[0] == '\0')
        strncpy_s(portsBuf, bufSz, tok, _TRUNCATE);
    else if (strlen(portsBuf) + strlen(tok) + 2 < bufSz)
    {
        strcat_s(portsBuf, bufSz, ",");
        strcat_s(portsBuf, bufSz, tok);
    }
}

static int GeoNodeMatchesActiveFilter(const GeoMapNode *nd)
{
    if (g_geoFilterMode == GEO_FILTER_RISK && !nd->highRisk && !nd->isProxy)
        return 0;
    if (g_geoFilterMode == GEO_FILTER_BLOCKED && !nd->blocked && !nd->ipBlocked)
        return 0;
    if (g_geoFilterCountry[0] && _stricmp(nd->cc, g_geoFilterCountry) != 0)
        return 0;
    return 1;
}

static void GeoRadar_SyncInternal(int forceSync)
{
    int i, needResolve = 0;
    GeoMapNode nextNodes[GEO_NODES_MAX];
    int nextN = 0;
    char filtro[128] = "", filtroLow[128] = "";
    int soEstab = 0;
    char prevSelIp[64] = "", prevSelProc[64] = "";
    char prevHovIp[64] = "", prevHovProc[64] = "";

    if (!forceSync && !g_geoMapMode)
        return;

    if (g_geoSelectIdx >= 0 && g_geoSelectIdx < g_geoNodeCount)
    {
        strncpy_s(prevSelIp, sizeof(prevSelIp), g_geoNodes[g_geoSelectIdx].ip, _TRUNCATE);
        strncpy_s(prevSelProc, sizeof(prevSelProc), g_geoNodes[g_geoSelectIdx].proc, _TRUNCATE);
    }
    if (g_geoHoverIdx >= 0 && g_geoHoverIdx < g_geoNodeCount)
    {
        strncpy_s(prevHovIp, sizeof(prevHovIp), g_geoNodes[g_geoHoverIdx].ip, _TRUNCATE);
        strncpy_s(prevHovProc, sizeof(prevHovProc), g_geoNodes[g_geoHoverIdx].proc, _TRUNCATE);
    }

    if (hEditLig)
        GetWindowTextA(hEditLig, filtro, sizeof(filtro));
    ParaMinusculas(filtroLow, sizeof(filtroLow), filtro);
    soEstab = (hChkLigAtivas && Button_GetCheck(hChkLigAtivas) == BST_CHECKED);

    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);

    for (i = 0; i < g_conexoesTotal; i++)
    {
        const ConexaoInfo *c = &g_conexoes[i];
        char ip[64];
        int k, cacheIdx = -1, nodeIdx = -1;

        if (c->udp || strcmp(c->remoto, "*") == 0)
            continue;
        if (!CxPassaFiltro(c, filtroLow, soEstab))
            continue;
        if (!CxExtrairIP(c->remoto, ip, sizeof(ip)))
            continue;
        if (GeoIsPrivateIp(ip))
            continue;

        for (k = 0; k < g_geoCacheCount; k++)
        {
            if (strcmp(g_geoCache[k].ip, ip) == 0)
            {
                cacheIdx = k;
                break;
            }
        }
        if (cacheIdx < 0 && g_geoCacheCount < GEO_CACHE_MAX)
        {
            cacheIdx = g_geoCacheCount++;
            ZeroMemory(&g_geoCache[cacheIdx], sizeof(GeoCacheEntry));
            strncpy_s(g_geoCache[cacheIdx].ip, sizeof(g_geoCache[cacheIdx].ip), ip, _TRUNCATE);
            g_geoCache[cacheIdx].state = 0;
            needResolve = 1;
        }
        else if (cacheIdx >= 0 && g_geoCache[cacheIdx].state == 0)
        {
            needResolve = 1;
        }

        if (cacheIdx < 0 || g_geoCache[cacheIdx].state != 1)
            continue;

        for (k = 0; k < nextN; k++)
        {
            if (strcmp(nextNodes[k].ip, ip) == 0 && _stricmp(nextNodes[k].proc, c->proc) == 0)
            {
                nodeIdx = k;
                break;
            }
        }
        if (nodeIdx >= 0)
        {
            nextNodes[nodeIdx].connCount++;
            GeoAppendPort(nextNodes[nodeIdx].ports, sizeof(nextNodes[nodeIdx].ports), c->remoto);
            if (c->portaIncomum)
                nextNodes[nodeIdx].highRisk = 1;
        }
        else if (nextN < GEO_NODES_MAX)
        {
            GeoMapNode *nd = &nextNodes[nextN++];
            ZeroMemory(nd, sizeof(*nd));
            strncpy_s(nd->ip, sizeof(nd->ip), ip, _TRUNCATE);
            strncpy_s(nd->proc, sizeof(nd->proc), c->proc, _TRUNCATE);
            nd->pid = c->pid;
            strncpy_s(nd->remoto, sizeof(nd->remoto), c->remoto, _TRUNCATE);
            strncpy_s(nd->proto, sizeof(nd->proto), CxProtoTxt(c), _TRUNCATE);
            GeoAppendPort(nd->ports, sizeof(nd->ports), c->remoto);
            nd->highRisk = c->portaIncomum ? 1 : 0;
            nd->blocked = 0;
            nd->ipBlocked = 0;
            nd->isProxy = g_geoCache[cacheIdx].isProxy;
            nd->isHosting = g_geoCache[cacheIdx].isHosting;
            nd->lat = g_geoCache[cacheIdx].lat;
            nd->lon = g_geoCache[cacheIdx].lon;
            strncpy_s(nd->country, sizeof(nd->country), g_geoCache[cacheIdx].country, _TRUNCATE);
            strncpy_s(nd->cc, sizeof(nd->cc), g_geoCache[cacheIdx].cc, _TRUNCATE);
            strncpy_s(nd->city, sizeof(nd->city), g_geoCache[cacheIdx].city, _TRUNCATE);
            strncpy_s(nd->isp, sizeof(nd->isp), g_geoCache[cacheIdx].isp, _TRUNCATE);
            strncpy_s(nd->org, sizeof(nd->org), g_geoCache[cacheIdx].org, _TRUNCATE);
            strncpy_s(nd->asn, sizeof(nd->asn), g_geoCache[cacheIdx].asn, _TRUNCATE);
            nd->connCount = 1;
            nd->distKm = GeoHaversineKm(g_geoHomeLat, g_geoHomeLon, nd->lat, nd->lon);
            nd->rttMs = -3;
        }
    }

    LeaveCriticalSection(&g_geoLock);

    /* Attach firewall states, cached RTT values & live process bandwidth (KB/s) */
    for (i = 0; i < nextN; i++)
    {
        int p;
        nextNodes[i].blocked = FwIsProcessBlocked(nextNodes[i].proc);
        nextNodes[i].ipBlocked = FwIsIpBlocked(nextNodes[i].ip);
        nextNodes[i].rttMs = GeoRttLookup(nextNodes[i].ip);
        nextNodes[i].kbps = 0.0;
        for (p = 0; p < totalListaProcessos; p++)
        {
            if (listaProcessos[p].pid == nextNodes[i].pid)
            {
                nextNodes[i].kbps = (listaProcessos[p].netDownBps + listaProcessos[p].netUpBps) / 1024.0;
                break;
            }
        }
    }

    memcpy(g_geoNodes, nextNodes, (size_t)nextN * sizeof(GeoMapNode));
    g_geoNodeCount = nextN;

    /* Preserve selection and hover across refreshes */
    g_geoSelectIdx = -1;
    g_geoHoverIdx = -1;
    if (prevSelIp[0])
    {
        for (i = 0; i < g_geoNodeCount; i++)
        {
            if (strcmp(g_geoNodes[i].ip, prevSelIp) == 0 && _stricmp(g_geoNodes[i].proc, prevSelProc) == 0)
            {
                g_geoSelectIdx = i;
                break;
            }
        }
    }
    if (prevHovIp[0])
    {
        for (i = 0; i < g_geoNodeCount; i++)
        {
            if (strcmp(g_geoNodes[i].ip, prevHovIp) == 0 && _stricmp(g_geoNodes[i].proc, prevHovProc) == 0)
            {
                g_geoHoverIdx = i;
                break;
            }
        }
    }

    if ((needResolve || !g_geoHomeReady) && InterlockedCompareExchange(&g_geoWorkerRunning, 1, 0) == 0)
    {
        HANDLE th = CreateThread(NULL, 0, GeoResolveThread, NULL, 0, NULL);
        if (th)
            CloseHandle(th);
        else
            InterlockedExchange(&g_geoWorkerRunning, 0);
    }
}

void GeoRadar_SyncConnections(void)
{
    GeoRadar_SyncInternal(0);
}

void GeoRadar_SyncForRemote(void)
{
    GeoRadar_SyncInternal(1);
}

void GeoRadar_PingIp(const char *ip)
{
    if (ip && ip[0])
        GeoTriggerPing(ip, 1);
}

static void GeoJsonEsc(const char *src, char *dst, size_t dstSz)
{
    size_t i = 0;
    if (!src || dstSz < 2)
    {
        if (dst && dstSz > 0) dst[0] = '\0';
        return;
    }
    while (*src && i + 2 < dstSz)
    {
        unsigned char c = (unsigned char)*src++;
        if (c == '"' || c == '\\')
        {
            if (i + 3 >= dstSz) break;
            dst[i++] = '\\';
            dst[i++] = (char)c;
        }
        else if (c < 0x20)
            dst[i++] = ' ';
        else
            dst[i++] = (char)c;
    }
    dst[i] = '\0';
}

int GeoRadar_BuildNodesJson(char *out, size_t outSz)
{
    int off = 0, i;
    char hEsc[96];

    GeoJsonEsc(g_geoHomeLabel, hEsc, sizeof(hEsc));
    off += snprintf(out + off, outSz - (size_t)off,
                    "\"home\":{\"lat\":%.3f,\"lon\":%.3f,\"label\":\"%s\"},\"nodes\":[",
                    g_geoHomeLat, g_geoHomeLon, hEsc);

    for (i = 0; i < g_geoNodeCount && off < (int)outSz - 420; i++)
    {
        const GeoMapNode *nd = &g_geoNodes[i];
        char pEsc[80], cEsc[64], coEsc[64], ispEsc[80], asnEsc[64], ptEsc[64];
        GeoJsonEsc(nd->proc, pEsc, sizeof(pEsc));
        GeoJsonEsc(nd->city, cEsc, sizeof(cEsc));
        GeoJsonEsc(nd->country, coEsc, sizeof(coEsc));
        GeoJsonEsc(nd->isp, ispEsc, sizeof(ispEsc));
        GeoJsonEsc(nd->asn, asnEsc, sizeof(asnEsc));
        GeoJsonEsc(nd->ports, ptEsc, sizeof(ptEsc));
        off += snprintf(out + off, outSz - (size_t)off,
                        "%s{\"ip\":\"%s\",\"proc\":\"%s\",\"pid\":%lu,\"proto\":\"%s\",\"ports\":\"%s\","
                        "\"lat\":%.3f,\"lon\":%.3f,\"city\":\"%s\",\"country\":\"%s\",\"cc\":\"%s\","
                        "\"isp\":\"%s\",\"asn\":\"%s\",\"proxy\":%d,\"hosting\":%d,"
                        "\"conns\":%d,\"dist\":%d,\"rtt\":%d,\"kbps\":%.1f,\"risk\":%d,\"blocked\":%d,\"ipBlocked\":%d}",
                        i > 0 ? "," : "",
                        nd->ip, pEsc, (unsigned long)nd->pid, nd->proto, ptEsc,
                        nd->lat, nd->lon, cEsc, coEsc, nd->cc, ispEsc, asnEsc,
                        nd->isProxy ? 1 : 0, nd->isHosting ? 1 : 0,
                        nd->connCount, nd->distKm, nd->rttMs, nd->kbps,
                        nd->highRisk ? 1 : 0, nd->blocked ? 1 : 0, nd->ipBlocked ? 1 : 0);
    }
    off += snprintf(out + off, outSz - (size_t)off, "]");
    return off;
}

/* ------------------------------------------------------------------------- */
/* Natural Earth 50m Cartographic World Map Data (228 countries, 112 lakes)  */
/* ------------------------------------------------------------------------- */
#include "20_world_map_data.h"
#include "20_geo_infra_data.h"

/* Builds & caches compact JSON of Natural Earth polygons for the Remote Web Map */
const char *GeoRadar_GetMapGeoJson(size_t *outLen)
{
    if (!g_geoMapJsonCache)
    {
        size_t cap = 160000;
        char *buf = (char *)malloc(cap);
        size_t off = 0;
        int p, firstPoly = 1;
        if (!buf)
        {
            if (outLen) *outLen = 0;
            return "[]";
        }
        buf[off++] = '[';
        for (p = 0; p < GEO_MAP_POLY_COUNT; p++)
        {
            const GeoMapPoly *pl = &kGeoMapPolys[p];
            int step, i, n = pl->vertCount;
            const GeoVert100 *v = &kGeoMapVerts[pl->vertStart];
            /* Skip tiny islets (< 0.4 deg span) to keep mobile payload ultra-fast */
            if ((pl->maxLon100 - pl->minLon100) < 40 && (pl->maxLat100 - pl->minLat100) < 40)
                continue;
            step = (n > 80) ? (n / 55) : (n > 24 ? 2 : 1);
            if (step < 1) step = 1;
            if (off + (size_t)(n / step + 4) * 14 >= cap)
            {
                cap *= 2;
                {
                    char *nb = (char *)realloc(buf, cap);
                    if (!nb) break;
                    buf = nb;
                }
            }
            if (!firstPoly) buf[off++] = ',';
            firstPoly = 0;
            buf[off++] = '[';
            for (i = 0; i < n; i += step)
            {
                if (i > 0) buf[off++] = ',';
                off += (size_t)snprintf(buf + off, cap - off, "%d,%d",
                                        (int)(v[i].lon100 / 10), (int)(v[i].lat100 / 10));
            }
            buf[off++] = ']';
        }
        buf[off++] = ']';
        buf[off] = '\0';
        g_geoMapJsonCache = buf;
        g_geoMapJsonLen = off;
    }
    if (outLen) *outLen = g_geoMapJsonLen;
    return g_geoMapJsonCache;
}

typedef struct { const char *name; float lon; float lat; int tier; } GeoHubCity;
static const GeoHubCity kWorldHubs[] = {
    /* Tier 1: Global IXP & Cloud Mega-Hubs (visible at zoom >= 1.6x) */
    {"New York",     -74.0f,  40.7f, 1}, {"Ashburn",      -77.5f,  39.0f, 1},
    {"San Fran",    -122.4f,  37.8f, 1}, {"Dallas",       -96.8f,  32.8f, 1},
    {"Sao Paulo",    -46.6f, -23.5f, 1}, {"London",        -0.1f,  51.5f, 1},
    {"Dublin",        -6.3f,  53.3f, 1}, {"Frankfurt",      8.7f,  50.1f, 1},
    {"Amsterdam",      4.9f,  52.4f, 1}, {"Paris",          2.3f,  48.9f, 1},
    {"Lisbon",        -9.1f,  38.7f, 1}, {"Stockholm",     18.1f,  59.3f, 1},
    {"Warsaw",        21.0f,  52.2f, 1}, {"Dubai",         55.3f,  25.2f, 1},
    {"Mumbai",        72.9f,  19.1f, 1}, {"Singapore",    103.8f,   1.3f, 1},
    {"Tokyo",        139.7f,  35.7f, 1}, {"Seoul",        127.0f,  37.6f, 1},
    {"Hong Kong",    114.2f,  22.3f, 1}, {"Sydney",       151.2f, -33.9f, 1},
    {"Johannesburg",  28.0f, -26.2f, 1},
    /* Tier 2: Regional Capitals & Hubs (visible at zoom >= 3.0x) */
    {"Madrid",        -3.7f,  40.4f, 2}, {"Barcelona",      2.2f,  41.4f, 2},
    {"Milan",          9.2f,  45.5f, 2}, {"Rome",          12.5f,  41.9f, 2},
    {"Zurich",         8.5f,  47.4f, 2}, {"Vienna",        16.4f,  48.2f, 2},
    {"Berlin",        13.4f,  52.5f, 2}, {"Brussels",       4.4f,  50.8f, 2},
    {"Prague",        14.4f,  50.1f, 2}, {"Oslo",          10.7f,  59.9f, 2},
    {"Helsinki",      24.9f,  60.2f, 2}, {"Athens",        23.7f,  38.0f, 2},
    {"Istanbul",      29.0f,  41.0f, 2}, {"Cairo",         31.2f,  30.0f, 2},
    {"Lagos",          3.4f,   6.5f, 2}, {"Nairobi",       36.8f,  -1.3f, 2},
    {"Riyadh",        46.7f,  24.7f, 2}, {"Tel Aviv",      34.8f,  32.1f, 2},
    {"Bangalore",     77.6f,  13.0f, 2}, {"Delhi",         77.2f,  28.6f, 2},
    {"Beijing",      116.4f,  39.9f, 2}, {"Shanghai",     121.5f,  31.2f, 2},
    {"Taipei",       121.5f,  25.0f, 2}, {"Osaka",        135.5f,  34.7f, 2},
    {"Bangkok",      100.5f,  13.8f, 2}, {"Jakarta",      106.8f,  -6.2f, 2},
    {"Melbourne",    145.0f, -37.8f, 2}, {"Auckland",     174.8f, -36.8f, 2},
    {"Toronto",      -79.4f,  43.7f, 2}, {"Chicago",      -87.6f,  41.9f, 2},
    {"Miami",        -80.2f,  25.8f, 2}, {"Los Angeles", -118.2f,  34.1f, 2},
    {"Seattle",     -122.3f,  47.6f, 2}, {"Mexico City",  -99.1f,  19.4f, 2},
    {"Bogota",       -74.1f,   4.7f, 2}, {"Buenos Aires", -58.4f, -34.6f, 2},
    {"Santiago",     -70.7f, -33.4f, 2}
};

static int GeoHitTestCountry(double lon, double lat)
{
    int x100 = (int)(lon * 100.0);
    int y100 = (int)(lat * 100.0);
    int p;

    for (p = 0; p < GEO_MAP_POLY_COUNT; p++)
    {
        const GeoMapPoly *pl = &kGeoMapPolys[p];
        int i, j, inside = 0;
        const GeoVert100 *v;

        if (x100 < pl->minLon100 || x100 > pl->maxLon100 ||
            y100 < pl->minLat100 || y100 > pl->maxLat100)
            continue;

        v = &kGeoMapVerts[pl->vertStart];
        for (i = 0, j = pl->vertCount - 1; i < pl->vertCount; j = i++)
        {
            int yi = v[i].lat100, yj = v[j].lat100;
            if (((yi > y100) != (yj > y100)) &&
                (x100 < (int)((double)(v[j].lon100 - v[i].lon100) * (double)(y100 - yi) / (double)(yj - yi) + (double)v[i].lon100)))
                inside = !inside;
        }
        if (inside)
            return (int)pl->countryIdx;
    }
    return -1;
}

/* ------------------------------------------------------------------------- */
/* Camera / Projection Helpers (2D Equirectangular & 3D Orthographic Globe)  */
/* ------------------------------------------------------------------------- */
static void GeoGetGlobeParams(RECT mapRc, double *outCx, double *outCy, double *outR)
{
    double w = (double)(mapRc.right - mapRc.left);
    double h = (double)(mapRc.bottom - mapRc.top);
    double minDim = (w < h) ? w : h;
    if (minDim < 40.0) minDim = 40.0;
    *outCx = (double)mapRc.left + w * 0.5;
    *outCy = (double)mapRc.top + h * 0.5;
    *outR = minDim * 0.43 * g_geoZoom;
}

static void GeoClampCamera(void)
{
    if (g_geoMode3D)
    {
        if (g_geoZoom < 1.0) g_geoZoom = 1.0;
        if (g_geoZoom > 12.0) g_geoZoom = 12.0;
        while (g_geoCenterLon > 180.0) g_geoCenterLon -= 360.0;
        while (g_geoCenterLon < -180.0) g_geoCenterLon += 360.0;
        if (g_geoCenterLat < -82.0) g_geoCenterLat = -82.0;
        if (g_geoCenterLat > 82.0) g_geoCenterLat = 82.0;
    }
    else
    {
        double halfSpanLon, halfSpanLat;
        if (g_geoZoom < 1.0) g_geoZoom = 1.0;
        if (g_geoZoom > 16.0) g_geoZoom = 16.0;

        halfSpanLon = 180.0 / g_geoZoom;
        halfSpanLat = (GEO_MAX_LAT - GEO_MIN_LAT) * 0.5 / g_geoZoom;

        if (g_geoCenterLon - halfSpanLon < -180.0) g_geoCenterLon = -180.0 + halfSpanLon;
        if (g_geoCenterLon + halfSpanLon >  180.0) g_geoCenterLon =  180.0 - halfSpanLon;
        if (g_geoCenterLat - halfSpanLat < GEO_MIN_LAT) g_geoCenterLat = GEO_MIN_LAT + halfSpanLat;
        if (g_geoCenterLat + halfSpanLat > GEO_MAX_LAT) g_geoCenterLat = GEO_MAX_LAT - halfSpanLat;
    }
}

static POINT GeoProject(double lon, double lat, RECT mapRc)
{
    POINT pt;
    double w = (double)(mapRc.right - mapRc.left);
    double h = (double)(mapRc.bottom - mapRc.top);
    double halfSpanLon = 180.0 / g_geoZoom;
    double halfSpanLat = (GEO_MAX_LAT - GEO_MIN_LAT) * 0.5 / g_geoZoom;
    double minLon = g_geoCenterLon - halfSpanLon;
    double maxLat = g_geoCenterLat + halfSpanLat;
    double nx = (lon - minLon) / (2.0 * halfSpanLon);
    double ny = (maxLat - lat) / (2.0 * halfSpanLat);

    pt.x = mapRc.left + (int)(nx * w);
    pt.y = mapRc.top + (int)(ny * h);
    return pt;
}

/* Projects (lon, lat) at radial multiplier rMul (1.0 = Earth surface, >1.0 = orbit/arc).
   Returns 1 if visible (not occluded by the Earth sphere), 0 if hidden behind the globe. */
static int GeoProject3D(double lon, double lat, double rMul, RECT mapRc, POINT *outPt, double *outZ)
{
    double cx, cy, R;
    double deg2rad = GEO_PI / 180.0;
    double phi = lat * deg2rad;
    double phi0 = g_geoCenterLat * deg2rad;
    double dLam = (lon - g_geoCenterLon) * deg2rad;
    double cPhi = cos(phi), sPhi = sin(phi);
    double cPhi0 = cos(phi0), sPhi0 = sin(phi0);
    double cDL = cos(dLam), sDL = sin(dLam);
    double x3 = cPhi * sDL;
    double y3 = cPhi0 * sPhi - sPhi0 * cPhi * cDL;
    double z3 = sPhi0 * sPhi + cPhi0 * cPhi * cDL;

    GeoGetGlobeParams(mapRc, &cx, &cy, &R);
    if (outPt)
    {
        outPt->x = (LONG)(cx + x3 * rMul * R + 0.5);
        outPt->y = (LONG)(cy - y3 * rMul * R + 0.5);
    }
    if (outZ)
        *outZ = z3;

    if (rMul <= 1.001)
        return (z3 >= 0.0) ? 1 : 0;
    /* Elevated object (satellite/arc): visible if in front of limb plane OR peeking past horizon */
    if (z3 >= 0.0)
        return 1;
    return ((x3 * x3 + y3 * y3) * rMul * rMul >= 1.0) ? 1 : 0;
}

static int GeoProjectAny(double lon, double lat, double rMul, RECT mapRc, POINT *outPt)
{
    if (g_geoMode3D)
        return GeoProject3D(lon, lat, rMul, mapRc, outPt, NULL);
    if (outPt)
        *outPt = GeoProject(lon, lat, mapRc);
    return 1;
}

static int GeoUnproject3D(int sx, int sy, RECT mapRc, double *outLon, double *outLat)
{
    double cx, cy, R, nx, ny, rho2, rho, sinC, cosC, phi0, lam0, latRad, lonRad;
    double deg2rad = GEO_PI / 180.0;

    GeoGetGlobeParams(mapRc, &cx, &cy, &R);
    if (R < 5.0)
        return 0;
    nx = ((double)sx - cx) / R;
    ny = (cy - (double)sy) / R;
    rho2 = nx * nx + ny * ny;
    if (rho2 > 1.0)
        return 0;

    phi0 = g_geoCenterLat * deg2rad;
    lam0 = g_geoCenterLon * deg2rad;
    rho = sqrt(rho2);
    if (rho < 1e-7)
    {
        latRad = phi0;
        lonRad = lam0;
    }
    else
    {
        sinC = rho;
        cosC = sqrt(1.0 - rho2);
        latRad = asin(cosC * sin(phi0) + (ny * sinC * cos(phi0)) / rho);
        lonRad = lam0 + atan2(nx * sinC, rho * cos(phi0) * cosC - ny * sin(phi0) * sinC);
    }

    *outLat = latRad / deg2rad;
    *outLon = lonRad / deg2rad;
    while (*outLon > 180.0) *outLon -= 360.0;
    while (*outLon < -180.0) *outLon += 360.0;
    return 1;
}

static void GeoUnproject(int sx, int sy, RECT mapRc, double *outLon, double *outLat)
{
    double w = (double)(mapRc.right - mapRc.left);
    double h = (double)(mapRc.bottom - mapRc.top);
    double halfSpanLon = 180.0 / g_geoZoom;
    double halfSpanLat = (GEO_MAX_LAT - GEO_MIN_LAT) * 0.5 / g_geoZoom;
    double nx = (w > 1.0) ? ((double)(sx - mapRc.left) / w) : 0.5;
    double ny = (h > 1.0) ? ((double)(sy - mapRc.top) / h) : 0.5;

    *outLon = (g_geoCenterLon - halfSpanLon) + nx * (2.0 * halfSpanLon);
    *outLat = (g_geoCenterLat + halfSpanLat) - ny * (2.0 * halfSpanLat);
}

static void GeoResetView(void)
{
    g_geoZoom = 1.0;
    if (g_geoMode3D)
    {
        g_geoCenterLon = g_geoHomeReady ? g_geoHomeLon : -10.0;
        g_geoCenterLat = g_geoHomeReady ? g_geoHomeLat : 26.0;
    }
    else
    {
        g_geoCenterLon = 0.0;
        g_geoCenterLat = (GEO_MIN_LAT + GEO_MAX_LAT) * 0.5;
    }
    GeoClampCamera();
}

static void GeoFitAllNodes(void)
{
    double minLon = g_geoHomeLon, maxLon = g_geoHomeLon;
    double minLat = g_geoHomeLat, maxLat = g_geoHomeLat;
    int i, count = 0;
    double spanLon, spanLat, zLon, zLat, targetZ;

    for (i = 0; i < g_geoNodeCount; i++)
    {
        if (!GeoNodeMatchesActiveFilter(&g_geoNodes[i]))
            continue;
        if (g_geoNodes[i].lon < minLon) minLon = g_geoNodes[i].lon;
        if (g_geoNodes[i].lon > maxLon) maxLon = g_geoNodes[i].lon;
        if (g_geoNodes[i].lat < minLat) minLat = g_geoNodes[i].lat;
        if (g_geoNodes[i].lat > maxLat) maxLat = g_geoNodes[i].lat;
        count++;
    }
    if (count == 0)
    {
        GeoResetView();
        return;
    }

    spanLon = (maxLon - minLon) * 1.35;
    spanLat = (maxLat - minLat) * 1.45;
    if (spanLon < 28.0) spanLon = 28.0;
    if (spanLat < 18.0) spanLat = 18.0;

    zLon = (g_geoMode3D ? 160.0 : 360.0) / spanLon;
    zLat = (g_geoMode3D ? 130.0 : (GEO_MAX_LAT - GEO_MIN_LAT)) / spanLat;
    targetZ = (zLon < zLat) ? zLon : zLat;
    if (targetZ < 1.0) targetZ = 1.0;
    if (targetZ > 5.5) targetZ = 5.5;

    g_geoZoom = targetZ;
    g_geoCenterLon = (minLon + maxLon) * 0.5;
    g_geoCenterLat = (minLat + maxLat) * 0.5;
    GeoClampCamera();
}

static void GeoFocusLonLat(double lon, double lat, double minZoom)
{
    if (g_geoZoom < minZoom)
        g_geoZoom = minZoom;
    g_geoCenterLon = lon;
    g_geoCenterLat = lat;
    GeoClampCamera();
}

static void GeoZoomAt(double factor, int anchorX, int anchorY)
{
    double beforeLon, beforeLat;
    double maxZ = g_geoMode3D ? 12.0 : 16.0;
    double newZoom = g_geoZoom * factor;
    if (newZoom < 1.0) newZoom = 1.0;
    if (newZoom > maxZ) newZoom = maxZ;

    if (g_geoMode3D)
    {
        if (factor > 1.0 && g_geoMapRc.right > g_geoMapRc.left + 10 &&
            GeoUnproject3D(anchorX, anchorY, g_geoMapRc, &beforeLon, &beforeLat))
        {
            double blend = 0.22;
            double dLon = beforeLon - g_geoCenterLon;
            while (dLon > 180.0) dLon -= 360.0;
            while (dLon < -180.0) dLon += 360.0;
            g_geoCenterLon += dLon * blend;
            g_geoCenterLat += (beforeLat - g_geoCenterLat) * blend;
        }
        g_geoZoom = newZoom;
    }
    else if (g_geoMapRc.right > g_geoMapRc.left + 10)
    {
        double w = (double)(g_geoMapRc.right - g_geoMapRc.left);
        double h = (double)(g_geoMapRc.bottom - g_geoMapRc.top);
        double nx = (double)(anchorX - g_geoMapRc.left) / w;
        double ny = (double)(anchorY - g_geoMapRc.top) / h;
        double newHalfLon, newHalfLat;

        GeoUnproject(anchorX, anchorY, g_geoMapRc, &beforeLon, &beforeLat);
        g_geoZoom = newZoom;
        newHalfLon = 180.0 / g_geoZoom;
        newHalfLat = (GEO_MAX_LAT - GEO_MIN_LAT) * 0.5 / g_geoZoom;
        g_geoCenterLon = beforeLon - (nx - 0.5) * (2.0 * newHalfLon);
        g_geoCenterLat = beforeLat + (ny - 0.5) * (2.0 * newHalfLat);
    }
    else
    {
        g_geoZoom = newZoom;
    }
    GeoClampCamera();
}

/* ------------------------------------------------------------------------- */
/* Drawing Helpers                                                           */
/* ------------------------------------------------------------------------- */
static void GeoDrawMapPoly100(HDC dc, const GeoMapPoly *pl, RECT mapRc,
                              double minLon, double invSpanLon, double maxLat, double invSpanLat)
{
    int i, n = pl->vertCount;
    double w = (double)(mapRc.right - mapRc.left);
    double h = (double)(mapRc.bottom - mapRc.top);
    const GeoVert100 *v = &kGeoMapVerts[pl->vertStart];

    if (n < 3) return;
    if (n > 2048) n = 2048;

    for (i = 0; i < n; i++)
    {
        double nx = ((double)v[i].lon100 * 0.01 - minLon) * invSpanLon;
        double ny = (maxLat - (double)v[i].lat100 * 0.01) * invSpanLat;
        g_geoPolyPts[i].x = mapRc.left + (LONG)(nx * w);
        g_geoPolyPts[i].y = mapRc.top + (LONG)(ny * h);
    }
    Polygon(dc, g_geoPolyPts, n);
}

static void GeoDrawSolarTerminator(HDC dc, RECT mapRc)
{
    SYSTEMTIME st;
    int dayOfYear;
    static const int mdays[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    double utcHours, declDeg, declRad, subSolarLon;
    POINT termPts[75];
    POINT nightPoly[78];
    int i, n = 0;
    COLORREF termCol = g_ui.isDark ? RGB(72, 98, 140) : RGB(120, 142, 172);
    COLORREF nightFill = g_ui.isDark ? RGB(6, 10, 18) : RGB(210, 220, 234);
    HPEN pen, oldPen;
    HBRUSH br, oldBr;
    POINT sunPt;

    GetSystemTime(&st);
    dayOfYear = mdays[(st.wMonth - 1) % 12] + st.wDay;
    utcHours = (double)st.wHour + (double)st.wMinute / 60.0 + (double)st.wSecond / 3600.0;
    declDeg = -23.44 * cos((2.0 * GEO_PI / 365.0) * (dayOfYear + 10.0));
    if (fabs(declDeg) < 0.35)
        declDeg = (declDeg >= 0.0) ? 0.35 : -0.35;
    declRad = declDeg * GEO_PI / 180.0;
    subSolarLon = 180.0 - utcHours * 15.0;
    while (subSolarLon > 180.0) subSolarLon -= 360.0;
    while (subSolarLon < -180.0) subSolarLon += 360.0;

    for (i = 0; i <= 72; i++)
    {
        double lon = -180.0 + (double)i * 5.0;
        double haRad = (lon - subSolarLon) * GEO_PI / 180.0;
        double lat = atan(-cos(haRad) / tan(declRad)) * 180.0 / GEO_PI;
        if (lat < GEO_MIN_LAT) lat = GEO_MIN_LAT;
        if (lat > GEO_MAX_LAT) lat = GEO_MAX_LAT;
        termPts[n] = GeoProject(lon, lat, mapRc);
        nightPoly[n] = termPts[n];
        n++;
    }

    /* Close night polygon toward the dark pole */
    {
        double darkPoleLat = (declDeg > 0.0) ? GEO_MIN_LAT : GEO_MAX_LAT;
        nightPoly[n++] = GeoProject(180.0, darkPoleLat, mapRc);
        nightPoly[n++] = GeoProject(-180.0, darkPoleLat, mapRc);
    }

    br = CreateSolidBrush(nightFill);
    oldBr = (HBRUSH)SelectObject(dc, br);
    oldPen = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
    Polygon(dc, nightPoly, n);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBr);
    DeleteObject(br);

    pen = CreatePen(PS_DASH, 1, termCol);
    oldPen = (HPEN)SelectObject(dc, pen);
    Polyline(dc, termPts, 73);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    /* Subtle Sun marker at subsolar point */
    sunPt = GeoProject(subSolarLon, declDeg, mapRc);
    if (PtInRect(&mapRc, sunPt))
    {
        HBRUSH sb = CreateSolidBrush(RGB(251, 191, 36));
        HPEN sp = CreatePen(PS_SOLID, 1, UiBlendColor(RGB(251, 191, 36), g_ui.isDark ? RGB(10, 15, 25) : RGB(228, 236, 246), 120));
        oldBr = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
        oldPen = (HPEN)SelectObject(dc, sp);
        Ellipse(dc, sunPt.x - 8, sunPt.y - 8, sunPt.x + 9, sunPt.y + 9);
        SelectObject(dc, sb);
        SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, sunPt.x - 4, sunPt.y - 4, sunPt.x + 5, sunPt.y + 5);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBr);
        DeleteObject(sb);
        DeleteObject(sp);
    }
}

static void GeoDrawBezierArc(HDC dc, POINT a, POINT b, COLORREF col, COLORREF oceanBg,
                             int connCount, float phase, int highlight)
{
    POINT ctrl;
    int dx = b.x - a.x;
    int dy = b.y - a.y;
    double dist = sqrt((double)(dx * dx + dy * dy));
    int lift = (int)(dist * 0.24);
    HPEN glowPen, pen, oldPen;
    POINT pts[29];
    int i, pulseCount;
    COLORREF glowCol = UiBlendColor(col, oceanBg, highlight ? 130 : 72);

    if (lift < 16) lift = 16;
    if (lift > 150) lift = 150;
    ctrl.x = (a.x + b.x) / 2;
    ctrl.y = ((a.y + b.y) / 2) - lift;

    for (i = 0; i <= 28; i++)
    {
        float t = (float)i / 28.0f;
        float u = 1.0f - t;
        pts[i].x = (LONG)(u * u * a.x + 2.0f * u * t * ctrl.x + t * t * b.x);
        pts[i].y = (LONG)(u * u * a.y + 2.0f * u * t * ctrl.y + t * t * b.y);
    }

    /* Soft outer halo */
    glowPen = CreatePen(PS_SOLID, highlight ? 5 : (connCount >= 4 ? 4 : 3), glowCol);
    oldPen = (HPEN)SelectObject(dc, glowPen);
    Polyline(dc, pts, 29);
    SelectObject(dc, oldPen);
    DeleteObject(glowPen);

    /* Crisp core arc */
    pen = CreatePen(PS_SOLID, highlight ? 2 : 1, col);
    oldPen = (HPEN)SelectObject(dc, pen);
    Polyline(dc, pts, 29);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    /* Animated traveling data packet dots along the arc (1..3 based on connCount) */
    pulseCount = (connCount >= 6) ? 3 : (connCount >= 2 ? 2 : 1);
    {
        HBRUSH br = CreateSolidBrush(highlight ? RGB(255, 255, 255) : UiBlendColor(RGB(255, 255, 255), col, 210));
        HPEN np = (HPEN)GetStockObject(NULL_PEN);
        HBRUSH oldB = (HBRUSH)SelectObject(dc, br);
        HPEN oldP = (HPEN)SelectObject(dc, np);
        int r = highlight ? 4 : 3;
        int p;
        for (p = 0; p < pulseCount; p++)
        {
            float t = fmodf(phase + (float)p / (float)pulseCount, 1.0f);
            float u = 1.0f - t;
            int px = (int)(u * u * a.x + 2.0f * u * t * ctrl.x + t * t * b.x);
            int py = (int)(u * u * a.y + 2.0f * u * t * ctrl.y + t * t * b.y);
            Ellipse(dc, px - r, py - r, px + r + 1, py + r + 1);
        }
        SelectObject(dc, oldP);
        SelectObject(dc, oldB);
        DeleteObject(br);
    }
}

/* ------------------------------------------------------------------------- */
/* 3D Globe Rendering, Great-Circle Arcs, Servers, Cables & Satellites       */
/* ------------------------------------------------------------------------- */
static void GeoDrawMapPoly3D(HDC dc, const GeoMapPoly *pl, double cx, double cy, double R,
                             double cPhi0, double sPhi0, double lam0Rad)
{
    int i, n = pl->vertCount, outN = 0, visCount = 0;
    const GeoVert100 *v = &kGeoMapVerts[pl->vertStart];
    double deg2rad = GEO_PI / 180.0;
    double prevX = 0.0, prevY = 0.0, prevZ = 0.0;
    int hasPrev = 0;

    if (n < 3) return;
    if (n > 1500) n = 1500;

    for (i = 0; i < n; i++)
    {
        double lat = (double)v[i].lat100 * 0.01 * deg2rad;
        double lon = (double)v[i].lon100 * 0.01 * deg2rad;
        double cPhi = cos(lat), sPhi = sin(lat);
        double dL = lon - lam0Rad;
        double cDL = cos(dL), sDL = sin(dL);
        double x3 = cPhi * sDL;
        double y3 = cPhi0 * sPhi - sPhi0 * cPhi * cDL;
        double z3 = sPhi0 * sPhi + cPhi0 * cPhi * cDL;

        if (z3 >= 0.0) visCount++;

        /* Smoothly emit exact horizon crossing point when straddling the limb */
        if (hasPrev && ((prevZ >= 0.0) != (z3 >= 0.0)) && outN < 2046)
        {
            double denom = prevZ - z3;
            double t = (fabs(denom) > 1e-6) ? (prevZ / denom) : 0.5;
            double ix = prevX + t * (x3 - prevX);
            double iy = prevY + t * (y3 - prevY);
            double ilen = sqrt(ix * ix + iy * iy);
            if (ilen > 1e-6) { ix /= ilen; iy /= ilen; }
            g_geoPolyPts[outN].x = (LONG)(cx + ix * R + 0.5);
            g_geoPolyPts[outN].y = (LONG)(cy - iy * R + 0.5);
            outN++;
        }

        if (outN < 2047)
        {
            double px = x3, py = y3;
            if (z3 < 0.0)
            {
                double len = sqrt(px * px + py * py);
                if (len > 1e-6) { px /= len; py /= len; }
            }
            g_geoPolyPts[outN].x = (LONG)(cx + px * R + 0.5);
            g_geoPolyPts[outN].y = (LONG)(cy - py * R + 0.5);
            outN++;
        }

        prevX = x3; prevY = y3; prevZ = z3;
        hasPrev = 1;
    }

    if (visCount == 0 || outN < 3)
        return;
    Polygon(dc, g_geoPolyPts, outN);
}

/* Draws a true Great-Circle geodesic curve between (lat1,lon1) and (lat2,lon2).
   In 3D mode, curves gracefully over the sphere at elevation maxLift (e.g. 0.0..0.18).
   In 2D mode, splits cleanly across the antimeridian if needed. */
static void GeoDrawGreatCircle(HDC dc, double lat1, double lon1, double lat2, double lon2,
                               RECT mapRc, double maxLift, COLORREF col, COLORREF bgCol,
                               int width, int drawGlow, int pulseCount, float phase, int highlight)
{
    double deg2rad = GEO_PI / 180.0;
    double p1 = lat1 * deg2rad, l1 = lon1 * deg2rad;
    double p2 = lat2 * deg2rad, l2 = lon2 * deg2rad;
    double x1 = cos(p1) * cos(l1), y1 = cos(p1) * sin(l1), z1 = sin(p1);
    double x2 = cos(p2) * cos(l2), y2 = cos(p2) * sin(l2), z2 = sin(p2);
    double dot = x1 * x2 + y1 * y2 + z1 * z2;
    double omega, sinOm;
    int steps = 32, i;
    POINT pts[35];
    unsigned char vis[35];
    HPEN glowPen = NULL, corePen, oldPen;

    if (dot > 1.0) dot = 1.0;
    if (dot < -1.0) dot = -1.0;
    omega = acos(dot);
    sinOm = sin(omega);

    for (i = 0; i <= steps; i++)
    {
        double t = (double)i / (double)steps;
        double ux, uy, uz, lat, lon, rMul;

        if (sinOm < 1e-4)
        {
            ux = x1 + t * (x2 - x1);
            uy = y1 + t * (y2 - y1);
            uz = z1 + t * (z2 - z1);
        }
        else
        {
            double a = sin((1.0 - t) * omega) / sinOm;
            double b = sin(t * omega) / sinOm;
            ux = a * x1 + b * x2;
            uy = a * y1 + b * y2;
            uz = a * z1 + b * z2;
        }
        {
            double len = sqrt(ux * ux + uy * uy + uz * uz);
            if (len > 1e-7) { ux /= len; uy /= len; uz /= len; }
        }
        lat = asin(uz) / deg2rad;
        lon = atan2(uy, ux) / deg2rad;
        rMul = 1.0 + sin(t * GEO_PI) * maxLift;
        vis[i] = (unsigned char)GeoProjectAny(lon, lat, rMul, mapRc, &pts[i]);
    }

    if (drawGlow)
    {
        COLORREF glowCol = UiBlendColor(col, bgCol, highlight ? 135 : 75);
        glowPen = CreatePen(PS_SOLID, highlight ? (width + 4) : (width + 2), glowCol);
        oldPen = (HPEN)SelectObject(dc, glowPen);
        for (i = 0; i < steps; i++)
        {
            if (vis[i] && vis[i + 1])
            {
                if (!g_geoMode3D && abs(pts[i + 1].x - pts[i].x) > (mapRc.right - mapRc.left) / 2)
                    continue;
                MoveToEx(dc, pts[i].x, pts[i].y, NULL);
                LineTo(dc, pts[i + 1].x, pts[i + 1].y);
            }
        }
        SelectObject(dc, oldPen);
        DeleteObject(glowPen);
    }

    corePen = CreatePen(PS_SOLID, width, col);
    oldPen = (HPEN)SelectObject(dc, corePen);
    for (i = 0; i < steps; i++)
    {
        if (vis[i] && vis[i + 1])
        {
            if (!g_geoMode3D && abs(pts[i + 1].x - pts[i].x) > (mapRc.right - mapRc.left) / 2)
                continue;
            MoveToEx(dc, pts[i].x, pts[i].y, NULL);
            LineTo(dc, pts[i + 1].x, pts[i + 1].y);
        }
    }
    SelectObject(dc, oldPen);
    DeleteObject(corePen);

    if (pulseCount > 0)
    {
        HBRUSH br = CreateSolidBrush(highlight ? RGB(255, 255, 255) : UiBlendColor(RGB(255, 255, 255), col, 210));
        HBRUSH oldB = (HBRUSH)SelectObject(dc, br);
        HPEN oldP = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
        int r = highlight ? 4 : 3;
        int p;
        for (p = 0; p < pulseCount; p++)
        {
            float ft = fmodf(phase + (float)p / (float)pulseCount, 1.0f);
            float idxF = ft * (float)steps;
            int idx = (int)idxF;
            float frac = idxF - (float)idx;
            if (idx >= steps) { idx = steps - 1; frac = 1.0f; }
            if (vis[idx] && vis[idx + 1])
            {
                if (!g_geoMode3D && abs(pts[idx + 1].x - pts[idx].x) > (mapRc.right - mapRc.left) / 2)
                    continue;
                {
                    int px = pts[idx].x + (int)((pts[idx + 1].x - pts[idx].x) * frac);
                    int py = pts[idx].y + (int)((pts[idx + 1].y - pts[idx].y) * frac);
                    Ellipse(dc, px - r, py - r, px + r + 1, py + r + 1);
                }
            }
        }
        SelectObject(dc, oldP);
        SelectObject(dc, oldB);
        DeleteObject(br);
    }
}

static void GeoDrawSubseaCables(HDC dc, RECT mapRc, COLORREF oceanCol)
{
    int i;
    COLORREF cableCol = UiBlendColor(RGB(20, 184, 166), oceanCol, g_ui.isDark ? 95 : 115);
    for (i = 0; i < GEO_SUBSEA_CABLE_COUNT; i++)
    {
        const GeoSubseaCable *cb = &kGeoSubseaCables[i];
        GeoDrawGreatCircle(dc, cb->lat1, cb->lon1, cb->lat2, cb->lon2,
                           mapRc, 0.002, cableCol, oceanCol, 1, 0, 0, 0.0f, 0);
    }
}

static void GeoRenderBaseMap3D(HDC dc, int w, int h, const unsigned char countryFlags[GEO_MAP_COUNTRY_COUNT])
{
    RECT localRc = {0, 0, w, h};
    double cx, cy, R;
    double deg2rad = GEO_PI / 180.0;
    double phi0 = g_geoCenterLat * deg2rad;
    double lam0 = g_geoCenterLon * deg2rad;
    double cPhi0 = cos(phi0), sPhi0 = sin(phi0);
    COLORREF spaceBg  = g_ui.isDark ? RGB(5, 8, 16) : RGB(18, 28, 46);
    COLORREF oceanLit = g_ui.isDark ? RGB(17, 36, 64) : RGB(44, 96, 152);
    COLORREF oceanRim = g_ui.isDark ? RGB(7, 15, 29) : RGB(22, 48, 86);
    COLORREF landCol  = g_ui.isDark ? RGB(28, 44, 66) : RGB(166, 194, 178);
    COLORREF landNight = UiBlendColor(landCol, RGB(6, 10, 20), 120);
    COLORREF landHover  = g_ui.isDark ? RGB(48, 74, 110) : RGB(144, 182, 214);
    COLORREF landActive = g_ui.isDark ? RGB(28, 62, 92) : RGB(114, 168, 214);
    COLORREF landRisk   = g_ui.isDark ? RGB(78, 34, 46) : RGB(214, 126, 134);
    COLORREF landBlock  = g_ui.isDark ? RGB(78, 48, 26) : RGB(220, 156, 104);
    COLORREF landFilt   = g_ui.isDark ? RGB(24, 78, 68) : RGB(96, 188, 164);
    COLORREF borderCol  = g_ui.isDark ? RGB(54, 82, 118) : RGB(92, 124, 150);
    COLORREF lakeCol    = g_ui.isDark ? RGB(13, 27, 48) : RGB(36, 78, 128);
    double sunX = 0.0, sunY = 0.0, sunZ = 1.0, declDeg = 0.0, subSolarLon = 0.0;
    HBRUSH brSpace, brLand, brLandNight, brHover, brActive, brRisk, brBlock, brFilt, brLake, oldBr;
    HPEN penBorder, penAccent, penLake, oldPen;
    HRGN hSphereRgn;
    HFONT oldFont;
    int i, p;

    GeoGetGlobeParams(localRc, &cx, &cy, &R);

    /* 1. Deep Space Backdrop + Deterministic Starfield */
    brSpace = CreateSolidBrush(spaceBg);
    FillRect(dc, &localRc, brSpace);
    DeleteObject(brSpace);

    for (i = 0; i < 130; i++)
    {
        unsigned int h1 = (unsigned int)(i * 2654435761u + 1013904223u);
        unsigned int h2 = (unsigned int)((i + 37) * 2246822519u + 3266489917u);
        int sx = (int)(h1 % (unsigned int)(w > 1 ? w : 1));
        int sy = (int)(h2 % (unsigned int)(h > 1 ? h : 1));
        int br = 95 + (int)((h1 >> 16) % 130);
        COLORREF sc = RGB(br, br + 10, br + 26 > 255 ? 255 : br + 26);
        SetPixelV(dc, sx, sy, sc);
        if ((i % 7) == 0 && sx + 1 < w && sy + 1 < h)
        {
            SetPixelV(dc, sx + 1, sy, sc);
            SetPixelV(dc, sx, sy + 1, sc);
        }
    }

    /* 2. Multi-Ring Atmospheric Halo Glow around Earth */
    {
        static const int kHaloPad[5] = {20, 14, 9, 5, 2};
        static const int kHaloAlpha[5] = {24, 48, 82, 130, 195};
        COLORREF atmoCol = g_ui.isDark ? RGB(56, 168, 248) : RGB(84, 184, 255);
        oldPen = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
        for (i = 0; i < 5; i++)
        {
            int rr = (int)R + kHaloPad[i];
            HBRUSH hb = CreateSolidBrush(UiBlendColor(atmoCol, spaceBg, kHaloAlpha[i]));
            oldBr = (HBRUSH)SelectObject(dc, hb);
            Ellipse(dc, (int)cx - rr, (int)cy - rr, (int)cx + rr, (int)cy + rr);
            SelectObject(dc, oldBr);
            DeleteObject(hb);
        }
        SelectObject(dc, oldPen);
    }

    /* 3. Compute Sun Direction for Live 3D Day/Night Lighting */
    if (g_geoShowNight)
    {
        SYSTEMTIME st;
        static const int mdays[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
        int doy;
        double utcHours, dRad, lRad;
        GetSystemTime(&st);
        doy = mdays[(st.wMonth - 1) % 12] + st.wDay;
        utcHours = (double)st.wHour + (double)st.wMinute / 60.0;
        declDeg = -23.44 * cos((2.0 * GEO_PI / 365.0) * (doy + 10.0));
        subSolarLon = 180.0 - utcHours * 15.0;
        while (subSolarLon > 180.0) subSolarLon -= 360.0;
        while (subSolarLon < -180.0) subSolarLon += 360.0;
        dRad = declDeg * deg2rad;
        lRad = subSolarLon * deg2rad;
        sunX = cos(dRad) * cos(lRad);
        sunY = cos(dRad) * sin(lRad);
        sunZ = sin(dRad);
    }

    /* 4. Clip to Exact Spherical Earth Disc */
    hSphereRgn = CreateEllipticRgn((int)(cx - R), (int)(cy - R), (int)(cx + R + 1), (int)(cy + R + 1));
    SaveDC(dc);
    if (hSphereRgn)
        SelectClipRgn(dc, hSphereRgn);

    /* 5. Radial 3D Spherical Ocean Shading (subtle specular highlight) */
    {
        int rings = 14;
        double lightOx = cx - R * 0.24;
        double lightOy = cy - R * 0.24;
        oldPen = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
        for (i = 0; i < rings; i++)
        {
            double frac = 1.0 - (double)i / (double)rings;
            double rad = R * (0.25 + 1.05 * frac);
            double lx = cx + (lightOx - cx) * (1.0 - frac);
            double ly = cy + (lightOy - cy) * (1.0 - frac);
            COLORREF c = UiBlendColor(oceanLit, oceanRim, (int)((1.0 - frac) * 255.0));
            HBRUSH ob = CreateSolidBrush(c);
            oldBr = (HBRUSH)SelectObject(dc, ob);
            Ellipse(dc, (int)(lx - rad), (int)(ly - rad), (int)(lx + rad), (int)(ly + rad));
            SelectObject(dc, oldBr);
            DeleteObject(ob);
        }
        SelectObject(dc, oldPen);
    }

    /* 6. 3D Graticule (Parallels & Meridians) */
    {
        int step = (g_geoZoom >= 5.0) ? 10 : (g_geoZoom >= 2.2) ? 15 : 30;
        HPEN gridPen = CreatePen(PS_SOLID, 1, UiBlendColor(RGB(66, 110, 166), oceanRim, 65));
        HPEN eqPen   = CreatePen(PS_DASH, 1, UiBlendColor(RGB(88, 148, 212), oceanRim, 110));
        int latD, lonD;

        oldPen = (HPEN)SelectObject(dc, gridPen);
        /* Meridians */
        for (lonD = -180; lonD < 180; lonD += step)
        {
            POINT prev = {0, 0};
            int prevVis = 0;
            for (latD = -85; latD <= 85; latD += 5)
            {
                POINT cur;
                int v = GeoProject3D((double)lonD, (double)latD, 1.0, localRc, &cur, NULL);
                if (v && prevVis)
                {
                    MoveToEx(dc, prev.x, prev.y, NULL);
                    LineTo(dc, cur.x, cur.y);
                }
                prev = cur; prevVis = v;
            }
        }
        /* Parallels */
        for (latD = -60; latD <= 75; latD += step)
        {
            POINT prev = {0, 0};
            int prevVis = 0;
            SelectObject(dc, (latD == 0) ? eqPen : gridPen);
            for (lonD = -180; lonD <= 180; lonD += 6)
            {
                POINT cur;
                int v = GeoProject3D((double)lonD, (double)latD, 1.0, localRc, &cur, NULL);
                if (v && prevVis)
                {
                    MoveToEx(dc, prev.x, prev.y, NULL);
                    LineTo(dc, cur.x, cur.y);
                }
                prev = cur; prevVis = v;
            }
        }
        SelectObject(dc, oldPen);
        DeleteObject(gridPen);
        DeleteObject(eqPen);
    }

    /* 7. Submarine Fiber-Optic Backbone Cables on Ocean Floor */
    if (g_geoShowCables)
        GeoDrawSubseaCables(dc, localRc, oceanRim);

    /* 8. All 228 Natural Earth 50m Countries Projected onto 3D Sphere */
    brLand      = CreateSolidBrush(landCol);
    brLandNight = CreateSolidBrush(landNight);
    brHover     = CreateSolidBrush(landHover);
    brActive    = CreateSolidBrush(landActive);
    brRisk      = CreateSolidBrush(landRisk);
    brBlock     = CreateSolidBrush(landBlock);
    brFilt      = CreateSolidBrush(landFilt);
    penBorder   = CreatePen(PS_SOLID, 1, borderCol);
    penAccent   = CreatePen(PS_SOLID, 1, g_ui.accent);

    oldBr = (HBRUSH)SelectObject(dc, brLand);
    oldPen = (HPEN)SelectObject(dc, penBorder);
    for (p = 0; p < GEO_MAP_POLY_COUNT; p++)
    {
        const GeoMapPoly *pl = &kGeoMapPolys[p];
        int ci = (int)pl->countryIdx;
        unsigned char fl = (ci >= 0 && ci < GEO_MAP_COUNTRY_COUNT) ? countryFlags[ci] : 0;
        int isHov = (ci == g_geoHoverCountryIdx);
        int isFilt = (ci >= 0 && ci < GEO_MAP_COUNTRY_COUNT &&
                      g_geoFilterCountry[0] && _stricmp(kGeoMapCountries[ci].cc, g_geoFilterCountry) == 0);
        HBRUSH useBr = brLand;
        HPEN usePen = penBorder;

        if (isFilt)      { useBr = brFilt;   usePen = penAccent; }
        else if (isHov)  { useBr = brHover;  usePen = penAccent; }
        else if (fl & 4) { useBr = brBlock; }
        else if (fl & 2) { useBr = brRisk; }
        else if (fl & 1) { useBr = brActive; }
        else if (g_geoShowNight && ci >= 0 && ci < GEO_MAP_COUNTRY_COUNT)
        {
            double clat = (double)kGeoMapCountries[ci].labelLat100 * 0.01 * deg2rad;
            double clon = (double)kGeoMapCountries[ci].labelLon100 * 0.01 * deg2rad;
            double dot = cos(clat) * cos(clon) * sunX + cos(clat) * sin(clon) * sunY + sin(clat) * sunZ;
            if (dot < -0.05)
                useBr = brLandNight;
        }

        SelectObject(dc, useBr);
        SelectObject(dc, usePen);
        GeoDrawMapPoly3D(dc, pl, cx, cy, R, cPhi0, sPhi0, lam0);
    }
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBr);
    DeleteObject(brLand);
    DeleteObject(brLandNight);
    DeleteObject(brHover);
    DeleteObject(brActive);
    DeleteObject(brRisk);
    DeleteObject(brBlock);
    DeleteObject(brFilt);
    DeleteObject(penBorder);
    DeleteObject(penAccent);

    /* 9. Major Lakes & Inland Seas on 3D Sphere */
    brLake = CreateSolidBrush(lakeCol);
    penLake = CreatePen(PS_SOLID, 1, borderCol);
    oldBr = (HBRUSH)SelectObject(dc, brLake);
    oldPen = (HPEN)SelectObject(dc, penLake);
    for (p = 0; p < GEO_MAP_LAKE_COUNT; p++)
        GeoDrawMapPoly3D(dc, &kGeoMapLakes[p], cx, cy, R, cPhi0, sPhi0, lam0);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBr);
    DeleteObject(brLake);
    DeleteObject(penLake);

    /* 10. Live 3D Solar Terminator Curve + Subsolar Sun Marker */
    if (g_geoShowNight)
    {
        double dRad = declDeg * deg2rad;
        HPEN termPen = CreatePen(PS_DASH, 1, RGB(251, 191, 36));
        POINT prev = {0, 0};
        int prevVis = 0;
        POINT sunPt;
        if (fabs(declDeg) < 0.35)
            dRad = (declDeg >= 0.0 ? 0.35 : -0.35) * deg2rad;

        oldPen = (HPEN)SelectObject(dc, termPen);
        for (i = 0; i <= 72; i++)
        {
            double lon = -180.0 + (double)i * 5.0;
            double ha = (lon - subSolarLon) * deg2rad;
            double lat = atan(-cos(ha) / tan(dRad)) / deg2rad;
            POINT cur;
            int v = GeoProject3D(lon, lat, 1.0, localRc, &cur, NULL);
            if (v && prevVis)
            {
                MoveToEx(dc, prev.x, prev.y, NULL);
                LineTo(dc, cur.x, cur.y);
            }
            prev = cur; prevVis = v;
        }
        SelectObject(dc, oldPen);
        DeleteObject(termPen);

        if (GeoProject3D(subSolarLon, declDeg, 1.0, localRc, &sunPt, NULL))
        {
            HBRUSH sb = CreateSolidBrush(RGB(251, 191, 36));
            HPEN sp = CreatePen(PS_SOLID, 1, RGB(254, 240, 138));
            oldBr = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
            oldPen = (HPEN)SelectObject(dc, sp);
            Ellipse(dc, sunPt.x - 8, sunPt.y - 8, sunPt.x + 9, sunPt.y + 9);
            SelectObject(dc, sb);
            SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, sunPt.x - 4, sunPt.y - 4, sunPt.x + 5, sunPt.y + 5);
            SelectObject(dc, oldPen);
            SelectObject(dc, oldBr);
            DeleteObject(sb);
            DeleteObject(sp);
        }
    }

    /* 11. Country Name Labels on Front Hemisphere */
    SetBkMode(dc, TRANSPARENT);
    oldFont = (HFONT)SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    {
        RECT usedLbl[80];
        int usedN = 0;
        int zoom10 = (int)(g_geoZoom * 10.0 + 0.5);
        COLORREF lblCol = g_ui.isDark ? RGB(104, 134, 170) : RGB(214, 230, 246);
        COLORREF lblAct = g_ui.isDark ? RGB(178, 212, 246) : RGB(255, 255, 255);

        for (i = 0; i < GEO_MAP_COUNTRY_COUNT && usedN < 80; i++)
        {
            const GeoMapCountry *ct = &kGeoMapCountries[i];
            int isHov = (i == g_geoHoverCountryIdx);
            int isAct = (countryFlags[i] != 0);
            POINT pt;
            double z3 = 0.0;
            SIZE sz = {0, 0};
            RECT lr, tmp;
            int k, ov = 0;

            if (!isHov && zoom10 < ct->minZoom10)
                continue;
            if (!GeoProject3D((double)ct->labelLon100 * 0.01, (double)ct->labelLat100 * 0.01, 1.0, localRc, &pt, &z3))
                continue;
            if (z3 < 0.22 && !isHov)
                continue;
            if (pt.x < 24 || pt.x > w - 24 || pt.y < 68 || pt.y > h - 28)
                continue;

            GetTextExtentPoint32A(dc, ct->name, (int)strlen(ct->name), &sz);
            SetRect(&lr, pt.x - sz.cx / 2 - 2, pt.y - sz.cy / 2, pt.x + sz.cx / 2 + 2, pt.y + sz.cy / 2);
            for (k = 0; k < usedN; k++)
                if (IntersectRect(&tmp, &lr, &usedLbl[k])) { ov = 1; break; }
            if (!ov)
            {
                usedLbl[usedN++] = lr;
                SetTextColor(dc, (isHov || isAct) ? lblAct : lblCol);
                DrawTextA(dc, ct->name, -1, &lr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            }
        }
    }
    SelectObject(dc, oldFont);

    /* Restore clip region and draw crisp atmospheric rim */
    RestoreDC(dc, -1);
    if (hSphereRgn)
        DeleteObject(hSphereRgn);

    {
        HPEN rimPen = CreatePen(PS_SOLID, 2, UiBlendColor(RGB(72, 184, 255), spaceBg, 175));
        oldBr = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
        oldPen = (HPEN)SelectObject(dc, rimPen);
        Ellipse(dc, (int)(cx - R), (int)(cy - R), (int)(cx + R + 1), (int)(cy + R + 1));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBr);
        DeleteObject(rimPen);
    }
}

/* Draws Major Global Servers / Cloud Regions / IXP Mega-Hubs */
static void GeoDrawMajorServers(HDC dc, RECT mapRc)
{
    int i;
    COLORREF srvCol = RGB(168, 85, 247);   /* Vivid Violet */
    COLORREF srvRim = RGB(233, 213, 255);  /* Soft Lavender */
    HBRUSH brCore = CreateSolidBrush(srvCol);
    HPEN penRim = CreatePen(PS_SOLID, 1, srvRim);
    HPEN penHov = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
    HBRUSH oldB = (HBRUSH)SelectObject(dc, brCore);
    HPEN oldP = (HPEN)SelectObject(dc, penRim);

    ZeroMemory(g_geoServerVis, sizeof(g_geoServerVis));
    for (i = 0; i < GEO_MAJOR_SERVER_COUNT && i < 64; i++)
    {
        const GeoMajorServer *sv = &kGeoMajorServers[i];
        POINT pt;
        int vis;
        int hl = (i == g_geoHoverServerIdx);

        if (sv->tier == 2 && g_geoZoom < 1.5 && !hl)
            continue;
        vis = GeoProjectAny(sv->lon, sv->lat, 1.0, mapRc, &pt);
        if (!vis || !PtInRect(&mapRc, pt))
            continue;

        g_geoServerPts[i] = pt;
        g_geoServerVis[i] = 1;

        /* Diamond server-cluster icon */
        {
            int r = hl ? 6 : (sv->tier == 1 ? 4 : 3);
            POINT dia[4] = {
                {pt.x, pt.y - r},
                {pt.x + r, pt.y},
                {pt.x, pt.y + r},
                {pt.x - r, pt.y}
            };
            SelectObject(dc, brCore);
            SelectObject(dc, hl ? penHov : penRim);
            Polygon(dc, dia, 4);
        }

        if ((g_geoZoom >= 2.2 && sv->tier == 1) || hl)
        {
            RECT lr = {pt.x + 7, pt.y - 7, pt.x + 120, pt.y + 8};
            SetTextColor(dc, hl ? RGB(255, 255, 255) : RGB(216, 180, 254));
            DrawTextA(dc, sv->city, -1, &lr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
    }

    SelectObject(dc, oldP);
    SelectObject(dc, oldB);
    DeleteObject(brCore);
    DeleteObject(penRim);
    DeleteObject(penHov);
}

/* Computes live orbital (lat, lon) of satellite index i at time secNow */
static void GeoComputeSatLatLon(int idx, double secNow, double *outLat, double *outLon)
{
    const GeoSatelliteDef *sat = &kGeoSatellites[idx];
    double deg2rad = GEO_PI / 180.0;
    if (sat->speedDegPerSec <= 0.0001)
    {
        *outLat = sat->inclDeg;
        *outLon = sat->raanDeg;
        return;
    }
    {
        double u = (sat->phaseDeg + secNow * sat->speedDegPerSec) * deg2rad;
        double inc = sat->inclDeg * deg2rad;
        double latRad = asin(sin(inc) * sin(u));
        double lonDeg = sat->raanDeg + atan2(cos(inc) * sin(u), cos(u)) / deg2rad;
        while (lonDeg > 180.0) lonDeg -= 360.0;
        while (lonDeg < -180.0) lonDeg += 360.0;
        *outLat = latRad / deg2rad;
        *outLon = lonDeg;
    }
}

/* Draws Live Orbiting Satellites (LEO / MEO / GEO) + Orbital Rings */
static void GeoDrawSatellites(HDC dc, RECT mapRc, COLORREF bgCol)
{
    double secNow = (double)GetTickCount64() * 0.001;
    int i;

    ZeroMemory(g_geoSatVis, sizeof(g_geoSatVis));

    /* Subtle GEO equatorial belt & ISS orbital ring in 3D mode */
    if (g_geoMode3D)
    {
        int k;
        HPEN geoBelt = CreatePen(PS_DOT, 1, UiBlendColor(RGB(244, 114, 182), bgCol, 70));
        HPEN oldP = (HPEN)SelectObject(dc, geoBelt);
        POINT prev = {0, 0};
        int prevVis = 0;
        for (k = 0; k <= 72; k++)
        {
            double lon = -180.0 + (double)k * 5.0;
            POINT cur;
            int v = GeoProject3D(lon, 0.0, 1.300, mapRc, &cur, NULL);
            if (v && prevVis)
            {
                MoveToEx(dc, prev.x, prev.y, NULL);
                LineTo(dc, cur.x, cur.y);
            }
            prev = cur; prevVis = v;
        }
        SelectObject(dc, oldP);
        DeleteObject(geoBelt);
    }

    /* Draw orbital track for ISS (index 0) and any currently hovered satellite */
    for (i = 0; i < GEO_SATELLITE_COUNT && i < 32; i++)
    {
        const GeoSatelliteDef *sat = &kGeoSatellites[i];
        int drawTrack = (i == 0 || i == g_geoHoverSatIdx);
        double lat, lon;
        POINT pt;
        int vis;

        if (drawTrack && sat->speedDegPerSec > 0.001)
        {
            HPEN tp = CreatePen(PS_DOT, 1, UiBlendColor(sat->color, bgCol, (i == g_geoHoverSatIdx) ? 175 : 80));
            HPEN oldP = (HPEN)SelectObject(dc, tp);
            double deg2rad = GEO_PI / 180.0;
            double inc = sat->inclDeg * deg2rad;
            POINT prev = {0, 0};
            int prevVis = 0, k;
            for (k = 0; k <= 72; k++)
            {
                double u = (double)k * 5.0 * deg2rad;
                double tLat = asin(sin(inc) * sin(u)) / deg2rad;
                double tLon = sat->raanDeg + atan2(cos(inc) * sin(u), cos(u)) / deg2rad;
                POINT cur;
                int v;
                while (tLon > 180.0) tLon -= 360.0;
                while (tLon < -180.0) tLon += 360.0;
                v = GeoProjectAny(tLon, tLat, 1.0 + sat->altRadiusRatio, mapRc, &cur);
                if (v && prevVis)
                {
                    if (g_geoMode3D || abs(cur.x - prev.x) < (mapRc.right - mapRc.left) / 2)
                    {
                        MoveToEx(dc, prev.x, prev.y, NULL);
                        LineTo(dc, cur.x, cur.y);
                    }
                }
                prev = cur; prevVis = v;
            }
            SelectObject(dc, oldP);
            DeleteObject(tp);
        }

        GeoComputeSatLatLon(i, secNow, &lat, &lon);
        g_geoSatLat[i] = lat;
        g_geoSatLon[i] = lon;
        vis = GeoProjectAny(lon, lat, 1.0 + sat->altRadiusRatio, mapRc, &pt);
        if (!vis || !PtInRect(&mapRc, pt))
            continue;

        g_geoSatPts[i] = pt;
        g_geoSatVis[i] = 1;

        /* Draw satellite icon: central bus + two solar-panel wings + subtle nadir beam */
        {
            int hl = (i == g_geoHoverSatIdx);
            HPEN wingPen = CreatePen(PS_SOLID, hl ? 2 : 1, sat->color);
            HBRUSH bodyBr = CreateSolidBrush(hl ? RGB(255, 255, 255) : sat->color);
            HPEN oldP = (HPEN)SelectObject(dc, wingPen);
            HBRUSH oldB = (HBRUSH)SelectObject(dc, bodyBr);
            int wSpan = hl ? 8 : 5;

            /* Subtle nadir projection line down to Earth surface in 3D mode */
            if (g_geoMode3D && (hl || i == 0))
            {
                POINT gnd;
                if (GeoProject3D(lon, lat, 1.0, mapRc, &gnd, NULL))
                {
                    HPEN np = CreatePen(PS_DOT, 1, UiBlendColor(sat->color, bgCol, 110));
                    SelectObject(dc, np);
                    MoveToEx(dc, pt.x, pt.y, NULL);
                    LineTo(dc, gnd.x, gnd.y);
                    SelectObject(dc, wingPen);
                    DeleteObject(np);
                }
            }

            /* Solar wings */
            MoveToEx(dc, pt.x - wSpan, pt.y - 2, NULL);
            LineTo(dc, pt.x + wSpan, pt.y + 2);
            /* Satellite body */
            Rectangle(dc, pt.x - 2, pt.y - 2, pt.x + 3, pt.y + 3);

            if (i == 0 || hl)
            {
                RECT lr = {pt.x + 8, pt.y - 8, pt.x + 128, pt.y + 8};
                SetTextColor(dc, hl ? RGB(255, 255, 255) : sat->color);
                DrawTextA(dc, sat->name, -1, &lr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            }

            SelectObject(dc, oldB);
            SelectObject(dc, oldP);
            DeleteObject(wingPen);
            DeleteObject(bodyBr);
        }
    }
}

/* Draws the real multi-hop traceroute path for the currently selected node */
static void GeoDrawTracedRoute(HDC dc, RECT mapRc, const GeoMapNode *selNd, COLORREF bgCol)
{
    GeoTraceHop hops[GEO_TRACE_MAX_HOPS];
    int hopN = 0, i;
    double prevLat = g_geoHomeLat, prevLon = g_geoHomeLon;
    int hopBadgeNum = 0;

    if (!selNd) return;

    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);
    if (strcmp(g_geoTraceIp, selNd->ip) == 0 && g_geoTraceHopCount > 0)
    {
        hopN = g_geoTraceHopCount;
        memcpy(hops, g_geoTraceHops, (size_t)hopN * sizeof(GeoTraceHop));
    }
    LeaveCriticalSection(&g_geoLock);

    if (hopN == 0)
        return;

    /* Draw gold hop-by-hop geodesic segments */
    for (i = 0; i < hopN; i++)
    {
        if (hops[i].geoState != 1)
            continue;
        /* Skip zero-distance jumps */
        if (fabs(hops[i].lat - prevLat) > 0.05 || fabs(hops[i].lon - prevLon) > 0.05)
        {
            GeoDrawGreatCircle(dc, prevLat, prevLon, hops[i].lat, hops[i].lon,
                               mapRc, g_geoMode3D ? 0.065 : 0.0,
                               RGB(250, 204, 21), bgCol, 2, 1, 2,
                               g_geoAnimPhase * 1.4f + (float)i * 0.2f, 1);
        }
        prevLat = hops[i].lat;
        prevLon = hops[i].lon;
    }
    /* Final leg to destination if last resolved hop differs */
    if (fabs(selNd->lat - prevLat) > 0.05 || fabs(selNd->lon - prevLon) > 0.05)
    {
        GeoDrawGreatCircle(dc, prevLat, prevLon, selNd->lat, selNd->lon,
                           mapRc, g_geoMode3D ? 0.065 : 0.0,
                           RGB(250, 204, 21), bgCol, 2, 1, 2,
                           g_geoAnimPhase * 1.4f, 1);
    }

    /* Draw numbered hop badges and update cached screen positions */
    EnterCriticalSection(&g_geoLock);
    for (i = 0; i < hopN && i < g_geoTraceHopCount; i++)
    {
        POINT pt;
        int vis;
        g_geoTraceHops[i].visible = 0;
        if (hops[i].geoState != 1)
            continue;
        hopBadgeNum++;
        vis = GeoProjectAny(hops[i].lon, hops[i].lat, 1.0, mapRc, &pt);
        if (!vis || !PtInRect(&mapRc, pt))
            continue;
        g_geoTraceHops[i].screenX = pt.x;
        g_geoTraceHops[i].screenY = pt.y;
        g_geoTraceHops[i].visible = 1;

        {
            int hl = (i == g_geoHoverHopIdx);
            int r = hl ? 8 : 6;
            HBRUSH hb = CreateSolidBrush(hl ? RGB(255, 255, 255) : RGB(245, 158, 11));
            HPEN hp = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
            HBRUSH oldB = (HBRUSH)SelectObject(dc, hb);
            HPEN oldP = (HPEN)SelectObject(dc, hp);
            char numTxt[16];
            RECT nr = {pt.x - r, pt.y - r, pt.x + r + 1, pt.y + r + 1};

            Ellipse(dc, pt.x - r, pt.y - r, pt.x + r + 1, pt.y + r + 1);
            snprintf(numTxt, sizeof(numTxt), "%d", hopBadgeNum);
            SetTextColor(dc, RGB(15, 23, 42));
            DrawTextA(dc, numTxt, -1, &nr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);

            SelectObject(dc, oldP);
            SelectObject(dc, oldB);
            DeleteObject(hb);
            DeleteObject(hp);
        }
    }
    LeaveCriticalSection(&g_geoLock);
}

static void GeoDrawChip(HDC dc, RECT rc, const char *label, int active, int hovered, COLORREF activeCol)
{
    COLORREF bg = active ? activeCol
                : hovered ? g_ui.bgBtnHover
                : (g_ui.isDark ? RGB(17, 24, 39) : RGB(255, 255, 255));
    COLORREF bd = active ? activeCol : (hovered ? g_ui.accent : g_ui.border);
    COLORREF fg = active ? RGB(255, 255, 255) : g_ui.textPrimary;

    UiDrawRoundedRect(dc, rc, 6, bg, bd, 1);
    SetTextColor(dc, fg);
    DrawTextA(dc, label, -1, &rc, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
}

static void GeoCopySummaryToClipboard(HWND hwnd)
{
    char buf[4096];
    int off = 0, i;
    off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                    "WinMon Geo-Radar Summary (%d active endpoints)\r\n"
                    "Home: %s (%.2f, %.2f)\r\n\r\n",
                    g_geoNodeCount, g_geoHomeLabel, g_geoHomeLat, g_geoHomeLon);
    for (i = 0; i < g_geoNodeCount && off < (int)sizeof(buf) - 180; i++)
    {
        const GeoMapNode *nd = &g_geoNodes[i];
        if (!GeoNodeMatchesActiveFilter(nd))
            continue;
        off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                        "%s (PID %lu) -> %s [%s] %s, %s (%s) | %d km | %s%s%s%s%s\r\n",
                        nd->proc, (unsigned long)nd->pid, nd->ip, nd->ports,
                        nd->city[0] ? nd->city : "?", nd->country, nd->cc,
                        nd->distKm, nd->isp,
                        nd->asn[0] ? " | " : "", nd->asn,
                        nd->ipBlocked ? " [IP-BLOCKED]" : nd->blocked ? " [APP-BLOCKED]" : "",
                        nd->isProxy ? " [PROXY/VPN]" : nd->highRisk ? " [HIGH-RISK]" : "");
    }
    CopiarTextoClipboard(hwnd, buf);
}

/* ------------------------------------------------------------------------- */
/* Right-Click Context Menu                                                  */
/* ------------------------------------------------------------------------- */
static void GeoShowContextMenu(HWND hwnd, POINT clientPt)
{
    int i, found = -1, bestD2 = 18 * 18;
    HMENU hMenu;
    POINT scrPt = clientPt;
    UINT cmd;

    if (PtInRect(&g_geoMapRc, clientPt))
    {
        for (i = 0; i < g_geoNodeCount; i++)
        {
            if (!g_geoNodes[i].visible) continue;
            {
                int dx = clientPt.x - g_geoNodes[i].screenX;
                int dy = clientPt.y - g_geoNodes[i].screenY;
                int d2 = dx * dx + dy * dy;
                if (d2 < bestD2)
                {
                    bestD2 = d2;
                    found = i;
                }
            }
        }
    }
    else if (g_geoShowPanel && PtInRect(&g_geoPanelRc, clientPt))
    {
        for (i = 0; i < g_geoListRowCount; i++)
        {
            if (PtInRect(&g_geoListRowRc[i], clientPt))
            {
                found = g_geoListRowNodeIdx[i];
                break;
            }
        }
    }

    hMenu = CreatePopupMenu();
    if (!hMenu)
        return;

    ClientToScreen(hwnd, &scrPt);

    if (found >= 0 && found < g_geoNodeCount)
    {
        GeoMapNode snap = g_geoNodes[found];
        char txt[160];
        g_geoSelectIdx = found;
        InvalidateRect(hwnd, NULL, FALSE);

        snprintf(txt, sizeof(txt), "%s (PID %lu) - %s", snap.proc, (unsigned long)snap.pid, snap.ip);
        AppendMenuA(hMenu, MF_STRING | MF_GRAYED, 0, txt);
        AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
        snprintf(txt, sizeof(txt), snap.blocked ? "Unblock %s in Windows Firewall" : "Block %s in Windows Firewall", snap.proc);
        AppendMenuA(hMenu, MF_STRING | (snap.pid <= 4 ? MF_GRAYED : 0), 101, txt);
        snprintf(txt, sizeof(txt), snap.ipBlocked ? "Unblock IP %s in Windows Firewall" : "Block IP %s in Windows Firewall", snap.ip);
        AppendMenuA(hMenu, MF_STRING, 111, txt);
        AppendMenuA(hMenu, MF_STRING | (snap.pid <= 4 ? MF_GRAYED : 0), 102, "Security Inspect (Signature & SHA-256)...");
        AppendMenuA(hMenu, MF_STRING | (snap.pid <= 4 ? MF_GRAYED : 0), 103, "Open Process History");
        AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(hMenu, MF_STRING, 104, "Ping Endpoint Now (RTT)");
        AppendMenuA(hMenu, MF_STRING, 110, "Trace Connection Path (Hops)");
        snprintf(txt, sizeof(txt), "Filter Connections by %s", snap.proc);
        AppendMenuA(hMenu, MF_STRING, 105, txt);
        AppendMenuA(hMenu, MF_STRING, 106, "Focus / Zoom to Endpoint");
        AppendMenuA(hMenu, MF_STRING, 107, "Copy IP Address");
        AppendMenuA(hMenu, MF_STRING, 108, "Lookup IP in Browser (ipinfo.io)");
        AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(hMenu, MF_STRING | (snap.pid <= 4 ? MF_GRAYED : 0), 109, "Terminate Process");

        cmd = (UINT)TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, scrPt.x, scrPt.y, 0, hwnd, NULL);
        DestroyMenu(hMenu);

        switch (cmd)
        {
        case 101:
            FwToggleProcessBlock(hMainWindow, snap.pid, snap.proc);
            GeoRadar_SyncConnections();
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case 111:
            FwToggleIpBlock(hMainWindow, snap.ip);
            GeoRadar_SyncConnections();
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case 102:
            SecurityInspector_Open(hMainWindow, 1, snap.pid, snap.proc);
            break;
        case 103:
            if (snap.pid > 4)
                AbrirDetalheProcesso(snap.pid, snap.proc);
            break;
        case 104:
            GeoTriggerPing(snap.ip, 1);
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case 110:
            GeoTriggerTrace(snap.ip, 1);
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case 105:
            if (hEditLig)
                SetWindowTextA(hEditLig, snap.proc);
            break;
        case 106:
            GeoFocusLonLat(snap.lon, snap.lat, 3.0);
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case 107:
            CopiarTextoClipboard(hwnd, snap.ip);
            break;
        case 108:
        {
            char url[160];
            snprintf(url, sizeof(url), "https://ipinfo.io/%s", snap.ip);
            ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
            break;
        }
        case 109:
        {
            char msg[160];
            snprintf(msg, sizeof(msg), "Terminate %s (PID %lu)?", snap.proc, (unsigned long)snap.pid);
            if (snap.pid > 4 && MessageBoxA(hMainWindow, msg, "WinMon", MB_YESNO | MB_ICONWARNING) == IDYES)
            {
                HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, snap.pid);
                if (hp) { TerminateProcess(hp, 0); CloseHandle(hp); }
            }
            break;
        }
        }
    }
    else
    {
        int hovC = g_geoHoverCountryIdx;
        if (hovC >= 0 && hovC < GEO_MAP_COUNTRY_COUNT)
        {
            char cTitle[80];
            snprintf(cTitle, sizeof(cTitle), "%s (%s)", kGeoMapCountries[hovC].name, kGeoMapCountries[hovC].cc);
            AppendMenuA(hMenu, MF_STRING | MF_GRAYED, 0, cTitle);
            snprintf(cTitle, sizeof(cTitle), "Filter by %s (%s)", kGeoMapCountries[hovC].name, kGeoMapCountries[hovC].cc);
            AppendMenuA(hMenu, MF_STRING, 209, cTitle);
            snprintf(cTitle, sizeof(cTitle), "Zoom to %s", kGeoMapCountries[hovC].name);
            AppendMenuA(hMenu, MF_STRING, 210, cTitle);
            AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
        }
        AppendMenuA(hMenu, MF_STRING, 201, "Fit All Active Nodes (F)");
        AppendMenuA(hMenu, MF_STRING, 202, "Reset World View 1:1 (R / 1)");
        AppendMenuA(hMenu, MF_STRING, 211, "Jump to Europe (2)");
        AppendMenuA(hMenu, MF_STRING, 212, "Jump to Americas (3)");
        AppendMenuA(hMenu, MF_STRING, 213, "Jump to Asia-Pacific (4)");
        AppendMenuA(hMenu, MF_STRING, 214, "Jump to Home Beacon (5)");
        AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(hMenu, MF_STRING | (g_geoMode3D ? MF_CHECKED : 0), 216, "3D Globe View (V)");
        AppendMenuA(hMenu, MF_STRING | (g_geoShowServers ? MF_CHECKED : 0), 217, "Show Major Servers / IXPs (S)");
        AppendMenuA(hMenu, MF_STRING | (g_geoShowSats ? MF_CHECKED : 0), 218, "Show Orbiting Satellites (T)");
        AppendMenuA(hMenu, MF_STRING | (g_geoShowCables ? MF_CHECKED : 0), 219, "Show Submarine Fiber Cables (C)");
        AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(hMenu, MF_STRING | (g_geoShowArcs ? MF_CHECKED : 0), 203, "Show Connection Arcs");
        AppendMenuA(hMenu, MF_STRING | (g_geoShowLabels ? MF_CHECKED : 0), 204, "Show City & Process Labels (L)");
        AppendMenuA(hMenu, MF_STRING | (g_geoShowHeat ? MF_CHECKED : 0), 205, "Show Traffic Heatmap (H)");
        AppendMenuA(hMenu, MF_STRING | (g_geoShowNight ? MF_CHECKED : 0), 206, "Show Live Day/Night Terminator (N)");
        AppendMenuA(hMenu, MF_STRING | (g_geoShowRings ? MF_CHECKED : 0), 215, "Show Distance Range Rings & Sweep (G)");
        AppendMenuA(hMenu, MF_STRING | (g_geoShowPanel ? MF_CHECKED : 0), 207, "Show Live Side Panel (P)");
        AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(hMenu, MF_STRING, 220, "Ping All Visible Endpoints");
        AppendMenuA(hMenu, MF_STRING, 208, "Copy Geo-Radar Summary to Clipboard");

        cmd = (UINT)TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, scrPt.x, scrPt.y, 0, hwnd, NULL);
        DestroyMenu(hMenu);

        switch (cmd)
        {
        case 201: GeoFitAllNodes(); break;
        case 202: GeoResetView(); break;
        case 211: GeoFocusLonLat(12.0, 49.0, 3.4); break;
        case 212: GeoFocusLonLat(-82.0, 18.0, 2.0); break;
        case 213: GeoFocusLonLat(116.0, 16.0, 2.2); break;
        case 214: GeoFocusLonLat(g_geoHomeLon, g_geoHomeLat, 4.5); break;
        case 216: g_geoMode3D = !g_geoMode3D; GeoClampCamera(); break;
        case 217: g_geoShowServers = !g_geoShowServers; break;
        case 218: g_geoShowSats = !g_geoShowSats; break;
        case 219: g_geoShowCables = !g_geoShowCables; break;
        case 203: g_geoShowArcs = !g_geoShowArcs; break;
        case 204: g_geoShowLabels = !g_geoShowLabels; break;
        case 205: g_geoShowHeat = !g_geoShowHeat; break;
        case 206: g_geoShowNight = !g_geoShowNight; break;
        case 215: g_geoShowRings = !g_geoShowRings; break;
        case 207: g_geoShowPanel = !g_geoShowPanel; break;
        case 220: GeoTriggerPingAll(); break;
        case 208: GeoCopySummaryToClipboard(hwnd); break;
        case 209:
            if (hovC >= 0 && hovC < GEO_MAP_COUNTRY_COUNT)
            {
                if (_stricmp(g_geoFilterCountry, kGeoMapCountries[hovC].cc) == 0)
                    g_geoFilterCountry[0] = '\0';
                else
                    strncpy_s(g_geoFilterCountry, sizeof(g_geoFilterCountry), kGeoMapCountries[hovC].cc, _TRUNCATE);
                g_geoPanelScroll = 0;
            }
            break;
        case 210:
            if (hovC >= 0 && hovC < GEO_MAP_COUNTRY_COUNT)
                GeoFocusLonLat((double)kGeoMapCountries[hovC].labelLon100 * 0.01,
                               (double)kGeoMapCountries[hovC].labelLat100 * 0.01, 3.0);
            break;
        }
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

/* ------------------------------------------------------------------------- */
/* Window Procedure                                                          */
/* ------------------------------------------------------------------------- */
static int GeoPointOverInteractive(POINT pt)
{
    int i;
    if (PtInRect(&g_geoBtnZoomIn, pt) || PtInRect(&g_geoBtnZoomOut, pt) ||
        PtInRect(&g_geoBtnFit, pt) || PtInRect(&g_geoBtnReset, pt) ||
        PtInRect(&g_geoTog3D, pt) ||
        PtInRect(&g_geoChipAll, pt) || PtInRect(&g_geoChipRisk, pt) ||
        PtInRect(&g_geoChipBlocked, pt) || PtInRect(&g_geoChipCountry, pt) ||
        PtInRect(&g_geoTogArcs, pt) || PtInRect(&g_geoTogServers, pt) ||
        PtInRect(&g_geoTogSats, pt) || PtInRect(&g_geoTogCables, pt) ||
        PtInRect(&g_geoTogLabels, pt) ||
        PtInRect(&g_geoTogHeat, pt) || PtInRect(&g_geoTogNight, pt) ||
        PtInRect(&g_geoTogRings, pt) || PtInRect(&g_geoTogPanel, pt) ||
        PtInRect(&g_geoMiniMapRc, pt) || PtInRect(&g_geoBtnBlockRc, pt) ||
        PtInRect(&g_geoBtnBlockIpRc, pt) ||
        PtInRect(&g_geoBtnInspectRc, pt) || PtInRect(&g_geoBtnTraceRc, pt) ||
        PtInRect(&g_geoBtnPingRc, pt) ||
        PtInRect(&g_geoBtnFilterRc, pt) || PtInRect(&g_geoBtnKillRc, pt) ||
        PtInRect(&g_geoBtnClearRc, pt) || PtInRect(&g_geoBtnPingAllRc, pt) ||
        PtInRect(&g_geoSortConnsRc, pt) || PtInRect(&g_geoSortKbpsRc, pt) ||
        PtInRect(&g_geoSortRttRc, pt) || PtInRect(&g_geoSortRiskRc, pt))
        return 1;

    for (i = 0; i < g_geoCountryCount; i++)
        if (PtInRect(&g_geoCountries[i].barRc, pt))
            return 1;
    for (i = 0; i < g_geoListRowCount; i++)
        if (PtInRect(&g_geoListRowRc[i], pt))
            return 1;
    return (g_geoHoverIdx >= 0 || g_geoHoverServerIdx >= 0 || g_geoHoverSatIdx >= 0 || g_geoHoverHopIdx >= 0);
}

static void GeoRenderBaseMap(HDC dc, int w, int h, const unsigned char countryFlags[GEO_MAP_COUNTRY_COUNT])
{
    RECT localRc = {0, 0, w, h};
    COLORREF oceanTop = g_ui.isDark ? RGB(7, 12, 22) : RGB(210, 224, 240);
    COLORREF oceanMid = g_ui.isDark ? RGB(12, 20, 34) : RGB(226, 236, 247);
    COLORREF oceanCol = g_ui.isDark ? RGB(10, 16, 28) : RGB(220, 232, 245);
    COLORREF landCol  = g_ui.isDark ? RGB(26, 38, 56) : RGB(204, 216, 230);
    COLORREF landHover = g_ui.isDark ? RGB(42, 62, 92) : RGB(182, 200, 222);
    COLORREF landActive = g_ui.isDark ? RGB(26, 54, 78) : RGB(182, 212, 236);
    COLORREF landRisk   = g_ui.isDark ? RGB(66, 32, 42) : RGB(236, 194, 198);
    COLORREF landBlock  = g_ui.isDark ? RGB(68, 44, 26) : RGB(238, 208, 182);
    COLORREF landFilt   = g_ui.isDark ? RGB(24, 68, 62) : RGB(172, 224, 208);
    COLORREF coastGlow  = UiBlendColor(g_ui.isDark ? RGB(56, 98, 148) : RGB(130, 158, 190), oceanCol, 95);
    COLORREF borderCol  = g_ui.isDark ? RGB(48, 70, 102) : RGB(148, 166, 188);
    COLORREF lakeCol    = g_ui.isDark ? RGB(12, 22, 38) : RGB(214, 228, 244);
    double halfSpanLon = 180.0 / g_geoZoom;
    double halfSpanLat = (GEO_MAX_LAT - GEO_MIN_LAT) * 0.5 / g_geoZoom;
    double minLon = g_geoCenterLon - halfSpanLon;
    double maxLon = g_geoCenterLon + halfSpanLon;
    double minLat = g_geoCenterLat - halfSpanLat;
    double maxLat = g_geoCenterLat + halfSpanLat;
    double invSpanLon = 1.0 / (2.0 * halfSpanLon);
    double invSpanLat = 1.0 / (2.0 * halfSpanLat);
    int vMinLon100 = (int)(minLon * 100.0) - 50;
    int vMaxLon100 = (int)(maxLon * 100.0) + 50;
    int vMinLat100 = (int)(minLat * 100.0) - 50;
    int vMaxLat100 = (int)(maxLat * 100.0) + 50;
    int i, p;
    HBRUSH brLand, brHover, brActive, brRisk, brBlock, brFilt, brLake, oldBr;
    HPEN penGlow, penBorder, penAccent, penLake, oldPen;
    HFONT oldFont;

    /* 1. Subtle Ocean Bathymetry Gradient (32 horizontal bands) */
    for (i = 0; i < 32; i++)
    {
        int y0 = (i * h) / 32;
        int y1 = ((i + 1) * h) / 32;
        double t = 1.0 - fabs(((double)i + 0.5) / 16.0 - 1.0);
        COLORREF c = UiBlendColor(oceanMid, oceanTop, (int)(t * 255.0));
        HBRUSH br = CreateSolidBrush(c);
        RECT band = {0, y0, w, y1};
        FillRect(dc, &band, br);
        DeleteObject(br);
    }

    /* 2. Live Solar Day/Night Terminator */
    if (g_geoShowNight)
        GeoDrawSolarTerminator(dc, localRc);

    /* 3. Adaptive Lat / Lon Graticule (scales down to 1 deg at deep zoom) */
    {
        int step = (g_geoZoom >= 10.0) ? 1 : (g_geoZoom >= 6.0) ? 2 : (g_geoZoom >= 3.2) ? 5 : (g_geoZoom >= 1.8) ? 15 : 30;
        HPEN penGrid = CreatePen(PS_DOT, 1, g_ui.isDark ? RGB(24, 38, 60) : RGB(196, 210, 228));
        HPEN eqPen = CreatePen(PS_DASH, 1, g_ui.isDark ? RGB(42, 66, 98) : RGB(166, 186, 210));
        HPEN trPen = CreatePen(PS_DOT, 1, g_ui.isDark ? RGB(34, 52, 78) : RGB(184, 200, 218));
        POINT eq = GeoProject(0.0, 0.0, localRc);
        POINT tn = GeoProject(0.0, 23.44, localRc);
        POINT ts = GeoProject(0.0, -23.44, localRc);

        oldPen = (HPEN)SelectObject(dc, penGrid);
        for (i = -180 + step; i < 180; i += step)
        {
            POINT t = GeoProject((double)i, GEO_MAX_LAT, localRc);
            if (t.x >= 0 && t.x <= w)
            {
                MoveToEx(dc, t.x, 0, NULL);
                LineTo(dc, t.x, h);
            }
        }
        for (i = -60; i <= 80; i += step)
        {
            POINT l = GeoProject(-180.0, (double)i, localRc);
            if (l.y >= 0 && l.y <= h)
            {
                MoveToEx(dc, 0, l.y, NULL);
                LineTo(dc, w, l.y);
            }
        }
        SelectObject(dc, eqPen);
        if (eq.y >= 0 && eq.y <= h) { MoveToEx(dc, 0, eq.y, NULL); LineTo(dc, w, eq.y); }
        SelectObject(dc, trPen);
        if (tn.y >= 0 && tn.y <= h) { MoveToEx(dc, 0, tn.y, NULL); LineTo(dc, w, tn.y); }
        if (ts.y >= 0 && ts.y <= h) { MoveToEx(dc, 0, ts.y, NULL); LineTo(dc, w, ts.y); }
        SelectObject(dc, oldPen);
        DeleteObject(penGrid);
        DeleteObject(eqPen);
        DeleteObject(trPen);
    }

    /* 3b. Submarine Fiber-Optic Backbone Cables */
    if (g_geoShowCables)
        GeoDrawSubseaCables(dc, localRc, oceanCol);

    /* 4. Multi-Tier Bathymetric Continental Shelf (deep outer shelf + mid shelf glow) */
    {
        COLORREF deepShelf = UiBlendColor(g_ui.isDark ? RGB(32, 64, 108) : RGB(148, 178, 210), oceanCol, 58);
        HPEN penDeep = CreatePen(PS_SOLID, 7, deepShelf);
        penGlow = CreatePen(PS_SOLID, 3, coastGlow);
        oldBr = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
        oldPen = (HPEN)SelectObject(dc, penDeep);
        for (p = 0; p < GEO_MAP_POLY_COUNT; p++)
        {
            const GeoMapPoly *pl = &kGeoMapPolys[p];
            if (pl->maxLon100 < vMinLon100 || pl->minLon100 > vMaxLon100 ||
                pl->maxLat100 < vMinLat100 || pl->minLat100 > vMaxLat100)
                continue;
            GeoDrawMapPoly100(dc, pl, localRc, minLon, invSpanLon, maxLat, invSpanLat);
        }
        SelectObject(dc, penGlow);
        for (p = 0; p < GEO_MAP_POLY_COUNT; p++)
        {
            const GeoMapPoly *pl = &kGeoMapPolys[p];
            if (pl->maxLon100 < vMinLon100 || pl->minLon100 > vMaxLon100 ||
                pl->maxLat100 < vMinLat100 || pl->minLat100 > vMaxLat100)
                continue;
            GeoDrawMapPoly100(dc, pl, localRc, minLon, invSpanLon, maxLat, invSpanLat);
        }
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBr);
        DeleteObject(penDeep);
        DeleteObject(penGlow);
    }

    /* 5. All 228 Natural Earth 50m Countries with Borders, Elevation Tint & Active/Hover Tinting */
    brLand   = CreateSolidBrush(landCol);
    brHover  = CreateSolidBrush(landHover);
    brActive = CreateSolidBrush(landActive);
    brRisk   = CreateSolidBrush(landRisk);
    brBlock  = CreateSolidBrush(landBlock);
    brFilt   = CreateSolidBrush(landFilt);
    penBorder = CreatePen(PS_SOLID, 1, borderCol);
    penAccent = CreatePen(PS_SOLID, 1, g_ui.accent);

    {
        HBRUSH brLandPolar = CreateSolidBrush(UiBlendColor(g_ui.isDark ? RGB(34, 48, 70) : RGB(218, 226, 236), landCol, 155));
        HBRUSH brLandTrop  = CreateSolidBrush(UiBlendColor(g_ui.isDark ? RGB(22, 42, 54) : RGB(194, 214, 218), landCol, 130));
        oldBr = (HBRUSH)SelectObject(dc, brLand);
        oldPen = (HPEN)SelectObject(dc, penBorder);

        for (p = 0; p < GEO_MAP_POLY_COUNT; p++)
        {
            const GeoMapPoly *pl = &kGeoMapPolys[p];
            int ci = (int)pl->countryIdx;
            unsigned char fl;
            int isHov, isFilt;
            HBRUSH useBr = brLand;
            HPEN usePen = penBorder;

            if (pl->maxLon100 < vMinLon100 || pl->minLon100 > vMaxLon100 ||
                pl->maxLat100 < vMinLat100 || pl->minLat100 > vMaxLat100)
                continue;

            fl = (ci >= 0 && ci < GEO_MAP_COUNTRY_COUNT) ? countryFlags[ci] : 0;
            isHov = (ci == g_geoHoverCountryIdx);
            isFilt = (ci >= 0 && ci < GEO_MAP_COUNTRY_COUNT &&
                      g_geoFilterCountry[0] && _stricmp(kGeoMapCountries[ci].cc, g_geoFilterCountry) == 0);

            if (isFilt)        { useBr = brFilt;   usePen = penAccent; }
            else if (isHov)    { useBr = brHover;  usePen = penAccent; }
            else if (fl & 4)   { useBr = brBlock; }
            else if (fl & 2)   { useBr = brRisk; }
            else if (fl & 1)   { useBr = brActive; }
            else if (ci >= 0 && ci < GEO_MAP_COUNTRY_COUNT)
            {
                int absLat = abs((int)kGeoMapCountries[ci].labelLat100);
                if (absLat >= 5500) useBr = brLandPolar;
                else if (absLat <= 1800) useBr = brLandTrop;
            }

            SelectObject(dc, useBr);
            SelectObject(dc, usePen);
            GeoDrawMapPoly100(dc, pl, localRc, minLon, invSpanLon, maxLat, invSpanLat);
        }

        SelectObject(dc, oldPen);
        SelectObject(dc, oldBr);
        DeleteObject(brLandPolar);
        DeleteObject(brLandTrop);
    }
    DeleteObject(brLand);
    DeleteObject(brHover);
    DeleteObject(brActive);
    DeleteObject(brRisk);
    DeleteObject(brBlock);
    DeleteObject(brFilt);
    DeleteObject(penBorder);
    DeleteObject(penAccent);

    /* 6. 112 Major Lakes & Inland Seas (Caspian Sea, Great Lakes, Baikal, Victoria, etc.) */
    brLake = CreateSolidBrush(lakeCol);
    penLake = CreatePen(PS_SOLID, 1, borderCol);
    oldBr = (HBRUSH)SelectObject(dc, brLake);
    oldPen = (HPEN)SelectObject(dc, penLake);
    for (p = 0; p < GEO_MAP_LAKE_COUNT; p++)
    {
        const GeoMapPoly *pl = &kGeoMapLakes[p];
        if (pl->maxLon100 < vMinLon100 || pl->minLon100 > vMaxLon100 ||
            pl->maxLat100 < vMinLat100 || pl->minLat100 > vMaxLat100)
            continue;
        GeoDrawMapPoly100(dc, pl, localRc, minLon, invSpanLon, maxLat, invSpanLat);
    }
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBr);
    DeleteObject(brLake);
    DeleteObject(penLake);

    /* 7. Zoom-Adaptive Country Name Labels (clean overlap avoidance) */
    SetBkMode(dc, TRANSPARENT);
    oldFont = (HFONT)SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    {
        RECT usedLbl[96];
        int usedN = 0;
        int zoom10 = (int)(g_geoZoom * 10.0 + 0.5);
        COLORREF lblCol = g_ui.isDark ? RGB(92, 118, 152) : RGB(104, 124, 148);
        COLORREF lblActCol = g_ui.isDark ? RGB(154, 186, 224) : RGB(56, 84, 118);

        for (i = 0; i < GEO_MAP_COUNTRY_COUNT && usedN < 96; i++)
        {
            const GeoMapCountry *ct = &kGeoMapCountries[i];
            int isHov = (i == g_geoHoverCountryIdx);
            int isAct = (countryFlags[i] != 0);
            POINT pt;
            SIZE sz = {0, 0};
            RECT lr, tmp;
            int k, ov = 0;

            if (!isHov && zoom10 < ct->minZoom10)
                continue;
            if (ct->labelLon100 < vMinLon100 || ct->labelLon100 > vMaxLon100 ||
                ct->labelLat100 < vMinLat100 || ct->labelLat100 > vMaxLat100)
                continue;

            pt = GeoProject((double)ct->labelLon100 * 0.01, (double)ct->labelLat100 * 0.01, localRc);
            if (pt.x < 30 || pt.x > w - 30 || pt.y < 68 || pt.y > h - 30)
                continue;

            GetTextExtentPoint32A(dc, ct->name, (int)strlen(ct->name), &sz);
            SetRect(&lr, pt.x - sz.cx / 2 - 2, pt.y - sz.cy / 2, pt.x + sz.cx / 2 + 2, pt.y + sz.cy / 2);
            for (k = 0; k < usedN; k++)
            {
                if (IntersectRect(&tmp, &lr, &usedLbl[k])) { ov = 1; break; }
            }
            if (!ov)
            {
                usedLbl[usedN++] = lr;
                SetTextColor(dc, (isHov || isAct) ? lblActCol : lblCol);
                DrawTextA(dc, ct->name, -1, &lr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            }
        }
    }

    /* 8. Subtle Major Internet Hub & Regional Capital Markers (2 Tiers) */
    if (g_geoZoom >= 1.6)
    {
        int hc = (int)(sizeof(kWorldHubs) / sizeof(kWorldHubs[0]));
        HBRUSH hb = CreateSolidBrush(g_ui.isDark ? RGB(88, 122, 166) : RGB(96, 120, 148));
        oldBr = (HBRUSH)SelectObject(dc, hb);
        oldPen = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
        SetTextColor(dc, g_ui.isDark ? RGB(108, 138, 178) : RGB(88, 110, 138));
        for (i = 0; i < hc; i++)
        {
            POINT hp;
            if (kWorldHubs[i].tier == 2 && g_geoZoom < 3.0)
                continue;
            hp = GeoProject(kWorldHubs[i].lon, kWorldHubs[i].lat, localRc);
            if (hp.x > 16 && hp.x < w - 60 && hp.y > 68 && hp.y < h - 28)
            {
                RECT lr = {hp.x + 5, hp.y - 7, hp.x + 96, hp.y + 8};
                int rr = (kWorldHubs[i].tier == 1) ? 2 : 1;
                Ellipse(dc, hp.x - rr, hp.y - rr, hp.x + rr + 1, hp.y + rr + 1);
                DrawTextA(dc, kWorldHubs[i].name, -1, &lr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            }
        }
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBr);
        DeleteObject(hb);
    }

    SelectObject(dc, oldFont);
}

static LRESULT CALLBACK GeoRadarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;

    case WM_TIMER:
        if (wParam == TIMER_ID_GEO_ANIM && g_geoMapMode)
        {
            g_geoAnimPhase += 0.022f;
            if (g_geoAnimPhase >= 1000.0f)
                g_geoAnimPhase = 0.0f;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT)
        {
            if (g_geoDragging)
                SetCursor(LoadCursor(NULL, IDC_SIZEALL));
            else if (g_geoHoverHitHand)
                SetCursor(LoadCursor(NULL, IDC_HAND));
            else
                SetCursor(LoadCursor(NULL, IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_MOUSELEAVE:
        g_geoMouseInside = 0;
        g_geoCursorInMap = 0;
        g_geoHoverIdx = -1;
        g_geoHoverCountryIdx = -1;
        g_geoHoverServerIdx = -1;
        g_geoHoverSatIdx = -1;
        g_geoHoverHopIdx = -1;
        g_geoHoverHitHand = 0;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_MOUSEMOVE:
    {
        int mx = GET_X_LPARAM(lParam);
        int my = GET_Y_LPARAM(lParam);
        POINT pt = {mx, my};
        int i, found = -1, bestD2 = 16 * 16;

        if (!g_geoMouseInside)
        {
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
            g_geoMouseInside = 1;
        }
        g_geoMousePos = pt;

        if (g_geoDragging)
        {
            int dx = mx - g_geoDragStart.x;
            int dy = my - g_geoDragStart.y;
            double mw = (double)(g_geoMapRc.right - g_geoMapRc.left);
            double mh = (double)(g_geoMapRc.bottom - g_geoMapRc.top);
            if (dx * dx + dy * dy > 25)
                g_geoDraggedMoved = 1;
            if (mw > 10.0 && mh > 10.0)
            {
                if (g_geoMode3D)
                {
                    double cx, cy, R, degPerPx;
                    GeoGetGlobeParams(g_geoMapRc, &cx, &cy, &R);
                    degPerPx = (R > 10.0) ? (92.0 / R) : 0.4;
                    g_geoCenterLon = g_geoDragStartLon - (double)dx * degPerPx;
                    g_geoCenterLat = g_geoDragStartLat + (double)dy * degPerPx;
                }
                else
                {
                    double spanLon = 360.0 / g_geoZoom;
                    double spanLat = (GEO_MAX_LAT - GEO_MIN_LAT) / g_geoZoom;
                    g_geoCenterLon = g_geoDragStartLon - ((double)dx / mw) * spanLon;
                    g_geoCenterLat = g_geoDragStartLat + ((double)dy / mh) * spanLat;
                }
                GeoClampCamera();
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        g_geoHoverServerIdx = -1;
        g_geoHoverSatIdx = -1;
        g_geoHoverHopIdx = -1;
        g_geoCursorInMap = PtInRect(&g_geoMapRc, pt);
        if (g_geoCursorInMap)
        {
            if (g_geoMode3D)
            {
                if (GeoUnproject3D(mx, my, g_geoMapRc, &g_geoCursorLon, &g_geoCursorLat))
                    g_geoHoverCountryIdx = GeoHitTestCountry(g_geoCursorLon, g_geoCursorLat);
                else
                {
                    g_geoCursorInMap = 0;
                    g_geoHoverCountryIdx = -1;
                }
            }
            else
            {
                GeoUnproject(mx, my, g_geoMapRc, &g_geoCursorLon, &g_geoCursorLat);
                g_geoHoverCountryIdx = GeoHitTestCountry(g_geoCursorLon, g_geoCursorLat);
            }

            /* 1. Active connection nodes */
            for (i = 0; i < g_geoNodeCount; i++)
            {
                if (!g_geoNodes[i].visible) continue;
                if (g_geoMode3D && !GeoProject3D(g_geoNodes[i].lon, g_geoNodes[i].lat, 1.0, g_geoMapRc, NULL, NULL))
                    continue;
                {
                    int dx = mx - g_geoNodes[i].screenX;
                    int dy = my - g_geoNodes[i].screenY;
                    int d2 = dx * dx + dy * dy;
                    if (d2 < bestD2)
                    {
                        bestD2 = d2;
                        found = i;
                    }
                }
            }

            /* 2. Traced route hops */
            if (found < 0 && g_geoSelectIdx >= 0 && g_geoSelectIdx < g_geoNodeCount)
            {
                int hBest = 13 * 13;
                GeoEnsureLock();
                EnterCriticalSection(&g_geoLock);
                for (i = 0; i < g_geoTraceHopCount; i++)
                {
                    if (!g_geoTraceHops[i].visible) continue;
                    {
                        int dx = mx - g_geoTraceHops[i].screenX;
                        int dy = my - g_geoTraceHops[i].screenY;
                        int d2 = dx * dx + dy * dy;
                        if (d2 < hBest)
                        {
                            hBest = d2;
                            g_geoHoverHopIdx = i;
                        }
                    }
                }
                LeaveCriticalSection(&g_geoLock);
            }

            /* 3. Orbiting satellites */
            if (found < 0 && g_geoHoverHopIdx < 0 && g_geoShowSats)
            {
                int sBest = 14 * 14;
                for (i = 0; i < GEO_SATELLITE_COUNT && i < 32; i++)
                {
                    if (!g_geoSatVis[i]) continue;
                    {
                        int dx = mx - g_geoSatPts[i].x;
                        int dy = my - g_geoSatPts[i].y;
                        int d2 = dx * dx + dy * dy;
                        if (d2 < sBest)
                        {
                            sBest = d2;
                            g_geoHoverSatIdx = i;
                        }
                    }
                }
            }

            /* 4. Major global servers / IXP hubs */
            if (found < 0 && g_geoHoverHopIdx < 0 && g_geoHoverSatIdx < 0 && g_geoShowServers)
            {
                int vBest = 13 * 13;
                for (i = 0; i < GEO_MAJOR_SERVER_COUNT && i < 64; i++)
                {
                    if (!g_geoServerVis[i]) continue;
                    {
                        int dx = mx - g_geoServerPts[i].x;
                        int dy = my - g_geoServerPts[i].y;
                        int d2 = dx * dx + dy * dy;
                        if (d2 < vBest)
                        {
                            vBest = d2;
                            g_geoHoverServerIdx = i;
                        }
                    }
                }
            }
        }
        else if (g_geoShowPanel && PtInRect(&g_geoPanelRc, pt))
        {
            g_geoHoverCountryIdx = -1;
            for (i = 0; i < g_geoListRowCount; i++)
            {
                if (PtInRect(&g_geoListRowRc[i], pt))
                {
                    found = g_geoListRowNodeIdx[i];
                    break;
                }
            }
        }
        else
        {
            g_geoHoverCountryIdx = -1;
        }

        g_geoHoverIdx = found;
        g_geoHoverHitHand = GeoPointOverInteractive(pt);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_MOUSEWHEEL:
    {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);

        if (g_geoShowPanel && PtInRect(&g_geoPanelRc, pt))
        {
            g_geoPanelScroll += (delta > 0) ? -2 : 2;
            if (g_geoPanelScroll < 0) g_geoPanelScroll = 0;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        GeoZoomAt((delta > 0) ? 1.25 : 0.8, pt.x, pt.y);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_LBUTTONDBLCLK:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int i, found = -1, bestD2 = 18 * 18;

        if (PtInRect(&g_geoMapRc, pt))
        {
            for (i = 0; i < g_geoNodeCount; i++)
            {
                if (!g_geoNodes[i].visible) continue;
                {
                    int dx = pt.x - g_geoNodes[i].screenX;
                    int dy = pt.y - g_geoNodes[i].screenY;
                    int d2 = dx * dx + dy * dy;
                    if (d2 < bestD2)
                    {
                        bestD2 = d2;
                        found = i;
                    }
                }
            }
            if (found >= 0 && g_geoNodes[found].pid > 4)
            {
                AbrirDetalheProcesso(g_geoNodes[found].pid, g_geoNodes[found].proc);
                return 0;
            }
            GeoZoomAt(1.8, pt.x, pt.y);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int i;

        SetFocus(hwnd);

        /* Top-right zoom/nav controls */
        if (PtInRect(&g_geoBtnZoomIn, pt))
        {
            GeoZoomAt(1.35, (g_geoMapRc.left + g_geoMapRc.right) / 2, (g_geoMapRc.top + g_geoMapRc.bottom) / 2);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (PtInRect(&g_geoBtnZoomOut, pt))
        {
            GeoZoomAt(0.74, (g_geoMapRc.left + g_geoMapRc.right) / 2, (g_geoMapRc.top + g_geoMapRc.bottom) / 2);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (PtInRect(&g_geoBtnFit, pt))
        {
            GeoFitAllNodes();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (PtInRect(&g_geoBtnReset, pt))
        {
            GeoResetView();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        /* Mode, Filter & Layer chips */
        if (PtInRect(&g_geoTog3D, pt)) { g_geoMode3D = !g_geoMode3D; GeoClampCamera(); InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoChipAll, pt)) { g_geoFilterMode = GEO_FILTER_ALL; g_geoFilterCountry[0] = '\0'; g_geoPanelScroll = 0; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoChipRisk, pt)) { g_geoFilterMode = (g_geoFilterMode == GEO_FILTER_RISK) ? GEO_FILTER_ALL : GEO_FILTER_RISK; g_geoPanelScroll = 0; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoChipBlocked, pt)) { g_geoFilterMode = (g_geoFilterMode == GEO_FILTER_BLOCKED) ? GEO_FILTER_ALL : GEO_FILTER_BLOCKED; g_geoPanelScroll = 0; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (g_geoFilterCountry[0] && PtInRect(&g_geoChipCountry, pt)) { g_geoFilterCountry[0] = '\0'; g_geoPanelScroll = 0; InvalidateRect(hwnd, NULL, FALSE); return 0; }

        if (PtInRect(&g_geoTogArcs, pt)) { g_geoShowArcs = !g_geoShowArcs; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoTogServers, pt)) { g_geoShowServers = !g_geoShowServers; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoTogSats, pt)) { g_geoShowSats = !g_geoShowSats; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoTogCables, pt)) { g_geoShowCables = !g_geoShowCables; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoTogLabels, pt)) { g_geoShowLabels = !g_geoShowLabels; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoTogHeat, pt)) { g_geoShowHeat = !g_geoShowHeat; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoTogNight, pt)) { g_geoShowNight = !g_geoShowNight; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoTogRings, pt)) { g_geoShowRings = !g_geoShowRings; InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (PtInRect(&g_geoTogPanel, pt)) { g_geoShowPanel = !g_geoShowPanel; InvalidateRect(hwnd, NULL, FALSE); return 0; }

        /* Mini-map click-to-jump navigation */
        if (!IsRectEmpty(&g_geoMiniMapRc) && PtInRect(&g_geoMiniMapRc, pt))
        {
            double nx = (double)(pt.x - g_geoMiniMapRc.left) / (double)(g_geoMiniMapRc.right - g_geoMiniMapRc.left);
            double ny = (double)(pt.y - g_geoMiniMapRc.top) / (double)(g_geoMiniMapRc.bottom - g_geoMiniMapRc.top);
            g_geoCenterLon = -180.0 + nx * 360.0;
            g_geoCenterLat = GEO_MAX_LAT - ny * (GEO_MAX_LAT - GEO_MIN_LAT);
            GeoClampCamera();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        /* Bottom action bar buttons */
        if (g_geoSelectIdx >= 0 && g_geoSelectIdx < g_geoNodeCount)
        {
            GeoMapNode snap = g_geoNodes[g_geoSelectIdx];
            if (PtInRect(&g_geoBtnBlockRc, pt))
            {
                FwToggleProcessBlock(hMainWindow, snap.pid, snap.proc);
                GeoRadar_SyncConnections();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (PtInRect(&g_geoBtnBlockIpRc, pt))
            {
                FwToggleIpBlock(hMainWindow, snap.ip);
                GeoRadar_SyncConnections();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (PtInRect(&g_geoBtnInspectRc, pt))
            {
                if (snap.pid > 4)
                    SecurityInspector_Open(hMainWindow, 1, snap.pid, snap.proc);
                return 0;
            }
            if (PtInRect(&g_geoBtnTraceRc, pt))
            {
                GeoTriggerTrace(snap.ip, 1);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (PtInRect(&g_geoBtnPingRc, pt))
            {
                GeoTriggerPing(snap.ip, 1);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (PtInRect(&g_geoBtnFilterRc, pt))
            {
                if (hEditLig)
                    SetWindowTextA(hEditLig, snap.proc);
                return 0;
            }
            if (PtInRect(&g_geoBtnKillRc, pt))
            {
                char txt[160];
                snprintf(txt, sizeof(txt), "Terminate %s (PID %lu)?", snap.proc, (unsigned long)snap.pid);
                if (snap.pid > 4 && MessageBoxA(hMainWindow, txt, "WinMon", MB_YESNO | MB_ICONWARNING) == IDYES)
                {
                    HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, snap.pid);
                    if (hp) { TerminateProcess(hp, 0); CloseHandle(hp); }
                }
                return 0;
            }
            if (PtInRect(&g_geoBtnClearRc, pt))
            {
                g_geoSelectIdx = -1;
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }

        /* Side panel interactions */
        if (g_geoShowPanel && PtInRect(&g_geoPanelRc, pt))
        {
            if (PtInRect(&g_geoBtnPingAllRc, pt))
            {
                GeoTriggerPingAll();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (PtInRect(&g_geoSortConnsRc, pt)) { g_geoSortMode = GEO_SORT_CONNS; g_geoPanelScroll = 0; InvalidateRect(hwnd, NULL, FALSE); return 0; }
            if (PtInRect(&g_geoSortKbpsRc, pt))  { g_geoSortMode = GEO_SORT_KBPS;  g_geoPanelScroll = 0; InvalidateRect(hwnd, NULL, FALSE); return 0; }
            if (PtInRect(&g_geoSortRttRc, pt))   { g_geoSortMode = GEO_SORT_RTT;   g_geoPanelScroll = 0; InvalidateRect(hwnd, NULL, FALSE); return 0; }
            if (PtInRect(&g_geoSortRiskRc, pt))  { g_geoSortMode = GEO_SORT_RISK;  g_geoPanelScroll = 0; InvalidateRect(hwnd, NULL, FALSE); return 0; }

            for (i = 0; i < g_geoCountryCount; i++)
            {
                if (PtInRect(&g_geoCountries[i].barRc, pt))
                {
                    if (_stricmp(g_geoFilterCountry, g_geoCountries[i].cc) == 0)
                        g_geoFilterCountry[0] = '\0';
                    else
                    {
                        strncpy_s(g_geoFilterCountry, sizeof(g_geoFilterCountry), g_geoCountries[i].cc, _TRUNCATE);
                        if (g_geoCountries[i].nodeCount > 0)
                            GeoFocusLonLat(g_geoCountries[i].sumLon / g_geoCountries[i].nodeCount,
                                           g_geoCountries[i].sumLat / g_geoCountries[i].nodeCount, 2.2);
                    }
                    g_geoPanelScroll = 0;
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            for (i = 0; i < g_geoListRowCount; i++)
            {
                if (PtInRect(&g_geoListRowRc[i], pt))
                {
                    int idx = g_geoListRowNodeIdx[i];
                    if (idx >= 0 && idx < g_geoNodeCount)
                    {
                        g_geoSelectIdx = idx;
                        GeoFocusLonLat(g_geoNodes[idx].lon, g_geoNodes[idx].lat, 2.0);
                        GeoTriggerPing(g_geoNodes[idx].ip, 0);
                        GeoTriggerTrace(g_geoNodes[idx].ip, 0);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    return 0;
                }
            }
            return 0;
        }

        /* Start potential drag on map */
        if (PtInRect(&g_geoMapRc, pt))
        {
            g_geoDragging = 1;
            g_geoDraggedMoved = 0;
            g_geoDragStart = pt;
            g_geoDragStartLon = g_geoCenterLon;
            g_geoDragStartLat = g_geoCenterLat;
            SetCapture(hwnd);
        }
        return 0;
    }

    case WM_LBUTTONUP:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int wasDragged = g_geoDraggedMoved;
        if (g_geoDragging)
        {
            g_geoDragging = 0;
            g_geoDraggedMoved = 0;
            ReleaseCapture();
        }
        if (!wasDragged && PtInRect(&g_geoMapRc, pt))
        {
            int i, found = -1, bestD2 = 18 * 18;
            for (i = 0; i < g_geoNodeCount; i++)
            {
                if (!g_geoNodes[i].visible) continue;
                {
                    int dx = pt.x - g_geoNodes[i].screenX;
                    int dy = pt.y - g_geoNodes[i].screenY;
                    int d2 = dx * dx + dy * dy;
                    if (d2 < bestD2)
                    {
                        bestD2 = d2;
                        found = i;
                    }
                }
            }
            g_geoSelectIdx = found;
            if (found >= 0 && found < g_geoNodeCount)
            {
                GeoTriggerPing(g_geoNodes[found].ip, 0);
                GeoTriggerTrace(g_geoNodes[found].ip, 0);
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_RBUTTONUP:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        GeoShowContextMenu(hwnd, pt);
        return 0;
    }

    case WM_KEYDOWN:
    {
        double panStep = 20.0 / g_geoZoom;
        switch (wParam)
        {
        case VK_OEM_PLUS:
        case VK_ADD:
            GeoZoomAt(1.3, (g_geoMapRc.left + g_geoMapRc.right) / 2, (g_geoMapRc.top + g_geoMapRc.bottom) / 2);
            break;
        case VK_OEM_MINUS:
        case VK_SUBTRACT:
            GeoZoomAt(0.77, (g_geoMapRc.left + g_geoMapRc.right) / 2, (g_geoMapRc.top + g_geoMapRc.bottom) / 2);
            break;
        case VK_LEFT:  g_geoCenterLon -= panStep; GeoClampCamera(); break;
        case VK_RIGHT: g_geoCenterLon += panStep; GeoClampCamera(); break;
        case VK_UP:    g_geoCenterLat += panStep * 0.7; GeoClampCamera(); break;
        case VK_DOWN:  g_geoCenterLat -= panStep * 0.7; GeoClampCamera(); break;
        case 'R':      GeoResetView(); break;
        case '1':      GeoResetView(); break;
        case '2':      GeoFocusLonLat(12.0, 49.0, 3.4); break;
        case '3':      GeoFocusLonLat(-82.0, 18.0, 2.0); break;
        case '4':      GeoFocusLonLat(116.0, 16.0, 2.2); break;
        case '5':      GeoFocusLonLat(g_geoHomeLon, g_geoHomeLat, 4.5); break;
        case 'F':      GeoFitAllNodes(); break;
        case 'V':      g_geoMode3D = !g_geoMode3D; GeoClampCamera(); break;
        case 'S':      g_geoShowServers = !g_geoShowServers; break;
        case 'T':      g_geoShowSats = !g_geoShowSats; break;
        case 'C':      g_geoShowCables = !g_geoShowCables; break;
        case 'L':      g_geoShowLabels = !g_geoShowLabels; break;
        case 'H':      g_geoShowHeat = !g_geoShowHeat; break;
        case 'N':      g_geoShowNight = !g_geoShowNight; break;
        case 'G':      g_geoShowRings = !g_geoShowRings; break;
        case 'P':      g_geoShowPanel = !g_geoShowPanel; break;
        case VK_ESCAPE: g_geoSelectIdx = -1; break;
        default: return 0;
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc, mapRc;
        HDC dc;
        HBITMAP bmp, oldBmp;
        HBRUSH brOcean;
        HPEN oldPen;
        HFONT oldFont;
        POINT homePt;
        COLORREF oceanCol = g_ui.isDark ? RGB(10, 15, 25) : RGB(224, 234, 246);
        COLORREF landCol  = g_ui.isDark ? RGB(26, 38, 56) : RGB(204, 216, 230);
        int i, visibleNodes = 0, uniqueCountries = 0, totalConns = 0;
        int showDrawer;
        int drawerW = 248;
        RECT labelUsed[48];
        int labelUsedN = 0;
        unsigned char countryFlags[GEO_MAP_COUNTRY_COUNT];
        unsigned int activeHash = 2166136261u;
        int mapW, mapH, utcMin = 0;

        GetClientRect(hwnd, &rc);
        dc = CreateCompatibleDC(paint);
        bmp = CreateCompatibleBitmap(paint, rc.right, rc.bottom);
        if (!dc || !bmp)
        {
            if (dc) DeleteDC(dc);
            if (bmp) DeleteObject(bmp);
            EndPaint(hwnd, &ps);
            return 0;
        }
        oldBmp = (HBITMAP)SelectObject(dc, bmp);

        /* Base background */
        brOcean = CreateSolidBrush(oceanCol);
        FillRect(dc, &rc, brOcean);
        DeleteObject(brOcean);

        showDrawer = (g_geoShowPanel && rc.right >= 660);

        mapRc = rc;
        InflateRect(&mapRc, -10, -10);
        if (showDrawer)
            mapRc.right -= (drawerW + 10);
        if (g_geoSelectIdx >= 0 && g_geoSelectIdx < g_geoNodeCount)
            mapRc.bottom -= 56;
        g_geoMapRc = mapRc;

        if (showDrawer)
            SetRect(&g_geoPanelRc, mapRc.right + 10, rc.top + 10, rc.right - 10, mapRc.bottom);
        else
            SetRectEmpty(&g_geoPanelRc);

        /* Compute country stats, node screen positions & active country flags */
        ZeroMemory(countryFlags, sizeof(countryFlags));
        g_geoCountryCount = 0;
        for (i = 0; i < g_geoNodeCount; i++)
        {
            GeoMapNode *nd = &g_geoNodes[i];
            POINT dst;
            int k, foundC = -1;

            GeoProjectAny(nd->lon, nd->lat, 1.0, mapRc, &dst);
            nd->anchorX = dst.x;
            nd->anchorY = dst.y;
            nd->screenX = dst.x;
            nd->screenY = dst.y;
            nd->spiderfied = 0;
            nd->visible = GeoNodeMatchesActiveFilter(nd);

            if (nd->cc[0])
            {
                for (k = 0; k < GEO_MAP_COUNTRY_COUNT; k++)
                {
                    if (_stricmp(kGeoMapCountries[k].cc, nd->cc) == 0)
                    {
                        countryFlags[k] |= 1;
                        if (nd->highRisk || nd->isProxy) countryFlags[k] |= 2;
                        if (nd->blocked || nd->ipBlocked) countryFlags[k] |= 4;
                        break;
                    }
                }
                for (k = 0; k < g_geoCountryCount; k++)
                    if (strcmp(g_geoCountries[k].cc, nd->cc) == 0) { foundC = k; break; }
                if (foundC < 0 && g_geoCountryCount < 16)
                {
                    foundC = g_geoCountryCount++;
                    ZeroMemory(&g_geoCountries[foundC], sizeof(GeoCountryStat));
                    strncpy_s(g_geoCountries[foundC].cc, sizeof(g_geoCountries[foundC].cc), nd->cc, _TRUNCATE);
                    strncpy_s(g_geoCountries[foundC].country, sizeof(g_geoCountries[foundC].country), nd->country, _TRUNCATE);
                }
                if (foundC >= 0)
                {
                    g_geoCountries[foundC].nodeCount++;
                    g_geoCountries[foundC].connTotal += nd->connCount;
                    if (nd->highRisk || nd->isProxy) g_geoCountries[foundC].riskCount++;
                    g_geoCountries[foundC].sumLat += nd->lat;
                    g_geoCountries[foundC].sumLon += nd->lon;
                }
            }
            if (nd->visible)
            {
                visibleNodes++;
                totalConns += nd->connCount;
            }
        }

        /* Anti-overlap spiderfy pass: spread co-located visible nodes around a small ring */
        {
            unsigned char visited[GEO_NODES_MAX];
            ZeroMemory(visited, sizeof(visited));
            for (i = 0; i < g_geoNodeCount; i++)
            {
                int group[GEO_NODES_MAX];
                int gN = 0, j;
                if (visited[i] || !g_geoNodes[i].visible)
                    continue;
                if (g_geoMode3D && !GeoProject3D(g_geoNodes[i].lon, g_geoNodes[i].lat, 1.0, mapRc, NULL, NULL))
                    continue;
                visited[i] = 1;
                group[gN++] = i;
                for (j = i + 1; j < g_geoNodeCount; j++)
                {
                    int dx, dy;
                    if (visited[j] || !g_geoNodes[j].visible)
                        continue;
                    if (g_geoMode3D && !GeoProject3D(g_geoNodes[j].lon, g_geoNodes[j].lat, 1.0, mapRc, NULL, NULL))
                        continue;
                    dx = g_geoNodes[j].anchorX - g_geoNodes[i].anchorX;
                    dy = g_geoNodes[j].anchorY - g_geoNodes[i].anchorY;
                    if (dx * dx + dy * dy <= 36)
                    {
                        visited[j] = 1;
                        group[gN++] = j;
                    }
                }
                if (gN > 1)
                {
                    double ringR = (gN <= 4) ? 12.0 : (gN <= 8 ? 15.0 : 19.0);
                    for (j = 0; j < gN; j++)
                    {
                        double ang = (2.0 * GEO_PI * (double)j) / (double)gN - GEO_PI * 0.5;
                        GeoMapNode *gn = &g_geoNodes[group[j]];
                        gn->screenX = gn->anchorX + (int)(cos(ang) * ringR + (cos(ang) >= 0 ? 0.5 : -0.5));
                        gn->screenY = gn->anchorY + (int)(sin(ang) * ringR + (sin(ang) >= 0 ? 0.5 : -0.5));
                        gn->spiderfied = 1;
                    }
                }
            }
        }
        uniqueCountries = g_geoCountryCount;
        for (i = 0; i < GEO_MAP_COUNTRY_COUNT; i++)
            activeHash = (activeHash ^ (unsigned int)countryFlags[i]) * 16777619u;

        /* Sort countries descending by connection count */
        for (i = 0; i < g_geoCountryCount; i++)
        {
            int j;
            for (j = i + 1; j < g_geoCountryCount; j++)
            {
                if (g_geoCountries[j].connTotal > g_geoCountries[i].connTotal)
                {
                    GeoCountryStat tmp = g_geoCountries[i];
                    g_geoCountries[i] = g_geoCountries[j];
                    g_geoCountries[j] = tmp;
                }
            }
        }

        /* Blit cached high-detail Natural Earth base map (rebuild only on camera/state change) */
        mapW = mapRc.right - mapRc.left;
        mapH = mapRc.bottom - mapRc.top;
        if (g_geoShowNight)
        {
            SYSTEMTIME st;
            GetSystemTime(&st);
            utcMin = st.wHour * 60 + st.wMinute;
        }
        if (mapW > 0 && mapH > 0)
        {
            int needRebuild = !g_geoBaseValid ||
                g_geoBaseW != mapW || g_geoBaseH != mapH ||
                g_geoBaseZoom != g_geoZoom || g_geoBaseCLon != g_geoCenterLon || g_geoBaseCLat != g_geoCenterLat ||
                g_geoBaseDark != g_ui.isDark || g_geoBaseNight != g_geoShowNight ||
                g_geoBaseMode3D != g_geoMode3D || g_geoBaseCables != g_geoShowCables ||
                g_geoBaseHoverC != g_geoHoverCountryIdx ||
                strcmp(g_geoBaseFilterC, g_geoFilterCountry) != 0 ||
                g_geoBaseActiveHash != activeHash ||
                (g_geoShowNight && g_geoBaseUtcMin != utcMin);

            if (needRebuild)
            {
                HDC bdc = UiBackBufferBegin(&g_geoBaseBB, paint, mapW, mapH);
                if (bdc)
                {
                    if (g_geoMode3D)
                        GeoRenderBaseMap3D(bdc, mapW, mapH, countryFlags);
                    else
                        GeoRenderBaseMap(bdc, mapW, mapH, countryFlags);
                    g_geoBaseValid = 1;
                    g_geoBaseW = mapW;
                    g_geoBaseH = mapH;
                    g_geoBaseZoom = g_geoZoom;
                    g_geoBaseCLon = g_geoCenterLon;
                    g_geoBaseCLat = g_geoCenterLat;
                    g_geoBaseDark = g_ui.isDark;
                    g_geoBaseNight = g_geoShowNight;
                    g_geoBaseMode3D = g_geoMode3D;
                    g_geoBaseCables = g_geoShowCables;
                    g_geoBaseHoverC = g_geoHoverCountryIdx;
                    strncpy_s(g_geoBaseFilterC, sizeof(g_geoBaseFilterC), g_geoFilterCountry, _TRUNCATE);
                    g_geoBaseActiveHash = activeHash;
                    g_geoBaseUtcMin = utcMin;
                }
            }
            if (g_geoBaseBB.dc)
                BitBlt(dc, mapRc.left, mapRc.top, mapW, mapH, g_geoBaseBB.dc, 0, 0, SRCCOPY);
        }

        /* Clip dynamic overlays (heatmap, arcs, nodes, beacon) to map viewport */
        SaveDC(dc);
        IntersectClipRect(dc, mapRc.left, mapRc.top, mapRc.right, mapRc.bottom);
        SetBkMode(dc, TRANSPARENT);
        oldFont = (HFONT)SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));

        /* Optional Heatmap Layer (concentric density halos) */
        if (g_geoShowHeat)
        {
            oldPen = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
            for (i = 0; i < g_geoNodeCount; i++)
            {
                const GeoMapNode *nd = &g_geoNodes[i];
                COLORREF baseCol;
                int baseR;
                if (!nd->visible) continue;
                baseCol = (nd->blocked || nd->ipBlocked) ? RGB(249, 115, 22)
                        : (nd->highRisk || nd->isProxy) ? RGB(239, 68, 68)
                                                        : RGB(56, 189, 248);
                baseR = 16 + nd->connCount * 4;
                if (baseR > 42) baseR = 42;
                {
                    HBRUSH b1 = CreateSolidBrush(UiBlendColor(baseCol, landCol, 42));
                    HBRUSH b2 = CreateSolidBrush(UiBlendColor(baseCol, landCol, 85));
                    HBRUSH ob = (HBRUSH)SelectObject(dc, b1);
                    Ellipse(dc, nd->screenX - baseR, nd->screenY - baseR, nd->screenX + baseR, nd->screenY + baseR);
                    SelectObject(dc, b2);
                    Ellipse(dc, nd->screenX - baseR / 2, nd->screenY - baseR / 2, nd->screenX + baseR / 2, nd->screenY + baseR / 2);
                    SelectObject(dc, ob);
                    DeleteObject(b1);
                    DeleteObject(b2);
                }
            }
            SelectObject(dc, oldPen);
        }

        /* Home Beacon position */
        {
            int homeVis = GeoProjectAny(g_geoHomeLon, g_geoHomeLat, 1.0, mapRc, &homePt);

        /* Optional Geodesic Range Rings (2D mode) */
        if (g_geoShowRings && !g_geoMode3D)
        {
            static const int kRangesKm[4] = {1000, 2500, 5000, 10000};
            static const char *kRangeLbl[4] = {"1k km", "2.5k km", "5k km", "10k km"};
            double cosLat = cos(g_geoHomeLat * GEO_PI / 180.0);
            HPEN ringPen = CreatePen(PS_DOT, 1, UiBlendColor(RGB(16, 185, 129), oceanCol, 95));
            HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
            HPEN op = (HPEN)SelectObject(dc, ringPen);
            int rk;
            if (cosLat < 0.25) cosLat = 0.25;
            SetTextColor(dc, UiBlendColor(RGB(16, 185, 129), oceanCol, 140));
            for (rk = 0; rk < 4; rk++)
            {
                double dLat = (double)kRangesKm[rk] / 111.0;
                double dLon = dLat / cosLat;
                POINT pTop = GeoProject(g_geoHomeLon, g_geoHomeLat + dLat, mapRc);
                POINT pRgt = GeoProject(g_geoHomeLon + dLon, g_geoHomeLat, mapRc);
                int rx = abs(pRgt.x - homePt.x);
                int ry = abs(homePt.y - pTop.y);
                if (rx >= 12 && rx < 2400 && ry >= 10 && ry < 2400)
                {
                    RECT lr = {homePt.x - 24, homePt.y - ry - 8, homePt.x + 28, homePt.y - ry + 6};
                    Ellipse(dc, homePt.x - rx, homePt.y - ry, homePt.x + rx, homePt.y + ry);
                    if (PtInRect(&mapRc, (POINT){homePt.x, homePt.y - ry}))
                        DrawTextA(dc, kRangeLbl[rk], -1, &lr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                }
            }
            /* Rotating subtle radar sweep beam around Home Beacon */
            {
                double ang = (double)g_geoAnimPhase * 2.4;
                int sweepR = 54 + (int)(g_geoZoom * 10.0);
                int sx, sy;
                HPEN swPen = CreatePen(PS_SOLID, 1, UiBlendColor(RGB(16, 185, 129), oceanCol, 150));
                if (sweepR > 130) sweepR = 130;
                sx = homePt.x + (int)(cos(ang) * sweepR);
                sy = homePt.y + (int)(sin(ang) * sweepR);
                SelectObject(dc, swPen);
                MoveToEx(dc, homePt.x, homePt.y, NULL);
                LineTo(dc, sx, sy);
                DeleteObject(swPen);
            }
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(ringPen);
        }

        /* Major Global Servers / Cloud Regions / IXP Hubs */
        if (g_geoShowServers)
            GeoDrawMajorServers(dc, mapRc);

        /* Draw Connection Arcs (3D Great-Circle orbital curves in 3D, Bezier arcs in 2D) */
        if (g_geoShowArcs)
        {
            for (i = 0; i < g_geoNodeCount; i++)
            {
                const GeoMapNode *nd = &g_geoNodes[i];
                COLORREF col;
                if (!nd->visible || i == g_geoHoverIdx || i == g_geoSelectIdx) continue;
                col = (nd->blocked || nd->ipBlocked) ? RGB(249, 115, 22)
                    : (nd->highRisk || nd->isProxy) ? RGB(239, 68, 68)
                                                    : RGB(56, 189, 248);
                if (g_geoMode3D)
                {
                    double lift = 0.04 + (nd->distKm > 4000 ? 0.11 : (double)nd->distKm / 36000.0);
                    int pc = (nd->connCount >= 6) ? 3 : (nd->connCount >= 2 ? 2 : 1);
                    GeoDrawGreatCircle(dc, g_geoHomeLat, g_geoHomeLon, nd->lat, nd->lon,
                                       mapRc, lift, col, oceanCol, 1, 1, pc,
                                       g_geoAnimPhase + (float)i * 0.17f, 0);
                }
                else
                {
                    POINT dst = {nd->anchorX, nd->anchorY};
                    GeoDrawBezierArc(dc, homePt, dst, col, oceanCol, nd->connCount,
                                     g_geoAnimPhase + (float)i * 0.17f, 0);
                }
            }
            for (i = 0; i < g_geoNodeCount; i++)
            {
                const GeoMapNode *nd = &g_geoNodes[i];
                COLORREF col;
                if (!nd->visible || (i != g_geoHoverIdx && i != g_geoSelectIdx)) continue;
                col = (nd->blocked || nd->ipBlocked) ? RGB(249, 115, 22)
                    : (nd->highRisk || nd->isProxy) ? RGB(239, 68, 68)
                                                    : RGB(56, 189, 248);
                if (g_geoMode3D)
                {
                    double lift = 0.05 + (nd->distKm > 4000 ? 0.13 : (double)nd->distKm / 32000.0);
                    int pc = (nd->connCount >= 4) ? 3 : 2;
                    GeoDrawGreatCircle(dc, g_geoHomeLat, g_geoHomeLon, nd->lat, nd->lon,
                                       mapRc, lift, col, oceanCol, 2, 1, pc,
                                       g_geoAnimPhase + (float)i * 0.17f, 1);
                }
                else
                {
                    POINT dst = {nd->anchorX, nd->anchorY};
                    GeoDrawBezierArc(dc, homePt, dst, col, oceanCol, nd->connCount,
                                     g_geoAnimPhase + (float)i * 0.17f, 1);
                }
            }
        }

        /* Draw Real Multi-Hop Traceroute Path for Selected Node */
        if (g_geoSelectIdx >= 0 && g_geoSelectIdx < g_geoNodeCount)
            GeoDrawTracedRoute(dc, mapRc, &g_geoNodes[g_geoSelectIdx], oceanCol);

        /* Draw Destination Nodes + Optional On-Map Labels */
        for (i = 0; i < g_geoNodeCount; i++)
        {
            const GeoMapNode *nd = &g_geoNodes[i];
            int hl = (i == g_geoHoverIdx || i == g_geoSelectIdx);
            COLORREF col;
            int r;

            if (!nd->visible) continue;
            if (g_geoMode3D && !GeoProject3D(nd->lon, nd->lat, 1.0, mapRc, NULL, NULL))
                continue;
            col = (nd->blocked || nd->ipBlocked) ? RGB(249, 115, 22)
                : (nd->highRisk || nd->isProxy) ? RGB(239, 68, 68)
                                                : RGB(56, 189, 248);
            r = 4 + (nd->connCount >= 5 ? 2 : (nd->connCount >= 2 ? 1 : 0));
            if (hl) r += 2;

            /* Subtle spiderfy connector back to shared datacenter/city anchor */
            if (nd->spiderfied)
            {
                HPEN spPen = CreatePen(PS_SOLID, 1, UiBlendColor(col, oceanCol, hl ? 210 : 125));
                HBRUSH spBr = CreateSolidBrush(UiBlendColor(col, oceanCol, 165));
                HPEN op = (HPEN)SelectObject(dc, spPen);
                HBRUSH ob = (HBRUSH)SelectObject(dc, spBr);
                MoveToEx(dc, nd->anchorX, nd->anchorY, NULL);
                LineTo(dc, nd->screenX, nd->screenY);
                SelectObject(dc, GetStockObject(NULL_PEN));
                Ellipse(dc, nd->anchorX - 2, nd->anchorY - 2, nd->anchorX + 3, nd->anchorY + 3);
                SelectObject(dc, op);
                SelectObject(dc, ob);
                DeleteObject(spPen);
                DeleteObject(spBr);
            }

            /* Subtle outer ring for selected/hovered or high-risk nodes */
            if (hl || nd->highRisk || nd->isProxy)
            {
                int rr = r + (hl ? 5 : 3);
                HPEN rp = CreatePen(PS_SOLID, 1, UiBlendColor(col, oceanCol, hl ? 210 : 120));
                HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
                HPEN op = (HPEN)SelectObject(dc, rp);
                Ellipse(dc, nd->screenX - rr, nd->screenY - rr, nd->screenX + rr + 1, nd->screenY + rr + 1);
                SelectObject(dc, op);
                SelectObject(dc, ob);
                DeleteObject(rp);
            }

            /* Core pin */
            {
                HBRUSH nb = CreateSolidBrush(col);
                HPEN np = CreatePen(PS_SOLID, hl ? 2 : 1, RGB(255, 255, 255));
                HBRUSH ob = (HBRUSH)SelectObject(dc, nb);
                HPEN op = (HPEN)SelectObject(dc, np);
                Ellipse(dc, nd->screenX - r, nd->screenY - r, nd->screenX + r + 1, nd->screenY + r + 1);
                SelectObject(dc, op);
                SelectObject(dc, ob);
                DeleteObject(np);
                DeleteObject(nb);
            }

            /* On-map mini label pills when Labels layer is active (with simple overlap check) */
            if (g_geoShowLabels && labelUsedN < 48 && PtInRect(&mapRc, (POINT){nd->screenX, nd->screenY}))
            {
                char tag[64];
                SIZE sz = {0, 0};
                RECT lr, tmp;
                int k, overlap = 0;

                snprintf(tag, sizeof(tag), "%s (%s)", nd->proc, nd->cc[0] ? nd->cc : "?");
                GetTextExtentPoint32A(dc, tag, (int)strlen(tag), &sz);
                SetRect(&lr, nd->screenX + r + 4, nd->screenY - 9, nd->screenX + r + 12 + sz.cx, nd->screenY + 9);
                for (k = 0; k < labelUsedN; k++)
                {
                    if (IntersectRect(&tmp, &lr, &labelUsed[k])) { overlap = 1; break; }
                }
                if (!overlap)
                {
                    labelUsed[labelUsedN++] = lr;
                    UiDrawRoundedRect(dc, lr, 4, g_ui.isDark ? RGB(15, 23, 38) : RGB(255, 255, 255),
                                      hl ? col : g_ui.border, 1);
                    SetTextColor(dc, g_ui.textPrimary);
                    DrawTextA(dc, tag, -1, &lr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                }
            }
        }

        /* Draw Home Beacon Pulse */
        if (homeVis)
        {
            int pulseR1 = 6 + (int)(fmodf(g_geoAnimPhase * 2.0f, 1.0f) * 18.0f);
            int pulseR2 = 6 + (int)(fmodf(g_geoAnimPhase * 2.0f + 0.5f, 1.0f) * 18.0f);
            HPEN pp1 = CreatePen(PS_SOLID, 1, RGB(16, 185, 129));
            HPEN pp2 = CreatePen(PS_SOLID, 1, UiBlendColor(RGB(16, 185, 129), oceanCol, 110));
            HBRUSH hb = CreateSolidBrush(RGB(16, 185, 129));
            HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
            HPEN op = (HPEN)SelectObject(dc, pp1);
            Ellipse(dc, homePt.x - pulseR1, homePt.y - pulseR1, homePt.x + pulseR1, homePt.y + pulseR1);
            SelectObject(dc, pp2);
            Ellipse(dc, homePt.x - pulseR2, homePt.y - pulseR2, homePt.x + pulseR2, homePt.y + pulseR2);
            SelectObject(dc, hb);
            SelectObject(dc, pp1);
            Ellipse(dc, homePt.x - 5, homePt.y - 5, homePt.x + 6, homePt.y + 6);
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(pp1);
            DeleteObject(pp2);
            DeleteObject(hb);
        }

        /* Live Orbiting Satellites (LEO / MEO / GEO) drawn above Earth & arcs */
        if (g_geoShowSats)
            GeoDrawSatellites(dc, mapRc, g_geoMode3D ? RGB(5, 8, 16) : oceanCol);
        }

        /* Graticule edge labels (2D flat map only) */
        if (!g_geoMode3D)
        {
            int step = (g_geoZoom >= 10.0) ? 2 : (g_geoZoom >= 5.0) ? 5 : (g_geoZoom >= 1.8) ? 15 : 30;
            SetTextColor(dc, g_ui.isDark ? RGB(74, 96, 128) : RGB(118, 136, 158));
            for (i = -60; i <= 75; i += step)
            {
                POINT p = GeoProject(0.0, (double)i, mapRc);
                if (p.y > mapRc.top + 68 && p.y < mapRc.bottom - 34)
                {
                    char lb[16];
                    RECT r = {mapRc.left + 4, p.y - 8, mapRc.left + 44, p.y + 8};
                    if (i == 0) snprintf(lb, sizeof(lb), "0 EQ");
                    else snprintf(lb, sizeof(lb), "%d%c", i < 0 ? -i : i, i < 0 ? 'S' : 'N');
                    DrawTextA(dc, lb, -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
                }
            }
            for (i = -180 + step; i < 180; i += step)
            {
                POINT p = GeoProject((double)i, 0.0, mapRc);
                if (p.x > mapRc.left + 46 && p.x < mapRc.right - 36)
                {
                    char lb[16];
                    RECT r = {p.x - 20, mapRc.bottom - 38, p.x + 20, mapRc.bottom - 24};
                    if (i == 0) snprintf(lb, sizeof(lb), "0");
                    else snprintf(lb, sizeof(lb), "%d%c", i < 0 ? -i : i, i < 0 ? 'W' : 'E');
                    DrawTextA(dc, lb, -1, &r, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                }
            }
        }

        /* Interactive Mini-Map Inset (shown when zoomed >= 1.75x in 2D mode) */
        SetRectEmpty(&g_geoMiniMapRc);
        if (!g_geoMode3D && g_geoZoom >= 1.75 && (mapRc.right - mapRc.left) >= 520 && (mapRc.bottom - mapRc.top) >= 240)
        {
            RECT mm = {mapRc.left + 12, mapRc.bottom - 104, mapRc.left + 156, mapRc.bottom - 28};
            int mw = mm.right - mm.left, mh = mm.bottom - mm.top;
            HBRUSH brMmLand = CreateSolidBrush(g_ui.isDark ? RGB(42, 60, 88) : RGB(178, 194, 214));
            HPEN penVp = CreatePen(PS_SOLID, 1, g_ui.accent);
            HBRUSH ob;
            HPEN op;
            int p;

            g_geoMiniMapRc = mm;
            UiDrawRoundedRect(dc, mm, 6, g_ui.isDark ? RGB(10, 16, 28) : RGB(236, 242, 250), g_ui.border, 1);

            /* Fast coarse landmass preview */
            ob = (HBRUSH)SelectObject(dc, brMmLand);
            op = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
            for (p = 0; p < GEO_MAP_POLY_COUNT; p++)
            {
                const GeoMapPoly *pl = &kGeoMapPolys[p];
                if ((pl->maxLon100 - pl->minLon100) < 300 && (pl->maxLat100 - pl->minLat100) < 300)
                    continue;
                {
                    int step = (pl->vertCount > 40) ? (pl->vertCount / 22) : 1;
                    int k, cnt = 0;
                    const GeoVert100 *v = &kGeoMapVerts[pl->vertStart];
                    for (k = 0; k < pl->vertCount && cnt < 64; k += step)
                    {
                        double nx = ((double)v[k].lon100 * 0.01 + 180.0) / 360.0;
                        double ny = (GEO_MAX_LAT - (double)v[k].lat100 * 0.01) / (GEO_MAX_LAT - GEO_MIN_LAT);
                        g_geoPolyPts[cnt].x = mm.left + 2 + (LONG)(nx * (mw - 4));
                        g_geoPolyPts[cnt].y = mm.top + 2 + (LONG)(ny * (mh - 4));
                        cnt++;
                    }
                    if (cnt >= 3)
                        Polygon(dc, g_geoPolyPts, cnt);
                }
            }

            /* Active nodes & Home dot on mini-map */
            for (i = 0; i < g_geoNodeCount; i++)
            {
                if (!g_geoNodes[i].visible) continue;
                {
                    double nx = (g_geoNodes[i].lon + 180.0) / 360.0;
                    double ny = (GEO_MAX_LAT - g_geoNodes[i].lat) / (GEO_MAX_LAT - GEO_MIN_LAT);
                    int x = mm.left + 2 + (int)(nx * (mw - 4));
                    int y = mm.top + 2 + (int)(ny * (mh - 4));
                    COLORREF c = (g_geoNodes[i].blocked || g_geoNodes[i].ipBlocked) ? RGB(249, 115, 22)
                               : (g_geoNodes[i].highRisk || g_geoNodes[i].isProxy) ? RGB(239, 68, 68)
                                                                                   : RGB(56, 189, 248);
                    HBRUSH nb = CreateSolidBrush(c);
                    SelectObject(dc, nb);
                    Ellipse(dc, x - 2, y - 2, x + 2, y + 2);
                    DeleteObject(nb);
                }
            }
            {
                double nx = (g_geoHomeLon + 180.0) / 360.0;
                double ny = (GEO_MAX_LAT - g_geoHomeLat) / (GEO_MAX_LAT - GEO_MIN_LAT);
                int x = mm.left + 2 + (int)(nx * (mw - 4));
                int y = mm.top + 2 + (int)(ny * (mh - 4));
                HBRUSH hb = CreateSolidBrush(RGB(16, 185, 129));
                SelectObject(dc, hb);
                Ellipse(dc, x - 2, y - 2, x + 3, y + 3);
                DeleteObject(hb);
            }

            /* Current viewport rectangle */
            {
                double hLon = 180.0 / g_geoZoom;
                double hLat = (GEO_MAX_LAT - GEO_MIN_LAT) * 0.5 / g_geoZoom;
                int vx0 = mm.left + 2 + (int)(((g_geoCenterLon - hLon + 180.0) / 360.0) * (mw - 4));
                int vx1 = mm.left + 2 + (int)(((g_geoCenterLon + hLon + 180.0) / 360.0) * (mw - 4));
                int vy0 = mm.top + 2 + (int)(((GEO_MAX_LAT - (g_geoCenterLat + hLat)) / (GEO_MAX_LAT - GEO_MIN_LAT)) * (mh - 4));
                int vy1 = mm.top + 2 + (int)(((GEO_MAX_LAT - (g_geoCenterLat - hLat)) / (GEO_MAX_LAT - GEO_MIN_LAT)) * (mh - 4));
                SelectObject(dc, GetStockObject(NULL_BRUSH));
                SelectObject(dc, penVp);
                Rectangle(dc, vx0, vy0, vx1, vy1);
            }
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(brMmLand);
            DeleteObject(penVp);
        }

        RestoreDC(dc, -1);

        /* Crisp Map Frame Border */
        {
            HPEN bp = CreatePen(PS_SOLID, 1, g_ui.border);
            HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
            HPEN op = (HPEN)SelectObject(dc, bp);
            Rectangle(dc, mapRc.left, mapRc.top, mapRc.right, mapRc.bottom);
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(bp);
        }

        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));

        /* Top-Left Live HUD Pill */
        {
            char hud[220];
            int pillW = mapRc.right - mapRc.left - 180;
            RECT pill;
            if (pillW > 500) pillW = 500;
            if (pillW < 240) pillW = 240;
            SetRect(&pill, mapRc.left + 10, mapRc.top + 8, mapRc.left + 10 + pillW, mapRc.top + 34);
            UiDrawRoundedRect(dc, pill, 8, g_ui.isDark ? RGB(17, 24, 39) : RGB(255, 255, 255), g_ui.border, 1);
            snprintf(hud, sizeof(hud), "%s  |  %d Nodes (%d conns)  |  %d Countries  |  %d Blocked%s",
                     g_geoMode3D ? "LIVE 3D GLOBE" : "LIVE 2D RADAR",
                     visibleNodes, totalConns, uniqueCountries, g_fwBlockedCount + g_fwBlockedIpCount,
                     InterlockedCompareExchange(&g_geoWorkerRunning, 0, 0) ? "  |  Resolving..."
                     : InterlockedCompareExchange(&g_geoPingAllRunning, 0, 0) ? "  |  Pinging all..."
                     : InterlockedCompareExchange(&g_geoTraceRunning, 0, 0) ? "  |  Tracing route..." : "");
            SetTextColor(dc, g_ui.textPrimary);
            DrawTextA(dc, hud, -1, &pill, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }

        /* Second-Row Mode, Filter & Layer Chips */
        {
            int x = mapRc.left + 10;
            int y = mapRc.top + 40;
            int h = 22;

            SetRect(&g_geoTog3D, x, y, x + 34, y + h); x += 40;
            SetRect(&g_geoChipAll, x, y, x + 32, y + h); x += 36;
            SetRect(&g_geoChipRisk, x, y, x + 46, y + h); x += 50;
            SetRect(&g_geoChipBlocked, x, y, x + 52, y + h); x += 56;

            if (g_geoFilterCountry[0])
            {
                SetRect(&g_geoChipCountry, x, y, x + 48, y + h);
                x += 54;
            }
            else
                SetRectEmpty(&g_geoChipCountry);

            x += 6; /* visual gap between filters and layers */
            SetRect(&g_geoTogArcs, x, y, x + 40, y + h); x += 44;
            SetRect(&g_geoTogServers, x, y, x + 56, y + h); x += 60;
            SetRect(&g_geoTogSats, x, y, x + 40, y + h); x += 44;
            SetRect(&g_geoTogCables, x, y, x + 50, y + h); x += 54;
            SetRect(&g_geoTogLabels, x, y, x + 48, y + h); x += 52;
            SetRect(&g_geoTogHeat, x, y, x + 40, y + h); x += 44;
            SetRect(&g_geoTogNight, x, y, x + 44, y + h); x += 48;
            SetRectEmpty(&g_geoTogRings);
            SetRect(&g_geoTogPanel, x, y, x + 46, y + h);

            GeoDrawChip(dc, g_geoTog3D, g_geoMode3D ? "3D" : "2D", g_geoMode3D,
                        PtInRect(&g_geoTog3D, g_geoMousePos), RGB(14, 165, 233));
            GeoDrawChip(dc, g_geoChipAll, "All", g_geoFilterMode == GEO_FILTER_ALL && !g_geoFilterCountry[0],
                        PtInRect(&g_geoChipAll, g_geoMousePos), g_ui.accent);
            GeoDrawChip(dc, g_geoChipRisk, "Risk", g_geoFilterMode == GEO_FILTER_RISK,
                        PtInRect(&g_geoChipRisk, g_geoMousePos), RGB(220, 38, 38));
            GeoDrawChip(dc, g_geoChipBlocked, "Blocked", g_geoFilterMode == GEO_FILTER_BLOCKED,
                        PtInRect(&g_geoChipBlocked, g_geoMousePos), RGB(234, 88, 12));
            if (g_geoFilterCountry[0])
            {
                char cl[16];
                snprintf(cl, sizeof(cl), "%s x", g_geoFilterCountry);
                GeoDrawChip(dc, g_geoChipCountry, cl, 1, PtInRect(&g_geoChipCountry, g_geoMousePos), RGB(16, 185, 129));
            }

            GeoDrawChip(dc, g_geoTogArcs, "Arcs", g_geoShowArcs, PtInRect(&g_geoTogArcs, g_geoMousePos), RGB(37, 99, 235));
            GeoDrawChip(dc, g_geoTogServers, "Servers", g_geoShowServers, PtInRect(&g_geoTogServers, g_geoMousePos), RGB(147, 51, 234));
            GeoDrawChip(dc, g_geoTogSats, "Sats", g_geoShowSats, PtInRect(&g_geoTogSats, g_geoMousePos), RGB(219, 39, 119));
            GeoDrawChip(dc, g_geoTogCables, "Cables", g_geoShowCables, PtInRect(&g_geoTogCables, g_geoMousePos), RGB(13, 148, 136));
            GeoDrawChip(dc, g_geoTogLabels, "Labels", g_geoShowLabels, PtInRect(&g_geoTogLabels, g_geoMousePos), RGB(37, 99, 235));
            GeoDrawChip(dc, g_geoTogHeat, "Heat", g_geoShowHeat, PtInRect(&g_geoTogHeat, g_geoMousePos), RGB(147, 51, 234));
            GeoDrawChip(dc, g_geoTogNight, "Night", g_geoShowNight, PtInRect(&g_geoTogNight, g_geoMousePos), RGB(51, 65, 85));
            GeoDrawChip(dc, g_geoTogPanel, "Panel", g_geoShowPanel, PtInRect(&g_geoTogPanel, g_geoMousePos), RGB(37, 99, 235));
        }

        /* Top-Right Map Navigation Controls (+, -, Fit, 1:1) */
        {
            int rx = mapRc.right - 10;
            int ry = mapRc.top + 8;
            SetRect(&g_geoBtnReset, rx - 34, ry, rx, ry + 26); rx -= 38;
            SetRect(&g_geoBtnFit, rx - 34, ry, rx, ry + 26); rx -= 38;
            SetRect(&g_geoBtnZoomOut, rx - 26, ry, rx, ry + 26); rx -= 30;
            SetRect(&g_geoBtnZoomIn, rx - 26, ry, rx, ry + 26);

            GeoDrawChip(dc, g_geoBtnZoomIn, "+", 0, PtInRect(&g_geoBtnZoomIn, g_geoMousePos), g_ui.accent);
            GeoDrawChip(dc, g_geoBtnZoomOut, "-", 0, PtInRect(&g_geoBtnZoomOut, g_geoMousePos), g_ui.accent);
            GeoDrawChip(dc, g_geoBtnFit, "Fit", 0, PtInRect(&g_geoBtnFit, g_geoMousePos), g_ui.accent);
            GeoDrawChip(dc, g_geoBtnReset, "1:1", 0, PtInRect(&g_geoBtnReset, g_geoMousePos), g_ui.accent);
        }

        /* Bottom-Left Legend & Bottom-Right Cursor Country / Coordinates + Zoom */
        {
            RECT leg = {mapRc.left + 10, mapRc.bottom - 24, mapRc.right - 310, mapRc.bottom - 4};
            RECT coordRc = {mapRc.right - 306, mapRc.bottom - 24, mapRc.right - 8, mapRc.bottom - 4};
            char coordTxt[128];

            SetTextColor(dc, g_ui.textSecondary);
            DrawTextA(dc, g_geoMode3D
                      ? "Wheel: Zoom  |  Drag: Rotate 3D Globe  |  Green: You  |  Violet: Servers  |  Satellites: LEO/MEO/GEO  |  Gold: Traced Hops"
                      : "Wheel: Zoom  |  Drag: Pan  |  Right-Click: Menu  |  Green: You  |  Violet: Servers  |  Gold: Traced Hops",
                      -1, &leg, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

            if (g_geoCursorInMap)
            {
                if (g_geoHoverCountryIdx >= 0 && g_geoHoverCountryIdx < GEO_MAP_COUNTRY_COUNT)
                    snprintf(coordTxt, sizeof(coordTxt), "%s (%s)  |  %.2f%c, %.2f%c  |  %.1fx",
                             kGeoMapCountries[g_geoHoverCountryIdx].name,
                             kGeoMapCountries[g_geoHoverCountryIdx].cc,
                             fabs(g_geoCursorLat), g_geoCursorLat >= 0 ? 'N' : 'S',
                             fabs(g_geoCursorLon), g_geoCursorLon >= 0 ? 'E' : 'W', g_geoZoom);
                else
                    snprintf(coordTxt, sizeof(coordTxt), "Ocean  |  %.2f%c, %.2f%c  |  %.1fx",
                             fabs(g_geoCursorLat), g_geoCursorLat >= 0 ? 'N' : 'S',
                             fabs(g_geoCursorLon), g_geoCursorLon >= 0 ? 'E' : 'W', g_geoZoom);
            }
            else
                snprintf(coordTxt, sizeof(coordTxt), "%s  |  %.1fx", g_geoHomeLabel, g_geoZoom);

            UiDrawRoundedRect(dc, coordRc, 5, g_ui.isDark ? RGB(15, 22, 34) : RGB(248, 250, 253), g_ui.border, 1);
            SetTextColor(dc, g_ui.textSecondary);
            DrawTextA(dc, coordTxt, -1, &coordRc, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }

        /* Collapsible Right-Side Live Drawer (Top Countries + Active Endpoints) */
        g_geoListRowCount = 0;
        SetRectEmpty(&g_geoBtnPingAllRc);
        SetRectEmpty(&g_geoSortConnsRc);
        SetRectEmpty(&g_geoSortKbpsRc);
        SetRectEmpty(&g_geoSortRttRc);
        SetRectEmpty(&g_geoSortRiskRc);
        if (showDrawer)
        {
            RECT pr = g_geoPanelRc;
            int y = pr.top + 10;
            int maxShowCountries = 5;
            int maxConn = (g_geoCountryCount > 0 && g_geoCountries[0].connTotal > 0) ? g_geoCountries[0].connTotal : 1;

            UiDrawRoundedRect(dc, pr, 8, g_ui.bgCard, g_ui.border, 1);

            /* Section 1: Top Countries */
            {
                RECT hdr = {pr.left + 10, y, pr.right - 10, y + 18};
                SelectObject(dc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.textPrimary);
                DrawTextA(dc, "Top Countries", -1, &hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
                y += 22;
            }

            SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            if (g_geoCountryCount == 0)
            {
                RECT emp = {pr.left + 10, y, pr.right - 10, y + 20};
                SetTextColor(dc, g_ui.textMuted);
                DrawTextA(dc, "No external endpoints yet...", -1, &emp, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
                y += 24;
            }
            else
            {
                for (i = 0; i < g_geoCountryCount && i < maxShowCountries; i++)
                {
                    GeoCountryStat *cs = &g_geoCountries[i];
                    RECT rowRc = {pr.left + 8, y, pr.right - 8, y + 24};
                    int activeC = (g_geoFilterCountry[0] && _stricmp(g_geoFilterCountry, cs->cc) == 0);
                    int hovC = PtInRect(&rowRc, g_geoMousePos);
                    int barMaxW = (rowRc.right - rowRc.left) - 8;
                    int barW = (cs->connTotal * barMaxW) / maxConn;
                    char lb[80];
                    if (barW < 6) barW = 6;
                    cs->barRc = rowRc;

                    if (activeC || hovC)
                        UiDrawRoundedRect(dc, rowRc, 5, activeC ? g_ui.bgNavActive : g_ui.bgCardHover,
                                          activeC ? g_ui.accent : g_ui.border, 1);

                    /* Mini progress bar at bottom of row */
                    {
                        RECT bgBar = {rowRc.left + 4, rowRc.bottom - 5, rowRc.right - 4, rowRc.bottom - 2};
                        RECT fgBar = {rowRc.left + 4, rowRc.bottom - 5, rowRc.left + 4 + barW, rowRc.bottom - 2};
                        HBRUSH bBg = CreateSolidBrush(g_ui.border);
                        HBRUSH bFg = CreateSolidBrush(cs->riskCount > 0 ? RGB(239, 68, 68) : g_ui.accent);
                        FillRect(dc, &bgBar, bBg);
                        FillRect(dc, &fgBar, bFg);
                        DeleteObject(bBg);
                        DeleteObject(bFg);
                    }

                    snprintf(lb, sizeof(lb), "%.7s  %.39s", cs->cc, cs->country);
                    {
                        RECT trL = {rowRc.left + 5, rowRc.top + 1, rowRc.right - 44, rowRc.bottom - 6};
                        RECT trR = {rowRc.right - 44, rowRc.top + 1, rowRc.right - 5, rowRc.bottom - 6};
                        char cnt[24];
                        snprintf(cnt, sizeof(cnt), "%d", cs->connTotal);
                        SetTextColor(dc, g_ui.textPrimary);
                        DrawTextA(dc, lb, -1, &trL, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                        SetTextColor(dc, g_ui.textSecondary);
                        DrawTextA(dc, cnt, -1, &trR, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
                    }
                    y += 26;
                }
            }

            /* Clear unused country rects */
            for (i = maxShowCountries; i < g_geoCountryCount; i++)
                SetRectEmpty(&g_geoCountries[i].barRc);

            /* Divider */
            y += 4;
            {
                HPEN dp = CreatePen(PS_SOLID, 1, g_ui.border);
                HPEN op = (HPEN)SelectObject(dc, dp);
                MoveToEx(dc, pr.left + 8, y, NULL);
                LineTo(dc, pr.right - 8, y);
                SelectObject(dc, op);
                DeleteObject(dp);
            }
            y += 8;

            /* Section 2: Active Endpoints (sortable + Ping All) */
            {
                RECT hdr = {pr.left + 10, y, pr.right - 72, y + 18};
                char title[48];
                int pingingAll = (InterlockedCompareExchange(&g_geoPingAllRunning, 0, 0) != 0);
                snprintf(title, sizeof(title), "Active Endpoints (%d)", visibleNodes);
                SelectObject(dc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.textPrimary);
                DrawTextA(dc, title, -1, &hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

                SetRect(&g_geoBtnPingAllRc, pr.right - 68, y - 1, pr.right - 8, y + 18);
                SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                GeoDrawChip(dc, g_geoBtnPingAllRc, pingingAll ? "Ping..." : "Ping All",
                            pingingAll, PtInRect(&g_geoBtnPingAllRc, g_geoMousePos), RGB(14, 165, 233));
                y += 22;
            }

            /* Sort chips row: Conns | KB/s | RTT | Risk */
            {
                int sx = pr.left + 8;
                int availW = (pr.right - pr.left) - 16;
                int gap = 4;
                int cw = (availW - gap * 3) / 4;
                int sh = 19;
                SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetRect(&g_geoSortConnsRc, sx, y, sx + cw, y + sh); sx += cw + gap;
                SetRect(&g_geoSortKbpsRc,  sx, y, sx + cw, y + sh); sx += cw + gap;
                SetRect(&g_geoSortRttRc,   sx, y, sx + cw, y + sh); sx += cw + gap;
                SetRect(&g_geoSortRiskRc,  sx, y, pr.right - 8, y + sh);

                GeoDrawChip(dc, g_geoSortConnsRc, "Conns", g_geoSortMode == GEO_SORT_CONNS,
                            PtInRect(&g_geoSortConnsRc, g_geoMousePos), g_ui.accent);
                GeoDrawChip(dc, g_geoSortKbpsRc, "KB/s", g_geoSortMode == GEO_SORT_KBPS,
                            PtInRect(&g_geoSortKbpsRc, g_geoMousePos), RGB(16, 185, 129));
                GeoDrawChip(dc, g_geoSortRttRc, "RTT", g_geoSortMode == GEO_SORT_RTT,
                            PtInRect(&g_geoSortRttRc, g_geoMousePos), RGB(217, 119, 6));
                GeoDrawChip(dc, g_geoSortRiskRc, "Risk", g_geoSortMode == GEO_SORT_RISK,
                            PtInRect(&g_geoSortRiskRc, g_geoMousePos), RGB(220, 38, 38));
                y += sh + 5;
            }

            SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            {
                int rowH = 36;
                int availRows = (pr.bottom - 8 - y) / rowH;
                int visIdxList[GEO_NODES_MAX];
                int visN = 0;

                for (i = 0; i < g_geoNodeCount; i++)
                    if (g_geoNodes[i].visible)
                        visIdxList[visN++] = i;

                /* Sort visible endpoints according to active sort mode */
                for (i = 0; i < visN; i++)
                {
                    int j;
                    for (j = i + 1; j < visN; j++)
                    {
                        const GeoMapNode *a = &g_geoNodes[visIdxList[i]];
                        const GeoMapNode *b = &g_geoNodes[visIdxList[j]];
                        int swap = 0;
                        if (g_geoSortMode == GEO_SORT_KBPS)
                        {
                            if (b->kbps > a->kbps + 0.01 || (fabs(b->kbps - a->kbps) <= 0.01 && b->connCount > a->connCount))
                                swap = 1;
                        }
                        else if (g_geoSortMode == GEO_SORT_RTT)
                        {
                            int ra = (a->rttMs >= 0) ? a->rttMs : -1;
                            int rb = (b->rttMs >= 0) ? b->rttMs : -1;
                            if (rb > ra || (rb == ra && b->connCount > a->connCount))
                                swap = 1;
                        }
                        else if (g_geoSortMode == GEO_SORT_RISK)
                        {
                            int sa = (a->blocked || a->ipBlocked ? 4 : 0) + (a->highRisk ? 2 : 0) + (a->isProxy ? 2 : 0) + (a->isHosting ? 1 : 0);
                            int sb = (b->blocked || b->ipBlocked ? 4 : 0) + (b->highRisk ? 2 : 0) + (b->isProxy ? 2 : 0) + (b->isHosting ? 1 : 0);
                            if (sb > sa || (sb == sa && b->connCount > a->connCount))
                                swap = 1;
                        }
                        else /* GEO_SORT_CONNS */
                        {
                            if (b->connCount > a->connCount || (b->connCount == a->connCount && b->kbps > a->kbps))
                                swap = 1;
                        }
                        if (swap)
                        {
                            int tmp = visIdxList[i];
                            visIdxList[i] = visIdxList[j];
                            visIdxList[j] = tmp;
                        }
                    }
                }

                if (availRows < 1) availRows = 1;
                if (g_geoPanelScroll > visN - availRows)
                    g_geoPanelScroll = visN - availRows;
                if (g_geoPanelScroll < 0)
                    g_geoPanelScroll = 0;

                for (i = g_geoPanelScroll; i < visN && (y + rowH <= pr.bottom - 6); i++)
                {
                    int idx = visIdxList[i];
                    const GeoMapNode *nd = &g_geoNodes[idx];
                    RECT rRow = {pr.left + 6, y, pr.right - 6, y + rowH - 2};
                    int isSel = (idx == g_geoSelectIdx);
                    int isHov = (idx == g_geoHoverIdx);
                    COLORREF dotCol = (nd->blocked || nd->ipBlocked) ? RGB(249, 115, 22)
                                    : (nd->highRisk || nd->isProxy) ? RGB(239, 68, 68)
                                                                    : RGB(56, 189, 248);

                    if (g_geoListRowCount < GEO_NODES_MAX)
                    {
                        g_geoListRowRc[g_geoListRowCount] = rRow;
                        g_geoListRowNodeIdx[g_geoListRowCount] = idx;
                        g_geoListRowCount++;
                    }

                    if (isSel || isHov)
                        UiDrawRoundedRect(dc, rRow, 5, isSel ? g_ui.bgNavActive : g_ui.bgCardHover,
                                          isSel ? g_ui.accent : g_ui.border, 1);

                    /* Status dot */
                    {
                        HBRUSH db = CreateSolidBrush(dotCol);
                        HBRUSH ob = (HBRUSH)SelectObject(dc, db);
                        HPEN op = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
                        Ellipse(dc, rRow.left + 6, rRow.top + 13, rRow.left + 14, rRow.top + 21);
                        SelectObject(dc, op);
                        SelectObject(dc, ob);
                        DeleteObject(db);
                    }

                    {
                        char topL[80], subL[112], rtTxt[24];
                        COLORREF rtCol = g_ui.textSecondary;
                        RECT r1 = {rRow.left + 18, rRow.top + 2, rRow.right - 52, rRow.top + 18};
                        RECT r2 = {rRow.left + 18, rRow.top + 17, rRow.right - 6, rRow.bottom - 2};
                        RECT r3 = {rRow.right - 52, rRow.top + 2, rRow.right - 6, rRow.top + 18};

                        snprintf(topL, sizeof(topL), "%s", nd->proc);
                        if (g_geoSortMode == GEO_SORT_KBPS)
                        {
                            if (nd->kbps >= 1024.0) snprintf(rtTxt, sizeof(rtTxt), "%.1fM", nd->kbps / 1024.0);
                            else snprintf(rtTxt, sizeof(rtTxt), "%.1fK", nd->kbps);
                            if (nd->kbps >= 50.0) rtCol = RGB(16, 185, 129);
                        }
                        else if (g_geoSortMode == GEO_SORT_RTT || nd->rttMs >= 0)
                        {
                            if (nd->rttMs >= 0)
                            {
                                snprintf(rtTxt, sizeof(rtTxt), "%dms", nd->rttMs);
                                rtCol = (nd->rttMs < 40) ? RGB(16, 185, 129)
                                      : (nd->rttMs < 120) ? RGB(245, 158, 11)
                                                          : RGB(239, 68, 68);
                            }
                            else if (nd->rttMs == -2)
                                snprintf(rtTxt, sizeof(rtTxt), "...");
                            else
                                snprintf(rtTxt, sizeof(rtTxt), "x%d", nd->connCount);
                        }
                        else
                        {
                            snprintf(rtTxt, sizeof(rtTxt), "x%d", nd->connCount);
                        }

                        snprintf(subL, sizeof(subL), "%s, %s  |  %d km%s",
                                 nd->city[0] ? nd->city : "?", nd->cc[0] ? nd->cc : "?", nd->distKm,
                                 nd->ipBlocked ? " [IP]" : nd->isProxy ? " [VPN]" : "");

                        SetTextColor(dc, g_ui.textPrimary);
                        DrawTextA(dc, topL, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                        SetTextColor(dc, rtCol);
                        DrawTextA(dc, rtTxt, -1, &r3, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
                        SetTextColor(dc, g_ui.textMuted);
                        DrawTextA(dc, subL, -1, &r2, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                    }
                    y += rowH;
                }
            }
        }

        /* Rich Hover Tooltip Card (only when hovering a node on the map) */
        if (g_geoHoverIdx >= 0 && g_geoHoverIdx < g_geoNodeCount && g_geoNodes[g_geoHoverIdx].visible)
        {
            const GeoMapNode *nd = &g_geoNodes[g_geoHoverIdx];
            char l1[128], l2[140], l3[160], l4[140], rttBuf[24];
            int tw = 310, th = 94;
            int tx = nd->screenX + 16;
            int ty = nd->screenY - th - 12;
            RECT box;

            if (tx + tw > mapRc.right - 8) tx = nd->screenX - tw - 16;
            if (tx < mapRc.left + 8) tx = mapRc.left + 8;
            if (ty < mapRc.top + 68) ty = nd->screenY + 16;
            if (ty + th > mapRc.bottom - 28) ty = mapRc.bottom - th - 28;

            SetRect(&box, tx, ty, tx + tw, ty + th);
            UiDrawRoundedRect(dc, box, 8, g_ui.tooltipBg,
                              (nd->blocked || nd->ipBlocked) ? RGB(249, 115, 22)
                              : (nd->highRisk || nd->isProxy) ? RGB(239, 68, 68)
                                                              : g_ui.accent, 1);

            if (nd->rttMs >= 0) snprintf(rttBuf, sizeof(rttBuf), " | %d ms", nd->rttMs);
            else if (nd->rttMs == -2) snprintf(rttBuf, sizeof(rttBuf), " | ping...");
            else rttBuf[0] = '\0';

            snprintf(l1, sizeof(l1), "%s (PID %lu)  [%s x%d]%s", nd->proc, (unsigned long)nd->pid, nd->proto, nd->connCount,
                     nd->kbps >= 0.5 ? "  LIVE" : "");
            snprintf(l2, sizeof(l2), "%s, %s (%s)  |  %d km%s  |  %.1f KB/s",
                     nd->city[0] ? nd->city : "?", nd->country, nd->cc, nd->distKm, rttBuf, nd->kbps);
            snprintf(l3, sizeof(l3), "%s %s  |  %s", nd->ip, nd->ports, CxDnsNome(nd->remoto));
            snprintf(l4, sizeof(l4), "%s%s%s%s%s",
                     nd->asn[0] ? nd->asn : (nd->isp[0] ? nd->isp : "Unknown ISP"),
                     nd->ipBlocked ? "  [IP BLOCKED]" : nd->blocked ? "  [APP BLOCKED]" : "",
                     nd->isProxy ? "  [PROXY/VPN]" : "",
                     nd->isHosting ? "  [HOSTING]" : "",
                     nd->highRisk ? "  [HIGH-RISK]" : "");

            {
                RECT r1 = {box.left + 10, box.top + 6,  box.right - 10, box.top + 26};
                RECT r2 = {box.left + 10, box.top + 26, box.right - 10, box.top + 46};
                RECT r3 = {box.left + 10, box.top + 46, box.right - 10, box.top + 66};
                RECT r4 = {box.left + 10, box.top + 66, box.right - 10, box.top + 88};
                SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.tooltipText);
                DrawTextA(dc, l1, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, l2, -1, &r2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                SetTextColor(dc, g_ui.textMuted);
                DrawTextA(dc, l3, -1, &r3, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                SetTextColor(dc, (nd->blocked || nd->ipBlocked) ? RGB(249, 115, 22)
                                 : (nd->highRisk || nd->isProxy) ? RGB(248, 113, 113)
                                                                 : g_ui.textSecondary);
                DrawTextA(dc, l4, -1, &r4, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
        }
        else if (g_geoHoverHopIdx >= 0 && g_geoHoverHopIdx < GEO_TRACE_MAX_HOPS)
        {
            GeoTraceHop hop;
            int valid = 0;
            GeoEnsureLock();
            EnterCriticalSection(&g_geoLock);
            if (g_geoHoverHopIdx < g_geoTraceHopCount && g_geoTraceHops[g_geoHoverHopIdx].visible)
            {
                hop = g_geoTraceHops[g_geoHoverHopIdx];
                valid = 1;
            }
            LeaveCriticalSection(&g_geoLock);
            if (valid)
            {
                char l1[128], l2[180], l3[140];
                int tw = 275, th = 72;
                int tx = hop.screenX + 14, ty = hop.screenY - th - 10;
                RECT box;
                if (tx + tw > mapRc.right - 8) tx = hop.screenX - tw - 14;
                if (tx < mapRc.left + 8) tx = mapRc.left + 8;
                if (ty < mapRc.top + 68) ty = hop.screenY + 14;
                if (ty + th > mapRc.bottom - 28) ty = mapRc.bottom - th - 28;
                SetRect(&box, tx, ty, tx + tw, ty + th);
                UiDrawRoundedRect(dc, box, 8, g_ui.tooltipBg, RGB(245, 158, 11), 1);
                snprintf(l1, sizeof(l1), "Route Hop TTL #%d  |  %d ms", hop.ttl, hop.rttMs);
                snprintf(l2, sizeof(l2), "%s  -  %s, %s (%s)", hop.ip,
                         hop.city[0] ? hop.city : "?", hop.country[0] ? hop.country : "?", hop.cc);
                snprintf(l3, sizeof(l3), "Carrier / ISP: %s", hop.isp[0] ? hop.isp : "Backbone Router");
                {
                    RECT r1 = {box.left + 10, box.top + 6,  box.right - 10, box.top + 26};
                    RECT r2 = {box.left + 10, box.top + 26, box.right - 10, box.top + 46};
                    RECT r3 = {box.left + 10, box.top + 46, box.right - 10, box.top + 66};
                    SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                    SetTextColor(dc, RGB(251, 191, 36));
                    DrawTextA(dc, l1, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                    SetTextColor(dc, g_ui.tooltipText);
                    DrawTextA(dc, l2, -1, &r2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SetTextColor(dc, g_ui.textSecondary);
                    DrawTextA(dc, l3, -1, &r3, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                }
            }
        }
        else if (g_geoHoverSatIdx >= 0 && g_geoHoverSatIdx < GEO_SATELLITE_COUNT && g_geoSatVis[g_geoHoverSatIdx])
        {
            const GeoSatelliteDef *sat = &kGeoSatellites[g_geoHoverSatIdx];
            POINT sp = g_geoSatPts[g_geoHoverSatIdx];
            char l1[128], l2[140], l3[140];
            int tw = 265, th = 72;
            int tx = sp.x + 14, ty = sp.y - th - 10;
            RECT box;
            if (tx + tw > mapRc.right - 8) tx = sp.x - tw - 14;
            if (tx < mapRc.left + 8) tx = mapRc.left + 8;
            if (ty < mapRc.top + 68) ty = sp.y + 14;
            if (ty + th > mapRc.bottom - 28) ty = mapRc.bottom - th - 28;
            SetRect(&box, tx, ty, tx + tw, ty + th);
            UiDrawRoundedRect(dc, box, 8, g_ui.tooltipBg, sat->color, 1);
            snprintf(l1, sizeof(l1), "Satellite: %s  [%s]", sat->name, sat->orbitType);
            snprintf(l2, sizeof(l2), "Altitude: %d km  |  Inclination: %.1f deg", sat->altKm, sat->inclDeg);
            snprintf(l3, sizeof(l3), "Sub-Sat: %.2f%c, %.2f%c",
                     fabs(g_geoSatLat[g_geoHoverSatIdx]), g_geoSatLat[g_geoHoverSatIdx] >= 0 ? 'N' : 'S',
                     fabs(g_geoSatLon[g_geoHoverSatIdx]), g_geoSatLon[g_geoHoverSatIdx] >= 0 ? 'E' : 'W');
            {
                RECT r1 = {box.left + 10, box.top + 6,  box.right - 10, box.top + 26};
                RECT r2 = {box.left + 10, box.top + 26, box.right - 10, box.top + 46};
                RECT r3 = {box.left + 10, box.top + 46, box.right - 10, box.top + 66};
                SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, sat->color);
                DrawTextA(dc, l1, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.tooltipText);
                DrawTextA(dc, l2, -1, &r2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, l3, -1, &r3, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
        }
        else if (g_geoHoverServerIdx >= 0 && g_geoHoverServerIdx < GEO_MAJOR_SERVER_COUNT && g_geoServerVis[g_geoHoverServerIdx])
        {
            const GeoMajorServer *sv = &kGeoMajorServers[g_geoHoverServerIdx];
            POINT sp = g_geoServerPts[g_geoHoverServerIdx];
            char l1[128], l2[140], l3[140];
            int tw = 275, th = 72;
            int tx = sp.x + 14, ty = sp.y - th - 10;
            RECT box;
            if (tx + tw > mapRc.right - 8) tx = sp.x - tw - 14;
            if (tx < mapRc.left + 8) tx = mapRc.left + 8;
            if (ty < mapRc.top + 68) ty = sp.y + 14;
            if (ty + th > mapRc.bottom - 28) ty = mapRc.bottom - th - 28;
            SetRect(&box, tx, ty, tx + tw, ty + th);
            UiDrawRoundedRect(dc, box, 8, g_ui.tooltipBg, RGB(168, 85, 247), 1);
            snprintf(l1, sizeof(l1), "%s", sv->name);
            snprintf(l2, sizeof(l2), "Provider: %s  |  Tier %d Hub", sv->provider, sv->tier);
            snprintf(l3, sizeof(l3), "%s (%s)  |  %.2f%c, %.2f%c", sv->city, sv->cc,
                     fabs(sv->lat), sv->lat >= 0 ? 'N' : 'S',
                     fabs(sv->lon), sv->lon >= 0 ? 'E' : 'W');
            {
                RECT r1 = {box.left + 10, box.top + 6,  box.right - 10, box.top + 26};
                RECT r2 = {box.left + 10, box.top + 26, box.right - 10, box.top + 46};
                RECT r3 = {box.left + 10, box.top + 46, box.right - 10, box.top + 66};
                SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, RGB(192, 132, 252));
                DrawTextA(dc, l1, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.tooltipText);
                DrawTextA(dc, l2, -1, &r2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, l3, -1, &r3, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
        }

        /* Enhanced Bottom Action Bar when a node is selected */
        SetRectEmpty(&g_geoBtnBlockRc);
        SetRectEmpty(&g_geoBtnBlockIpRc);
        SetRectEmpty(&g_geoBtnInspectRc);
        SetRectEmpty(&g_geoBtnTraceRc);
        SetRectEmpty(&g_geoBtnPingRc);
        SetRectEmpty(&g_geoBtnFilterRc);
        SetRectEmpty(&g_geoBtnKillRc);
        SetRectEmpty(&g_geoBtnClearRc);
        if (g_geoSelectIdx >= 0 && g_geoSelectIdx < g_geoNodeCount)
        {
            const GeoMapNode *nd = &g_geoNodes[g_geoSelectIdx];
            RECT bar = {10, rc.bottom - 52, rc.right - 10, rc.bottom - 8};
            char infoTop[220], infoSub[320], rttTxt[24], traceTxt[72] = "";
            int bx = bar.right - 8;

            UiDrawRoundedRect(dc, bar, 10, g_ui.bgCard, g_ui.border, 1);

            SetRect(&g_geoBtnClearRc, bx - 46, bar.top + 8, bx, bar.bottom - 8); bx -= 51;
            SetRect(&g_geoBtnKillRc, bx - 44, bar.top + 8, bx, bar.bottom - 8); bx -= 49;
            SetRect(&g_geoBtnFilterRc, bx - 48, bar.top + 8, bx, bar.bottom - 8); bx -= 53;
            SetRect(&g_geoBtnPingRc, bx - 44, bar.top + 8, bx, bar.bottom - 8); bx -= 49;
            SetRect(&g_geoBtnTraceRc, bx - 48, bar.top + 8, bx, bar.bottom - 8); bx -= 53;
            SetRect(&g_geoBtnInspectRc, bx - 54, bar.top + 8, bx, bar.bottom - 8); bx -= 59;
            SetRect(&g_geoBtnBlockIpRc, bx - 76, bar.top + 8, bx, bar.bottom - 8); bx -= 81;
            SetRect(&g_geoBtnBlockRc, bx - 84, bar.top + 8, bx, bar.bottom - 8);

            if (nd->rttMs >= 0) snprintf(rttTxt, sizeof(rttTxt), "%d ms", nd->rttMs);
            else if (nd->rttMs == -2) snprintf(rttTxt, sizeof(rttTxt), "pinging...");
            else if (nd->rttMs == -1) snprintf(rttTxt, sizeof(rttTxt), "no ICMP");
            else snprintf(rttTxt, sizeof(rttTxt), "-");

            GeoEnsureLock();
            EnterCriticalSection(&g_geoLock);
            if (strcmp(g_geoTraceIp, nd->ip) == 0)
            {
                if (g_geoTraceRunning)
                    snprintf(traceTxt, sizeof(traceTxt), "  |  Path: tracing...");
                else if (g_geoTraceHopCount > 0)
                    snprintf(traceTxt, sizeof(traceTxt), "  |  Path: %d hops", g_geoTraceHopCount);
            }
            LeaveCriticalSection(&g_geoLock);

            snprintf(infoTop, sizeof(infoTop), "%s (PID %lu)  ->  %s, %s (%s)  |  %s%s",
                     nd->proc, (unsigned long)nd->pid,
                     nd->city[0] ? nd->city : "?", nd->country, nd->cc, nd->ip, nd->ports);
            snprintf(infoSub, sizeof(infoSub), "%s  |  Dist: %d km  |  RTT: %s%s  |  %.1f KB/s%s%s",
                     nd->asn[0] ? nd->asn : (nd->isp[0] ? nd->isp : "Unknown ISP"),
                     nd->distKm, rttTxt, traceTxt, nd->kbps,
                     nd->isProxy ? "  [PROXY/VPN]" : "",
                     nd->isHosting ? "  [HOSTING]" : "");
            {
                RECT tr1 = {bar.left + 12, bar.top + 4, g_geoBtnBlockRc.left - 10, bar.top + 23};
                RECT tr2 = {bar.left + 12, bar.top + 23, g_geoBtnBlockRc.left - 10, bar.bottom - 4};
                SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.textPrimary);
                DrawTextA(dc, infoTop, -1, &tr1, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, infoSub, -1, &tr2, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            }

            SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            UiDrawRoundedRect(dc, g_geoBtnBlockRc, 6,
                              nd->blocked ? RGB(16, 185, 129) : RGB(220, 38, 38),
                              nd->blocked ? RGB(16, 185, 129) : RGB(220, 38, 38), 1);
            SetTextColor(dc, RGB(255, 255, 255));
            DrawTextA(dc, nd->blocked ? "Unblock App" : "Block App", -1, &g_geoBtnBlockRc,
                      DT_CENTER | DT_SINGLELINE | DT_VCENTER);

            UiDrawRoundedRect(dc, g_geoBtnBlockIpRc, 6,
                              nd->ipBlocked ? RGB(16, 185, 129) : RGB(234, 88, 12),
                              nd->ipBlocked ? RGB(16, 185, 129) : RGB(234, 88, 12), 1);
            SetTextColor(dc, RGB(255, 255, 255));
            DrawTextA(dc, nd->ipBlocked ? "Unblock IP" : "Block IP", -1, &g_geoBtnBlockIpRc,
                      DT_CENTER | DT_SINGLELINE | DT_VCENTER);

            GeoDrawChip(dc, g_geoBtnInspectRc, "Inspect", 0, PtInRect(&g_geoBtnInspectRc, g_geoMousePos), g_ui.accent);
            GeoDrawChip(dc, g_geoBtnTraceRc, "Trace", InterlockedCompareExchange(&g_geoTraceRunning, 0, 0) != 0,
                        PtInRect(&g_geoBtnTraceRc, g_geoMousePos), RGB(217, 119, 6));
            GeoDrawChip(dc, g_geoBtnPingRc, "Ping", 0, PtInRect(&g_geoBtnPingRc, g_geoMousePos), g_ui.accent);
            GeoDrawChip(dc, g_geoBtnFilterRc, "Filter", 0, PtInRect(&g_geoBtnFilterRc, g_geoMousePos), g_ui.accent);
            GeoDrawChip(dc, g_geoBtnKillRc, "Kill", 0, PtInRect(&g_geoBtnKillRc, g_geoMousePos), RGB(220, 38, 38));
            GeoDrawChip(dc, g_geoBtnClearRc, "Close", 0, PtInRect(&g_geoBtnClearRc, g_geoMousePos), g_ui.accent);
        }

        SelectObject(dc, oldFont);
        BitBlt(paint, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void GeoRadar_CreateControls(HWND hwndPai)
{
    static int clsReg = 0;
    HINSTANCE hi = GetModuleHandle(NULL);

    if (!clsReg)
    {
        WNDCLASSA wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = GeoRadarWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = "WinMonGeoRadarClass";
        if (RegisterClassA(&wc))
            clsReg = 1;
    }

    hBtnGeoToggle = CreateWindowExA(0, "BUTTON", "World Map",
                                    WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                                    0, 0, 110, 24, hwndPai,
                                    (HMENU)(UINT_PTR)IDC_CX_GEO_TOGGLE, hi, NULL);
    UiEnableHoverButton(hBtnGeoToggle);

    hGeoRadarPanel = CreateWindowExA(0, "WinMonGeoRadarClass", "",
                                     WS_CHILD | WS_BORDER | WS_TABSTOP,
                                     0, 0, 100, 100, hwndPai, NULL, hi, NULL);

    GeoCacheLoadFromDisk();
    FwSyncExistingRulesAsync();
}

void GeoRadar_SetVisible(int tabVisible)
{
    if (hBtnGeoToggle)
        ShowWindow(hBtnGeoToggle, tabVisible ? SW_SHOW : SW_HIDE);

    if (tabVisible && g_geoMapMode)
    {
        if (hListViewLig) ShowWindow(hListViewLig, SW_HIDE);
        if (hGeoRadarPanel)
        {
            ShowWindow(hGeoRadarPanel, SW_SHOW);
            SetTimer(hGeoRadarPanel, TIMER_ID_GEO_ANIM, 40, NULL);
            GeoRadar_SyncConnections();
            InvalidateRect(hGeoRadarPanel, NULL, FALSE);
        }
    }
    else
    {
        if (hGeoRadarPanel)
        {
            KillTimer(hGeoRadarPanel, TIMER_ID_GEO_ANIM);
            ShowWindow(hGeoRadarPanel, SW_HIDE);
        }
        UiBackBufferFree(&g_geoBaseBB);
        g_geoBaseValid = 0;
        if (hListViewLig)
            ShowWindow(hListViewLig, tabVisible ? SW_SHOW : SW_HIDE);
    }
}

void GeoRadar_ReleaseGdiBuffers(void)
{
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel))
        KillTimer(hGeoRadarPanel, TIMER_ID_GEO_ANIM);
    UiBackBufferFree(&g_geoBaseBB);
    g_geoBaseValid = 0;
}

void GeoRadar_ToggleMode(void)
{
    g_geoMapMode = !g_geoMapMode;
    if (hBtnGeoToggle)
    {
        SetWindowTextA(hBtnGeoToggle, g_geoMapMode ? "Table View" : "World Map");
        InvalidateRect(hBtnGeoToggle, NULL, FALSE);
    }
    GeoRadar_SetVisible(abaAtual == 8 || Popout_IsTabDetached(8));
    TtsAnunciarAcao(g_geoMapMode ? "Geo network world map enabled." : "Connections table view.");
}

void GeoRadar_Layout(int cx, int cy, int cw, int ch, int barH, int xBtn)
{
    if (hBtnGeoToggle)
        MoveWindow(hBtnGeoToggle, xBtn, cy + 2, 108, 24, TRUE);
    if (hGeoRadarPanel && ch > barH)
        MoveWindow(hGeoRadarPanel, cx, cy + barH, cw, ch - barH, TRUE);
}

void GeoRadar_PaletteAction(int action)
{
    /* Ensure Connections tab (8) and World Map mode are active */
    if (abaAtual != 8)
    {
        if (hTab) TabCtrl_SetCurSel(hTab, 8);
        MostrarAba(8);
    }
    if (!g_geoMapMode)
        GeoRadar_ToggleMode();

    switch (action)
    {
    case 0: g_geoMode3D = 1; GeoClampCamera(); break;
    case 1: g_geoMode3D = !g_geoMode3D; GeoClampCamera(); break;
    case 2: g_geoShowServers = !g_geoShowServers; break;
    case 3: g_geoShowSats = !g_geoShowSats; break;
    case 4: g_geoShowCables = !g_geoShowCables; break;
    case 5: GeoFocusLonLat(12.0, 49.0, 2.8); break;     /* Europe */
    case 6: GeoFocusLonLat(-82.0, 18.0, 2.0); break;    /* Americas */
    case 7: GeoFocusLonLat(116.0, 16.0, 2.2); break;    /* Asia-Pacific */
    case 8: GeoFocusLonLat(g_geoHomeLon, g_geoHomeLat, 3.6); break; /* Home */
    case 9: GeoFitAllNodes(); break;
    }
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel))
        InvalidateRect(hGeoRadarPanel, NULL, FALSE);
}

void GeoRadar_Cleanup(void)
{
    InterlockedExchange(&g_geoClosing, 1);
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel))
        KillTimer(hGeoRadarPanel, TIMER_ID_GEO_ANIM);
    UiBackBufferFree(&g_geoBaseBB);
    g_geoBaseValid = 0;
    if (g_geoMapJsonCache)
    {
        free(g_geoMapJsonCache);
        g_geoMapJsonCache = NULL;
        g_geoMapJsonLen = 0;
    }
    if (g_geoLockReady)
    {
        int w = 0;
        InterlockedIncrement(&g_geoTraceGen);
        GeoCacheSaveToDisk();
        while ((InterlockedCompareExchange(&g_geoWorkerRunning, 0, 0) ||
                InterlockedCompareExchange(&g_geoTraceRunning, 0, 0) ||
                InterlockedCompareExchange(&g_geoPingThreads, 0, 0) > 0 ||
                InterlockedCompareExchange(&g_geoPingAllRunning, 0, 0) ||
                InterlockedCompareExchange(&g_fwSyncRunning, 0, 0)) && w < 150)
        {
            Sleep(10);
            w++;
        }
        if (InterlockedCompareExchange(&g_geoWorkerRunning, 0, 0) == 0 &&
            InterlockedCompareExchange(&g_geoTraceRunning, 0, 0) == 0 &&
            InterlockedCompareExchange(&g_geoPingThreads, 0, 0) == 0 &&
            InterlockedCompareExchange(&g_geoPingAllRunning, 0, 0) == 0 &&
            InterlockedCompareExchange(&g_fwSyncRunning, 0, 0) == 0)
        {
            DeleteCriticalSection(&g_geoLock);
            g_geoLockReady = 0;
        }
    }
}
