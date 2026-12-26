#include "../winmon.h"
#include <stdint.h>

/* ========================================================================= */
/* 24_netpro_phase3.c — Phase 3 Security, Recon & Subnet Engineering         */
/* ========================================================================= */

static void p3_append(char *buf, size_t cap, size_t *off, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (!buf || !off || *off + 1 >= cap)
        return;
    va_start(ap, fmt);
    n = vsnprintf(buf + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (n > 0)
    {
        if (*off + (size_t)n >= cap)
            *off = cap - 1;
        else
            *off += (size_t)n;
    }
}

static void p3_fmt_mac(const BYTE mac[6], char *out, size_t cap)
{
    snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static int p3_is_zero_or_bcast_mac(const BYTE mac[6])
{
    if ((mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0) return 1;
    if ((mac[0] & mac[1] & mac[2] & mac[3] & mac[4] & mac[5]) == 0xFF) return 1;
    if (mac[0] == 0x01 && mac[1] == 0x00 && mac[2] == 0x5E) return 1; /* IPv4 multicast */
    return 0;
}

static DWORD p3_get_default_gateway_v4(void)
{
    ULONG sz = 16384, rc = ERROR_BUFFER_OVERFLOW;
    IP_ADAPTER_ADDRESSES *buf = NULL, *a;
    DWORD gw = 0;
    int tries = 0;

    while (rc == ERROR_BUFFER_OVERFLOW && tries < 4)
    {
        free(buf);
        buf = (IP_ADAPTER_ADDRESSES *)malloc(sz);
        if (!buf) return 0;
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST,
                                  NULL, buf, &sz);
        tries++;
    }
    if (rc == NO_ERROR && buf)
    {
        for (a = buf; a && gw == 0; a = a->Next)
        {
            IP_ADAPTER_GATEWAY_ADDRESS_LH *g;
            if (a->OperStatus != IfOperStatusUp) continue;
            for (g = a->FirstGatewayAddress; g && gw == 0; g = g->Next)
            {
                if (g->Address.lpSockaddr && g->Address.lpSockaddr->sa_family == AF_INET)
                {
                    DWORD cand = ((struct sockaddr_in *)g->Address.lpSockaddr)->sin_addr.s_addr;
                    if (cand != 0) gw = cand;
                }
            }
        }
    }
    free(buf);
    return gw;
}

/* ========================================================================= */
/* TOOL 7: ARP GUARD & LAN INTEGRITY MONITOR                                 */
/* ========================================================================= */

typedef struct
{
    DWORD ip;
    BYTE mac[6];
    int isGateway;
} P3ArpEntry;

static int p3_read_arp_entries(P3ArpEntry *arr, int maxEntries, DWORD gwIp)
{
    ULONG sz = 0;
    MIB_IPNETTABLE *tbl = NULL;
    int cnt = 0;
    DWORD i;

    if (GetIpNetTable(NULL, &sz, FALSE) != ERROR_INSUFFICIENT_BUFFER || sz == 0)
        return 0;
    tbl = (MIB_IPNETTABLE *)malloc(sz);
    if (!tbl) return 0;

    if (GetIpNetTable(tbl, &sz, TRUE) == NO_ERROR)
    {
        for (i = 0; i < tbl->dwNumEntries && cnt < maxEntries; i++)
        {
            const MIB_IPNETROW *r = &tbl->table[i];
            if (r->dwPhysAddrLen != 6) continue;
            if (r->dwType != MIB_IPNET_TYPE_DYNAMIC && r->dwType != MIB_IPNET_TYPE_STATIC) continue;
            if (p3_is_zero_or_bcast_mac(r->bPhysAddr)) continue;

            arr[cnt].ip = r->dwAddr;
            memcpy(arr[cnt].mac, r->bPhysAddr, 6);
            arr[cnt].isGateway = (gwIp != 0 && r->dwAddr == gwIp) ? 1 : 0;
            cnt++;
        }
    }
    free(tbl);
    return cnt;
}

void NpP3_ArpSnapshot(char *outBuf, size_t outCap, char *statusOut, size_t statusCap)
{
    P3ArpEntry ents[256];
    DWORD gw = p3_get_default_gateway_v4();
    int n = p3_read_arp_entries(ents, 256, gw);
    size_t off = 0;
    int i, j, dupMacs = 0;
    char gwStr[20] = "(none)";

    outBuf[0] = '\0';
    if (gw) inet_ntop(AF_INET, &gw, gwStr, (socklen_t)sizeof(gwStr));

    p3_append(outBuf, outCap, &off,
              "=== ARP INTEGRITY SNAPSHOT (Default Gateway: %s) ===\r\n\r\n"
              "%-16s %-19s %-14s %s\r\n"
              "------------------------------------------------------------------------\r\n",
              gwStr, "IPv4 Address", "MAC Address", "Role", "Integrity Check");

    for (i = 0; i < n; i++)
    {
        char ipStr[20], macStr[20];
        int dup = 0;
        inet_ntop(AF_INET, &ents[i].ip, ipStr, (socklen_t)sizeof(ipStr));
        p3_fmt_mac(ents[i].mac, macStr, sizeof(macStr));

        for (j = 0; j < n; j++)
        {
            if (j != i && ents[j].ip != ents[i].ip && memcmp(ents[i].mac, ents[j].mac, 6) == 0)
            {
                dup = 1;
                break;
            }
        }
        if (dup) dupMacs++;

        p3_append(outBuf, outCap, &off, "%-16s %-19s %-14s %s\r\n",
                  ipStr, macStr,
                  ents[i].isGateway ? "GATEWAY" : "LAN Host",
                  dup ? "[!] DUPLICATE MAC (possible ARP spoofing / proxy ARP)" : "OK");
    }

    if (statusOut)
    {
        if (dupMacs > 0)
            snprintf(statusOut, statusCap,
                     "WARNING: %d ARP entry/entries share duplicate MACs! Gateway: %s | Hosts: %d",
                     dupMacs, gwStr, n);
        else
            snprintf(statusOut, statusCap,
                     "ARP Snapshot clean: %d valid neighbors | Default Gateway: %s", n, gwStr);
    }
}

void NpP3_ArpGuardLoop(volatile LONG *cancelFlag, NpP3LogCb cb, void *ctx)
{
    P3ArpEntry baseline[256];
    int baseCount = 0;
    DWORD gwIp = p3_get_default_gateway_v4();
    BYTE gwMac[6] = {0};
    int gwMacPinned = 0;
    char line[256], gwStr[20] = "(none)";
    int i;

    if (gwIp) inet_ntop(AF_INET, &gwIp, gwStr, (socklen_t)sizeof(gwStr));
    baseCount = p3_read_arp_entries(baseline, 256, gwIp);
    for (i = 0; i < baseCount; i++)
    {
        if (baseline[i].isGateway)
        {
            memcpy(gwMac, baseline[i].mac, 6);
            gwMacPinned = 1;
            break;
        }
    }

    if (gwMacPinned)
    {
        char m[20];
        p3_fmt_mac(gwMac, m, sizeof(m));
        snprintf(line, sizeof(line),
                 "[ARMED] ARP Guard active. Gateway %s pinned to MAC %s (%d hosts in baseline).",
                 gwStr, m, baseCount);
    }
    else
    {
        snprintf(line, sizeof(line),
                 "[ARMED] ARP Guard active. Gateway %s MAC not yet in ARP cache (%d hosts in baseline).",
                 gwStr, baseCount);
    }
    if (cb) cb(line, 0, ctx);

    while (!InterlockedCompareExchange(cancelFlag, 0, 0))
    {
        P3ArpEntry cur[256];
        int curCount, c, b;
        SYSTEMTIME st;
        int waitStep;

        for (waitStep = 0; waitStep < 20 && !InterlockedCompareExchange(cancelFlag, 0, 0); waitStep++)
            Sleep(100);
        if (InterlockedCompareExchange(cancelFlag, 0, 0))
            break;

        GetLocalTime(&st);
        curCount = p3_read_arp_entries(cur, 256, gwIp);

        for (c = 0; c < curCount; c++)
        {
            char ipStr[20], macNew[20], macOld[20];
            int found = 0;
            inet_ntop(AF_INET, &cur[c].ip, ipStr, (socklen_t)sizeof(ipStr));
            p3_fmt_mac(cur[c].mac, macNew, sizeof(macNew));

            /* Check Gateway MAC pin */
            if (cur[c].isGateway)
            {
                if (!gwMacPinned)
                {
                    memcpy(gwMac, cur[c].mac, 6);
                    gwMacPinned = 1;
                    snprintf(line, sizeof(line), "[%02u:%02u:%02u] Gateway %s pinned to MAC %s",
                             st.wHour, st.wMinute, st.wSecond, ipStr, macNew);
                    if (cb) cb(line, 0, ctx);
                }
                else if (memcmp(gwMac, cur[c].mac, 6) != 0)
                {
                    p3_fmt_mac(gwMac, macOld, sizeof(macOld));
                    snprintf(line, sizeof(line),
                             "[%02u:%02u:%02u] CRITICAL ARP SPOOFING ALERT! Gateway %s MAC changed: %s -> %s",
                             st.wHour, st.wMinute, st.wSecond, ipStr, macOld, macNew);
                    if (cb) cb(line, 1, ctx);
                    EnviarBalloon("WinMon ARP Guard — CRITICAL", line);
                    memcpy(gwMac, cur[c].mac, 6);
                }
            }

            /* Check baseline host MAC changes & new hosts */
            for (b = 0; b < baseCount; b++)
            {
                if (baseline[b].ip == cur[c].ip)
                {
                    found = 1;
                    if (memcmp(baseline[b].mac, cur[c].mac, 6) != 0)
                    {
                        p3_fmt_mac(baseline[b].mac, macOld, sizeof(macOld));
                        snprintf(line, sizeof(line),
                                 "[%02u:%02u:%02u] [!] IP/MAC CHANGE: %s changed MAC %s -> %s",
                                 st.wHour, st.wMinute, st.wSecond, ipStr, macOld, macNew);
                        if (cb) cb(line, 1, ctx);
                        memcpy(baseline[b].mac, cur[c].mac, 6);
                    }
                    break;
                }
            }

            if (!found)
            {
                /* Also check if this new IP claims an already-used MAC (ARP poisoning) */
                int dup = 0;
                for (b = 0; b < baseCount; b++)
                {
                    if (memcmp(baseline[b].mac, cur[c].mac, 6) == 0)
                    {
                        char otherIp[20];
                        inet_ntop(AF_INET, &baseline[b].ip, otherIp, (socklen_t)sizeof(otherIp));
                        snprintf(line, sizeof(line),
                                 "[%02u:%02u:%02u] [!] DUPLICATE MAC: %s claims MAC %s already used by %s",
                                 st.wHour, st.wMinute, st.wSecond, ipStr, macNew, otherIp);
                        if (cb) cb(line, 1, ctx);
                        dup = 1;
                        break;
                    }
                }
                if (!dup)
                {
                    snprintf(line, sizeof(line), "[%02u:%02u:%02u] [NEW] Host joined ARP cache: %s (%s)",
                             st.wHour, st.wMinute, st.wSecond, ipStr, macNew);
                    if (cb) cb(line, 0, ctx);
                }
                if (baseCount < 256)
                    baseline[baseCount++] = cur[c];
            }
        }
    }

    if (cb) cb("[STOPPED] ARP Guard disarmed.", 0, ctx);
}

/* ========================================================================= */
/* TOOL 8: RDAP / WHOIS + BANNER GRABBING + LISTENING PORTS AUDIT            */
/* ========================================================================= */

static int p3_json_extract_str(const char *json, const char *key, char *out, size_t cap)
{
    char pat[64];
    const char *p, *q;
    size_t n = 0;
    out[0] = '\0';
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    p = strstr(json, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return 0;
    p++;
    q = p;
    while (*q && *q != '"' && n + 1 < cap)
    {
        if (*q == '\\' && q[1]) q++;
        out[n++] = *q++;
    }
    out[n] = '\0';
    return n > 0;
}

void NpP3_RdapLookup(const char *query, char *outBuf, size_t outCap)
{
    HINTERNET hSess = NULL, hConn = NULL, hReq = NULL;
    struct in_addr ia4;
    struct in6_addr ia6;
    int isIp = 0;
    WCHAR wHost[128], wPath[256];
    char *json = NULL;
    size_t off = 0;
    DWORD avail = 0, got = 0, total = 0;
    const size_t kMaxJson = 65536;

    outBuf[0] = '\0';
    if (!query || !query[0])
    {
        snprintf(outBuf, outCap, "Enter an IPv4/IPv6 address (e.g. 1.1.1.1) or domain name (e.g. google.com).\r\n");
        return;
    }

    if (inet_pton(AF_INET, query, &ia4) == 1 || inet_pton(AF_INET6, query, &ia6) == 1)
        isIp = 1;

    if (isIp)
    {
        wcscpy_s(wHost, sizeof(wHost) / sizeof(wHost[0]), L"rdap.arin.net");
        swprintf(wPath, sizeof(wPath) / sizeof(wPath[0]), L"/registry/ip/%S", query);
    }
    else
    {
        wcscpy_s(wHost, sizeof(wHost) / sizeof(wHost[0]), L"rdap.org");
        swprintf(wPath, sizeof(wPath) / sizeof(wPath[0]), L"/domain/%S", query);
    }

    hSess = WinHttpOpen(L"WinMon-NetPro-RDAP/3.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (!hSess)
    {
        snprintf(outBuf, outCap, "WinHttpOpen failed (%lu).\r\n", GetLastError());
        return;
    }
    WinHttpSetTimeouts(hSess, 5000, 5000, 5000, 8000);

    hConn = WinHttpConnect(hSess, wHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (hConn)
    {
        hReq = WinHttpOpenRequest(hConn, L"GET", wPath, NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (hReq)
        {
            WinHttpAddRequestHeaders(hReq, L"Accept: application/rdap+json\r\n", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
            if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, NULL))
            {
                DWORD st = 0, stSz = sizeof(st);
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &st, &stSz, WINHTTP_NO_HEADER_INDEX);
                json = (char *)malloc(kMaxJson);
                if (json)
                {
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0 && total + 1 < kMaxJson)
                    {
                        DWORD chunk = avail;
                        if (total + chunk >= kMaxJson) chunk = (DWORD)(kMaxJson - total - 1);
                        if (!WinHttpReadData(hReq, json + total, chunk, &got) || got == 0) break;
                        total += got;
                    }
                    json[total] = '\0';

                    p3_append(outBuf, outCap, &off,
                              "=== RDAP / WHOIS REPORT: %s (HTTP %lu) ===\r\n\r\n",
                              query, (unsigned long)st);

                    if (st >= 200 && st < 300)
                    {
                        char val[256];
                        if (p3_json_extract_str(json, "handle", val, sizeof(val)))
                            p3_append(outBuf, outCap, &off, "Handle / ID    : %s\r\n", val);
                        if (p3_json_extract_str(json, "name", val, sizeof(val)))
                            p3_append(outBuf, outCap, &off, "Network Name   : %s\r\n", val);
                        if (p3_json_extract_str(json, "ldhName", val, sizeof(val)))
                            p3_append(outBuf, outCap, &off, "Domain (LDH)   : %s\r\n", val);
                        if (p3_json_extract_str(json, "startAddress", val, sizeof(val)))
                        {
                            char endAddr[64] = "";
                            p3_json_extract_str(json, "endAddress", endAddr, sizeof(endAddr));
                            p3_append(outBuf, outCap, &off, "IP Range       : %s  -  %s\r\n", val, endAddr);
                        }
                        if (p3_json_extract_str(json, "v4prefix", val, sizeof(val)))
                            p3_append(outBuf, outCap, &off, "CIDR Prefix    : %s\r\n", val);
                        if (p3_json_extract_str(json, "country", val, sizeof(val)))
                            p3_append(outBuf, outCap, &off, "Country        : %s\r\n", val);
                        if (p3_json_extract_str(json, "type", val, sizeof(val)))
                            p3_append(outBuf, outCap, &off, "Allocation Type: %s\r\n", val);
                        if (p3_json_extract_str(json, "parentHandle", val, sizeof(val)))
                            p3_append(outBuf, outCap, &off, "Parent Handle  : %s\r\n", val);

                        /* Scan for vCard fn (org name), email, and event dates */
                        {
                            const char *p = json;
                            int shownFn = 0, shownMail = 0, shownEv = 0;
                            while ((p = strstr(p, "\"fn\"")) != NULL && shownFn < 3)
                            {
                                const char *text = strstr(p, "\"text\"");
                                if (text && text - p < 64)
                                {
                                    const char *q = strchr(text + 6, '"');
                                    if (q)
                                    {
                                        char org[128];
                                        size_t k = 0;
                                        q++;
                                        while (*q && *q != '"' && k + 1 < sizeof(org)) org[k++] = *q++;
                                        org[k] = '\0';
                                        if (org[0])
                                        {
                                            p3_append(outBuf, outCap, &off, "Organization   : %s\r\n", org);
                                            shownFn++;
                                        }
                                    }
                                }
                                p += 4;
                            }
                            p = json;
                            while ((p = strstr(p, "\"email\"")) != NULL && shownMail < 3)
                            {
                                const char *text = strstr(p, "\"text\"");
                                if (text && text - p < 80)
                                {
                                    const char *q = strchr(text + 6, '"');
                                    if (q)
                                    {
                                        char mail[128];
                                        size_t k = 0;
                                        q++;
                                        while (*q && *q != '"' && k + 1 < sizeof(mail)) mail[k++] = *q++;
                                        mail[k] = '\0';
                                        if (mail[0])
                                        {
                                            p3_append(outBuf, outCap, &off, "Contact/Abuse  : %s\r\n", mail);
                                            shownMail++;
                                        }
                                    }
                                }
                                p += 7;
                            }
                            p = json;
                            while ((p = strstr(p, "\"eventAction\"")) != NULL && shownEv < 5)
                            {
                                char act[48] = "", dt[48] = "";
                                p3_json_extract_str(p, "eventAction", act, sizeof(act));
                                p3_json_extract_str(p, "eventDate", dt, sizeof(dt));
                                if (act[0] && dt[0])
                                {
                                    p3_append(outBuf, outCap, &off, "Event %-9s: %s\r\n", act, dt);
                                    shownEv++;
                                }
                                p += 13;
                            }
                        }
                    }
                    else
                    {
                        p3_append(outBuf, outCap, &off, "RDAP server returned HTTP %lu.\r\n", (unsigned long)st);
                    }
                    free(json);
                }
            }
            else
            {
                p3_append(outBuf, outCap, &off, "RDAP query failed (WinHTTP error %lu).\r\n", GetLastError());
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConn);
    }
    WinHttpCloseHandle(hSess);
}

void NpP3_BannerGrab(const char *hostAndPorts, char *outBuf, size_t outCap)
{
    WSADATA wsa;
    char copy[256] = "", host[128] = "", portList[128] = "";
    int ports[32];
    int portCount = 0;
    struct addrinfo hints, *res = NULL;
    char ipStr[20] = "";
    size_t off = 0;
    int i;

    outBuf[0] = '\0';
    if (!hostAndPorts || !hostAndPorts[0])
    {
        snprintf(outBuf, outCap, "Usage: <host> [comma-separated ports]\r\nExample: 192.168.1.1 22,80,443,8080\r\n");
        return;
    }

    strncpy_s(copy, sizeof(copy), hostAndPorts, _TRUNCATE);
    {
        char *sp = strchr(copy, ' ');
        if (sp)
        {
            *sp = '\0';
            while (*(sp + 1) == ' ') sp++;
            strncpy_s(portList, sizeof(portList), sp + 1, _TRUNCATE);
        }
        strncpy_s(host, sizeof(host), copy, _TRUNCATE);
    }

    if (portList[0])
    {
        char *tok, *ctx = NULL;
        for (tok = strtok_s(portList, ",;", &ctx); tok && portCount < 32; tok = strtok_s(NULL, ",;", &ctx))
        {
            int p = atoi(tok);
            if (p > 0 && p <= 65535) ports[portCount++] = p;
        }
    }
    else
    {
        static const int kDef[] = {21, 22, 25, 80, 110, 143, 443, 445, 3306, 3389, 5432, 6379, 8080};
        for (i = 0; i < (int)(sizeof(kDef) / sizeof(kDef[0])); i++)
            ports[portCount++] = kDef[i];
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;

    ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res)
    {
        snprintf(outBuf, outCap, "Could not resolve host: %s\r\n", host);
        WSACleanup();
        return;
    }

    {
        struct in_addr addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
        inet_ntop(AF_INET, &addr, ipStr, (socklen_t)sizeof(ipStr));
        freeaddrinfo(res);

        p3_append(outBuf, outCap, &off,
                  "=== TCP BANNER GRAB & SERVICE FINGERPRINT: %s (%s) ===\r\n\r\n"
                  "%-7s %-8s %s\r\n"
                  "--------------------------------------------------------------------------\r\n",
                  host, ipStr, "Port", "State", "Captured Banner / Service Response");

        for (i = 0; i < portCount; i++)
        {
            SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            struct sockaddr_in sa;
            u_long nb = 1;
            fd_set wfds;
            struct timeval tv = {0, 600000};
            int open = 0;

            if (s == INVALID_SOCKET) continue;
            ZeroMemory(&sa, sizeof(sa));
            sa.sin_family = AF_INET;
            sa.sin_addr = addr;
            sa.sin_port = htons((u_short)ports[i]);

            ioctlsocket(s, FIONBIO, &nb);
            connect(s, (struct sockaddr *)&sa, sizeof(sa));
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            if (select(0, NULL, &wfds, NULL, &tv) > 0)
            {
                int soErr = 0, soLen = sizeof(soErr);
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&soErr, &soLen);
                if (soErr == 0) open = 1;
            }

            if (open)
            {
                char banner[256] = "";
                DWORD rto = 700;
                int n;
                nb = 0;
                ioctlsocket(s, FIONBIO, &nb);
                setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&rto, sizeof(rto));

                /* For HTTP-like ports, send HEAD probe immediately */
                if (ports[i] == 80 || ports[i] == 8080 || ports[i] == 8000)
                {
                    char req[160];
                    snprintf(req, sizeof(req), "HEAD / HTTP/1.0\r\nHost: %s\r\n\r\n", host);
                    send(s, req, (int)strlen(req), 0);
                }
                n = recv(s, banner, (int)sizeof(banner) - 1, 0);
                if (n > 0)
                {
                    int k;
                    banner[n] = '\0';
                    for (k = 0; k < n; k++)
                        if (banner[k] == '\r' || banner[k] == '\n') banner[k] = ' ';
                        else if ((unsigned char)banner[k] < 32 || (unsigned char)banner[k] >= 127) banner[k] = '.';
                }
                else
                {
                    strcpy_s(banner, sizeof(banner),
                             ports[i] == 443 ? "(TLS/HTTPS port open — use Tab 5 for X.509 cert)" :
                             ports[i] == 3389 ? "(RDP open — binary protocol)" :
                             ports[i] == 445 ? "(SMB open — binary protocol)" : "(open — no plaintext greeting)");
                }
                p3_append(outBuf, outCap, &off, "%-7d %-8s %.110s\r\n", ports[i], "OPEN", banner);
            }
            closesocket(s);
        }
    }

    WSACleanup();
}

typedef struct
{
    DWORD pid;
    char name[64];
} P3PidName;

static void p3_lookup_pid_name(DWORD pid, const P3PidName *map, int count, char *out, size_t cap)
{
    int i;
    if (pid == 0) { strcpy_s(out, cap, "System Idle"); return; }
    if (pid == 4) { strcpy_s(out, cap, "System (Kernel)"); return; }
    for (i = 0; i < count; i++)
    {
        if (map[i].pid == pid)
        {
            strncpy_s(out, cap, map[i].name, _TRUNCATE);
            return;
        }
    }
    snprintf(out, cap, "PID %lu", (unsigned long)pid);
}

void NpP3_AuditListeners(char *outBuf, size_t outCap)
{
    P3PidName pidMap[512];
    int pidCount = 0;
    HANDLE snap;
    DWORD sz = 0;
    MIB_TCPTABLE_OWNER_PID *tcp = NULL;
    size_t off = 0;
    DWORD i;
    int exposedCount = 0, localCount = 0;

    outBuf[0] = '\0';

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE)
    {
        PROCESSENTRY32 pe;
        pe.dwSize = sizeof(pe);
        if (Process32First(snap, &pe))
        {
            do {
                if (pidCount < 512)
                {
                    pidMap[pidCount].pid = pe.th32ProcessID;
                    strncpy_s(pidMap[pidCount].name, sizeof(pidMap[pidCount].name), pe.szExeFile, _TRUNCATE);
                    pidCount++;
                }
            } while (Process32Next(snap, &pe));
        }
        CloseHandle(snap);
    }

    p3_append(outBuf, outCap, &off,
              "=== LOCAL LISTENING PORTS & EXPOSURE AUDIT (TCPv4) ===\r\n\r\n"
              "%-7s %-16s %-22s %-7s %-22s\r\n"
              "-------------------------------------------------------------------------------\r\n",
              "Port", "Bind Address", "Exposure Scope", "PID", "Process");

    if (GetExtendedTcpTable(NULL, &sz, TRUE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) == ERROR_INSUFFICIENT_BUFFER && sz > 0)
    {
        tcp = (MIB_TCPTABLE_OWNER_PID *)malloc(sz);
        if (tcp && GetExtendedTcpTable(tcp, &sz, TRUE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) == NO_ERROR)
        {
            for (i = 0; i < tcp->dwNumEntries; i++)
            {
                const MIB_TCPROW_OWNER_PID *r = &tcp->table[i];
                uint16_t port = ntohs((u_short)r->dwLocalPort);
                char ipStr[20], proc[64];
                const char *scope;
                DWORD ipHost = ntohl(r->dwLocalAddr);

                inet_ntop(AF_INET, &r->dwLocalAddr, ipStr, (socklen_t)sizeof(ipStr));
                p3_lookup_pid_name(r->dwOwningPid, pidMap, pidCount, proc, sizeof(proc));

                if (ipHost == 0)
                {
                    scope = "[!] ALL INTERFACES";
                    exposedCount++;
                }
                else if ((ipHost >> 24) == 127)
                {
                    scope = "Localhost only";
                    localCount++;
                }
                else
                {
                    scope = "Specific LAN IP";
                    exposedCount++;
                }

                p3_append(outBuf, outCap, &off, "%-7u %-16s %-22s %-7lu %-22s\r\n",
                          port, ipStr, scope, (unsigned long)r->dwOwningPid, proc);
            }
        }
        free(tcp);
    }

    p3_append(outBuf, outCap, &off,
              "\r\nSummary: %d listening sockets exposed to network/LAN  |  %d localhost-only.\r\n",
              exposedCount, localCount);
}

/* ========================================================================= */
/* TOOL 9: IPv4 VLSM PLANNER & IPv6 128-BIT SUBNETTER                        */
/* ========================================================================= */

typedef struct
{
    int reqHosts;
    int origIdx;
} P3VlsmReq;

static int p3_cmp_vlsm(const void *a, const void *b)
{
    const P3VlsmReq *ra = (const P3VlsmReq *)a;
    const P3VlsmReq *rb = (const P3VlsmReq *)b;
    return (rb->reqHosts > ra->reqHosts) ? 1 : (rb->reqHosts < ra->reqHosts) ? -1 : 0;
}

static void p3_u32_to_ip(uint32_t h, char *out, size_t cap)
{
    snprintf(out, cap, "%u.%u.%u.%u",
             (h >> 24) & 0xFFu, (h >> 16) & 0xFFu, (h >> 8) & 0xFFu, h & 0xFFu);
}

void NpP3_CalcVlsm(const char *baseCidr, const char *hostsList, char *outBuf, size_t outCap)
{
    char copy[128] = "", *slash;
    struct in_addr ia;
    int basePrefix = 24;
    uint32_t baseMask, baseNet, baseEnd, cur;
    P3VlsmReq reqs[64];
    int reqCount = 0, i;
    size_t off = 0;
    char hcopy[256] = "", *tok, *ctx = NULL;

    outBuf[0] = '\0';
    if (!baseCidr || !baseCidr[0]) baseCidr = "10.0.0.0/22";
    if (!hostsList || !hostsList[0]) hostsList = "200, 100, 50, 20, 2, 2";

    strncpy_s(copy, sizeof(copy), baseCidr, _TRUNCATE);
    slash = strchr(copy, '/');
    if (slash)
    {
        *slash = '\0';
        basePrefix = atoi(slash + 1);
    }
    if (basePrefix < 8 || basePrefix > 30 || inet_pton(AF_INET, copy, &ia) != 1)
    {
        snprintf(outBuf, outCap, "Invalid IPv4/CIDR base network: %s (example: 10.0.0.0/22)\r\n", baseCidr);
        return;
    }

    baseMask = (basePrefix == 0) ? 0u : (~0u << (32 - basePrefix));
    baseNet = ntohl(ia.s_addr) & baseMask;
    baseEnd = baseNet | (~baseMask);

    strncpy_s(hcopy, sizeof(hcopy), hostsList, _TRUNCATE);
    for (tok = strtok_s(hcopy, ", ;", &ctx); tok && reqCount < 64; tok = strtok_s(NULL, ", ;", &ctx))
    {
        int h = atoi(tok);
        if (h > 0)
        {
            reqs[reqCount].reqHosts = h;
            reqs[reqCount].origIdx = reqCount + 1;
            reqCount++;
        }
    }
    if (reqCount == 0)
    {
        snprintf(outBuf, outCap, "Enter comma-separated host counts (e.g. 200, 100, 50, 20, 2).\r\n");
        return;
    }

    qsort(reqs, (size_t)reqCount, sizeof(P3VlsmReq), p3_cmp_vlsm);

    {
        char bNetStr[20], bEndStr[20];
        p3_u32_to_ip(baseNet, bNetStr, sizeof(bNetStr));
        p3_u32_to_ip(baseEnd, bEndStr, sizeof(bEndStr));
        p3_append(outBuf, outCap, &off,
                  "=== IPv4 VLSM SUBNET PLANNER ===\r\n"
                  "Base Block: %s/%d  (%s - %s, %u total IPs)\r\n\r\n"
                  "%-8s %-6s %-18s %-15s %-15s %-33s %-15s\r\n"
                  "--------------------------------------------------------------------------------------------------------------\r\n",
                  bNetStr, basePrefix, bNetStr, bEndStr, (baseEnd - baseNet) + 1u,
                  "Subnet", "Need", "Network / CIDR", "Subnet Mask", "Wildcard", "Usable Host Range", "Broadcast");
    }

    cur = baseNet;
    for (i = 0; i < reqCount; i++)
    {
        int hostBits = 2;
        uint32_t blockSize, mask, wildcard, bcast;
        int prefix;
        char netStr[24], maskStr[20], wildStr[20], firstStr[20], lastStr[20], bcastStr[20], rangeStr[48];

        while (((1ULL << hostBits) - 2ULL) < (unsigned long long)reqs[i].reqHosts && hostBits < 30)
            hostBits++;
        prefix = 32 - hostBits;
        blockSize = 1u << hostBits;
        mask = ~0u << hostBits;
        wildcard = ~mask;

        /* Align cur to blockSize boundary */
        if ((cur & (blockSize - 1u)) != 0)
            cur = (cur + blockSize) & ~(blockSize - 1u);

        if (cur > baseEnd || (uint64_t)cur + (uint64_t)blockSize - 1ULL > (uint64_t)baseEnd)
        {
            p3_append(outBuf, outCap, &off,
                      "Sub #%-3d %-6d [OVERFLOW: not enough space left in %s!]\r\n",
                      reqs[i].origIdx, reqs[i].reqHosts, baseCidr);
            continue;
        }

        bcast = cur + blockSize - 1u;
        p3_u32_to_ip(cur, netStr, sizeof(netStr));
        snprintf(netStr + strlen(netStr), sizeof(netStr) - strlen(netStr), "/%d", prefix);
        p3_u32_to_ip(mask, maskStr, sizeof(maskStr));
        p3_u32_to_ip(wildcard, wildStr, sizeof(wildStr));
        p3_u32_to_ip(cur + 1u, firstStr, sizeof(firstStr));
        p3_u32_to_ip(bcast - 1u, lastStr, sizeof(lastStr));
        p3_u32_to_ip(bcast, bcastStr, sizeof(bcastStr));
        snprintf(rangeStr, sizeof(rangeStr), "%s - %s", firstStr, lastStr);

        p3_append(outBuf, outCap, &off,
                  "Sub #%-3d %-6d %-18s %-15s %-15s %-33s %-15s\r\n",
                  reqs[i].origIdx, reqs[i].reqHosts, netStr, maskStr, wildStr, rangeStr, bcastStr);

        cur = bcast + 1u;
    }

    if (cur <= baseEnd)
    {
        char remStr[20];
        p3_u32_to_ip(cur, remStr, sizeof(remStr));
        p3_append(outBuf, outCap, &off,
                  "\r\nRemaining unallocated space starts at %s (%u IPs free).\r\n",
                  remStr, (baseEnd - cur) + 1u);
    }
    else
    {
        p3_append(outBuf, outCap, &off, "\r\nBase block 100%% allocated.\r\n");
    }
}

static void p3_v6_expand(const uint8_t b[16], char *out, size_t cap)
{
    snprintf(out, cap,
             "%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

static const char *p3_v6_scope(const uint8_t b[16])
{
    int i, allZero = 1;
    for (i = 0; i < 15; i++) if (b[i]) { allZero = 0; break; }
    if (allZero && b[15] == 1) return "Loopback (::1/128)";
    if (allZero && b[15] == 0) return "Unspecified (::/128)";
    if (b[0] == 0xFF) return "Multicast (ff00::/8)";
    if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) return "Link-Local Unicast (fe80::/10)";
    if ((b[0] & 0xFE) == 0xFC) return "Unique Local Address / ULA (fc00::/7)";
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0D && b[3] == 0xB8) return "Documentation (2001:db8::/32)";
    if ((b[0] & 0xE0) == 0x20) return "Global Unicast (2000::/3)";
    return "Reserved / Special";
}

void NpP3_CalcIpv6(const char *ipv6Cidr, const char *targetPrefixStr, char *outBuf, size_t outCap)
{
    char copy[128] = "", *slash;
    uint8_t addr[16], net[16], last[16];
    int prefix = 48, subPrefix = 64;
    int i;
    char expAddr[48], compAddr[64], compNet[64], compLast[64];
    size_t off = 0;

    outBuf[0] = '\0';
    if (!ipv6Cidr || !ipv6Cidr[0]) ipv6Cidr = "2001:db8:abcd::1/48";

    strncpy_s(copy, sizeof(copy), ipv6Cidr, _TRUNCATE);
    slash = strchr(copy, '/');
    if (slash)
    {
        *slash = '\0';
        prefix = atoi(slash + 1);
    }
    if (prefix < 0 || prefix > 128 || inet_pton(AF_INET6, copy, addr) != 1)
    {
        snprintf(outBuf, outCap, "Invalid IPv6/prefix: %s (example: 2001:db8:abcd::/48)\r\n", ipv6Cidr);
        return;
    }

    if (targetPrefixStr && targetPrefixStr[0])
    {
        const char *tp = targetPrefixStr;
        if (*tp == '/') tp++;
        subPrefix = atoi(tp);
    }
    if (subPrefix < prefix || subPrefix > 128)
        subPrefix = (prefix < 64) ? 64 : prefix;

    memcpy(net, addr, 16);
    memcpy(last, addr, 16);
    for (i = 0; i < 16; i++)
    {
        int bitStart = i * 8;
        if (prefix <= bitStart)
        {
            net[i] = 0x00;
            last[i] = 0xFF;
        }
        else if (prefix < bitStart + 8)
        {
            uint8_t mask = (uint8_t)(0xFFu << (8 - (prefix - bitStart)));
            net[i] &= mask;
            last[i] |= (uint8_t)(~mask);
        }
    }

    p3_v6_expand(addr, expAddr, sizeof(expAddr));
    inet_ntop(AF_INET6, addr, compAddr, (socklen_t)sizeof(compAddr));
    inet_ntop(AF_INET6, net, compNet, (socklen_t)sizeof(compNet));
    inet_ntop(AF_INET6, last, compLast, (socklen_t)sizeof(compLast));

    p3_append(outBuf, outCap, &off,
              "=== IPv6 SUBNET INSPECTOR & PLANNER ===\r\n\r\n"
              "Compressed (RFC 5952) : %s/%d\r\n"
              "Expanded Full Form    : %s\r\n"
              "Address Scope / Type  : %s\r\n"
              "Network Prefix        : %s/%d\r\n"
              "First Address         : %s\r\n"
              "Last Address          : %s\r\n",
              compAddr, prefix, expAddr, p3_v6_scope(addr),
              compNet, prefix, compNet, compLast);

    if (prefix <= 64)
    {
        int diff64 = 64 - prefix;
        if (diff64 <= 60)
            p3_append(outBuf, outCap, &off, "Total /64 LAN Subnets : %llu\r\n", 1ULL << diff64);
        else
            p3_append(outBuf, outCap, &off, "Total /64 LAN Subnets : 2^%d\r\n", diff64);
    }

    /* Show first 16 child subnets when splitting prefix -> subPrefix */
    if (subPrefix > prefix && subPrefix <= 64)
    {
        int diff = subPrefix - prefix;
        uint64_t totalSub = (diff < 60) ? (1ULL << diff) : 0ULL;
        int showCount = (diff < 4) ? (int)(1u << diff) : 16;
        int s;

        p3_append(outBuf, outCap, &off,
                  "\r\n=== SUBNET SPLIT: /%d -> /%d (%s subnets; showing first %d) ===\r\n",
                  prefix, subPrefix, totalSub ? "enumerated" : "2^N", showCount);

        for (s = 0; s < showCount; s++)
        {
            uint8_t child[16];
            uint64_t hi64 = 0;
            char cStr[64];
            memcpy(child, net, 16);
            for (i = 0; i < 8; i++)
                hi64 = (hi64 << 8) | child[i];
            hi64 |= ((uint64_t)s << (64 - subPrefix));
            for (i = 7; i >= 0; i--)
            {
                child[i] = (uint8_t)(hi64 & 0xFFu);
                hi64 >>= 8;
            }
            inet_ntop(AF_INET6, child, cStr, (socklen_t)sizeof(cStr));
            p3_append(outBuf, outCap, &off, "  #%02d  %s/%d\r\n", s + 1, cStr, subPrefix);
        }
    }
}
