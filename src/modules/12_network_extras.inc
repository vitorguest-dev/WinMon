/*
 * 12_network_extras.inc — ferramentas de rede adicionais (janela propria).
 *
 * Ferramentas:
 *   0. Adaptadores   : placas ativas, IPs, gateway, DNS, MAC e velocidade.
 *   1. Monitor hosts : 10 pings por host (perda, min/med/max, jitter).
 *   2. Scan de portas: TCP connect em IPs privados/localhost (lista ou intervalo).
 *   3. Consumo dados : descarregado/enviado hoje e no mes (persistido no Registry).
 *
 * Desenho: modulo autonomo. Nao depende de nenhuma funcao dos outros .inc;
 * so usa os globais hFontUI/hFontMonitor (opcionais, ver abaixo). Todos os
 * simbolos internos tem prefixo nx/NX_ para evitar colisoes.
 *
 * API publica (2 funcoes):
 *   void NetExtras_Open(HWND parent);  abre (ou traz para a frente) a janela.
 *   void NetExtras_Tick(void);         opcional, chamar no timer principal para
 *                                      o consumo de dados ser contabilizado
 *                                      com continuidade (barato: 1 chamada API).
 *
 * Threads: as ferramentas lentas correm numa thread; a thread nunca toca em
 * controlos, so envia WM_NX_TEXT (string malloc'd) para a janela.
 *
 * Registry: HKCU\Software\WinMon\NetExtras
 * Bibliotecas: as mesmas ja usadas (iphlpapi, ws2_32, advapi32, user32).
 */

#include <netioapi.h>
#include <stdint.h>
#define NX_CLASS "WinMonNetExtrasClass"
#define NX_REG_KEY "Software\\WinMon\\NetExtras"

#define IDC_NX_TOOL 6100
#define IDC_NX_ARG 6101
#define IDC_NX_RUN 6102
#define IDC_NX_HINT 6103
#define IDC_NX_OUT 6104

#define WM_NX_TEXT (WM_APP + 40) /* lParam = char* (malloc), libertado no handler */
#define WM_NX_DONE (WM_APP + 41)

#define NX_PING_COUNT 10
#define NX_MAX_HOSTS 8
#define NX_MAX_PORTS 1024
#define NX_BATCH 32
#define NX_CONNECT_TIMEOUT_MS 800

typedef struct
{
    HWND hwnd;
    int tool;
    char arg[256];
} NxJob;

typedef struct
{
    int loaded;
    int haLast;
    DWORD dia, mes; /* yyyymmdd, yyyymm */
    ULONG64 hojeIn, hojeOut, mesIn, mesOut;
    ULONG64 lastIn, lastOut;
    ULONGLONG ultimoSave;
} NxUsage;

static HWND nxWnd = NULL;
static HWND nxTool = NULL;
static HWND nxArg = NULL;
static HWND nxRun = NULL;
static HWND nxHint = NULL;
static HWND nxOut = NULL;
static HANDLE nxThread = NULL; /* so acedido pela thread da UI */
static volatile LONG nxCancel = 0;
static NxUsage nxU;

/* ------------------------------------------------------------------ */
/* Utilitarios                                                        */
/* ------------------------------------------------------------------ */

static void nx_post(HWND w, const char *fmt, ...)
{
    char *buf = (char *)malloc(1024);
    va_list ap;
    size_t n;

    if (!buf)
        return;
    va_start(ap, fmt);
    vsnprintf(buf, 1000, fmt, ap);
    va_end(ap);
    n = strlen(buf);
    buf[n] = '\r';
    buf[n + 1] = '\n';
    buf[n + 2] = 0;
    if (!PostMessageA(w, WM_NX_TEXT, 0, (LPARAM)buf))
        free(buf);
}

static void nx_w2a(const WCHAR *w, char *out, size_t cap)
{
    if (cap == 0)
        return;
    out[0] = 0;
    if (!w)
        return;
    if (!WideCharToMultiByte(CP_ACP, 0, w, -1, out, (int)cap, NULL, NULL))
        out[0] = 0;
}

static void nx_fmt_bytes(double b, char *out, size_t cap)
{
    static const char *u[] = {"B", "KB", "MB", "GB", "TB"};
    int i = 0;
    while (b >= 1024.0 && i < 4)
    {
        b /= 1024.0;
        i++;
    }
    snprintf(out, cap, i == 0 ? "%.0f %s" : "%.2f %s", b, u[i]);
}

static int nx_addr_text(const SOCKADDR *sa, int len, char *out, size_t cap)
{
    return getnameinfo(sa, (socklen_t)len, out, (DWORD)cap, NULL, 0, NI_NUMERICHOST) == 0;
}

static int nx_resolve_v4(const char *host, struct in_addr *out)
{
    struct addrinfo hints, *res = NULL;
    int ok = 0;

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) == 0 && res)
    {
        *out = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
        ok = 1;
    }
    if (res)
        freeaddrinfo(res);
    return ok;
}

static int nx_is_private_v4(struct in_addr a)
{
    DWORD h = ntohl(a.s_addr);
    return (h >> 24) == 10 || (h >> 24) == 127 || (h >> 20) == 0xAC1 ||
           (h >> 16) == 0xC0A8 || (h >> 16) == 0xA9FE;
}

static const char *nx_if_type(DWORD t)
{
    switch (t)
    {
    case IF_TYPE_ETHERNET_CSMACD:
        return "Ethernet";
    case IF_TYPE_IEEE80211:
        return "Wi-Fi";
    case IF_TYPE_TUNNEL:
        return "Tunnel";
    case IF_TYPE_PPP:
        return "PPP/VPN";
    default:
        return "Other";
    }
}

static IP_ADAPTER_ADDRESSES *nx_get_adapters(void)
{
    ULONG sz = 15000, rc = ERROR_BUFFER_OVERFLOW;
    IP_ADAPTER_ADDRESSES *b = NULL;
    int i;

    for (i = 0; i < 4 && rc == ERROR_BUFFER_OVERFLOW; i++)
    {
        free(b);
        b = (IP_ADAPTER_ADDRESSES *)malloc(sz);
        if (!b)
            return NULL;
        rc = GetAdaptersAddresses(AF_UNSPEC,
                                  GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST,
                                  NULL, b, &sz);
    }
    if (rc != NO_ERROR)
    {
        free(b);
        return NULL;
    }
    return b;
}

static int nx_default_gateway(char *out, size_t cap)
{
    IP_ADAPTER_ADDRESSES *list = nx_get_adapters(), *a;
    IP_ADAPTER_GATEWAY_ADDRESS_LH *g;
    int ok = 0;

    for (a = list; a && !ok; a = a->Next)
    {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        for (g = a->FirstGatewayAddress; g; g = g->Next)
        {
            if (g->Address.lpSockaddr && g->Address.lpSockaddr->sa_family == AF_INET)
            {
                ok = nx_addr_text(g->Address.lpSockaddr, g->Address.iSockaddrLength, out, cap);
                break;
            }
        }
    }
    free(list);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Ferramenta 0: adaptadores                                          */
/* ------------------------------------------------------------------ */

static void nx_tool_adapters(HWND w)
{
    IP_ADAPTER_ADDRESSES *list = nx_get_adapters(), *a;
    int shown = 0, hidden = 0;

    if (!list)
    {
        nx_post(w, "Could not retrieve network adapters list.");
        return;
    }
    for (a = list; a; a = a->Next)
    {
        char nome[128], desc[160], ip[96];
        IP_ADAPTER_UNICAST_ADDRESS_LH *u;
        IP_ADAPTER_GATEWAY_ADDRESS_LH *g;
        IP_ADAPTER_DNS_SERVER_ADDRESS_XP *d;

        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        if (a->OperStatus != IfOperStatusUp)
        {
            hidden++;
            continue;
        }
        shown++;
        nx_w2a(a->FriendlyName, nome, sizeof nome);
        nx_w2a(a->Description, desc, sizeof desc);
        nx_post(w, "[%s] %s", nx_if_type(a->IfType), nome);
        nx_post(w, "  %s", desc);
        if (a->ReceiveLinkSpeed && a->ReceiveLinkSpeed != (ULONG64)-1)
            nx_post(w, "  Speed      : %llu Mbps", (unsigned long long)(a->ReceiveLinkSpeed / 1000000ULL));
        if (a->PhysicalAddressLength == 6)
            nx_post(w, "  MAC        : %02X:%02X:%02X:%02X:%02X:%02X",
                    a->PhysicalAddress[0], a->PhysicalAddress[1], a->PhysicalAddress[2],
                    a->PhysicalAddress[3], a->PhysicalAddress[4], a->PhysicalAddress[5]);
        for (u = a->FirstUnicastAddress; u; u = u->Next)
            if (u->Address.lpSockaddr && nx_addr_text(u->Address.lpSockaddr, u->Address.iSockaddrLength, ip, sizeof ip))
                nx_post(w, "  IP         : %s/%u", ip, (unsigned)u->OnLinkPrefixLength);
        for (g = a->FirstGatewayAddress; g; g = g->Next)
            if (g->Address.lpSockaddr && nx_addr_text(g->Address.lpSockaddr, g->Address.iSockaddrLength, ip, sizeof ip))
                nx_post(w, "  Gateway    : %s", ip);
        for (d = a->FirstDnsServerAddress; d; d = d->Next)
            if (d->Address.lpSockaddr && nx_addr_text(d->Address.lpSockaddr, d->Address.iSockaddrLength, ip, sizeof ip))
                nx_post(w, "  DNS        : %s", ip);
        nx_post(w, "");
    }
    nx_post(w, "%d active adapter(s), %d inactive omitted.", shown, hidden);
    free(list);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 1: monitor de hosts (ICMP)                              */
/* ------------------------------------------------------------------ */
/* Registo persistente dos testes de qualidade de ligacao. */
static void nx_log_ping(const char *host, const char *ip, int sent, int recv,
                        double minMs, double avgMs, double maxMs, double jitterMs)
{
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    char *slash;
    FILE *f = NULL;
    SYSTEMTIME st;
    int exists;
    if (!n || n >= MAX_PATH) return;
    slash = strrchr(path, '\\');
    if (!slash) slash = strrchr(path, '/');
    if (!slash) return;
    slash[1] = 0;
    if (strlen(path) + sizeof("winmon_rede.csv") >= sizeof path) return;
    strcat_s(path, sizeof path, "winmon_rede.csv");
    exists = GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
    if (fopen_s(&f, path, "a") != 0 || !f) return;
    if (!exists)
        fputs("timestamp,host,ip,enviados,recebidos,perda_pct,min_ms,media_ms,max_ms,jitter_ms\n", f);
    GetLocalTime(&st);
    fprintf(f, "%04u-%02u-%02u %02u:%02u:%02u,%s,%s,%d,%d,%.2f,%.2f,%.2f,%.2f,%.2f\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            host, ip, sent, recv, sent ? 100.0 * (sent - recv) / sent : 100.0,
            recv ? minMs : -1.0, recv ? avgMs : -1.0, recv ? maxMs : -1.0,
            recv ? jitterMs : -1.0);
    fclose(f);
}


static void nx_ping_host(HWND w, HANDLE icmp, const char *host)
{
    struct in_addr ia;
    char ip[16];
    unsigned char payload[32];
    DWORD rsz = (DWORD)(sizeof(ICMP_ECHO_REPLY) + sizeof payload + 8);
    unsigned char *reply;
    int sent = 0, recv = 0, jn = 0, i;
    double sum = 0.0, mn = 1e9, mx = 0.0, jsum = 0.0, prev = -1.0;

    if (!nx_resolve_v4(host, &ia))
    {
        nx_post(w, "%-24s could not resolve (IPv4 only)", host);
        return;
    }
    inet_ntop(AF_INET, &ia, ip, sizeof ip);
    reply = (unsigned char *)malloc(rsz);
    if (!reply)
        return;
    memset(payload, 'a', sizeof payload);

    for (i = 0; i < NX_PING_COUNT && !nxCancel; i++)
    {
        DWORD n = IcmpSendEcho(icmp, ia.s_addr, payload, (WORD)sizeof payload, NULL, reply, rsz, 1000);
        sent++;
        if (n > 0)
        {
            ICMP_ECHO_REPLY *r = (ICMP_ECHO_REPLY *)reply;
            if (r->Status == IP_SUCCESS)
            {
                double ms = (double)r->RoundTripTime;
                recv++;
                sum += ms;
                if (ms < mn)
                    mn = ms;
                if (ms > mx)
                    mx = ms;
                if (prev >= 0.0)
                {
                    jsum += fabs(ms - prev);
                    jn++;
                }
                prev = ms;
            }
        }
        Sleep(200);
    }
    free(reply);

    if (sent == 0)
        return;
    if (recv == 0)
    {
        nx_post(w, "%-24s %-15s 100%% loss (%d sent)", host, ip, sent);
        nx_log_ping(host, ip, sent, recv, -1.0, -1.0, -1.0, -1.0);
    }
    else
    {
        double avg = sum / recv;
        double jitter = jn ? jsum / jn : 0.0;
        nx_post(w, "%-24s %-15s loss %3.0f%%  min/avg/max %.0f/%.1f/%.0f ms  jitter %.1f ms",
                host, ip, 100.0 * (sent - recv) / sent, mn, avg, mx, jitter);
        nx_log_ping(host, ip, sent, recv, mn, avg, mx, jitter);
    }
}

static void nx_tool_hosts(HWND w, const char *arg)
{
    char hosts[NX_MAX_HOSTS][64];
    int n = 0, i;
    HANDLE icmp;
    const char *p = arg;

    while (*p && n < NX_MAX_HOSTS)
    {
        size_t len = 0;
        while (*p == ',' || *p == ' ')
            p++;
        if (!*p)
            break;
        while (p[len] && p[len] != ',' && p[len] != ' ')
            len++;
        if (len >= sizeof hosts[0])
            len = sizeof hosts[0] - 1;
        memcpy(hosts[n], p, len);
        hosts[n][len] = 0;
        n++;
        p += len;
        while (*p && *p != ',' && *p != ' ')
            p++; /* descarta o excedente de nomes demasiado longos */
    }
    if (n == 0)
    {
        if (nx_default_gateway(hosts[n], sizeof hosts[n]))
            n++;
        snprintf(hosts[n++], sizeof hosts[0], "1.1.1.1");
        snprintf(hosts[n++], sizeof hosts[0], "8.8.8.8");
    }

    icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE)
    {
        nx_post(w, "IcmpCreateFile failed (error %lu).", GetLastError());
        return;
    }
    nx_post(w, "Sending %d pings per host (1 s timeout)...", NX_PING_COUNT);
    nx_post(w, "");
    for (i = 0; i < n && !nxCancel; i++)
        nx_ping_host(w, icmp, hosts[i]);
    IcmpCloseHandle(icmp);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 2: scan de portas TCP (apenas IPs privados / localhost)  */
/* ------------------------------------------------------------------ */

static const unsigned short NX_COMMON_PORTS[] = {
    21, 22, 23, 25, 53, 80, 110, 135, 139, 143, 443, 445, 993, 995, 1433, 3000,
    3306, 3389, 5000, 5432, 5900, 6379, 8000, 8080, 8443, 9200, 27017};

static const char *nx_service(unsigned p)
{
    switch (p)
    {
    case 21: return "FTP";
    case 22: return "SSH";
    case 23: return "Telnet";
    case 25: return "SMTP";
    case 53: return "DNS";
    case 80: return "HTTP";
    case 110: return "POP3";
    case 135: return "RPC";
    case 139: return "NetBIOS";
    case 143: return "IMAP";
    case 443: return "HTTPS";
    case 445: return "SMB";
    case 993: return "IMAPS";
    case 995: return "POP3S";
    case 1433: return "SQL Server";
    case 3000: return "Dev server";
    case 3306: return "MySQL/MariaDB";
    case 3389: return "RDP";
    case 5000: return "Dev server";
    case 5432: return "PostgreSQL";
    case 5900: return "VNC";
    case 6379: return "Redis";
    case 8000: return "HTTP alt";
    case 8080: return "HTTP alt";
    case 8443: return "HTTPS alt";
    case 9200: return "Elasticsearch";
    case 27017: return "MongoDB";
    default: return "";
    }
}

/* "22,80,443,8000-8010" -> lista. Devolve n, -1 (sintaxe) ou -2 (demasiadas). */
static int nx_parse_ports(const char *s, unsigned short *out, int max)
{
    int n = 0;
    const char *p = s;

    while (*p)
    {
        char *end;
        long a, b, x;

        while (*p == ',' || *p == ' ')
            p++;
        if (!*p)
            break;
        a = strtol(p, &end, 10);
        if (end == p)
            return -1;
        b = a;
        p = end;
        if (*p == '-')
        {
            p++;
            b = strtol(p, &end, 10);
            if (end == p)
                return -1;
            p = end;
        }
        if (a < 1 || b > 65535 || a > b)
            return -1;
        for (x = a; x <= b; x++)
        {
            if (n >= max)
                return -2;
            out[n++] = (unsigned short)x;
        }
    }
    return n;
}

static void nx_tool_scan(HWND w, const char *arg)
{
    char host[128] = {0}, ports[200] = {0}, ip[16];
    unsigned short list[NX_MAX_PORTS];
    struct in_addr ia;
    const char *sp = arg;
    size_t hl = 0;
    int np, base, open = 0;

    while (*sp == ' ')
        sp++;
    while (sp[hl] && sp[hl] != ' ')
        hl++;
    if (hl == 0 || hl >= sizeof host)
    {
        nx_post(w, "Usage: host [ports]   e.g.: 192.168.1.1 22,80,443,8000-8010");
        return;
    }
    memcpy(host, sp, hl);
    sp += hl;
    while (*sp == ' ')
        sp++;
    snprintf(ports, sizeof ports, "%s", sp);

    if (!nx_resolve_v4(host, &ia))
    {
        nx_post(w, "Could not resolve '%s' (IPv4 only).", host);
        return;
    }
    inet_ntop(AF_INET, &ia, ip, sizeof ip);
    if (!nx_is_private_v4(ia))
    {
        nx_post(w, "Refused: %s is not a private/localhost IP.", ip);
        nx_post(w, "This tool only scans your own network (10.x, 172.16-31.x, 192.168.x, 127.x, 169.254.x).");
        return;
    }
    if (ports[0])
    {
        np = nx_parse_ports(ports, list, NX_MAX_PORTS);
        if (np == -1)
        {
            nx_post(w, "Invalid port list. Example: 22,80,443,8000-8010");
            return;
        }
        if (np == -2)
        {
            nx_post(w, "Too many ports (maximum %d per run).", NX_MAX_PORTS);
            return;
        }
    }
    else
    {
        np = (int)(sizeof NX_COMMON_PORTS / sizeof NX_COMMON_PORTS[0]);
        memcpy(list, NX_COMMON_PORTS, sizeof NX_COMMON_PORTS);
    }
    if (np == 0)
        return;

    nx_post(w, "Scanning %s (%s): %d port(s)...", host, ip, np);
    nx_post(w, "");

    for (base = 0; base < np && !nxCancel; base += NX_BATCH)
    {
        SOCKET s[NX_BATCH];
        int state[NX_BATCH]; /* 0 = pendente, 1 = aberta, 2 = fechada */
        int cnt = np - base < NX_BATCH ? np - base : NX_BATCH;
        int pending = 0, i;
        ULONGLONG end;

        for (i = 0; i < cnt; i++)
        {
            struct sockaddr_in sa;
            u_long nb = 1;

            state[i] = 2;
            s[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s[i] == INVALID_SOCKET)
                continue;
            ioctlsocket(s[i], FIONBIO, &nb);
            memset(&sa, 0, sizeof sa);
            sa.sin_family = AF_INET;
            sa.sin_addr = ia;
            sa.sin_port = htons(list[base + i]);
            if (connect(s[i], (SOCKADDR *)&sa, sizeof sa) == 0)
                state[i] = 1;
            else if (WSAGetLastError() == WSAEWOULDBLOCK)
            {
                state[i] = 0;
                pending++;
            }
        }

        end = GetTickCount64() + NX_CONNECT_TIMEOUT_MS;
        while (pending > 0 && !nxCancel)
        {
            fd_set wr, ex;
            struct timeval tv;
            LONG64 left = (LONG64)(end - GetTickCount64());

            if (left <= 0)
                break;
            FD_ZERO(&wr);
            FD_ZERO(&ex);
            for (i = 0; i < cnt; i++)
                if (state[i] == 0)
                {
                    FD_SET(s[i], &wr);
                    FD_SET(s[i], &ex);
                }
            tv.tv_sec = (long)(left / 1000);
            tv.tv_usec = (long)((left % 1000) * 1000);
            if (select(0, NULL, &wr, &ex, &tv) <= 0)
                break;
            for (i = 0; i < cnt; i++)
            {
                if (state[i] != 0)
                    continue;
                if (FD_ISSET(s[i], &wr))
                {
                    int err = 1, len = (int)sizeof err;
                    getsockopt(s[i], SOL_SOCKET, SO_ERROR, (char *)&err, &len);
                    state[i] = (err == 0) ? 1 : 2;
                    pending--;
                }
                else if (FD_ISSET(s[i], &ex))
                {
                    state[i] = 2;
                    pending--;
                }
            }
        }

        for (i = 0; i < cnt; i++)
        {
            if (s[i] != INVALID_SOCKET)
                closesocket(s[i]);
            if (state[i] == 1)
            {
                open++;
                nx_post(w, "  %5u/tcp  OPEN     %s", (unsigned)list[base + i], nx_service(list[base + i]));
            }
        }
    }
    nx_post(w, "");
    nx_post(w, "%d open port(s) out of %d tested. Remaining ports are closed or filtered.", open, np);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 3: consumo de dados (hoje / mes), persistido            */
/* ------------------------------------------------------------------ */

static int nx_reg_get64(HKEY k, const char *name, ULONG64 *v)
{
    DWORD type = 0, sz = sizeof(ULONG64);
    ULONG64 tmp = 0;

    if (RegQueryValueExA(k, name, NULL, &type, (BYTE *)&tmp, &sz) == ERROR_SUCCESS &&
        type == REG_QWORD && sz == sizeof tmp)
    {
        *v = tmp;
        return 1;
    }
    return 0;
}

static void nx_reg_set64(HKEY k, const char *name, ULONG64 v)
{
    RegSetValueExA(k, name, 0, REG_QWORD, (const BYTE *)&v, sizeof v);
}

static void nx_reg_getdw(HKEY k, const char *name, DWORD *v)
{
    DWORD type = 0, sz = sizeof(DWORD), tmp = 0;

    if (RegQueryValueExA(k, name, NULL, &type, (BYTE *)&tmp, &sz) == ERROR_SUCCESS && type == REG_DWORD)
        *v = tmp;
}

static void nx_usage_load(void)
{
    HKEY k;

    if (nxU.loaded)
        return;
    nxU.loaded = 1;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, NX_REG_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS)
        return;
    nx_reg_getdw(k, "Dia", &nxU.dia);
    nx_reg_getdw(k, "Mes", &nxU.mes);
    nx_reg_get64(k, "HojeIn", &nxU.hojeIn);
    nx_reg_get64(k, "HojeOut", &nxU.hojeOut);
    nx_reg_get64(k, "MesIn", &nxU.mesIn);
    nx_reg_get64(k, "MesOut", &nxU.mesOut);
    nxU.haLast = nx_reg_get64(k, "UltimoIn", &nxU.lastIn) && nx_reg_get64(k, "UltimoOut", &nxU.lastOut);
    RegCloseKey(k);
}

static void nx_usage_save(void)
{
    HKEY k;

    if (RegCreateKeyExA(HKEY_CURRENT_USER, NX_REG_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS)
        return;
    RegSetValueExA(k, "Dia", 0, REG_DWORD, (const BYTE *)&nxU.dia, sizeof(DWORD));
    RegSetValueExA(k, "Mes", 0, REG_DWORD, (const BYTE *)&nxU.mes, sizeof(DWORD));
    nx_reg_set64(k, "HojeIn", nxU.hojeIn);
    nx_reg_set64(k, "HojeOut", nxU.hojeOut);
    nx_reg_set64(k, "MesIn", nxU.mesIn);
    nx_reg_set64(k, "MesOut", nxU.mesOut);
    nx_reg_set64(k, "UltimoIn", nxU.lastIn);
    nx_reg_set64(k, "UltimoOut", nxU.lastOut);
    RegCloseKey(k);
    nxU.ultimoSave = GetTickCount64();
}

/* Soma dos octetos das placas fisicas (inclui as inativas, para o total nao recuar). */
static int nx_sum_octets(ULONG64 *in, ULONG64 *out)
{
    MIB_IF_TABLE2 *t = NULL;
    ULONG i;

    if (GetIfTable2(&t) != NO_ERROR || !t)
        return 0;
    *in = 0;
    *out = 0;
    for (i = 0; i < t->NumEntries; i++)
    {
        const MIB_IF_ROW2 *r = &t->Table[i];
        if (r->Type == IF_TYPE_SOFTWARE_LOOPBACK || !r->InterfaceAndOperStatusFlags.HardwareInterface)
            continue;
        *in += r->InOctets;
        *out += r->OutOctets;
    }
    FreeMibTable(t);
    return 1;
}

void NetExtras_Tick(void)
{
    ULONG64 in, out, dIn, dOut;
    SYSTEMTIME st;
    DWORD dia, mes;

    nx_usage_load();
    if (!nx_sum_octets(&in, &out))
        return;
    GetLocalTime(&st);
    dia = (DWORD)st.wYear * 10000u + (DWORD)st.wMonth * 100u + st.wDay;
    mes = (DWORD)st.wYear * 100u + st.wMonth;
    if (dia != nxU.dia)
    {
        nxU.dia = dia;
        nxU.hojeIn = nxU.hojeOut = 0;
    }
    if (mes != nxU.mes)
    {
        nxU.mes = mes;
        nxU.mesIn = nxU.mesOut = 0;
    }
    /* contadores menores que a ultima leitura = reboot/reset: conta desde zero */
    dIn = (nxU.haLast && in >= nxU.lastIn) ? in - nxU.lastIn : in;
    dOut = (nxU.haLast && out >= nxU.lastOut) ? out - nxU.lastOut : out;
    nxU.hojeIn += dIn;
    nxU.hojeOut += dOut;
    nxU.mesIn += dIn;
    nxU.mesOut += dOut;
    nxU.lastIn = in;
    nxU.lastOut = out;
    nxU.haLast = 1;
    if (nxU.ultimoSave == 0 || GetTickCount64() - nxU.ultimoSave >= 60000ULL)
        nx_usage_save();
}

static void nx_tool_usage(HWND w)
{
    char a[32], b[32], c[32];

    NetExtras_Tick();
    nx_usage_save();
    nx_post(w, "Data usage (physical adapters, Windows counters)");
    nx_post(w, "");
    nx_fmt_bytes((double)nxU.hojeIn, a, sizeof a);
    nx_fmt_bytes((double)nxU.hojeOut, b, sizeof b);
    nx_fmt_bytes((double)(nxU.hojeIn + nxU.hojeOut), c, sizeof c);
    nx_post(w, "Today : received %-10s sent %-10s total %s", a, b, c);
    nx_fmt_bytes((double)nxU.mesIn, a, sizeof a);
    nx_fmt_bytes((double)nxU.mesOut, b, sizeof b);
    nx_fmt_bytes((double)(nxU.mesIn + nxU.mesOut), c, sizeof c);
    nx_post(w, "Month : received %-10s sent %-10s total %s", a, b, c);
    nx_post(w, "");
    nx_post(w, "Totals count since the first run of this tool; traffic while");
    nx_post(w, "WinMon is closed is added on next launch (unless the system rebooted).");
}

/* ------------------------------------------------------------------ */
/* Ferramenta 4: estatisticas de protocolo (TCP/UDP/IP, IPv4 e IPv6)  */
/* ------------------------------------------------------------------ */

static void nx_tool_protostats(HWND w)
{
    static const ULONG fam[2] = {AF_INET, AF_INET6};
    static const char *nome[2] = {"IPv4", "IPv6"};
    int i;

    nx_post(w, "Cumulative counters since Windows boot");
    for (i = 0; i < 2; i++)
    {
        MIB_TCPSTATS ts;
        MIB_UDPSTATS us;
        MIB_IPSTATS ips;
        double ret = 0.0;

        nx_post(w, "");
        nx_post(w, "=== %s ===", nome[i]);
        if (GetTcpStatisticsEx(&ts, fam[i]) == NO_ERROR)
        {
            if (ts.dwOutSegs)
                ret = 100.0 * (double)ts.dwRetransSegs / (double)ts.dwOutSegs;
            nx_post(w, "TCP  active connections: %lu   opens (active/passive): %lu / %lu",
                    (unsigned long)ts.dwCurrEstab, (unsigned long)ts.dwActiveOpens, (unsigned long)ts.dwPassiveOpens);
            nx_post(w, "TCP  segments recv/sent: %lu / %lu   retransmitted: %lu (%.2f%%)",
                    (unsigned long)ts.dwInSegs, (unsigned long)ts.dwOutSegs, (unsigned long)ts.dwRetransSegs, ret);
            nx_post(w, "TCP  connection failures: %lu   resets: %lu   input errors: %lu",
                    (unsigned long)ts.dwAttemptFails, (unsigned long)ts.dwEstabResets, (unsigned long)ts.dwInErrs);
        }
        if (GetUdpStatisticsEx(&us, fam[i]) == NO_ERROR)
            nx_post(w, "UDP  datagrams recv/sent: %lu / %lu   no port: %lu   errors: %lu",
                    (unsigned long)us.dwInDatagrams, (unsigned long)us.dwOutDatagrams,
                    (unsigned long)us.dwNoPorts, (unsigned long)us.dwInErrors);
        if (GetIpStatisticsEx(&ips, fam[i]) == NO_ERROR)
            nx_post(w, "IP   packets recv/req: %lu / %lu   discards (in/out): %lu / %lu   header errors: %lu",
                    (unsigned long)ips.dwInReceives, (unsigned long)ips.dwOutRequests,
                    (unsigned long)ips.dwInDiscards, (unsigned long)ips.dwOutDiscards,
                    (unsigned long)ips.dwInHdrErrors);
    }
    nx_post(w, "");
    nx_post(w, "Tip: retransmissions above ~2%% or rising discards indicate network/Wi-Fi issues.");
}

/* ------------------------------------------------------------------ */
/* Ferramenta 5: Wake-on-LAN (1 pacote UDP de 102 bytes)              */
/* ------------------------------------------------------------------ */

static int nx_parse_mac(const char *s, unsigned char mac[6])
{
    int n = 0, nib = 0, cur = 0;

    for (; *s && *s != ' ' && *s != '\t'; s++)
    {
        if (*s == ':' || *s == '-')
        {
            if (nib != 2 || n >= 5)
                return 0;
            mac[n++] = (unsigned char)cur;
            nib = 0;
            cur = 0;
        }
        else if (isxdigit((unsigned char)*s))
        {
            if (nib >= 2)
                return 0;
            cur = cur * 16 + (isdigit((unsigned char)*s) ? *s - '0' : (tolower((unsigned char)*s) - 'a' + 10));
            nib++;
        }
        else
            return 0;
    }
    if (nib != 2 || n != 5)
        return 0;
    mac[n] = (unsigned char)cur;
    return 1;
}

static void nx_tool_wol(HWND w, const char *arg)
{
    unsigned char mac[6], pkt[102];
    char bc[64] = "255.255.255.255";
    const char *p = arg;
    SOCKET s;
    struct sockaddr_in to;
    BOOL on = TRUE;
    int i, r;

    while (*p == ' ' || *p == '\t')
        p++;
    if (!nx_parse_mac(p, mac))
    {
        nx_post(w, "Invalid MAC. Use format AA:BB:CC:DD:EE:FF (or with '-').");
        nx_post(w, "Optional: second value for subnet broadcast, e.g.: AA:BB:CC:DD:EE:FF 192.168.1.255");
        return;
    }
    while (*p && *p != ' ' && *p != '\t')
        p++;
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p)
        sscanf(p, "%63s", bc);
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(9);
    to.sin_addr.s_addr = inet_addr(bc);
    if (to.sin_addr.s_addr == INADDR_NONE && strcmp(bc, "255.255.255.255") != 0)
    {
        nx_post(w, "Invalid broadcast address: %s", bc);
        return;
    }
    memset(pkt, 0xFF, 6);
    for (i = 0; i < 16; i++)
        memcpy(pkt + 6 + i * 6, mac, 6);
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
    {
        nx_post(w, "Failed to create socket (error %d).", WSAGetLastError());
        return;
    }
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof on);
    r = sendto(s, (const char *)pkt, (int)sizeof pkt, 0, (struct sockaddr *)&to, (int)sizeof to);
    closesocket(s);
    if (r == (int)sizeof pkt)
        nx_post(w, "Magic packet sent to %02X:%02X:%02X:%02X:%02X:%02X via %s:9",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], bc);
    else
        nx_post(w, "Failed to send (error %d).", WSAGetLastError());
    nx_post(w, "Target PC must have Wake-on-LAN enabled in BIOS and network adapter settings.");
}

/* ------------------------------------------------------------------ */
/* Ferramenta 6: MTU do caminho (ICMP com DF + pesquisa binaria)      */
/* ------------------------------------------------------------------ */

#ifndef NX_IP_FLAG_DF
#define NX_IP_FLAG_DF 0x02
#endif
#define NX_MTU_MAX_PAYLOAD 1472 /* 1500 - 20 (IP) - 8 (ICMP) */

static int nx_mtu_probe(HANDLE icmp, ULONG addr, const unsigned char *data, int payload,
                        unsigned char *reply, DWORD rsz)
{
    IP_OPTION_INFORMATION opt;
    DWORD n;

    memset(&opt, 0, sizeof opt);
    opt.Ttl = 128;
    opt.Flags = NX_IP_FLAG_DF;
    n = IcmpSendEcho(icmp, addr, (LPVOID)data, (WORD)payload, &opt, reply, rsz, 1000);
    return n > 0 && ((ICMP_ECHO_REPLY *)reply)->Status == IP_SUCCESS;
}

static void nx_tool_mtu(HWND w, const char *arg)
{
    char host[64] = "1.1.1.1", ip[16];
    struct in_addr ia;
    unsigned char data[NX_MTU_MAX_PAYLOAD];
    unsigned char *reply;
    DWORD rsz = (DWORD)(sizeof(ICMP_ECHO_REPLY) + NX_MTU_MAX_PAYLOAD + 64);
    HANDLE icmp;
    int lo = 32, hi = NX_MTU_MAX_PAYLOAD, probes = 2;

    if (arg)
        sscanf(arg, "%63s", host); /* vazio: mantem 1.1.1.1 */
    if (!nx_resolve_v4(host, &ia))
    {
        nx_post(w, "Could not resolve '%s' (IPv4 only).", host);
        return;
    }
    inet_ntop(AF_INET, &ia, ip, sizeof ip);
    icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE)
    {
        nx_post(w, "Failed to open ICMP channel.");
        return;
    }
    reply = (unsigned char *)malloc(rsz);
    if (!reply)
    {
        IcmpCloseHandle(icmp);
        return;
    }
    memset(data, 'a', sizeof data);

    nx_post(w, "Path MTU to %s (%s)...", host, ip);
    if (!nx_mtu_probe(icmp, ia.s_addr, data, 32, reply, rsz))
        nx_post(w, "Target does not reply to ICMP (or blocks it): unable to measure.");
    else
    {
        if (nx_mtu_probe(icmp, ia.s_addr, data, NX_MTU_MAX_PAYLOAD, reply, rsz))
            lo = NX_MTU_MAX_PAYLOAD;
        else
        {
            while (hi - lo > 1 && !nxCancel)
            {
                int mid = (lo + hi) / 2;
                probes++;
                if (nx_mtu_probe(icmp, ia.s_addr, data, mid, reply, rsz))
                    lo = mid;
                else
                    hi = mid;
            }
        }
        if (!nxCancel)
        {
            int mtu = lo + 28;
            IP_ADAPTER_ADDRESSES *ads = nx_get_adapters(), *a;
            char nome[64];

            nx_post(w, "");
            nx_post(w, "Path MTU: %d bytes  (max payload %d + 28 header bytes, %d probes)", mtu, lo, probes);
            if (mtu >= 1500)
                nx_post(w, "Normal for Ethernet: nothing to fix.");
            else if (mtu >= 1480)
                nx_post(w, "Slightly below 1500 (e.g., PPPoE = 1492): normal on many links.");
            else
                nx_post(w, "Well below normal (VPN/tunnel?): may cause pages to stall or load slowly.");
            for (a = ads; a; a = a->Next)
            {
                if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
                    !a->FirstGatewayAddress)
                    continue;
                nx_w2a(a->FriendlyName, nome, sizeof nome);
                nx_post(w, "Local interface %-24s MTU %lu", nome, (unsigned long)a->Mtu);
            }
            free(ads);
        }
    }
    free(reply);
    IcmpCloseHandle(icmp);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 7: tabela de rotas (IPv4 + IPv6)                        */
/* ------------------------------------------------------------------ */

static int nx_inet_text(const SOCKADDR_INET *a, char *out, size_t cap)
{
    out[0] = 0;
    if (a->si_family == AF_INET)
        return inet_ntop(AF_INET, (void *)&a->Ipv4.sin_addr, out, cap) != NULL;
    if (a->si_family == AF_INET6)
        return inet_ntop(AF_INET6, (void *)&a->Ipv6.sin6_addr, out, cap) != NULL;
    return 0;
}

static int nx_inet_is_zero(const SOCKADDR_INET *a)
{
    if (a->si_family == AF_INET)
        return a->Ipv4.sin_addr.s_addr == 0;
    if (a->si_family == AF_INET6)
    {
        const unsigned char *b = a->Ipv6.sin6_addr.u.Byte;
        int i;
        for (i = 0; i < 16; i++)
            if (b[i])
                return 0;
    }
    return 1;
}

static IP_ADAPTER_ADDRESSES *nx_find_if(IP_ADAPTER_ADDRESSES *list, ULONG idx, int v6)
{
    IP_ADAPTER_ADDRESSES *a;
    for (a = list; a; a = a->Next)
        if ((v6 ? a->Ipv6IfIndex : a->IfIndex) == idx)
            return a;
    return NULL;
}

static void nx_routes_family(HWND w, ADDRESS_FAMILY fam, IP_ADAPTER_ADDRESSES *ads)
{
    PMIB_IPFORWARD_TABLE2 t = NULL;
    ULONG i;
    int defaults = 0;

    if (GetIpForwardTable2(fam, &t) != NO_ERROR || !t)
    {
        nx_post(w, "Could not read the routing table.");
        return;
    }
    nx_post(w, "%-44s %-30s %-8s %s", "Destination", "Next hop", "Metric", "Interface");
    for (i = 0; i < t->NumEntries; i++)
    {
        const MIB_IPFORWARD_ROW2 *r = &t->Table[i];
        IP_ADAPTER_ADDRESSES *a = nx_find_if(ads, r->InterfaceIndex, fam == AF_INET6);
        char dst[64], via[64], pfx[80], nome[64];
        int isdef = r->DestinationPrefix.PrefixLength == 0;

        if (a && a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        if (fam == AF_INET)
        {
            DWORD h = ntohl(r->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr);
            if ((h >> 28) == 0xE || h == 0xFFFFFFFF) /* multicast / broadcast */
                continue;
        }
        else if (r->DestinationPrefix.Prefix.Ipv6.sin6_addr.u.Byte[0] == 0xFF) /* ff00::/8 */
            continue;
        if (r->DestinationPrefix.PrefixLength == (fam == AF_INET ? 32 : 128)) /* rotas de host (os teus proprios IPs) */
            continue;
        nx_inet_text(&r->DestinationPrefix.Prefix, dst, sizeof dst);
        snprintf(pfx, sizeof pfx, "%s/%u", dst, (unsigned)r->DestinationPrefix.PrefixLength);
        if (nx_inet_is_zero(&r->NextHop))
            snprintf(via, sizeof via, "(on-link)");
        else
            nx_inet_text(&r->NextHop, via, sizeof via);
        if (a)
            nx_w2a(a->FriendlyName, nome, sizeof nome);
        else
            snprintf(nome, sizeof nome, "if%lu", (unsigned long)r->InterfaceIndex);
        if (isdef)
            defaults++;
        nx_post(w, "%-44s %-30s %-8lu %s%s", pfx, via, (unsigned long)r->Metric, nome,
                isdef ? "   <- default" : "");
    }
    FreeMibTable(t);
    if (defaults > 1)
        nx_post(w, "Warning: %d default routes; lowest total metric (route + interface) wins.", defaults);
}

static void nx_tool_routes(HWND w)
{
    IP_ADAPTER_ADDRESSES *ads = nx_get_adapters();

    nx_post(w, "=== IPv4 ===");
    nx_routes_family(w, AF_INET, ads);
    nx_post(w, "");
    nx_post(w, "=== IPv6 ===");
    nx_routes_family(w, AF_INET6, ads);
    nx_post(w, "");
    nx_post(w, "Notes: loopback, multicast and broadcast routes omitted; metric shown is route-only (total adds interface metric).");
}

/* ------------------------------------------------------------------ */
/* Ferramenta 8: teste de endpoint HTTP/HTTPS                          */
/* ------------------------------------------------------------------ */
static void nx_tool_http(HWND w, const char *arg)
{
    WCHAR url[1024], host[256], path[768], extra[256];
    URL_COMPONENTS uc;
    HINTERNET ses = NULL, con = NULL, req = NULL;
    DWORD status = 0, statusSz = sizeof status;
    DWORD flags = 0;
    ULONGLONG t0, elapsed;
    int n;

    if (!arg || !*arg)
    {
        nx_post(w, "Enter a URL, e.g.: https://example.com/ or http://192.168.1.1/health");
        return;
    }
    n = MultiByteToWideChar(CP_ACP, 0, arg, -1, url, (int)(sizeof url / sizeof url[0]));
    if (!n)
    {
        nx_post(w, "URL too long or invalid encoding.");
        return;
    }
    ZeroMemory(&uc, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host;
    uc.dwHostNameLength = (DWORD)(sizeof host / sizeof host[0]);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = (DWORD)(sizeof path / sizeof path[0]);
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = (DWORD)(sizeof extra / sizeof extra[0]);
    if (!WinHttpCrackUrl(url, 0, 0, &uc) ||
        (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS) ||
        uc.dwHostNameLength >= sizeof host / sizeof host[0] ||
        uc.dwUrlPathLength >= sizeof path / sizeof path[0] ||
        uc.dwExtraInfoLength >= sizeof extra / sizeof extra[0])
    {
        nx_post(w, "Invalid URL: use http:// or https://.");
        return;
    }
    if (uc.dwUrlPathLength == 0)
        wcscpy_s(path, sizeof path / sizeof path[0], L"/");
    else if (uc.dwUrlPathLength >= sizeof path / sizeof path[0])
    {
        nx_post(w, "URL path too long.");
        return;
    }
    if (uc.dwUrlPathLength) path[uc.dwUrlPathLength] = 0;
    if (uc.dwExtraInfoLength && wcslen(path) + uc.dwExtraInfoLength < sizeof path / sizeof path[0])
    {
        extra[uc.dwExtraInfoLength] = 0;
        wcscat_s(path, sizeof path / sizeof path[0], extra);
    }

    nx_post(w, "Testing %s ...", arg);
    t0 = GetTickCount64();
    ses = WinHttpOpen(L"WinMon/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) goto failed;
    WinHttpSetTimeouts(ses, 5000, 5000, 5000, 8000);
    con = WinHttpConnect(ses, host, uc.nPort, 0);
    if (!con) goto failed;
    if (uc.nScheme == INTERNET_SCHEME_HTTPS) flags |= WINHTTP_FLAG_SECURE;
    req = WinHttpOpenRequest(con, L"GET", path, NULL, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req) goto failed;
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(req, NULL))
        goto failed;
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX))
        goto failed;
    elapsed = GetTickCount64() - t0;
    nx_post(w, "Result: HTTP %lu %s", (unsigned long)status,
            status >= 200 && status < 400 ? "(success/redirect)" : "(non-2xx/3xx HTTP response)");
    nx_post(w, "Response time: %llu ms | protocol: %s | port: %u",
            (unsigned long long)elapsed, flags ? "HTTPS" : "HTTP", (unsigned)uc.nPort);
    goto cleanup;
failed:
    nx_post(w, "Connection/request failed (WinHTTP error %lu). Check DNS, proxy, firewall, TLS and URL.",
            (unsigned long)GetLastError());
cleanup:
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 9: consulta DNS A/AAAA e DNS inverso                     */
/* ------------------------------------------------------------------ */
static void nx_tool_dns(HWND w, const char *arg)
{
    char host[256];
    struct addrinfo hints, *res = NULL, *it;
    int rc, count = 0;
    if (!arg || sscanf(arg, "%255s", host) != 1)
    {
        nx_post(w, "Enter a hostname or IP address, e.g.: openai.com or 1.1.1.1");
        return;
    }
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_CANONNAME;
    rc = getaddrinfo(host, NULL, &hints, &res);
    if (rc != 0)
    {
        nx_post(w, "Resolution of '%s' failed (Winsock code %d).", host, rc);
        return;
    }
    nx_post(w, "Address records for %s:", host);
    for (it = res; it; it = it->ai_next)
    {
        char ip[INET6_ADDRSTRLEN], reverse[NI_MAXHOST];
        if (it->ai_family != AF_INET && it->ai_family != AF_INET6) continue;
        if (!nx_addr_text(it->ai_addr, (int)it->ai_addrlen, ip, sizeof ip)) continue;
        if (getnameinfo(it->ai_addr, (socklen_t)it->ai_addrlen, reverse, sizeof reverse,
                        NULL, 0, NI_NAMEREQD) != 0)
            strcpy_s(reverse, sizeof reverse, "(no PTR)");
        nx_post(w, "  %-4s %s  PTR: %s", it->ai_family == AF_INET ? "A" : "AAAA", ip, reverse);
        count++;
    }
    nx_post(w, "Total: %d address(es). Results depend on the DNS configured in Windows.", count);
    freeaddrinfo(res);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 10: estado e qualidade das interfaces Wi-Fi              */
/* ------------------------------------------------------------------ */
static const char *nx_auth_name(DOT11_AUTH_ALGORITHM a)
{
    switch (a)
    {
    case DOT11_AUTH_ALGO_80211_OPEN: return "Open";
    case DOT11_AUTH_ALGO_80211_SHARED_KEY: return "WEP/Shared";
    case DOT11_AUTH_ALGO_WPA: return "WPA";
    case DOT11_AUTH_ALGO_WPA_PSK: return "WPA-PSK";
    case DOT11_AUTH_ALGO_RSNA: return "WPA2/802.1X";
    case DOT11_AUTH_ALGO_RSNA_PSK: return "WPA2-PSK";
#ifdef DOT11_AUTH_ALGO_WPA3
    case DOT11_AUTH_ALGO_WPA3: return "WPA3";
    case DOT11_AUTH_ALGO_WPA3_SAE: return "WPA3-SAE";
#endif
    default: return "Other/unknown";
    }
}

static const char *nx_phy_name(DOT11_PHY_TYPE p)
{
    /*
     * Valores definidos pela enum DOT11_PHY_TYPE do Windows SDK.
     * Usar os valores numericos evita depender dos nomes dos enumeradores,
     * que nao estao expostos de forma consistente em algumas versoes MinGW-w64.
     */
    switch ((int)p)
    {
    case 1:  return "FHSS";
    case 2:  return "DSSS";
    case 3:  return "IR";
    case 4:  return "802.11a/g";
    case 5:  return "802.11b";
    case 6:  return "802.11g";
    case 7:  return "802.11n";
    case 8:  return "802.11ac";
    case 10: return "802.11ax";
    case 11: return "802.11be";
    default: return "Other/unknown";
    }
}

static void nx_tool_wifi(HWND w)
{
    HANDLE client = NULL;
    DWORD version = 0, rc;
    PWLAN_INTERFACE_INFO_LIST list = NULL;
    DWORD i;
    rc = WlanOpenHandle(2, NULL, &version, &client);
    if (rc != ERROR_SUCCESS)
    {
        nx_post(w, "Could not open WLAN API (error %lu).", (unsigned long)rc);
        return;
    }
    rc = WlanEnumInterfaces(client, NULL, &list);
    if (rc != ERROR_SUCCESS || !list)
    {
        nx_post(w, "Could not enumerate Wi-Fi interfaces (error %lu).", (unsigned long)rc);
        WlanCloseHandle(client, NULL);
        return;
    }
    if (!list->dwNumberOfItems) nx_post(w, "No Wi-Fi interfaces found.");
    for (i = 0; i < list->dwNumberOfItems; i++)
    {
        WLAN_INTERFACE_INFO *inf = &list->InterfaceInfo[i];
        WLAN_CONNECTION_ATTRIBUTES *attr = NULL;
        DWORD size = 0;
        WLAN_OPCODE_VALUE_TYPE type;
        char name[256];
        nx_w2a(inf->strInterfaceDescription, name, sizeof name);
        nx_post(w, "Interface: %s | status: %s", name,
                inf->isState == wlan_interface_state_connected ? "connected" : "disconnected");
        if (inf->isState != wlan_interface_state_connected) continue;
        rc = WlanQueryInterface(client, &inf->InterfaceGuid, wlan_intf_opcode_current_connection,
                                NULL, &size, (PVOID *)&attr, &type);
        if (rc == ERROR_SUCCESS && attr)
        {
            char ssid[DOT11_SSID_MAX_LENGTH + 1];
            DWORD q = attr->wlanAssociationAttributes.wlanSignalQuality;
            size_t len = attr->wlanAssociationAttributes.dot11Ssid.uSSIDLength;
            if (len > DOT11_SSID_MAX_LENGTH) len = DOT11_SSID_MAX_LENGTH;
            memcpy(ssid, attr->wlanAssociationAttributes.dot11Ssid.ucSSID, len);
            ssid[len] = 0;
            nx_post(w, "  SSID: %s | signal: %lu%% | PHY: %s",
                    ssid, (unsigned long)q,
                    nx_phy_name(attr->wlanAssociationAttributes.dot11PhyType));
            nx_post(w, "  PHY Speed: RX %lu Kbps / TX %lu Kbps",
                    (unsigned long)attr->wlanAssociationAttributes.ulRxRate,
                    (unsigned long)attr->wlanAssociationAttributes.ulTxRate);
            nx_post(w, "  Security: %s | BSSID: %02X:%02X:%02X:%02X:%02X:%02X",
                    nx_auth_name(attr->wlanSecurityAttributes.dot11AuthAlgorithm),
                    attr->wlanAssociationAttributes.dot11Bssid[0], attr->wlanAssociationAttributes.dot11Bssid[1],
                    attr->wlanAssociationAttributes.dot11Bssid[2], attr->wlanAssociationAttributes.dot11Bssid[3],
                    attr->wlanAssociationAttributes.dot11Bssid[4], attr->wlanAssociationAttributes.dot11Bssid[5]);
            WlanFreeMemory(attr);
        }
        else nx_post(w, "  Could not query connection (error %lu).", (unsigned long)rc);
    }
    WlanFreeMemory(list);
    WlanCloseHandle(client, NULL);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 11: certificado TLS (validade, emissor, protocolo)       */
/* ------------------------------------------------------------------ */

/* Junta as linhas "CN=..\r\nO=.." numa so linha. */
static void nx_oneline(char *s)
{
    char *r = s, *o = s;

    for (; *r; r++)
    {
        if (*r == '\r')
            continue;
        if (*r == '\n')
        {
            *o++ = ';';
            *o++ = ' ';
        }
        else
            *o++ = *r;
    }
    *o = 0;
}

/* 1 = certificado obtido. lenient=1 ignora data/CA/nome invalidos para ainda o poder mostrar. */
static int nx_cert_query(const WCHAR *host, INTERNET_PORT port, int lenient,
                         WINHTTP_CERTIFICATE_INFO *ci, DWORD *err)
{
    HINTERNET ses, con = NULL, req = NULL;
    DWORD sz = sizeof *ci;
    DWORD fl = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
               SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
    int ok = 0;

    ZeroMemory(ci, sizeof *ci);
    ses = WinHttpOpen(L"WinMon/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses)
        goto done;
    WinHttpSetTimeouts(ses, 5000, 5000, 5000, 8000);
    con = WinHttpConnect(ses, host, port, 0);
    if (!con)
        goto done;
    req = WinHttpOpenRequest(con, L"HEAD", L"/", NULL, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!req)
        goto done;
    if (lenient)
        WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &fl, sizeof fl);
    /* O handshake TLS acontece no SendRequest; o certificado ja fica disponivel. */
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
        goto done;
    ok = WinHttpQueryOption(req, WINHTTP_OPTION_SECURITY_CERTIFICATE_STRUCT, ci, &sz) ? 1 : 0;
done:
    *err = ok ? 0 : GetLastError();
    if (req)
        WinHttpCloseHandle(req);
    if (con)
        WinHttpCloseHandle(con);
    if (ses)
        WinHttpCloseHandle(ses);
    return ok;
}

static void nx_tool_cert(HWND w, const char *arg)
{
    char buf[1024];
    WCHAR url[512], host[256];
    URL_COMPONENTS uc;
    WINHTTP_CERTIFICATE_INFO ci;
    DWORD err = 0;
    int trusted = 1;
    ULARGE_INTEGER ex, now;
    FILETIME ftNow;
    SYSTEMTIME st;
    LONGLONG dias;
    char tmp[600];

    while (arg && *arg == ' ')
        arg++;
    if (!arg || !*arg)
    {
        nx_post(w, "Enter a host or URL, e.g.: example.com  or  example.com:8443  or  https://example.com/");
        return;
    }
    /* Sem esquema => assume HTTPS. */
    if (strstr(arg, "://"))
        snprintf(buf, sizeof buf, "%s", arg);
    else
        snprintf(buf, sizeof buf, "https://%s", arg);
    if (!MultiByteToWideChar(CP_ACP, 0, buf, -1, url, (int)(sizeof url / sizeof url[0])))
    {
        nx_post(w, "Host too long or invalid encoding.");
        return;
    }
    ZeroMemory(&uc, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host;
    uc.dwHostNameLength = (DWORD)(sizeof host / sizeof host[0]);
    if (!WinHttpCrackUrl(url, 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS ||
        uc.dwHostNameLength == 0 || uc.dwHostNameLength >= sizeof host / sizeof host[0])
    {
        nx_post(w, "Invalid target: HTTPS only (e.g., example.com or example.com:8443).");
        return;
    }
    host[uc.dwHostNameLength] = 0;

    nx_post(w, "Fetching certificate from %s:%u ...", buf + (strstr(buf, "://") ? strstr(buf, "://") - buf + 3 : 0), (unsigned)uc.nPort);
    if (!nx_cert_query(host, uc.nPort, 0, &ci, &err))
    {
        DWORD e1 = err;
        /* O Windows recusou (data, CA ou nome). Repete sem validacao so para mostrar o certificado. */
        trusted = 0;
        if (e1 != ERROR_WINHTTP_SECURE_FAILURE || !nx_cert_query(host, uc.nPort, 1, &ci, &err))
        {
            nx_post(w, "Failed to fetch certificate (WinHTTP error %lu). Check host, port, DNS, proxy and firewall.",
                    (unsigned long)(e1 == ERROR_WINHTTP_SECURE_FAILURE ? err : e1));
            return;
        }
    }

    nx_w2a(ci.lpszSubjectInfo, tmp, sizeof tmp);
    nx_oneline(tmp);
    nx_post(w, "Subject   : %s", tmp);
    nx_w2a(ci.lpszIssuerInfo, tmp, sizeof tmp);
    nx_oneline(tmp);
    nx_post(w, "Issuer    : %s", tmp);

    FileTimeToSystemTime(&ci.ftStart, &st);
    nx_post(w, "Valid from: %04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
    FileTimeToSystemTime(&ci.ftExpiry, &st);
    nx_post(w, "Expires on: %04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);

    GetSystemTimeAsFileTime(&ftNow);
    now.LowPart = ftNow.dwLowDateTime;
    now.HighPart = ftNow.dwHighDateTime;
    ex.LowPart = ci.ftExpiry.dwLowDateTime;
    ex.HighPart = ci.ftExpiry.dwHighDateTime;
    dias = ((LONGLONG)ex.QuadPart - (LONGLONG)now.QuadPart) / (10000000LL * 86400LL);
    if ((LONGLONG)ex.QuadPart < (LONGLONG)now.QuadPart)
        nx_post(w, "Status    : EXPIRED %lld day(s) ago", -dias);
    else if (dias <= 14)
        nx_post(w, "Status    : warning - expires in %lld day(s)", dias);
    else
        nx_post(w, "Status    : %lld day(s) remaining", dias);

    nx_w2a(ci.lpszProtocolName, tmp, sizeof tmp);
    {
        char sig[128], enc[128];
        nx_w2a(ci.lpszSignatureAlgName, sig, sizeof sig);
        nx_w2a(ci.lpszEncryptionAlgName, enc, sizeof enc);
        nx_post(w, "Protocol  : %s | signature: %s | cipher: %s | key: %lu bits", tmp[0] ? tmp : "?",
                sig[0] ? sig : "?", enc[0] ? enc : "?", (unsigned long)ci.dwKeySize);
    }
    nx_post(w, "Trust     : %s", trusted ? "Windows validated chain, hostname and dates"
                                          : "NOT validated (date, unknown CA, or hostname mismatch)");

    if (ci.lpszSubjectInfo)
        LocalFree(ci.lpszSubjectInfo);
    if (ci.lpszIssuerInfo)
        LocalFree(ci.lpszIssuerInfo);
    if (ci.lpszProtocolName)
        LocalFree(ci.lpszProtocolName);
    if (ci.lpszSignatureAlgName)
        LocalFree(ci.lpszSignatureAlgName);
    if (ci.lpszEncryptionAlgName)
        LocalFree(ci.lpszEncryptionAlgName);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 12: saude das interfaces (erros, descartes, debito)      */
/* ------------------------------------------------------------------ */
static const char *nx_oper_name(IF_OPER_STATUS s)
{
    switch (s)
    {
    case IfOperStatusUp:
        return "up";
    case IfOperStatusDown:
        return "down";
    case IfOperStatusDormant:
        return "dormant";
    case IfOperStatusNotPresent:
        return "not present";
    default:
        return "unknown";
    }
}

static void nx_tool_ifhealth(HWND w)
{
    MIB_IF_TABLE2 *a = NULL, *b = NULL;
    ULONG i, j;
    int shown = 0, k;

    if (GetIfTable2(&a) != NO_ERROR || !a)
    {
        nx_post(w, "Could not read interface table.");
        return;
    }
    nx_post(w, "Measuring for 2 s ...");
    for (k = 0; k < 20 && !nxCancel; k++)
        Sleep(100);
    if (nxCancel || GetIfTable2(&b) != NO_ERROR || !b)
    {
        FreeMibTable(a);
        if (b)
            FreeMibTable(b);
        return;
    }
    for (i = 0; i < a->NumEntries; i++)
    {
        const MIB_IF_ROW2 *r0 = &a->Table[i], *r1 = NULL;
        char nome[300], rx[40], tx[40];
        ULONG64 pk, er, ds, dpk;
        double secs = 2.0;

        if (r0->Type == IF_TYPE_SOFTWARE_LOOPBACK || !r0->InterfaceAndOperStatusFlags.HardwareInterface)
            continue;
        for (j = 0; j < b->NumEntries; j++)
            if (b->Table[j].InterfaceLuid.Value == r0->InterfaceLuid.Value)
            {
                r1 = &b->Table[j];
                break;
            }
        if (!r1)
            continue;
        nx_w2a(r1->Alias, nome, sizeof nome);
        pk = r1->InUcastPkts + r1->InNUcastPkts + r1->OutUcastPkts + r1->OutNUcastPkts;
        er = r1->InErrors + r1->OutErrors;
        ds = r1->InDiscards + r1->OutDiscards;
        dpk = (r1->InUcastPkts + r1->InNUcastPkts + r1->OutUcastPkts + r1->OutNUcastPkts) -
              (r0->InUcastPkts + r0->InNUcastPkts + r0->OutUcastPkts + r0->OutNUcastPkts);
        nx_fmt_bytes((double)(r1->InOctets - r0->InOctets) / secs, rx, sizeof rx);
        nx_fmt_bytes((double)(r1->OutOctets - r0->OutOctets) / secs, tx, sizeof tx);
        nx_post(w, "%s (%s, %s)", nome, nx_if_type(r1->Type), nx_oper_name(r1->OperStatus));
        nx_post(w, "  Link speed : %llu / %llu Mbps (rx/tx)",
                (unsigned long long)(r1->ReceiveLinkSpeed / 1000000ULL),
                (unsigned long long)(r1->TransmitLinkSpeed / 1000000ULL));
        nx_post(w, "  Throughput : %s/s recv | %s/s sent | %llu pkt/s", rx, tx,
                (unsigned long long)(dpk / 2));
        nx_post(w, "  Cumulative : %llu packets | errors %llu | discards %llu | unknown proto %llu",
                (unsigned long long)pk, (unsigned long long)er, (unsigned long long)ds,
                (unsigned long long)r1->InUnknownProtos);
        if (pk > 1000 && (er + ds) * 1000ULL > pk)
            nx_post(w, "  >> Over 0.1%% errors/discards: check cable, Wi-Fi signal, driver, or congestion.");
        if (er > r0->InErrors + r0->OutErrors)
            nx_post(w, "  >> New errors occurred during measurement.");
        nx_post(w, "");
        shown++;
    }
    if (!shown)
        nx_post(w, "No physical interfaces found.");
    FreeMibTable(a);
    FreeMibTable(b);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 13: calculadora IPv4/CIDR                               */
/* ------------------------------------------------------------------ */
static void nx_tool_subnet(HWND w, const char *arg)
{
    char input[128], *slash;
    struct in_addr addr;
    unsigned prefix = 32;
    uint32_t ip, mask, network, broadcast, first, last;
    unsigned long long hosts;
    char a[INET_ADDRSTRLEN], m[INET_ADDRSTRLEN], n[INET_ADDRSTRLEN];
    char b[INET_ADDRSTRLEN], f[INET_ADDRSTRLEN], l[INET_ADDRSTRLEN];

    if (!arg || !*arg) {
        nx_post(w, "Format: IPv4/CIDR  (e.g.: 192.168.1.25/24)");
        return;
    }
    strncpy(input, arg, sizeof(input)-1); input[sizeof(input)-1] = 0;
    slash = strchr(input, '/');
    if (slash) {
        char *end; unsigned long v;
        *slash++ = 0; v = strtoul(slash, &end, 10);
        if (*slash == 0 || *end || v > 32) {
            nx_post(w, "Invalid CIDR prefix. Use a value between 0 and 32."); return;
        }
        prefix = (unsigned)v;
    }
    if (inet_pton(AF_INET, input, &addr) != 1) {
        nx_post(w, "Invalid IPv4 address. Example: 192.168.1.25/24"); return;
    }
    ip = ntohl(addr.s_addr);
    mask = prefix == 0 ? 0U : (uint32_t)(0xFFFFFFFFU << (32-prefix));
    network = ip & mask; broadcast = network | ~mask;
    first = prefix >= 31 ? network : network + 1;
    last = prefix >= 31 ? broadcast : broadcast - 1;
    hosts = prefix == 32 ? 1ULL : prefix == 31 ? 2ULL : ((1ULL << (32-prefix)) - 2ULL);
#define NX_IPSTR(v,out) do { struct in_addr _x; _x.s_addr=htonl((v)); inet_ntop(AF_INET,&_x,(out),INET_ADDRSTRLEN); } while(0)
    NX_IPSTR(ip,a); NX_IPSTR(mask,m); NX_IPSTR(network,n); NX_IPSTR(broadcast,b);
    NX_IPSTR(first,f); NX_IPSTR(last,l);
    nx_post(w, "IPv4 Subnet Calculator — %s/%u", a, prefix);
    nx_post(w, "Subnet mask     : %s", m);
    nx_post(w, "Network address : %s", n);
    nx_post(w, "Broadcast       : %s", b);
    nx_post(w, "First host      : %s", f);
    nx_post(w, "Last host       : %s", l);
    nx_post(w, "Usable hosts    : %llu", hosts);
#undef NX_IPSTR
}

/* ------------------------------------------------------------------ */
/* Ferramenta 14: tabela ARP                                          */
/* ------------------------------------------------------------------ */
static void nx_tool_arp(HWND w)
{
    PMIB_IPNET_TABLE2 t = NULL;
    ULONG i; int shown = 0;
    DWORD rc = GetIpNetTable2(AF_UNSPEC, &t);
    if (rc != NO_ERROR || !t) {
        nx_post(w, "Could not query ARP/Neighbor table (error %lu).", rc);
        return;
    }
    nx_post(w, "IPv4/IPv6 Neighbor table (Windows local cache):");
    for (i=0; i<t->NumEntries; ++i) {
        MIB_IPNET_ROW2 *r = &t->Table[i];
        char ip[INET6_ADDRSTRLEN], mac[64] = "-";
        unsigned j; size_t off=0;
        if (!nx_inet_text(&r->Address, ip, sizeof(ip))) continue;
        if (r->PhysicalAddressLength) {
            for (j=0; j<r->PhysicalAddressLength && off+4<sizeof(mac); ++j)
                off += (size_t)snprintf(mac+off, sizeof(mac)-off, j ? ":%02X" : "%02X", r->PhysicalAddress[j]);
        }
        nx_post(w, "%-40s  MAC %-24s  interface %lu  state %d", ip, mac, r->InterfaceIndex, (int)r->State);
        shown++;
    }
    if (!shown) nx_post(w, "The table currently has no entries.");
    nx_post(w, "Note: shows neighbors already known by the OS; does not scan the network.");
    FreeMibTable(t);
}

/* ------------------------------------------------------------------ */
/* Ferramenta 15: monitor continuo de disponibilidade (60 amostras)   */
/* ------------------------------------------------------------------ */
static void nx_tool_watch(HWND w, const char *arg)
{
    struct in_addr ia; char ip[INET_ADDRSTRLEN];
    unsigned char payload[32];
    DWORD rsz=(DWORD)(sizeof(ICMP_ECHO_REPLY)+sizeof(payload)+8);
    unsigned char *reply; HANDLE icmp; int i, ok=0; double sum=0, mn=1e9, mx=0;
    char host[64];
    if (arg && *arg) { strncpy(host,arg,sizeof(host)-1); host[sizeof(host)-1]=0; }
    else if (!nx_default_gateway(host,sizeof(host))) strcpy(host,"1.1.1.1");
    if (!nx_resolve_v4(host,&ia)) { nx_post(w,"Could not resolve IPv4 target: %s",host); return; }
    inet_ntop(AF_INET,&ia,ip,sizeof(ip));
    icmp=IcmpCreateFile();
    if (icmp==INVALID_HANDLE_VALUE) { nx_post(w,"IcmpCreateFile failed (error %lu).",GetLastError()); return; }
    reply=(unsigned char*)malloc(rsz);
    if (!reply) { IcmpCloseHandle(icmp); return; }
    memset(payload,'w',sizeof(payload));
    nx_post(w,"Monitoring %s (%s): 60 samples, 1-second interval.",host,ip);
    nx_post(w,"You can interrupt using the Stop button. Each sample is saved to winmon_rede.csv.");
    for (i=0;i<60 && !nxCancel;i++) {
        SYSTEMTIME st; DWORD n; double ms=-1;
        n=IcmpSendEcho(icmp,ia.s_addr,payload,(WORD)sizeof(payload),NULL,reply,rsz,900);
        if (n>0 && ((ICMP_ECHO_REPLY*)reply)->Status==IP_SUCCESS) {
            ms=(double)((ICMP_ECHO_REPLY*)reply)->RoundTripTime; ok++; sum+=ms;
            if(ms<mn)mn=ms; if(ms>mx)mx=ms;
        }
        GetLocalTime(&st);
        if(ms>=0) {
            nx_post(w,"%02u:%02u:%02u  REACHABLE   %.0f ms",st.wHour,st.wMinute,st.wSecond,ms);
            nx_log_ping(host,ip,1,1,ms,ms,ms,0.0);
        } else {
            nx_post(w,"%02u:%02u:%02u  NO RESPONSE",st.wHour,st.wMinute,st.wSecond);
            nx_log_ping(host,ip,1,0,-1,-1,-1,-1);
        }
        if (i<59 && !nxCancel) Sleep(1000);
    }
    nx_post(w,"Summary: %d/%d replies; loss %.1f%%.",ok,i,i?100.0*(i-ok)/i:0.0);
    if(ok) nx_post(w,"Latency min/avg/max: %.0f / %.1f / %.0f ms.",mn,sum/ok,mx);
    free(reply); IcmpCloseHandle(icmp);
}

/* ------------------------------------------------------------------ */
/* Thread de trabalho                                                 */
/* ------------------------------------------------------------------ */

static DWORD WINAPI nx_thread(LPVOID p)
{
    NxJob *j = (NxJob *)p;
    HWND w = j->hwnd;
    WSADATA wd;

    if (WSAStartup(MAKEWORD(2, 2), &wd) == 0)
    {
        switch (j->tool)
        {
        case 0:
            nx_tool_adapters(w);
            break;
        case 1:
            nx_tool_hosts(w, j->arg);
            break;
        case 2:
            nx_tool_scan(w, j->arg);
            break;
        case 4:
            nx_tool_protostats(w);
            break;
        case 5:
            nx_tool_wol(w, j->arg);
            break;   
        case 6:
            nx_tool_mtu(w, j->arg);
            break;
        case 7:
            nx_tool_routes(w);
            break;
        case 8:
            nx_tool_http(w, j->arg);
            break;
        case 9:
            nx_tool_dns(w, j->arg);
            break;
        case 10:
            nx_tool_wifi(w);
            break;
        case 11:
            nx_tool_cert(w, j->arg);
            break;
        case 12:
            nx_tool_ifhealth(w);
            break;
        case 13:
            nx_tool_subnet(w, j->arg);
            break;
        case 14:
            nx_tool_arp(w);
            break;
        case 15:
            nx_tool_watch(w, j->arg);
            break;
        default:
            break;
        }
        if (nxCancel)
            nx_post(w, "(stopped)");
        WSACleanup();
    }
    else
        nx_post(w, "Failed to initialize Winsock.");
    free(j);
    PostMessageA(w, WM_NX_DONE, 0, 0);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Janela                                                             */
/* ------------------------------------------------------------------ */

static void nx_update_hint(void)
{
        static const char *hints[] = {
        "No arguments: shows active adapters, IPs, gateway and DNS.",
        "Comma-separated hosts. Empty = gateway, 1.1.1.1 and 8.8.8.8. 10 pings; logs to winmon_rede.csv.",
        "host [ports]  e.g.: 192.168.1.1 22,80,443,8000-8010  (empty = common ports; private IPs only)",
        "No arguments: data received/sent today and this month.",
        "No arguments: TCP/UDP/IP counters (retransmissions, errors, discards).",
        "MAC [broadcast]  e.g.: AA:BB:CC:DD:EE:FF  or  AA:BB:CC:DD:EE:FF 192.168.1.255",
        "Target host (empty = 1.1.1.1). Discovers largest unfragmented packet size.",
        "No arguments: IPv4/IPv6 routes with next hop, metric and interface.",
        "HTTP/HTTPS URL, e.g.: https://example.com/health. Measures response time and HTTP status.",
        "Hostname or IP to query A/AAAA and attempt reverse PTR resolution.",
        "No arguments: SSID, signal, PHY type, speeds, BSSID and security of Wi-Fi interfaces.",
        "Host or HTTPS URL, e.g.: example.com or example.com:8443. Shows validity, issuer, TLS protocol and days left.",
        "No arguments: measures 2 s and shows throughput, errors and discards for each physical interface.",
        "IPv4/CIDR, e.g.: 192.168.1.25/24. Shows mask, network, broadcast and host range.",
        "No arguments: displays IPv4/IPv6 neighbors known in Windows ARP/Neighbor cache.",
        "IPv4 host or DNS name. Monitors for 60 s, logs each sample and calculates loss/latency."};
    int t = (int)SendMessageA(nxTool, CB_GETCURSEL, 0, 0);

    if (t < 0 || t > 15)
        t = 0;
    SetWindowTextA(nxHint, hints[t]);
    EnableWindow(nxArg, t == 1 || t == 2 || t == 5 || t == 6 || t == 8 || t == 9 || t == 11 || t == 13 || t == 15);
}

static void nx_run(HWND hwnd)
{
    int tool;
    NxJob *j;

    if (nxThread)
    {
        InterlockedExchange(&nxCancel, 1);
        return;
    }
    tool = (int)SendMessageA(nxTool, CB_GETCURSEL, 0, 0);
    SetWindowTextA(nxOut, "");
    if (tool == 3)
    {
        nx_tool_usage(hwnd); /* rapido: corre na thread da UI */
        return;
    }
    j = (NxJob *)calloc(1, sizeof *j);
    if (!j)
        return;
    GetWindowTextA(nxArg, j->arg, (int)sizeof j->arg);
    j->hwnd = hwnd;
    j->tool = tool;
    InterlockedExchange(&nxCancel, 0);
    nxThread = CreateThread(NULL, 0, nx_thread, j, 0, NULL);
    if (!nxThread)
    {
        free(j);
        nx_post(hwnd, "Could not create worker thread.");
        return;
    }
    SetWindowTextA(nxRun, "Stop");
}

static void nx_layout(int cw, int ch)
{
    const int m = 10, h = 26;
    int argX = m + 180, runW = 90;

    MoveWindow(nxTool, m, m, 170, 200, TRUE);
    MoveWindow(nxArg, argX, m, cw - argX - runW - 2 * m, h, TRUE);
    MoveWindow(nxRun, cw - runW - m, m, runW, h, TRUE);
    MoveWindow(nxHint, m, m + h + 6, cw - 2 * m, 20, TRUE);
    MoveWindow(nxOut, m, m + h + 30, cw - 2 * m, ch - (m + h + 30) - m, TRUE);
}

static LRESULT CALLBACK nx_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandleA(NULL);
        HFONT fUi = hFontUI ? hFontUI : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HFONT fMono = hFontMonitor ? hFontMonitor : (HFONT)GetStockObject(ANSI_FIXED_FONT);
        static const char *nomes[] = {"Adapters", "Latency / jitter / loss", "Port scan", "Data usage",
                              "Protocol statistics", "Wake-on-LAN", "Path MTU", "Routing table", "HTTP/HTTPS test", "DNS lookup", "Wi-Fi details",
                              "TLS certificate", "Interface health", "IPv4/CIDR calculator", "ARP / neighbor table", "Continuous host monitor"};
        int i;

        nxTool = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NX_TOOL, hi, NULL);
        nxArg = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NX_ARG, hi, NULL);
        nxRun = CreateWindowExA(0, "BUTTON", "Run", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NX_RUN, hi, NULL);
        nxHint = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10,
                                 hwnd, (HMENU)(INT_PTR)IDC_NX_HINT, hi, NULL);
        nxOut = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE |
                                    ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                                0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NX_OUT, hi, NULL);
        for (i = 0; i < 16; i++)
            SendMessageA(nxTool, CB_ADDSTRING, 0, (LPARAM)nomes[i]);
        SendMessageA(nxTool, CB_SETCURSEL, 0, 0);
        SendMessageA(nxOut, EM_SETLIMITTEXT, 2000000, 0);
        SendMessageA(nxTool, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(nxArg, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(nxRun, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(nxHint, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(nxOut, WM_SETFONT, (WPARAM)fMono, TRUE);
        nx_update_hint();
        return 0;
    }
    case WM_SIZE:
        if (nxOut && wp != SIZE_MINIMIZED)
            nx_layout(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)lp)->ptMinTrackSize.x = 520;
        ((MINMAXINFO *)lp)->ptMinTrackSize.y = 320;
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_NX_TOOL && HIWORD(wp) == CBN_SELCHANGE)
            nx_update_hint();
        else if (LOWORD(wp) == IDC_NX_RUN && HIWORD(wp) == BN_CLICKED)
            nx_run(hwnd);
        return 0;
    case WM_NX_TEXT:
    {
        char *s = (char *)lp;
        SendMessageA(nxOut, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
        SendMessageA(nxOut, EM_REPLACESEL, FALSE, (LPARAM)s);
        free(s);
        return 0;
    }
    case WM_NX_DONE:
        if (nxThread)
        {
            CloseHandle(nxThread);
            nxThread = NULL;
        }
        SetWindowTextA(nxRun, "Run");
        return 0;
    case WM_CLOSE:
    {
        MSG m;
        if (nxThread)
        {
            InterlockedExchange(&nxCancel, 1);
            WaitForSingleObject(nxThread, 3000);
            CloseHandle(nxThread);
            nxThread = NULL;
        }
        while (PeekMessageA(&m, hwnd, WM_NX_TEXT, WM_NX_TEXT, PM_REMOVE))
            free((void *)m.lParam);
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY:
        nxWnd = NULL;
        nxTool = nxArg = nxRun = nxHint = nxOut = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void NetExtras_Open(HWND parent)
{
    static int registered = 0;
    HINSTANCE hi = GetModuleHandleA(NULL);

    if (nxWnd)
    {
        ShowWindow(nxWnd, SW_RESTORE);
        SetForegroundWindow(nxWnd);
        return;
    }
    if (!registered)
    {
        WNDCLASSEXA wc;
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = nx_wndproc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = NX_CLASS;
        if (!RegisterClassExA(&wc))
            return;
        registered = 1;
    }
    nxWnd = CreateWindowExA(0, NX_CLASS, "WinMon - Network Tools", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            CW_USEDEFAULT, CW_USEDEFAULT, 780, 520, parent, NULL, hi, NULL);
}
