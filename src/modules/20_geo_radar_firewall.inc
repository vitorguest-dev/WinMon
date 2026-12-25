/* 20 geo radar & firewall: Live Geo-Network World Map Radar + 1-Click Windows Firewall
 *
 * Features:
 *   - Crisp vector world map rendered natively in GDI (double-buffered, theme-aware)
 *   - Async batch IP geolocation via WinHTTP (ip-api.com) with thread-safe 512-entry cache
 *   - Animated quadratic Bezier arcs with traveling data-packet pulses from Home Beacon
 *   - Interactive hover tooltips & click-to-select bottom action bar
 *   - 1-Click Windows Firewall Block / Unblock per process (inbound + outbound rules)
 */

#define IDC_CX_GEO_TOGGLE   6055
#define TIMER_ID_GEO_ANIM   41
#define GEO_CACHE_MAX       512
#define GEO_NODES_MAX       128
#define FW_BLOCKED_MAX      64

/* ------------------------------------------------------------------------- */
/* 1-Click Windows Firewall Block / Unblock                                  */
/* ------------------------------------------------------------------------- */
static char g_fwBlockedExes[FW_BLOCKED_MAX][64];
static int g_fwBlockedCount = 0;

static int FwIsProcessBlocked(const char *exeName)
{
    int i;
    if (!exeName || !exeName[0])
        return 0;
    for (i = 0; i < g_fwBlockedCount; i++)
    {
        if (_stricmp(g_fwBlockedExes[i], exeName) == 0)
            return 1;
    }
    return 0;
}

static void FwMarkBlocked(const char *exeName, int blocked)
{
    int i;
    if (!exeName || !exeName[0])
        return;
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
            return;
        }
    }
    if (blocked && g_fwBlockedCount < FW_BLOCKED_MAX)
        strncpy_s(g_fwBlockedExes[g_fwBlockedCount++], sizeof(g_fwBlockedExes[0]), exeName, _TRUNCATE);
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

static int FwRunNetsh(HWND hwnd, const char *cmdArgs)
{
    SHELLEXECUTEINFOA sei;
    char fullParams[1536];

    snprintf(fullParams, sizeof(fullParams), "/C %s", cmdArgs);
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = hwnd;
    sei.lpVerb = FwIsElevated() ? "open" : "runas";
    sei.lpFile = "cmd.exe";
    sei.lpParameters = fullParams;
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExA(&sei))
        return 0;

    if (sei.hProcess)
    {
        DWORD exitCode = 1;
        WaitForSingleObject(sei.hProcess, 8000);
        GetExitCodeProcess(sei.hProcess, &exitCode);
        CloseHandle(sei.hProcess);
        return (exitCode == 0);
    }
    return 1;
}

static int FwGetExePath(DWORD pid, const char *exeName, char *outPath, size_t outSz)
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

    /* Fallback: search running processes by exeName */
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

static void FwToggleProcessBlock(HWND hwnd, DWORD pid, const char *exeName)
{
    char safeName[64];
    char exePath[MAX_PATH];
    char cmd[1400];
    char msg[256];
    int currentlyBlocked;

    if (!exeName || !exeName[0] || pid <= 4)
    {
        MessageBoxA(hwnd, "Cannot apply firewall rules to this system process.", "WinMon Firewall", MB_OK | MB_ICONWARNING);
        return;
    }

    strncpy_s(safeName, sizeof(safeName), exeName, _TRUNCATE);
    /* Strip any quotes for shell safety */
    {
        char *p;
        for (p = safeName; *p; p++)
            if (*p == '"' || *p == '&' || *p == '|' || *p == ';')
                *p = '_';
    }

    currentlyBlocked = FwIsProcessBlocked(safeName);
    if (!currentlyBlocked)
    {
        if (!FwGetExePath(pid, safeName, exePath, sizeof(exePath)))
        {
            MessageBoxA(hwnd, "Could not resolve executable path (may require Administrator privileges).",
                        "WinMon Firewall", MB_OK | MB_ICONWARNING);
            return;
        }
        snprintf(msg, sizeof(msg),
                 "Block all inbound & outbound internet traffic for:\n\n%s\n(%s)\n\nProceed?",
                 safeName, exePath);
        if (MessageBoxA(hwnd, msg, "WinMon — 1-Click Firewall", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;

        snprintf(cmd, sizeof(cmd),
                 "netsh advfirewall firewall delete rule name=\"WinMon Block: %s\" >nul 2>&1 & "
                 "netsh advfirewall firewall add rule name=\"WinMon Block: %s\" dir=out action=block program=\"%s\" enable=yes >nul && "
                 "netsh advfirewall firewall add rule name=\"WinMon Block: %s\" dir=in action=block program=\"%s\" enable=yes >nul",
                 safeName, safeName, exePath, safeName, exePath);

        if (FwRunNetsh(hwnd, cmd))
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
                 "netsh advfirewall firewall delete rule name=\"WinMon Block: %s\" >nul",
                 safeName);
        if (FwRunNetsh(hwnd, cmd))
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

/* ------------------------------------------------------------------------- */
/* GeoIP Cache & Async Batch Resolver (WinHTTP -> ip-api.com)                */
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
    int state; /* 0 = pending, 1 = resolved, -1 = failed */
} GeoCacheEntry;

typedef struct
{
    char ip[64];
    char proc[64];
    DWORD pid;
    char remoto[72];
    char proto[8];
    int highRisk;
    int blocked;
    double lat;
    double lon;
    char country[40];
    char cc[8];
    char city[40];
    char isp[56];
    int connCount;
    int screenX;
    int screenY;
} GeoMapNode;

static HWND hBtnGeoToggle = NULL;
static HWND hGeoRadarPanel = NULL;
static int g_geoMapMode = 0;

static CRITICAL_SECTION g_geoLock;
static int g_geoLockReady = 0;
static GeoCacheEntry g_geoCache[GEO_CACHE_MAX];
static int g_geoCacheCount = 0;
static volatile LONG g_geoWorkerRunning = 0;

static int g_geoHomeReady = 0;
static double g_geoHomeLat = 38.72;
static double g_geoHomeLon = -9.14;
static char g_geoHomeLabel[64] = "Local PC";

static GeoMapNode g_geoNodes[GEO_NODES_MAX];
static int g_geoNodeCount = 0;
static int g_geoHoverIdx = -1;
static int g_geoSelectIdx = -1;
static float g_geoAnimPhase = 0.0f;
static RECT g_geoBtnBlockRc = {0, 0, 0, 0};
static RECT g_geoBtnKillRc = {0, 0, 0, 0};
static RECT g_geoBtnClearRc = {0, 0, 0, 0};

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

static int GeoHttpRequest(const wchar_t *method, const wchar_t *path,
                          const char *postBody, char *respOut, size_t respSz)
{
    HINTERNET hSess = NULL, hConn = NULL, hReq = NULL;
    DWORD bodyLen = postBody ? (DWORD)strlen(postBody) : 0;
    size_t total = 0;
    int ok = 0;

    respOut[0] = '\0';
    hSess = WinHttpOpen(L"WinMon-GeoRadar/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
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
    char resp[32768];
    char pendingIps[48][64];
    int pendingN = 0;
    int i;
    (void)param;

    /* 1. Resolve home location once */
    if (!g_geoHomeReady)
    {
        if (GeoHttpRequest(L"GET", L"/json/?fields=status,country,countryCode,city,lat,lon", NULL, resp, sizeof(resp)))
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
                g_geoHomeReady = 1;
                LeaveCriticalSection(&g_geoLock);
            }
        }
    }

    /* 2. Collect up to 48 pending IPs */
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

        if (GeoHttpRequest(L"POST", L"/batch?fields=query,status,country,countryCode,city,lat,lon,isp",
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
                            g_geoCache[i].lat = lat;
                            g_geoCache[i].lon = lon;
                            strncpy_s(g_geoCache[i].country, sizeof(g_geoCache[i].country), country, _TRUNCATE);
                            strncpy_s(g_geoCache[i].cc, sizeof(g_geoCache[i].cc), cc, _TRUNCATE);
                            strncpy_s(g_geoCache[i].city, sizeof(g_geoCache[i].city), city, _TRUNCATE);
                            strncpy_s(g_geoCache[i].isp, sizeof(g_geoCache[i].isp), isp, _TRUNCATE);
                            g_geoCache[i].state = 1;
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
            /* Network failed: mark pending as failed so we don't spin */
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

    InterlockedExchange(&g_geoWorkerRunning, 0);
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel) && g_geoMapMode)
        InvalidateRect(hGeoRadarPanel, NULL, FALSE);
    return 0;
}

/* Rebuilds the active GeoMapNode list from g_conexoes and triggers async GeoIP if needed */
static void GeoRadar_SyncConnections(void)
{
    int i, needResolve = 0;
    GeoMapNode nextNodes[GEO_NODES_MAX];
    int nextN = 0;

    if (!g_geoMapMode)
        return;

    GeoEnsureLock();
    EnterCriticalSection(&g_geoLock);

    for (i = 0; i < g_conexoesTotal; i++)
    {
        const ConexaoInfo *c = &g_conexoes[i];
        char ip[64];
        int k, cacheIdx = -1, nodeIdx = -1;

        if (c->udp || strcmp(c->remoto, "*") == 0)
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

        /* Deduplicate by IP + Process */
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
            nd->highRisk = c->portaIncomum ? 1 : 0;
            nd->blocked = FwIsProcessBlocked(c->proc);
            nd->lat = g_geoCache[cacheIdx].lat;
            nd->lon = g_geoCache[cacheIdx].lon;
            strncpy_s(nd->country, sizeof(nd->country), g_geoCache[cacheIdx].country, _TRUNCATE);
            strncpy_s(nd->cc, sizeof(nd->cc), g_geoCache[cacheIdx].cc, _TRUNCATE);
            strncpy_s(nd->city, sizeof(nd->city), g_geoCache[cacheIdx].city, _TRUNCATE);
            strncpy_s(nd->isp, sizeof(nd->isp), g_geoCache[cacheIdx].isp, _TRUNCATE);
            nd->connCount = 1;
        }
    }

    LeaveCriticalSection(&g_geoLock);

    memcpy(g_geoNodes, nextNodes, (size_t)nextN * sizeof(GeoMapNode));
    g_geoNodeCount = nextN;
    if (g_geoHoverIdx >= g_geoNodeCount) g_geoHoverIdx = -1;
    if (g_geoSelectIdx >= g_geoNodeCount) g_geoSelectIdx = -1;

    if ((needResolve || !g_geoHomeReady) && InterlockedCompareExchange(&g_geoWorkerRunning, 1, 0) == 0)
    {
        HANDLE th = CreateThread(NULL, 0, GeoResolveThread, NULL, 0, NULL);
        if (th)
            CloseHandle(th);
        else
            InterlockedExchange(&g_geoWorkerRunning, 0);
    }
}

/* ------------------------------------------------------------------------- */
/* Vector World Map Polygons (Lon, Lat pairs)                                */
/* ------------------------------------------------------------------------- */
typedef struct { short lon; short lat; } GeoPt;

static const GeoPt kPolyNAmerica[] = {
    {-168,66},{-162,70},{-140,70},{-125,70},{-95,69},{-82,63},{-78,52},{-64,60},
    {-55,52},{-60,46},{-67,45},{-70,42},{-75,35},{-80,25},{-82,25},{-84,30},
    {-90,29},{-97,26},{-96,19},{-88,21},{-83,10},{-78,8},{-84,9},{-92,15},
    {-105,20},{-110,24},{-117,32},{-124,40},{-125,49},{-136,58},{-152,60},{-164,55},{-168,66}
};
static const GeoPt kPolyGreenland[] = {
    {-52,60},{-42,60},{-32,68},{-18,76},{-24,82},{-45,82},{-60,76},{-54,68},{-52,60}
};
static const GeoPt kPolySAmerica[] = {
    {-78,9},{-70,12},{-60,8},{-50,1},{-35,-6},{-38,-14},{-41,-22},{-48,-26},
    {-54,-34},{-64,-42},{-68,-54},{-74,-52},{-73,-40},{-71,-18},{-81,-5},{-78,9}
};
static const GeoPt kPolyEurope[] = {
    {-9,37},{-9,43},{-2,43},{-5,48},{2,51},{8,54},{10,58},{5,61},{14,68},
    {28,71},{40,67},{58,68},{58,52},{45,45},{38,45},{29,41},{24,37},{18,40},
    {13,45},{9,44},{3,42},{-5,36},{-9,37}
};
static const GeoPt kPolyUK[] = {
    {-6,50},{1,51},{-1,55},{-5,58},{-6,54},{-6,50}
};
static const GeoPt kPolyAfrica[] = {
    {-17,15},{-13,28},{-6,36},{10,37},{15,32},{25,31},{32,31},{40,15},{51,12},
    {42,-2},{40,-15},{33,-26},{20,-35},{14,-22},{12,-6},{9,4},{-5,5},{-16,11},{-17,15}
};
static const GeoPt kPolyMadagascar[] = {
    {44,-25},{47,-25},{50,-15},{47,-13},{44,-20},{44,-25}
};
static const GeoPt kPolyAsia[] = {
    {28,41},{40,42},{52,40},{58,52},{58,68},{75,72},{105,76},{138,72},{170,66},
    {162,56},{142,54},{135,44},{129,35},{121,39},{122,31},{114,22},{108,16},
    {104,2},{99,8},{94,18},{88,22},{80,10},{76,8},{68,24},{56,26},{50,29},
    {59,22},{44,13},{35,28},{35,36},{28,41}
};
static const GeoPt kPolyJapan[] = {
    {130,31},{135,34},{141,38},{145,44},{140,42},{137,37},{131,34},{130,31}
};
static const GeoPt kPolyIndonesia[] = {
    {96,5},{105,-6},{115,-8},{125,-8},{120,-3},{108,0},{96,5}
};
static const GeoPt kPolyAustralia[] = {
    {114,-22},{122,-18},{131,-12},{136,-12},{142,-11},{146,-18},{153,-26},
    {150,-37},{140,-38},{131,-32},{115,-34},{113,-26},{114,-22}
};
static const GeoPt kPolyNZ[] = {
    {167,-46},{172,-42},{178,-37},{174,-35},{170,-43},{167,-46}
};

static POINT GeoProject(double lon, double lat, RECT mapRc)
{
    POINT pt;
    double w = (double)(mapRc.right - mapRc.left);
    double h = (double)(mapRc.bottom - mapRc.top);
    /* Crop Antarctica below -58 deg for better visual balance */
    double minLat = -58.0, maxLat = 82.0;
    double x = (lon + 180.0) / 360.0;
    double y = (maxLat - lat) / (maxLat - minLat);
    if (x < 0.0) x = 0.0;
    if (x > 1.0) x = 1.0;
    if (y < 0.0) y = 0.0;
    if (y > 1.0) y = 1.0;
    pt.x = mapRc.left + (int)(x * w);
    pt.y = mapRc.top + (int)(y * h);
    return pt;
}

static void GeoDrawPoly(HDC dc, const GeoPt *pts, int count, RECT mapRc)
{
    POINT screenPts[48];
    int i;
    if (count > 48) count = 48;
    for (i = 0; i < count; i++)
        screenPts[i] = GeoProject((double)pts[i].lon, (double)pts[i].lat, mapRc);
    Polygon(dc, screenPts, count);
}

static void GeoDrawBezierArc(HDC dc, POINT a, POINT b, COLORREF col, int width, float phase, int highlight)
{
    POINT ctrl;
    int dx = b.x - a.x;
    int dy = b.y - a.y;
    double dist = sqrt((double)(dx * dx + dy * dy));
    int lift = (int)(dist * 0.24);
    HPEN pen, oldPen;
    POINT pts[25];
    int i;

    if (lift < 18) lift = 18;
    if (lift > 130) lift = 130;
    ctrl.x = (a.x + b.x) / 2;
    ctrl.y = ((a.y + b.y) / 2) - lift;

    for (i = 0; i <= 24; i++)
    {
        float t = (float)i / 24.0f;
        float u = 1.0f - t;
        pts[i].x = (LONG)(u * u * a.x + 2.0f * u * t * ctrl.x + t * t * b.x);
        pts[i].y = (LONG)(u * u * a.y + 2.0f * u * t * ctrl.y + t * t * b.y);
    }

    pen = CreatePen(PS_SOLID, highlight ? width + 1 : width, col);
    oldPen = (HPEN)SelectObject(dc, pen);
    Polyline(dc, pts, 25);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    /* Animated traveling data packet dot along the arc */
    {
        float t = fmodf(phase, 1.0f);
        float u = 1.0f - t;
        int px = (int)(u * u * a.x + 2.0f * u * t * ctrl.x + t * t * b.x);
        int py = (int)(u * u * a.y + 2.0f * u * t * ctrl.y + t * t * b.y);
        HBRUSH br = CreateSolidBrush(RGB(255, 255, 255));
        HPEN np = (HPEN)GetStockObject(NULL_PEN);
        HBRUSH oldB = (HBRUSH)SelectObject(dc, br);
        HPEN oldP = (HPEN)SelectObject(dc, np);
        int r = highlight ? 4 : 3;
        Ellipse(dc, px - r, py - r, px + r + 1, py + r + 1);
        SelectObject(dc, oldP);
        SelectObject(dc, oldB);
        DeleteObject(br);
    }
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

    case WM_MOUSEMOVE:
    {
        int mx = GET_X_LPARAM(lParam);
        int my = GET_Y_LPARAM(lParam);
        int i, found = -1, bestD2 = 16 * 16;
        for (i = 0; i < g_geoNodeCount; i++)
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
        if (found != g_geoHoverIdx)
        {
            g_geoHoverIdx = found;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int i, found = -1, bestD2 = 18 * 18;

        /* Check bottom action bar buttons if a node is selected */
        if (g_geoSelectIdx >= 0 && g_geoSelectIdx < g_geoNodeCount)
        {
            if (PtInRect(&g_geoBtnBlockRc, pt))
            {
                DWORD pid = g_geoNodes[g_geoSelectIdx].pid;
                char proc[64];
                strncpy_s(proc, sizeof(proc), g_geoNodes[g_geoSelectIdx].proc, _TRUNCATE);
                FwToggleProcessBlock(hMainWindow, pid, proc);
                GeoRadar_SyncConnections();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (PtInRect(&g_geoBtnKillRc, pt))
            {
                DWORD pid = g_geoNodes[g_geoSelectIdx].pid;
                char proc[64], txt[160];
                strncpy_s(proc, sizeof(proc), g_geoNodes[g_geoSelectIdx].proc, _TRUNCATE);
                snprintf(txt, sizeof(txt), "Terminate %s (PID %lu)?", proc, (unsigned long)pid);
                if (pid > 4 && MessageBoxA(hMainWindow, txt, "WinMon", MB_YESNO | MB_ICONWARNING) == IDYES)
                {
                    HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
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

        for (i = 0; i < g_geoNodeCount; i++)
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
        g_geoSelectIdx = found;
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
        HBRUSH brOcean, brLand, oldBr;
        HPEN penGrid, penCoast, oldPen;
        HFONT oldFont;
        POINT homePt;
        int i, uniqueCountries = 0;
        char countries[64][8];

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

        /* Ocean background */
        brOcean = CreateSolidBrush(g_ui.isDark ? RGB(10, 15, 25) : RGB(228, 236, 246));
        FillRect(dc, &rc, brOcean);
        DeleteObject(brOcean);

        mapRc = rc;
        InflateRect(&mapRc, -12, -12);
        if (g_geoSelectIdx >= 0 && g_geoSelectIdx < g_geoNodeCount)
            mapRc.bottom -= 54;

        /* Lat / Lon Radar Grid */
        penGrid = CreatePen(PS_DOT, 1, g_ui.isDark ? RGB(24, 36, 56) : RGB(202, 214, 228));
        oldPen = (HPEN)SelectObject(dc, penGrid);
        for (i = -150; i <= 150; i += 30)
        {
            POINT t = GeoProject((double)i, 82.0, mapRc);
            POINT b = GeoProject((double)i, -58.0, mapRc);
            MoveToEx(dc, t.x, t.y, NULL);
            LineTo(dc, b.x, b.y);
        }
        for (i = -30; i <= 60; i += 30)
        {
            POINT l = GeoProject(-180.0, (double)i, mapRc);
            POINT r = GeoProject(180.0, (double)i, mapRc);
            MoveToEx(dc, l.x, l.y, NULL);
            LineTo(dc, r.x, r.y);
        }
        SelectObject(dc, oldPen);
        DeleteObject(penGrid);

        /* Continents */
        brLand = CreateSolidBrush(g_ui.isDark ? RGB(24, 35, 52) : RGB(200, 212, 226));
        penCoast = CreatePen(PS_SOLID, 1, g_ui.isDark ? RGB(48, 72, 104) : RGB(150, 168, 190));
        oldBr = (HBRUSH)SelectObject(dc, brLand);
        oldPen = (HPEN)SelectObject(dc, penCoast);

        GeoDrawPoly(dc, kPolyNAmerica, (int)(sizeof(kPolyNAmerica) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyGreenland, (int)(sizeof(kPolyGreenland) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolySAmerica, (int)(sizeof(kPolySAmerica) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyEurope, (int)(sizeof(kPolyEurope) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyUK, (int)(sizeof(kPolyUK) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyAfrica, (int)(sizeof(kPolyAfrica) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyMadagascar, (int)(sizeof(kPolyMadagascar) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyAsia, (int)(sizeof(kPolyAsia) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyJapan, (int)(sizeof(kPolyJapan) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyIndonesia, (int)(sizeof(kPolyIndonesia) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyAustralia, (int)(sizeof(kPolyAustralia) / sizeof(GeoPt)), mapRc);
        GeoDrawPoly(dc, kPolyNZ, (int)(sizeof(kPolyNZ) / sizeof(GeoPt)), mapRc);

        SelectObject(dc, oldPen);
        SelectObject(dc, oldBr);
        DeleteObject(penCoast);
        DeleteObject(brLand);

        /* Home Beacon */
        homePt = GeoProject(g_geoHomeLon, g_geoHomeLat, mapRc);

        /* Draw Bezier Arcs & Destination Nodes */
        for (i = 0; i < g_geoNodeCount; i++)
        {
            GeoMapNode *nd = &g_geoNodes[i];
            POINT dst = GeoProject(nd->lon, nd->lat, mapRc);
            int hl = (i == g_geoHoverIdx || i == g_geoSelectIdx);
            COLORREF col = nd->blocked ? RGB(249, 115, 22)
                         : nd->highRisk ? RGB(239, 68, 68)
                                        : RGB(56, 189, 248);
            int k, seen = 0;

            nd->screenX = dst.x;
            nd->screenY = dst.y;

            for (k = 0; k < uniqueCountries; k++)
                if (strcmp(countries[k], nd->cc) == 0) { seen = 1; break; }
            if (!seen && nd->cc[0] && uniqueCountries < 64)
                strncpy_s(countries[uniqueCountries++], sizeof(countries[0]), nd->cc, _TRUNCATE);

            GeoDrawBezierArc(dc, homePt, dst, col, 1, g_geoAnimPhase + (float)i * 0.17f, hl);

            /* Node Pin */
            {
                int r = hl ? 6 : 4;
                HBRUSH nb = CreateSolidBrush(col);
                HPEN np = CreatePen(PS_SOLID, hl ? 2 : 1, RGB(255, 255, 255));
                HBRUSH ob = (HBRUSH)SelectObject(dc, nb);
                HPEN op = (HPEN)SelectObject(dc, np);
                Ellipse(dc, dst.x - r, dst.y - r, dst.x + r + 1, dst.y + r + 1);
                SelectObject(dc, op);
                SelectObject(dc, ob);
                DeleteObject(np);
                DeleteObject(nb);
            }
        }

        /* Draw Home Beacon Pulse */
        {
            int pulseR = 6 + (int)(fmodf(g_geoAnimPhase * 2.0f, 1.0f) * 14.0f);
            HPEN pp = CreatePen(PS_SOLID, 1, RGB(16, 185, 129));
            HBRUSH hb = CreateSolidBrush(RGB(16, 185, 129));
            HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
            HPEN op = (HPEN)SelectObject(dc, pp);
            Ellipse(dc, homePt.x - pulseR, homePt.y - pulseR, homePt.x + pulseR, homePt.y + pulseR);
            SelectObject(dc, hb);
            Ellipse(dc, homePt.x - 5, homePt.y - 5, homePt.x + 6, homePt.y + 6);
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(pp);
            DeleteObject(hb);
        }

        SetBkMode(dc, TRANSPARENT);
        oldFont = (HFONT)SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));

        /* Top-Left Live HUD Pill */
        {
            char hud[192];
            RECT pill = {16, 14, 490, 42};
            UiDrawRoundedRect(dc, pill, 8, g_ui.isDark ? RGB(17, 24, 39) : RGB(255, 255, 255), g_ui.border, 1);
            snprintf(hud, sizeof(hud), "LIVE GEO-RADAR  |  Endpoints: %d  |  Countries: %d  |  Blocked: %d%s",
                     g_geoNodeCount, uniqueCountries, g_fwBlockedCount,
                     InterlockedCompareExchange(&g_geoWorkerRunning, 0, 0) ? "  |  Resolving..." : "");
            SetTextColor(dc, g_ui.textPrimary);
            DrawTextA(dc, hud, -1, &pill, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }

        /* Bottom-Left Legend */
        {
            RECT leg = {16, mapRc.bottom - 24, 440, mapRc.bottom - 2};
            SetTextColor(dc, g_ui.textSecondary);
            DrawTextA(dc, "Green: You   |   Cyan: Normal   |   Red: High-Risk Port   |   Orange: Blocked   |   Click node to act",
                      -1, &leg, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        /* Hover Tooltip Card */
        if (g_geoHoverIdx >= 0 && g_geoHoverIdx < g_geoNodeCount)
        {
            const GeoMapNode *nd = &g_geoNodes[g_geoHoverIdx];
            char l1[128], l2[128], l3[128];
            int tw = 270, th = 72;
            int tx = nd->screenX + 14;
            int ty = nd->screenY - th - 10;
            RECT box;

            if (tx + tw > rc.right - 12) tx = nd->screenX - tw - 14;
            if (ty < 48) ty = nd->screenY + 14;
            SetRect(&box, tx, ty, tx + tw, ty + th);
            UiDrawRoundedRect(dc, box, 8, g_ui.tooltipBg, g_ui.accent, 1);

            snprintf(l1, sizeof(l1), "%s (PID %lu)  [%s x%d]", nd->proc, (unsigned long)nd->pid, nd->proto, nd->connCount);
            snprintf(l2, sizeof(l2), "%s, %s (%s)  |  %s", nd->city[0] ? nd->city : "?", nd->country, nd->cc, nd->ip);
            snprintf(l3, sizeof(l3), "%s%s", nd->isp[0] ? nd->isp : "Unknown ISP",
                     nd->blocked ? "  [BLOCKED]" : nd->highRisk ? "  [HIGH-RISK]" : "");

            {
                RECT r1 = {box.left + 10, box.top + 6, box.right - 10, box.top + 26};
                RECT r2 = {box.left + 10, box.top + 26, box.right - 10, box.top + 46};
                RECT r3 = {box.left + 10, box.top + 46, box.right - 10, box.top + 66};
                SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.tooltipText);
                DrawTextA(dc, l1, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, l2, -1, &r2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                SetTextColor(dc, nd->blocked ? RGB(249, 115, 22) : nd->highRisk ? RGB(248, 113, 113) : g_ui.textMuted);
                DrawTextA(dc, l3, -1, &r3, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
        }

        /* Bottom Action Bar when a node is selected */
        SetRectEmpty(&g_geoBtnBlockRc);
        SetRectEmpty(&g_geoBtnKillRc);
        SetRectEmpty(&g_geoBtnClearRc);
        if (g_geoSelectIdx >= 0 && g_geoSelectIdx < g_geoNodeCount)
        {
            const GeoMapNode *nd = &g_geoNodes[g_geoSelectIdx];
            RECT bar = {12, rc.bottom - 50, rc.right - 12, rc.bottom - 8};
            char info[220];
            UiDrawRoundedRect(dc, bar, 10, g_ui.bgCard, g_ui.border, 1);

            SetRect(&g_geoBtnClearRc, bar.right - 72, bar.top + 7, bar.right - 10, bar.bottom - 7);
            SetRect(&g_geoBtnKillRc, g_geoBtnClearRc.left - 116, bar.top + 7, g_geoBtnClearRc.left - 8, bar.bottom - 7);
            SetRect(&g_geoBtnBlockRc, g_geoBtnKillRc.left - 156, bar.top + 7, g_geoBtnKillRc.left - 8, bar.bottom - 7);

            snprintf(info, sizeof(info), "%s (PID %lu)  ->  %s, %s  (%s)  |  %s",
                     nd->proc, (unsigned long)nd->pid,
                     nd->city[0] ? nd->city : "?", nd->country, nd->ip, nd->isp);
            {
                RECT tr = {bar.left + 12, bar.top, g_geoBtnBlockRc.left - 10, bar.bottom};
                SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.textPrimary);
                DrawTextA(dc, info, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            }

            /* Action buttons */
            SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            UiDrawRoundedRect(dc, g_geoBtnBlockRc, 6,
                              nd->blocked ? RGB(16, 185, 129) : RGB(220, 38, 38),
                              nd->blocked ? RGB(16, 185, 129) : RGB(220, 38, 38), 1);
            SetTextColor(dc, RGB(255, 255, 255));
            DrawTextA(dc, nd->blocked ? "Unblock Firewall" : "Block in Firewall", -1, &g_geoBtnBlockRc,
                      DT_CENTER | DT_SINGLELINE | DT_VCENTER);

            UiDrawRoundedRect(dc, g_geoBtnKillRc, 6, g_ui.bgBtn, g_ui.border, 1);
            SetTextColor(dc, g_ui.textPrimary);
            DrawTextA(dc, "Kill Process", -1, &g_geoBtnKillRc, DT_CENTER | DT_SINGLELINE | DT_VCENTER);

            UiDrawRoundedRect(dc, g_geoBtnClearRc, 6, g_ui.bgBtn, g_ui.border, 1);
            DrawTextA(dc, "Close", -1, &g_geoBtnClearRc, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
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

static void GeoRadar_CreateControls(HWND hwndPai)
{
    static int clsReg = 0;
    HINSTANCE hi = GetModuleHandle(NULL);

    if (!clsReg)
    {
        WNDCLASSA wc;
        ZeroMemory(&wc, sizeof(wc));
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
                                     WS_CHILD | WS_BORDER,
                                     0, 0, 100, 100, hwndPai, NULL, hi, NULL);
}

static void GeoRadar_SetVisible(int tabVisible)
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
        if (hListViewLig)
            ShowWindow(hListViewLig, tabVisible ? SW_SHOW : SW_HIDE);
    }
}

static void GeoRadar_ToggleMode(void)
{
    g_geoMapMode = !g_geoMapMode;
    if (hBtnGeoToggle)
    {
        SetWindowTextA(hBtnGeoToggle, g_geoMapMode ? "Table View" : "World Map");
        InvalidateRect(hBtnGeoToggle, NULL, FALSE);
    }
    GeoRadar_SetVisible(abaAtual == 8);
    TtsAnunciarAcao(g_geoMapMode ? "Geo network world map enabled." : "Connections table view.");
}

static void GeoRadar_Layout(int cx, int cy, int cw, int ch, int barH, int xBtn)
{
    if (hBtnGeoToggle)
        MoveWindow(hBtnGeoToggle, xBtn, cy + 2, 108, 24, TRUE);
    if (hGeoRadarPanel && ch > barH)
        MoveWindow(hGeoRadarPanel, cx, cy + barH, cw, ch - barH, TRUE);
}

static void GeoRadar_Cleanup(void)
{
    if (hGeoRadarPanel && IsWindow(hGeoRadarPanel))
        KillTimer(hGeoRadarPanel, TIMER_ID_GEO_ANIM);
    if (g_geoLockReady)
    {
        int w = 0;
        while (InterlockedCompareExchange(&g_geoWorkerRunning, 0, 0) && w < 100)
        {
            Sleep(10);
            w++;
        }
        if (InterlockedCompareExchange(&g_geoWorkerRunning, 0, 0) == 0)
        {
            DeleteCriticalSection(&g_geoLock);
            g_geoLockReady = 0;
        }
    }
}
