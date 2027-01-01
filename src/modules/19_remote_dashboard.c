#include "../exocet.h"


#define WM_REMOTE_STATUS_UPD (WM_APP + 41)

#define REMOTE_ACT_OVERLAY   1
#define REMOTE_ACT_VOICE     2
#define REMOTE_ACT_KILL      3
#define REMOTE_ACT_LANSCAN   4
#define REMOTE_ACT_FWBLOCK   5
#define REMOTE_ACT_FWIP      6

#define REMOTE_DEFAULT_PORT  8765
#define REMOTE_MAX_CLIENTS   12
#define REMOTE_JSON_MAX      16384
#define REMOTE_NET_JSON_MAX  32768

#define IDC_REM_TOGGLE       8601
#define IDC_REM_COPY         8602
#define IDC_REM_OPEN         8603
#define IDC_REM_NEWPIN       8604
#define IDC_REM_PROM_COPY    8605
#define IDC_REM_WEBHOOKS     8606

#define REMOTE_PROM_MAX      8192
#define REMOTE_HEALTH_MAX    2048
#define REMOTE_PROCS_MAX     16384

/* ------------------------------------------------------------------------- */
/* Pure-C ISO/IEC 18004 QR Code Generator (Version 3-L 29x29 & 4-L 33x33)    */
/* ------------------------------------------------------------------------- */
typedef struct
{
    int size;
    BYTE modules[41][41]; /* 1 = dark, 0 = light */
    BYTE isFunc[41][41];
} WmQrCode;

static BYTE QrGfMul(BYTE a, BYTE b)
{
    BYTE r = 0;
    int i;
    for (i = 0; i < 8; i++)
    {
        if (b & 1)
            r ^= a;
        {
            int hi = a & 0x80;
            a <<= 1;
            if (hi)
                a ^= 0x1D; /* 0x11D mod 256 */
        }
        b >>= 1;
    }
    return r;
}

static void QrComputeReedSolomon(const BYTE *data, int dataLen, BYTE *ecOut, int ecLen)
{
    BYTE gen[32];
    int i, j;
    BYTE root = 1;

    memset(gen, 0, sizeof(gen));
    gen[ecLen - 1] = 1;

    for (i = 0; i < ecLen; i++)
    {
        for (j = 0; j < ecLen; j++)
        {
            gen[j] = QrGfMul(gen[j], root);
            if (j + 1 < ecLen)
                gen[j] ^= gen[j + 1];
        }
        root = QrGfMul(root, 0x02);
    }

    memset(ecOut, 0, (size_t)ecLen);
    for (i = 0; i < dataLen; i++)
    {
        BYTE factor = data[i] ^ ecOut[0];
        memmove(ecOut, ecOut + 1, (size_t)(ecLen - 1));
        ecOut[ecLen - 1] = 0;
        for (j = 0; j < ecLen; j++)
            ecOut[j] ^= QrGfMul(gen[j], factor);
    }
}

static void QrSetFunc(WmQrCode *qr, int x, int y, int dark)
{
    if (x < 0 || y < 0 || x >= qr->size || y >= qr->size)
        return;
    qr->modules[y][x] = (BYTE)(dark ? 1 : 0);
    qr->isFunc[y][x] = 1;
}

static void QrDrawFinder(WmQrCode *qr, int cx, int cy)
{
    int dy, dx;
    for (dy = -4; dy <= 4; dy++)
    {
        for (dx = -4; dx <= 4; dx++)
        {
            int dist = (abs(dx) > abs(dy)) ? abs(dx) : abs(dy);
            int dark = (dist != 2 && dist != 4);
            QrSetFunc(qr, cx + dx, cy + dy, dark);
        }
    }
}

static void QrDrawAlignment(WmQrCode *qr, int cx, int cy)
{
    int dy, dx;
    for (dy = -2; dy <= 2; dy++)
    {
        for (dx = -2; dx <= 2; dx++)
        {
            int dist = (abs(dx) > abs(dy)) ? abs(dx) : abs(dy);
            QrSetFunc(qr, cx + dx, cy + dy, dist != 1);
        }
    }
}

static void QrDrawFormatBits(WmQrCode *qr, int mask)
{
    /* EC Level L = 01 */
    int data = (1 << 3) | (mask & 7);
    int rem = data;
    int i, bits;

    for (i = 0; i < 10; i++)
        rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    bits = ((data << 10) | rem) ^ 0x5412;

    /* Copy 1 around top-left finder (MSB = bit 14 at (0,8) .. bit 0 at (8,0)) */
    for (i = 0; i <= 5; i++)
        QrSetFunc(qr, i, 8, (bits >> (14 - i)) & 1);
    QrSetFunc(qr, 7, 8, (bits >> 8) & 1);
    QrSetFunc(qr, 8, 8, (bits >> 7) & 1);
    QrSetFunc(qr, 8, 7, (bits >> 6) & 1);
    for (i = 0; i <= 5; i++)
        QrSetFunc(qr, 8, 5 - i, (bits >> (5 - i)) & 1);

    /* Copy 2 around bottom-left & top-right finders */
    for (i = 0; i <= 6; i++)
        QrSetFunc(qr, 8, qr->size - 1 - i, (bits >> (14 - i)) & 1);
    for (i = 0; i <= 7; i++)
        QrSetFunc(qr, qr->size - 8 + i, 8, (bits >> (7 - i)) & 1);
}

static int QrMaskBit(int mask, int x, int y)
{
    switch (mask)
    {
    case 0: return ((x + y) % 2) == 0;
    case 1: return (y % 2) == 0;
    case 2: return (x % 3) == 0;
    case 3: return ((x + y) % 3) == 0;
    case 4: return (((y / 2) + (x / 3)) % 2) == 0;
    case 5: return (((x * y) % 2) + ((x * y) % 3)) == 0;
    case 6: return ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0;
    default: return ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0;
    }
}

static int QrPenaltyScore(const WmQrCode *qr)
{
    int score = 0;
    int y, x, run, darkCount = 0;
    int s = qr->size;

    /* Horizontal runs */
    for (y = 0; y < s; y++)
    {
        run = 1;
        for (x = 1; x < s; x++)
        {
            if (qr->modules[y][x] == qr->modules[y][x - 1])
            {
                run++;
                if (run == 5) score += 3;
                else if (run > 5) score += 1;
            }
            else
                run = 1;
        }
    }
    /* Vertical runs */
    for (x = 0; x < s; x++)
    {
        run = 1;
        for (y = 1; y < s; y++)
        {
            if (qr->modules[y][x] == qr->modules[y - 1][x])
            {
                run++;
                if (run == 5) score += 3;
                else if (run > 5) score += 1;
            }
            else
                run = 1;
        }
    }
    /* 2x2 blocks */
    for (y = 0; y < s - 1; y++)
    {
        for (x = 0; x < s - 1; x++)
        {
            BYTE c = qr->modules[y][x];
            if (c == qr->modules[y][x + 1] &&
                c == qr->modules[y + 1][x] &&
                c == qr->modules[y + 1][x + 1])
                score += 3;
        }
    }
    /* Balance */
    for (y = 0; y < s; y++)
        for (x = 0; x < s; x++)
            if (qr->modules[y][x])
                darkCount++;
    {
        int total = s * s;
        int pct = (darkCount * 100) / total;
        int diff = abs(pct - 50) / 5;
        score += diff * 10;
    }
    return score;
}

static int QrEncodeText(const char *text, WmQrCode *qr)
{
    size_t len;
    int dataCap, ecLen, alignPos;
    BYTE codewords[128];
    int bitPos = 0;
    int i, x, y;

    if (!text || !qr)
        return 0;

    len = strlen(text);
    if (len == 0 || len > 78)
        return 0;

    memset(qr, 0, sizeof(*qr));
    if (len <= 53)
    {
        /* Version 3-L: 29x29, 55 data + 15 EC */
        qr->size = 29;
        dataCap = 55;
        ecLen = 15;
        alignPos = 22;
    }
    else
    {
        /* Version 4-L: 33x33, 80 data + 20 EC */
        qr->size = 33;
        dataCap = 80;
        ecLen = 20;
        alignPos = 26;
    }

    memset(codewords, 0, sizeof(codewords));

    /* Helper macro to append bits MSB-first */
    #define QR_PUT_BITS(val, nbits) do { \
        int _k; \
        for (_k = (nbits) - 1; _k >= 0; _k--) { \
            if (((val) >> _k) & 1) \
                codewords[bitPos >> 3] |= (BYTE)(1u << (7 - (bitPos & 7))); \
            bitPos++; \
        } \
    } while (0)

    /* Byte mode (0100), 8-bit length, payload bytes, terminator */
    QR_PUT_BITS(0x4, 4);
    QR_PUT_BITS((int)len, 8);
    for (i = 0; i < (int)len; i++)
        QR_PUT_BITS((unsigned char)text[i], 8);
    {
        int maxBits = dataCap * 8;
        int term = maxBits - bitPos;
        if (term > 4) term = 4;
        if (term > 0) QR_PUT_BITS(0, term);
        while (bitPos & 7) QR_PUT_BITS(0, 1);
    }
    {
        int byteIdx = bitPos >> 3;
        int padToggle = 0;
        while (byteIdx < dataCap)
        {
            codewords[byteIdx++] = padToggle ? 0x11 : 0xEC;
            padToggle = !padToggle;
        }
    }
    #undef QR_PUT_BITS

    /* Reed-Solomon EC bytes */
    QrComputeReedSolomon(codewords, dataCap, codewords + dataCap, ecLen);

    /* Function patterns */
    for (i = 0; i < qr->size; i++)
    {
        QrSetFunc(qr, 6, i, (i % 2) == 0);
        QrSetFunc(qr, i, 6, (i % 2) == 0);
    }
    QrDrawFinder(qr, 3, 3);
    QrDrawFinder(qr, qr->size - 4, 3);
    QrDrawFinder(qr, 3, qr->size - 4);
    QrDrawAlignment(qr, alignPos, alignPos);
    QrSetFunc(qr, 8, qr->size - 8, 1); /* Dark module */
    QrDrawFormatBits(qr, 0);           /* Reserve format areas */

    /* Place data + EC bits in zig-zag order */
    {
        int totalBits = (dataCap + ecLen) * 8;
        int idx = 0;
        int right;
        for (right = qr->size - 1; right >= 1; right -= 2)
        {
            int vert;
            if (right == 6)
                right = 5;
            for (vert = 0; vert < qr->size; vert++)
            {
                int j;
                int upward = ((right + 1) & 2) == 0;
                y = upward ? (qr->size - 1 - vert) : vert;
                for (j = 0; j < 2; j++)
                {
                    x = right - j;
                    if (!qr->isFunc[y][x])
                    {
                        int bit = 0;
                        if (idx < totalBits)
                            bit = (codewords[idx >> 3] >> (7 - (idx & 7))) & 1;
                        qr->modules[y][x] = (BYTE)bit;
                        idx++;
                    }
                }
            }
        }
    }

    /* Evaluate all 8 masks and pick the lowest penalty */
    {
        int bestMask = 0;
        int bestScore = 0x7FFFFFFF;
        int m;
        for (m = 0; m < 8; m++)
        {
            for (y = 0; y < qr->size; y++)
                for (x = 0; x < qr->size; x++)
                    if (!qr->isFunc[y][x] && QrMaskBit(m, x, y))
                        qr->modules[y][x] ^= 1;
            QrDrawFormatBits(qr, m);
            {
                int sc = QrPenaltyScore(qr);
                if (sc < bestScore)
                {
                    bestScore = sc;
                    bestMask = m;
                }
            }
            /* Unapply mask */
            for (y = 0; y < qr->size; y++)
                for (x = 0; x < qr->size; x++)
                    if (!qr->isFunc[y][x] && QrMaskBit(m, x, y))
                        qr->modules[y][x] ^= 1;
        }
        /* Apply best mask permanently */
        for (y = 0; y < qr->size; y++)
            for (x = 0; x < qr->size; x++)
                if (!qr->isFunc[y][x] && QrMaskBit(bestMask, x, y))
                    qr->modules[y][x] ^= 1;
        QrDrawFormatBits(qr, bestMask);
    }

    return 1;
}

static void QrDrawGdi(HDC dc, const WmQrCode *qr, RECT box)
{
    int quiet = 3;
    int totalMods = qr->size + quiet * 2;
    int availW = box.right - box.left;
    int availH = box.bottom - box.top;
    int side = (availW < availH) ? availW : availH;
    int cell = side / totalMods;
    int drawSize, ox, oy, x, y;
    HBRUSH brWhite, brBlack;

    if (cell < 2 || qr->size <= 0)
        return;

    drawSize = cell * totalMods;
    ox = box.left + (availW - drawSize) / 2;
    oy = box.top + (availH - drawSize) / 2;

    /* Crisp white rounded card behind QR */
    {
        RECT card = {ox - 6, oy - 6, ox + drawSize + 6, oy + drawSize + 6};
        UiDrawRoundedRect(dc, card, 12, RGB(255, 255, 255), RGB(220, 226, 236), 1);
    }

    brWhite = CreateSolidBrush(RGB(255, 255, 255));
    brBlack = CreateSolidBrush(RGB(12, 16, 24));
    {
        RECT bg = {ox, oy, ox + drawSize, oy + drawSize};
        FillRect(dc, &bg, brWhite);
    }

    for (y = 0; y < qr->size; y++)
    {
        for (x = 0; x < qr->size; x++)
        {
            if (qr->modules[y][x])
            {
                RECT r = {
                    ox + (x + quiet) * cell,
                    oy + (y + quiet) * cell,
                    ox + (x + quiet + 1) * cell,
                    oy + (y + quiet + 1) * cell};
                FillRect(dc, &r, brBlack);
            }
        }
    }

    DeleteObject(brWhite);
    DeleteObject(brBlack);
}

/* ------------------------------------------------------------------------- */
/* Remote Dashboard Server State & Thread-Safe Telemetry Snapshot            */
/* ------------------------------------------------------------------------- */
HWND hBtnRemote = NULL;
HWND hRemoteDlg = NULL;
static HWND hRemBtnToggle = NULL;
static HWND hRemBtnCopy = NULL;
static HWND hRemBtnOpen = NULL;
static HWND hRemBtnPin = NULL;
static HWND hRemBtnProm = NULL;
static HWND hRemBtnHook = NULL;

static CRITICAL_SECTION g_remLock;
static int g_remLockReady = 0;
volatile LONG g_remRunning = 0;
static volatile LONG g_remClients = 0;
static SOCKET g_remListenSock = INVALID_SOCKET;
static HANDLE g_remAcceptThread = NULL;
static int g_remPort = REMOTE_DEFAULT_PORT;
static char g_remLanIp[64] = "127.0.0.1";
static char g_remPin[16] = "";
static char g_remUrl[160] = "";
static char g_remJson[REMOTE_JSON_MAX] = "{}";
static char g_remNetJson[REMOTE_NET_JSON_MAX] = "{}";
static char g_remPromText[REMOTE_PROM_MAX] = "";
static char g_remHealthJson[REMOTE_HEALTH_MAX] = "{}";
static char g_remProcsJson[REMOTE_PROCS_MAX] = "{\"processes\":[]}";
static ULONGLONG g_remLastNetTick = 0;
static char g_remFwProc[64] = "";
static char g_remFwIp[64] = "";
static WmQrCode g_remQr;
static int g_remQrValid = 0;
static LONG g_remFailCount = 0;
static ULONGLONG g_remLockUntilTick = 0;

static void RemoteDash_EnsureLock(void)
{
    if (!g_remLockReady)
    {
        InitializeCriticalSection(&g_remLock);
        g_remLockReady = 1;
    }
}

static void RemoteDash_GeneratePin(void)
{
    static const char kAlpha[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    BYTE rnd[8];
    int gotCsprng = 0;
    int i;

    /* Use Windows CSPRNG (BCryptGenRandom from System32) for unpredictable 8-char token */
    {
        HMODULE hBcrypt = LoadLibraryExA("bcrypt.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (hBcrypt)
        {
            typedef LONG (WINAPI *PFN_BCryptGenRandom)(PVOID, PUCHAR, ULONG, ULONG);
            PFN_BCryptGenRandom pGen = (PFN_BCryptGenRandom)(void *)GetProcAddress(hBcrypt, "BCryptGenRandom");
            if (pGen && pGen(NULL, rnd, (ULONG)sizeof(rnd), 0x00000002 /* BCRYPT_USE_SYSTEM_PREFERRED_RNG */) == 0)
                gotCsprng = 1;
            FreeLibrary(hBcrypt);
        }
    }
    if (!gotCsprng)
    {
        LARGE_INTEGER pc;
        ULONGLONG st = GetTickCount64() ^ ((ULONGLONG)GetCurrentProcessId() << 17);
        QueryPerformanceCounter(&pc);
        st ^= (ULONGLONG)pc.QuadPart;
        for (i = 0; i < 8; i++)
        {
            st = st * 6364136223846793005ULL + 1442695040888963407ULL;
            rnd[i] = (BYTE)(st >> 56);
        }
    }
    for (i = 0; i < 8; i++)
        g_remPin[i] = kAlpha[rnd[i] & 31];
    g_remPin[8] = '\0';
    g_remFailCount = 0;
    g_remLockUntilTick = 0;
}

static void RemoteDash_DetectLanIp(char *out, size_t outSz)
{
    ULONG bufLen = 16384;
    PIP_ADAPTER_ADDRESSES addrs = NULL;
    DWORD ret;
    char bestIp[64] = "";
    int bestScore = -1;

    strncpy_s(out, outSz, "127.0.0.1", _TRUNCATE);

    addrs = (PIP_ADAPTER_ADDRESSES)malloc(bufLen);
    if (!addrs)
        return;

    ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                               NULL, addrs, &bufLen);
    if (ret == ERROR_BUFFER_OVERFLOW)
    {
        free(addrs);
        addrs = (PIP_ADAPTER_ADDRESSES)malloc(bufLen);
        if (!addrs)
            return;
        ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   NULL, addrs, &bufLen);
    }

    if (ret == NO_ERROR)
    {
        PIP_ADAPTER_ADDRESSES a;
        for (a = addrs; a; a = a->Next)
        {
            PIP_ADAPTER_UNICAST_ADDRESS ua;
            int score = 0;

            if (a->OperStatus != IfOperStatusUp)
                continue;
            if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
                continue;

            if (a->IfType == IF_TYPE_IEEE80211) score = 30;
            else if (a->IfType == IF_TYPE_ETHERNET_CSMACD) score = 25;
            else score = 10;

            /* Penalize virtual / VPN / WSL / Hyper-V adapters */
            if (a->Description)
            {
                if (wcsstr(a->Description, L"Virtual") ||
                    wcsstr(a->Description, L"Hyper-V") ||
                    wcsstr(a->Description, L"VMware") ||
                    wcsstr(a->Description, L"VirtualBox") ||
                    wcsstr(a->Description, L"WSL") ||
                    wcsstr(a->Description, L"Loopback"))
                    score -= 20;
            }

            for (ua = a->FirstUnicastAddress; ua; ua = ua->Next)
            {
                if (ua->Address.lpSockaddr && ua->Address.lpSockaddr->sa_family == AF_INET)
                {
                    struct sockaddr_in *sin = (struct sockaddr_in *)ua->Address.lpSockaddr;
                    char ip[64] = "";
                    int ipScore = score;
                    if (InetNtopA(AF_INET, &sin->sin_addr, ip, sizeof(ip)))
                    {
                        if (strncmp(ip, "169.254.", 8) == 0 || strncmp(ip, "127.", 4) == 0)
                            continue;
                        if (strncmp(ip, "192.168.", 8) == 0) ipScore += 15;
                        else if (strncmp(ip, "10.", 3) == 0) ipScore += 10;
                        else if (strncmp(ip, "172.", 4) == 0) ipScore += 8;

                        if (ipScore > bestScore)
                        {
                            bestScore = ipScore;
                            strncpy_s(bestIp, sizeof(bestIp), ip, _TRUNCATE);
                        }
                    }
                }
            }
        }
    }

    free(addrs);
    if (bestIp[0])
        strncpy_s(out, outSz, bestIp, _TRUNCATE);
}

static void RemoteDash_RebuildUrlAndQr(void)
{
    snprintf(g_remUrl, sizeof(g_remUrl), "http://%s:%d/?pin=%s", g_remLanIp, g_remPort, g_remPin);
    g_remQrValid = QrEncodeText(g_remUrl, &g_remQr);
}

static void RemoteDash_JsonEscape(const char *src, char *dst, size_t dstSz)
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
        {
            dst[i++] = ' ';
        }
        else
        {
            dst[i++] = (char)c;
        }
    }
    dst[i] = '\0';
}

/* Called on the UI thread inside AtualizarMonitor() */
void RemoteDash_UpdateSnapshot(void)
{
    char buf[REMOTE_JSON_MAX];
    int off = 0;
    char host[64] = "Windows PC";
    DWORD hostLen = sizeof(host);
    double tempMax = ObterTemperaturaMaxima();
    double pingMs = -1.0;
    ULONGLONG upSec = GetTickCount64() / 1000ULL;
    int i, count;
    ProcessoInfo top[25];
    int topN = 0;
    SystemHealthSnapshot hs;
    GamingFpsSnapshot fpsSnap;
    PowerBatterySnapshot pwrSnap;

    if (!g_remRunning)
        return;

    RemoteDash_EnsureLock();
    GetComputerNameA(host, &hostLen);
    HealthEngine_GetSnapshot(&hs);
    GamingPower_GetFpsSnapshot(&fpsSnap);
    GamingPower_GetPowerSnapshot(&pwrSnap);

    {
        PingEstado pe;
        WifiEstado we;
        PingWifiObter(&pe, &we);
        if (pe.ativo && !pe.semGateway && !isnan(pe.ultimoMs) && pe.ultimoMs >= 0.0)
            pingMs = pe.ultimoMs;
    }

    /* Pick top 25 processes by CPU then RAM */
    for (i = 0; i < totalListaProcessos; i++)
    {
        const ProcessoInfo *p = &listaProcessos[i];
        int pos = topN;
        if (p->pid == 0)
            continue;
        while (pos > 0 &&
               (p->cpuPercent > top[pos - 1].cpuPercent + 0.05 ||
                (fabs(p->cpuPercent - top[pos - 1].cpuPercent) <= 0.05 && p->memUsageMB > top[pos - 1].memUsageMB)))
        {
            if (pos < 25)
                top[pos] = top[pos - 1];
            pos--;
        }
        if (pos < 25)
        {
            top[pos] = *p;
            if (topN < 25)
                topN++;
        }
    }

    {
        char hostEsc[96];
        RemoteDash_JsonEscape(host, hostEsc, sizeof(hostEsc));
        off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                        "{\"host\":\"%s\",\"uptime\":%llu,\"alert\":%d,\"alertN\":%d,\"overlay\":%d,\"voice\":%d,"
                        "\"health\":%d,\"grade\":\"%s\",\"fps\":%.1f,\"fps1\":%.1f,"
                        "\"bat\":%d,\"watts\":%.1f,\"ac\":%d,"
                        "\"cpu\":%.1f,\"cpuFreq\":%.0f,\"ram\":%.1f,\"gpu\":%.1f,\"vramUsed\":%.0f,\"vramTotal\":%.0f,"
                        "\"temp\":%.1f,\"diskR\":%.2f,\"diskW\":%.2f,\"netD\":%.2f,\"netU\":%.2f,\"ping\":%.1f,"
                        "\"disks\":[",
                        hostEsc,
                        (unsigned long long)upSec,
                        alertaGlobalAtivo ? 1 : 0,
                        g_alertHistoryCount,
                        overlayAtivo ? 1 : 0,
                        TtsEstaAtivo() ? 1 : 0,
                        hs.overallScore,
                        hs.grade,
                        fpsSnap.active ? fpsSnap.fps : -1.0,
                        fpsSnap.active ? fpsSnap.fps1PctLow : -1.0,
                        pwrSnap.hasBattery ? pwrSnap.percent : -1,
                        pwrSnap.hasBattery ? pwrSnap.watts : 0.0,
                        pwrSnap.acOnline ? 1 : 0,
                        ultimoCpuPercent,
                        ultimoCpuFreqMHz,
                        ultimoRamPercent,
                        ultimoGpuPercent,
                        ultimaVramUsadaMB >= 0.0 ? ultimaVramUsadaMB : 0.0,
                        g_vramTotalMB,
                        tempMax,
                        ultimoDiskRead / 1048576.0,
                        ultimoDiskWrite / 1048576.0,
                        ultimoNetDown / 1048576.0,
                        ultimoNetUp / 1048576.0,
                        pingMs);
    }

    for (i = 0; i < g_diskHealthCount && off < REMOTE_JSON_MAX - 512; i++)
    {
        char mdl[96];
        RemoteDash_JsonEscape(g_diskHealth[i].model, mdl, sizeof(mdl));
        off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                        "%s{\"model\":\"%s\",\"bus\":\"%s\",\"temp\":%d,\"health\":%d,\"tbw\":%.1f,\"status\":%d}",
                        i > 0 ? "," : "",
                        mdl,
                        g_diskHealth[i].busName,
                        g_diskHealth[i].hasTemp ? g_diskHealth[i].tempC : -1,
                        g_diskHealth[i].hasHealth ? g_diskHealth[i].healthPct : -1,
                        g_diskHealth[i].hasTbw ? g_diskHealth[i].tbwTB : -1.0,
                        g_diskHealth[i].status);
    }

    off += snprintf(buf + off, sizeof(buf) - (size_t)off, "],\"procs\":[");
    count = topN;
    for (i = 0; i < count && off < REMOTE_JSON_MAX - 1024; i++)
    {
        char nm[128];
        RemoteDash_JsonEscape(top[i].exeFile, nm, sizeof(nm));
        off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                        "%s{\"pid\":%lu,\"name\":\"%s\",\"cpu\":%.1f,\"ram\":%llu,\"net\":%.1f}",
                        i > 0 ? "," : "",
                        (unsigned long)top[i].pid,
                        nm,
                        top[i].cpuPercent,
                        (unsigned long long)top[i].memUsageMB,
                        (top[i].netDownBps + top[i].netUpBps) / 1024.0);
    }
    off += snprintf(buf + off, sizeof(buf) - (size_t)off, "],\"alerts\":[");
    {
        int start = (g_alertHistoryCount > 6) ? (g_alertHistoryCount - 6) : 0;
        int firstA = 1;
        for (i = g_alertHistoryCount - 1; i >= start && off < REMOTE_JSON_MAX - 180; i--)
        {
            const AlertaHistoricoItem *a = &g_alertHistory[i];
            char rEsc[48], cEsc[96];
            RemoteDash_JsonEscape(a->recurso, rEsc, sizeof(rEsc));
            RemoteDash_JsonEscape(a->culpado, cEsc, sizeof(cEsc));
            off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                            "%s{\"t\":\"%02u:%02u:%02u\",\"res\":\"%s\",\"val\":%.1f,\"lim\":%.1f,\"proc\":\"%s\"}",
                            firstA ? "" : ",",
                            a->timestamp.wHour, a->timestamp.wMinute, a->timestamp.wSecond,
                            rEsc, a->valor, a->limite, cEsc);
            firstA = 0;
        }
    }
    snprintf(buf + off, sizeof(buf) - (size_t)off, "]}");

    /* Build Prometheus /metrics text, /api/v1/health, and /api/v1/processes */
    {
        static char promBuf[REMOTE_PROM_MAX];
        static char healthBuf[REMOTE_HEALTH_MAX];
        static char procsBuf[REMOTE_PROCS_MAX];
        int poff = 0, proff = 0;
        char sumEsc[220];

        RemoteDash_JsonEscape(hs.summary, sumEsc, sizeof(sumEsc));
        snprintf(healthBuf, sizeof(healthBuf),
                 "{\"overallScore\":%d,\"grade\":\"%s\",\"cpuScore\":%d,\"ramScore\":%d,"
                 "\"thermalScore\":%d,\"diskScore\":%d,\"netScore\":%d,\"securityScore\":%d,"
                 "\"samplesAnalyzed\":%llu,\"summary\":\"%s\"}",
                 hs.overallScore, hs.grade, hs.cpuScore, hs.ramScore,
                 hs.thermalScore, hs.diskScore, hs.netScore, hs.securityScore,
                 (unsigned long long)hs.samplesAnalyzed, sumEsc);

        poff += snprintf(promBuf + poff, sizeof(promBuf) - (size_t)poff,
            "# HELP exocet_cpu_usage_percent Total CPU usage percentage\n"
            "# TYPE exocet_cpu_usage_percent gauge\n"
            "exocet_cpu_usage_percent %.2f\n"
            "# HELP exocet_cpu_frequency_mhz Effective CPU frequency in MHz\n"
            "# TYPE exocet_cpu_frequency_mhz gauge\n"
            "exocet_cpu_frequency_mhz %.1f\n"
            "# HELP exocet_ram_usage_percent Physical RAM usage percentage\n"
            "# TYPE exocet_ram_usage_percent gauge\n"
            "exocet_ram_usage_percent %.2f\n"
            "# HELP exocet_gpu_usage_percent GPU 3D engine usage percentage\n"
            "# TYPE exocet_gpu_usage_percent gauge\n"
            "exocet_gpu_usage_percent %.2f\n"
            "# HELP exocet_vram_used_megabytes GPU VRAM used in MB\n"
            "# TYPE exocet_vram_used_megabytes gauge\n"
            "exocet_vram_used_megabytes %.1f\n"
            "# HELP exocet_vram_total_megabytes GPU VRAM total in MB\n"
            "# TYPE exocet_vram_total_megabytes gauge\n"
            "exocet_vram_total_megabytes %.1f\n"
            "# HELP exocet_temperature_celsius Maximum thermal sensor temperature\n"
            "# TYPE exocet_temperature_celsius gauge\n"
            "exocet_temperature_celsius %.1f\n"
            "# HELP exocet_disk_read_bytes_per_second Disk read throughput B/s\n"
            "# TYPE exocet_disk_read_bytes_per_second gauge\n"
            "exocet_disk_read_bytes_per_second %.0f\n"
            "# HELP exocet_disk_write_bytes_per_second Disk write throughput B/s\n"
            "# TYPE exocet_disk_write_bytes_per_second gauge\n"
            "exocet_disk_write_bytes_per_second %.0f\n"
            "# HELP exocet_network_down_bytes_per_second Network download B/s\n"
            "# TYPE exocet_network_down_bytes_per_second gauge\n"
            "exocet_network_down_bytes_per_second %.0f\n"
            "# HELP exocet_network_up_bytes_per_second Network upload B/s\n"
            "# TYPE exocet_network_up_bytes_per_second gauge\n"
            "exocet_network_up_bytes_per_second %.0f\n"
            "# HELP exocet_ping_milliseconds Gateway ICMP latency in ms\n"
            "# TYPE exocet_ping_milliseconds gauge\n"
            "exocet_ping_milliseconds %.2f\n"
            "# HELP exocet_uptime_seconds System uptime in seconds\n"
            "# TYPE exocet_uptime_seconds counter\n"
            "exocet_uptime_seconds %llu\n"
            "# HELP exocet_health_score EXOCET system health score (0-100)\n"
            "# TYPE exocet_health_score gauge\n"
            "exocet_health_score %d\n"
            "# HELP exocet_alert_active Whether a threshold alert is currently active\n"
            "# TYPE exocet_alert_active gauge\n"
            "exocet_alert_active %d\n"
            "# HELP exocet_processes_total Number of running processes\n"
            "# TYPE exocet_processes_total gauge\n"
            "exocet_processes_total %d\n"
            "# HELP exocet_fps_current Current DXGI/D3D frames per second\n"
            "# TYPE exocet_fps_current gauge\n"
            "exocet_fps_current %.1f\n"
            "# HELP exocet_fps_1pct_low 1%% low FPS\n"
            "# TYPE exocet_fps_1pct_low gauge\n"
            "exocet_fps_1pct_low %.1f\n"
            "# HELP exocet_battery_percent Battery charge percentage\n"
            "# TYPE exocet_battery_percent gauge\n"
            "exocet_battery_percent %d\n"
            "# HELP exocet_battery_watts Battery power rate in Watts\n"
            "# TYPE exocet_battery_watts gauge\n"
            "exocet_battery_watts %.2f\n",
            ultimoCpuPercent, ultimoCpuFreqMHz, ultimoRamPercent, ultimoGpuPercent,
            ultimaVramUsadaMB >= 0.0 ? ultimaVramUsadaMB : 0.0, g_vramTotalMB,
            tempMax, ultimoDiskRead, ultimoDiskWrite, ultimoNetDown, ultimoNetUp,
            pingMs, (unsigned long long)upSec, hs.overallScore,
            alertaGlobalAtivo ? 1 : 0, totalListaProcessos,
            fpsSnap.active ? fpsSnap.fps : 0.0,
            fpsSnap.active ? fpsSnap.fps1PctLow : 0.0,
            pwrSnap.hasBattery ? pwrSnap.percent : -1,
            pwrSnap.hasBattery ? pwrSnap.watts : 0.0);

        proff += snprintf(procsBuf + proff, sizeof(procsBuf) - (size_t)proff,
                          "{\"total\":%d,\"processes\":[", totalListaProcessos);
        {
            int limit = totalListaProcessos < 30 ? totalListaProcessos : 30;
            for (i = 0; i < limit && proff < REMOTE_PROCS_MAX - 256; i++)
            {
                char nm[128];
                RemoteDash_JsonEscape(listaProcessos[i].exeFile, nm, sizeof(nm));
                proff += snprintf(procsBuf + proff, sizeof(procsBuf) - (size_t)proff,
                    "%s{\"pid\":%lu,\"ppid\":%lu,\"name\":\"%s\",\"cpu\":%.2f,\"ram_mb\":%llu,"
                    "\"disk_r_bps\":%.0f,\"disk_w_bps\":%.0f,\"net_d_bps\":%.0f,\"net_u_bps\":%.0f}",
                    i > 0 ? "," : "",
                    (unsigned long)listaProcessos[i].pid,
                    (unsigned long)listaProcessos[i].ppid,
                    nm,
                    listaProcessos[i].cpuPercent,
                    (unsigned long long)listaProcessos[i].memUsageMB,
                    listaProcessos[i].diskReadBps,
                    listaProcessos[i].diskWriteBps,
                    listaProcessos[i].netDownBps,
                    listaProcessos[i].netUpBps);
            }
        }
        snprintf(procsBuf + proff, sizeof(procsBuf) - (size_t)proff, "]}");

        EnterCriticalSection(&g_remLock);
        strncpy_s(g_remJson, sizeof(g_remJson), buf, _TRUNCATE);
        strncpy_s(g_remPromText, sizeof(g_remPromText), promBuf, _TRUNCATE);
        strncpy_s(g_remHealthJson, sizeof(g_remHealthJson), healthBuf, _TRUNCATE);
        strncpy_s(g_remProcsJson, sizeof(g_remProcsJson), procsBuf, _TRUNCATE);
        LeaveCriticalSection(&g_remLock);
    }

    /* Refresh extended network + Geo-Map + LAN snapshot every ~2 seconds */
    {
        ULONGLONG now = GetTickCount64();
        if (now - g_remLastNetTick >= 1800ULL || (g_remNetJson[0] == '{' && g_remNetJson[1] == '}'))
        {
            static char nbuf[REMOTE_NET_JSON_MAX];
            int noff = 0, estab = 0, riskN = 0, blkN = 0, emitted = 0;
            PingEstado pe;
            WifiEstado we;
            char ssidEsc[96];

            g_remLastNetTick = now;
            if (abaAtual != 8)
                ConexoesRecolher();
            GeoRadar_SyncForRemote();
            PingWifiObter(&pe, &we);
            RemoteDash_JsonEscape(we.ligado ? we.ssid : "", ssidEsc, sizeof(ssidEsc));

            for (i = 0; i < g_conexoesTotal; i++)
            {
                if (g_conexoes[i].estabelecida) estab++;
                if (g_conexoes[i].portaIncomum) riskN++;
                if (FwIsProcessBlocked(g_conexoes[i].proc)) blkN++;
            }

            noff += snprintf(nbuf + noff, sizeof(nbuf) - (size_t)noff,
                             "{\"wifi\":{\"on\":%d,\"ssid\":\"%s\",\"sig\":%d,\"ping\":%.1f},"
                             "\"stats\":{\"total\":%d,\"estab\":%d,\"risk\":%d,\"blocked\":%d,\"lan\":%d,\"netD\":%.2f,\"netU\":%.2f},",
                             we.ligado ? 1 : 0, ssidEsc, we.ligado ? we.qualidade : 0, pingMs,
                             g_conexoesTotal, estab, riskN, blkN, g_lanDeviceCount,
                             ultimoNetDown / 1048576.0, ultimoNetUp / 1048576.0);

            noff += GeoRadar_BuildNodesJson(nbuf + noff, sizeof(nbuf) - (size_t)noff);

            /* Top 50 external / established connections */
            noff += snprintf(nbuf + noff, sizeof(nbuf) - (size_t)noff, ",\"conns\":[");
            for (i = 0; i < g_conexoesTotal && emitted < 50 && noff < REMOTE_NET_JSON_MAX - 2200; i++)
            {
                const ConexaoInfo *c = &g_conexoes[i];
                char pEsc[80], rEsc[96];
                if (c->udp || strcmp(c->remoto, "*") == 0)
                    continue;
                if (!c->estabelecida && !c->portaIncomum)
                    continue;
                RemoteDash_JsonEscape(c->proc, pEsc, sizeof(pEsc));
                RemoteDash_JsonEscape(c->remoto, rEsc, sizeof(rEsc));
                noff += snprintf(nbuf + noff, sizeof(nbuf) - (size_t)noff,
                                 "%s{\"proc\":\"%s\",\"pid\":%lu,\"proto\":\"%s\",\"rem\":\"%s\",\"risk\":%d,\"blk\":%d}",
                                 emitted > 0 ? "," : "",
                                 pEsc, (unsigned long)c->pid, CxProtoTxt(c), rEsc,
                                 c->portaIncomum ? 1 : 0, FwIsProcessBlocked(c->proc) ? 1 : 0);
                emitted++;
            }

            /* Discovered LAN ARP devices (up to 40) */
            noff += snprintf(nbuf + noff, sizeof(nbuf) - (size_t)noff, "],\"lan\":[");
            for (i = 0; i < g_lanDeviceCount && i < 40 && noff < REMOTE_NET_JSON_MAX - 220; i++)
            {
                const LanDevice *d = &g_lanDevices[i];
                char vEsc[64], hEsc[80], eEsc[24];
                RemoteDash_JsonEscape(d->vendor, vEsc, sizeof(vEsc));
                RemoteDash_JsonEscape(d->host, hEsc, sizeof(hEsc));
                RemoteDash_JsonEscape(d->estado, eEsc, sizeof(eEsc));
                noff += snprintf(nbuf + noff, sizeof(nbuf) - (size_t)noff,
                                 "%s{\"ip\":\"%s\",\"mac\":\"%s\",\"vendor\":\"%s\",\"host\":\"%s\",\"st\":\"%s\"}",
                                 i > 0 ? "," : "", d->ipText, d->macText, vEsc, hEsc, eEsc);
            }
            snprintf(nbuf + noff, sizeof(nbuf) - (size_t)noff, "]}");

            EnterCriticalSection(&g_remLock);
            strncpy_s(g_remNetJson, sizeof(g_remNetJson), nbuf, _TRUNCATE);
            LeaveCriticalSection(&g_remLock);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Self-contained Responsive Dark Mobile Web Dashboard (HTML5 + CSS + JS)    */
/* ------------------------------------------------------------------------- */
static const char kRemoteHtmlPart1[] =
    "<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no'>"
    "<meta name='theme-color' content='#0b0f17'><meta name='apple-mobile-web-app-capable' content='yes'>"
    "<meta name='apple-mobile-web-app-status-bar-style' content='black-translucent'>"
    "<link rel='icon' href=\"data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 32 32'><rect width='32' height='32' rx='8' fill='%233b82f6'/><path d='M5 20l5-8 5 6 4-10 8 12' stroke='white' stroke-width='2.6' fill='none' stroke-linecap='round' stroke-linejoin='round'/></svg>\">"
    "<title>EXOCET Live</title><style>"
    ":root{--bg:#0b0f17;--card:#141a26;--bdr:#222c3e;--txt:#e8eef8;--mut:#8b9bb4;--acc:#3b82f6;--ok:#10b981;--warn:#f59e0b;--err:#ef4444;--hd:#101521;--bar:#1f293b;}"
    "body.oled{--bg:#000000;--card:#090b10;--bdr:#1a202c;--hd:#05070a;--bar:#141923;}"
    "body.light{--bg:#f1f5f9;--card:#ffffff;--bdr:#cbd5e1;--txt:#0f172a;--mut:#64748b;--hd:#e2e8f0;--bar:#e2e8f0;}"
    "*{box-sizing:border-box;margin:0;padding:0;-webkit-tap-highlight-color:transparent}"
    "body{background:var(--bg);color:var(--txt);font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;padding:12px;padding-bottom:36px;max-width:1120px;margin:0 auto;transition:background .2s,color .2s}"
    ".hdr{display:flex;align-items:center;justify-content:space-between;margin-bottom:10px;gap:8px;flex-wrap:wrap}"
    ".brand{display:flex;align-items:center;gap:10px}"
    ".dot{width:10px;height:10px;border-radius:50%;background:var(--ok);box-shadow:0 0 10px var(--ok);animation:p 1.8s infinite}"
    ".dot.off{background:var(--err);box-shadow:0 0 10px var(--err);animation:none}"
    ".dot.pau{background:var(--warn);box-shadow:0 0 10px var(--warn);animation:none}"
    "@keyframes p{0%,100%{opacity:1;transform:scale(1)}50%{opacity:.45;transform:scale(.85)}}"
    "h1{font-size:18px;font-weight:700;letter-spacing:-.2px;display:flex;align-items:center;gap:8px}.sub{font-size:12px;color:var(--mut)}"
    ".hpill{font-size:11px;font-weight:800;padding:2px 8px;border-radius:99px;background:rgba(16,185,129,.16);color:#10b981;border:1px solid rgba(16,185,129,.35)}"
    ".acts{display:flex;gap:5px;flex-wrap:wrap}"
    ".btn{background:var(--card);color:var(--txt);border:1px solid var(--bdr);border-radius:10px;padding:6px 10px;font-size:11px;font-weight:600;cursor:pointer;transition:.15s}"
    ".btn:active{transform:scale(.96)}.btn.on{border-color:var(--acc);color:var(--acc);background:rgba(59,130,246,.14)}"
    ".tabs{display:flex;gap:6px;margin-bottom:12px;background:var(--hd);padding:4px;border-radius:12px;border:1px solid var(--bdr)}"
    ".tab{flex:1;text-align:center;padding:8px 10px;border-radius:9px;font-size:13px;font-weight:700;color:var(--mut);cursor:pointer;border:none;background:transparent;transition:.15s}"
    ".tab.act{background:var(--acc);color:#fff}"
    ".view{display:none}.view.act{display:block}"
    ".alert{display:none;background:rgba(239,68,68,.15);border:1px solid rgba(239,68,68,.5);color:#f87171;padding:10px 14px;border-radius:12px;margin-bottom:12px;font-size:13px;font-weight:600}"
    ".strip{display:none;gap:8px;flex-wrap:wrap;margin-bottom:12px}"
    ".chip{background:var(--card);border:1px solid var(--bdr);border-radius:10px;padding:6px 11px;font-size:12px;font-weight:600;display:inline-flex;align-items:center;gap:6px}"
    ".grid{display:grid;grid-template-columns:repeat(2,1fr);gap:10px;margin-bottom:14px}"
    "@media(min-width:680px){.grid{grid-template-columns:repeat(3,1fr)}}"
    ".card{background:var(--card);border:1px solid var(--bdr);border-radius:14px;padding:12px;position:relative;overflow:hidden}"
    ".lbl{font-size:11px;color:var(--mut);text-transform:uppercase;letter-spacing:.6px;display:flex;justify-content:space-between}"
    ".val{font-size:24px;font-weight:700;margin:4px 0 6px;letter-spacing:-.5px}"
    ".subv{font-size:11px;color:var(--mut);margin-bottom:6px}"
    ".bar{height:5px;background:var(--bar);border-radius:4px;overflow:hidden}"
    ".fill{height:100%;border-radius:4px;transition:width .4s ease}"
    "canvas.sp{width:100%;height:34px;display:block;margin-top:6px}"
    ".sec{font-size:12px;font-weight:700;color:var(--mut);text-transform:uppercase;letter-spacing:.6px;margin:14px 0 8px;display:flex;align-items:center;justify-content:space-between;gap:8px;flex-wrap:wrap}"
    ".disks{display:flex;gap:8px;overflow-x:auto;padding-bottom:4px;margin-bottom:10px}"
    ".dk{min-width:190px;background:var(--card);border:1px solid var(--bdr);border-radius:12px;padding:10px;font-size:12px}"
    ".dk b{display:block;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;margin-bottom:4px}"
    ".tbl{background:var(--card);border:1px solid var(--bdr);border-radius:14px;overflow:hidden}"
    ".row{display:grid;grid-template-columns:1fr 52px 58px 54px 48px;align-items:center;padding:9px 12px;border-bottom:1px solid var(--bdr);font-size:12px;gap:6px}"
    ".row.cx{grid-template-columns:1.2fr 1.4fr 48px 92px}"
    ".row.lan{grid-template-columns:1fr 1.1fr 64px}"
    ".row.al{grid-template-columns:64px 70px 1fr 74px}"
    ".row.hd{font-size:11px;color:var(--mut);font-weight:700;text-transform:uppercase;background:var(--hd)}"
    ".row:last-child{border-bottom:none}"
    ".pn{white-space:nowrap;overflow:hidden;text-overflow:ellipsis;font-weight:600}"
    ".pid{font-size:10px;color:var(--mut);display:block}"
    ".kill{background:rgba(239,68,68,.14);color:#f87171;border:1px solid rgba(239,68,68,.35);border-radius:8px;padding:4px 7px;font-size:11px;font-weight:700;cursor:pointer}"
    ".fw{background:rgba(245,158,11,.15);color:#f59e0b;border:1px solid rgba(245,158,11,.35);border-radius:8px;padding:4px 7px;font-size:11px;font-weight:700;cursor:pointer;margin-right:4px}"
    ".fw.blk{background:rgba(16,185,129,.15);color:#10b981;border-color:rgba(16,185,129,.4)}"
    ".mapwrap{position:relative;background:#080e1a;border:1px solid var(--bdr);border-radius:14px;overflow:hidden;margin-bottom:10px;touch-action:none}"
    "#gmap{width:100%;height:340px;display:block;cursor:grab}@media(min-width:700px){#gmap{height:440px}}"
    ".mbar{display:flex;gap:6px;flex-wrap:wrap;margin-bottom:10px;align-items:center}"
    ".pill{display:inline-flex;align-items:center;gap:6px;background:var(--card);border:1px solid var(--bdr);border-radius:20px;padding:4px 10px;font-size:11px;cursor:pointer}"
    ".pill.act{border-color:var(--acc);background:rgba(59,130,246,.16);color:var(--acc)}"
    ".inp{background:var(--card);color:var(--txt);border:1px solid var(--bdr);border-radius:10px;padding:7px 10px;font-size:12px;flex:1;min-width:140px;outline:none}"
    ".inp:focus{border-color:var(--acc)}"
    ".kpis{display:grid;grid-template-columns:repeat(2,1fr);gap:8px;margin-bottom:12px}@media(min-width:640px){.kpis{grid-template-columns:repeat(4,1fr)}}"
    ".kpi{background:var(--card);border:1px solid var(--bdr);border-radius:12px;padding:10px}.kpi .kv{font-size:18px;font-weight:700;margin-top:2px}"
    ".selcard{display:none;background:var(--card);border:1px solid var(--acc);border-radius:14px;padding:12px;margin-bottom:12px;font-size:12px}"
    ".badge{display:inline-block;padding:2px 6px;border-radius:6px;font-size:10px;font-weight:700;margin-left:3px}"
    ".b-risk{background:rgba(239,68,68,.2);color:#f87171}.b-ok{background:rgba(16,185,129,.2);color:#10b981}.b-new{background:rgba(245,158,11,.2);color:#f59e0b}.b-info{background:rgba(59,130,246,.2);color:#60a5fa}"
    ".toast{position:fixed;bottom:16px;left:50%;transform:translateX(-50%);background:#1e293b;color:#fff;border:1px solid #334155;padding:9px 16px;border-radius:10px;font-size:12px;display:none;z-index:99}"
    ".gate{position:fixed;inset:0;background:rgba(6,10,18,.92);display:none;align-items:center;justify-content:center;z-index:120;padding:16px}"
    ".gate.show{display:flex}.gcard{background:var(--card);border:1px solid var(--bdr);border-radius:16px;padding:22px;width:100%;max-width:340px;text-align:center}"
    ".gcard h2{font-size:18px;margin-bottom:6px}.gcard p{font-size:12px;color:var(--mut);margin-bottom:14px}"
    ".gcard input{width:100%;text-align:center;letter-spacing:4px;font-size:16px;font-weight:700;text-transform:uppercase;margin-bottom:12px}"
    "</style></head><body>";

static const char kRemoteHtmlPart2[] =
    "<div id='pinGate' class='gate'><div class='gcard'><h2>EXOCET Remote PIN</h2><p>Enter the 8-character PIN shown in EXOCET</p>"
    "<input id='pinInp' class='inp' maxlength='16' placeholder='PIN' onkeydown=\"if(event.key==='Enter')submitPin()\">"
    "<button class='btn on' style='width:100%;padding:9px' onclick='submitPin()'>Connect</button></div></div>"
    "<div class='hdr'><div class='brand'><div id='dot' class='dot'></div><div><h1><span id='host'>EXOCET Live</span><span id='hPill' class='hpill'>--</span></h1><div class='sub' id='up'>Connecting...</div></div></div>"
    "<div class='acts'>"
    "<button id='bPause' class='btn' onclick='togPause()'>Live</button>"
    "<button id='bWake' class='btn' onclick='togWake()'>Awake</button>"
    "<button class='btn' onclick='togFs()'>FS</button>"
    "<button id='bThm' class='btn' onclick='cycTheme()'>Dark</button>"
    "<button id='bOv' class='btn' onclick=\"act('overlay')\">Overlay</button>"
    "<button class='btn' onclick=\"act('voice')\">Speak</button>"
    "</div></div>"
    "<div class='tabs'><button id='tOv' class='tab act' onclick=\"swTab('ov')\">Overview</button><button id='tMp' class='tab' onclick=\"swTab('mp')\">Geo-Map</button><button id='tNt' class='tab' onclick=\"swTab('nt')\">Network</button></div>"
    "<div id='alrt' class='alert'>SYSTEM ALERT ACTIVE - Threshold exceeded</div>"
    "<div id='v-ov' class='view act'>"
    "<div id='extraStrip' class='strip'></div>"
    "<div class='grid'>"
    "<div class='card'><div class='lbl'><span>CPU</span><span id='cFreq'></span></div><div class='val' id='vCpu'>--%</div><div class='bar'><div id='bCpu' class='fill' style='background:#3b82f6;width:0'></div></div><canvas id='sCpu' class='sp' width='160' height='34'></canvas></div>"
    "<div class='card'><div class='lbl'><span>Memory</span><span>RAM</span></div><div class='val' id='vRam'>--%</div><div class='bar'><div id='bRam' class='fill' style='background:#a78bfa;width:0'></div></div><canvas id='sRam' class='sp' width='160' height='34'></canvas></div>"
    "<div class='card'><div class='lbl'><span>GPU 3D</span><span id='vVram'></span></div><div class='val' id='vGpu'>--%</div><div class='bar'><div id='bGpu' class='fill' style='background:#c084fc;width:0'></div></div><canvas id='sGpu' class='sp' width='160' height='34'></canvas></div>"
    "<div class='card'><div class='lbl'><span>Temp</span><span>Max</span></div><div class='val' id='vTmp'>--&deg;C</div><div class='bar'><div id='bTmp' class='fill' style='background:#f59e0b;width:0'></div></div><canvas id='sTmp' class='sp' width='160' height='34'></canvas></div>"
    "<div class='card'><div class='lbl'><span>Disk I/O</span><span>R / W</span></div><div class='val' id='vDsk'>0.0</div><div class='subv' id='sDsk'>R 0.0 / W 0.0 MB/s</div><canvas id='cDsk' class='sp' width='160' height='34'></canvas></div>"
    "<div class='card'><div class='lbl'><span>Network</span><span id='vPng'>-- ms</span></div><div class='val' id='vNet'>0.0</div><div class='subv' id='sNet'>D 0.0 / U 0.0 MB/s</div><canvas id='cNet' class='sp' width='160' height='34'></canvas></div>"
    "</div>"
    "<div id='dkSec' style='display:none'><div class='sec'>Storage Health (NVMe / S.M.A.R.T.)</div><div id='disks' class='disks'></div></div>"
    "<div id='alSec' style='display:none'><div class='sec'>Recent Alerts</div><div class='tbl'><div class='row al hd'><div>Time</div><div>Metric</div><div>Culprit</div><div>Value</div></div><div id='alRows'></div></div></div>"
    "<div class='sec'><span>Top Processes</span><div style='display:flex;gap:4px'><button id='psCpu' class='btn on' onclick=\"setPSort('cpu')\">CPU</button><button id='psRam' class='btn' onclick=\"setPSort('ram')\">RAM</button><button id='psNet' class='btn' onclick=\"setPSort('net')\">Net</button></div></div>"
    "<div class='mbar'><input id='pQ' class='inp' placeholder='Filter processes by name or PID...' oninput='renderProcs()'></div>"
    "<div class='tbl'><div class='row hd'><div>Process</div><div>CPU</div><div>RAM</div><div>Net</div><div>Action</div></div><div id='procs'></div></div>"
    "</div>"
    "<div id='v-mp' class='view'>"
    "<div class='mbar'>"
    "<button class='btn' onclick='mZoom(1.35)'>+</button><button class='btn' onclick='mZoom(0.74)'>-</button>"
    "<button class='btn' onclick='mFit()'>Fit</button><button class='btn' onclick='mReset()'>1:1</button>"
    "<button id='mLb' class='btn' onclick='mTog(\"lbl\")'>Labels</button>"
    "<button id='mHt' class='btn' onclick='mTog(\"heat\")'>Heat</button>"
    "<button id='mRg' class='btn on' onclick='mTog(\"rings\")'>Rings</button>"
    "<span id='mStat' class='sub' style='margin-left:auto'>Loading map...</span>"
    "</div>"
    "<div class='mapwrap'><canvas id='gmap'></canvas></div>"
    "<div id='mSel' class='selcard'></div>"
    "<div id='mCtrs' class='mbar'></div>"
    "</div>"
    "<div id='v-nt' class='view'>"
    "<div class='kpis'>"
    "<div class='kpi'><div class='lbl'>Wi-Fi / Link</div><div class='kv' id='nWifi'>--</div></div>"
    "<div class='kpi'><div class='lbl'>Throughput</div><div class='kv' id='nThr'>0.0 MB/s</div></div>"
    "<div class='kpi'><div class='lbl'>Connections</div><div class='kv' id='nCnt'>0</div></div>"
    "<div class='kpi'><div class='lbl'>High-Risk / Blk</div><div class='kv' id='nRsk'>0 / 0</div></div>"
    "</div>"
    "<div class='mbar'><input id='cxQ' class='inp' placeholder='Filter process, IP or port...' oninput='renderNet()'><button id='bRsk' class='btn' onclick='rskOnly=!rskOnly;this.classList.toggle(\"on\",rskOnly);renderNet()'>High-Risk</button><button class='btn' onclick='fetchNet()'>Refresh</button></div>"
    "<div class='tbl'><div class='row cx hd'><div>Process</div><div>Remote</div><div>Proto</div><div>Action</div></div><div id='cxRows'></div></div>"
    "<div class='sec'><span>Local Network (LAN ARP Devices)</span><button class='btn' onclick=\"act('lanscan')\">Scan LAN</button></div>"
    "<div class='tbl'><div class='row lan hd'><div>Device / IP</div><div>MAC / Vendor</div><div>Status</div></div><div id='lanRows'></div></div>"
    "</div>"
    "<div id='toast' class='toast'></div>";

static const char kRemoteHtmlPart3[] =
    "<script>"
    "let PIN='';(function(){const q=new URLSearchParams(location.search).get('pin');if(q){PIN=q.trim();sessionStorage.setItem('wm_pin',PIN);try{history.replaceState(null,'','/');}catch(_){}}else{PIN=sessionStorage.getItem('wm_pin')||'';}})();"
    "const H={cpu:[],ram:[],gpu:[],tmp:[],dsk:[],net:[]};const MAX=40;"
    "let curTab='ov',netData=null,mapPolys=null,rskOnly=false,fltCc='',paused=false,pSort='cpu',lastProcs=[],lastAlertN=-1,wakeLock=null,es=null;"
    "const THMS=['dark','oled','light'];let thmIdx=Math.max(0,THMS.indexOf(localStorage.getItem('wm_thm')||'dark'));"
    "function applyTheme(){const t=THMS[thmIdx];document.body.className=t==='dark'?'':t;document.getElementById('bThm').textContent=t==='oled'?'OLED':t==='light'?'Light':'Dark';document.querySelector('meta[name=theme-color]').content=t==='oled'?'#000000':t==='light'?'#f1f5f9':'#0b0f17';localStorage.setItem('wm_thm',t);}"
    "function cycTheme(){thmIdx=(thmIdx+1)%THMS.length;applyTheme();}applyTheme();"
    "function showGate(){document.getElementById('pinGate').classList.add('show');setTimeout(()=>document.getElementById('pinInp').focus(),50);}"
    "function submitPin(){const v=(document.getElementById('pinInp').value||'').trim().toUpperCase();if(!v)return;PIN=v;sessionStorage.setItem('wm_pin',PIN);document.getElementById('pinGate').classList.remove('show');startLive();}"
    "function togPause(){paused=!paused;const b=document.getElementById('bPause');b.textContent=paused?'Paused':'Live';b.classList.toggle('on',paused);if(paused)document.getElementById('dot').className='dot pau';}"
    "async function togWake(){const b=document.getElementById('bWake');if(wakeLock){try{await wakeLock.release();}catch(_){}wakeLock=null;b.classList.remove('on');toast('Screen Wake Lock off');return;}if(!('wakeLock' in navigator)){toast('Wake Lock not supported in this browser');return;}try{wakeLock=await navigator.wakeLock.request('screen');b.classList.add('on');toast('Screen will stay awake');wakeLock.addEventListener('release',()=>{wakeLock=null;b.classList.remove('on');});}catch(_){toast('Wake Lock requires HTTPS or localhost');}}"
    "function togFs(){if(!document.fullscreenElement)document.documentElement.requestFullscreen?.().catch(()=>{});else document.exitFullscreen?.();}"
    "const M={z:1,cx:0,cy:12,lbl:false,heat:false,rings:true,sel:null,drag:false,dx:0,dy:0,scx:0,scy:12,ph:0};"
    "function esc(s){return String(s||'').replace(/[&<>\"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[c]));}"
    "function swTab(t){curTab=t;['ov','mp','nt'].forEach(k=>{document.getElementById('v-'+k).classList.toggle('act',k===t);document.getElementById('t'+(k=='ov'?'Ov':k=='mp'?'Mp':'Nt')).classList.toggle('act',k===t);});if(t!=='ov'){fetchNet();if(t==='mp'){ensureMapGeo();resizeMap();}}}"
    "function push(k,v){H[k].push(v);if(H[k].length>MAX)H[k].shift();}"
    "function spark(id,arr,col,mx){const c=document.getElementById(id);if(!c||arr.length<2)return;const g=c.getContext('2d'),w=c.width,h=c.height;g.clearRect(0,0,w,h);let top=mx||Math.max(1,...arr);g.beginPath();arr.forEach((v,i)=>{const x=i*(w/(MAX-1)),y=h-Math.min(1,Math.max(0,v/top))*(h-4)-2;i?g.lineTo(x,y):g.moveTo(x,y)});g.strokeStyle=col;g.lineWidth=2;g.stroke();g.lineTo((arr.length-1)*(w/(MAX-1)),h);g.lineTo(0,h);g.closePath();g.fillStyle=col+'24';g.fill();}"
    "function toast(m){const t=document.getElementById('toast');t.textContent=m;t.style.display='block';clearTimeout(window._tt);window._tt=setTimeout(()=>t.style.display='none',2400);}"
    "function fmtUp(s){const h=Math.floor(s/3600),m=Math.floor((s%3600)/60);return 'Up '+h+'h '+m+'m';}"
    "function setPSort(k){pSort=k;['cpu','ram','net'].forEach(x=>document.getElementById('ps'+(x=='cpu'?'Cpu':x=='ram'?'Ram':'Net')).classList.toggle('on',x===k));renderProcs();}"
    "function renderProcs(){const q=(document.getElementById('pQ').value||'').toLowerCase();"
    "let arr=lastProcs.filter(p=>!q||(p.name+' '+p.pid).toLowerCase().includes(q));"
    "arr.sort((a,b)=>(b[pSort]||0)-(a[pSort]||0));"
    "document.getElementById('procs').innerHTML=arr.length?arr.map(p=>`<div class='row'><div class='pn'>${esc(p.name)}<span class='pid'>PID ${p.pid}</span></div><div>${p.cpu.toFixed(1)}%</div><div>${p.ram}M</div><div>${p.net>=1?p.net.toFixed(0)+'K':'-'}</div><div><button class='kill' onclick='killP(${p.pid},\"${esc(p.name)}\")'>Kill</button></div></div>`).join(''):'<div class=\"row\"><div class=\"sub\">No matching processes</div></div>';}"
    "function render(d){if(paused)return;"
    "document.getElementById('dot').className='dot';"
    "document.getElementById('host').textContent=d.host||'EXOCET Live';"
    "if(typeof d.health==='number'){const hp=document.getElementById('hPill');hp.textContent=(d.grade||'')+' '+d.health;const hc=d.health>=80?'#10b981':d.health>=60?'#f59e0b':'#ef4444';hp.style.color=hc;hp.style.borderColor=hc+'66';hp.style.background=hc+'22';}"
    "document.getElementById('up').textContent=fmtUp(d.uptime||0)+' \u2022 Live 1Hz';"
    "document.getElementById('alrt').style.display=d.alert?'block':'none';"
    "if(lastAlertN>=0&&(d.alertN||0)>lastAlertN){navigator.vibrate?.([120,60,120]);toast('New EXOCET system alert!');}lastAlertN=d.alertN||0;"
    "document.getElementById('bOv').className='btn'+(d.overlay?' on':'');"
    "let stHtml='';if(d.fps>=0)stHtml+=`<span class='chip' style='border-color:#a855f7'>FPS <b>${d.fps.toFixed(0)}</b> <span class='sub'>1% ${d.fps1>=0?d.fps1.toFixed(0):'-'}</span></span>`;"
    "if(d.bat>=0)stHtml+=`<span class='chip'>Battery <b>${d.bat}%</b> <span class='sub'>${d.watts>0?d.watts.toFixed(1)+'W ':''}${d.ac?'AC':'DC'}</span></span>`;"
    "const esEl=document.getElementById('extraStrip');esEl.style.display=stHtml?'flex':'none';esEl.innerHTML=stHtml;"
    "document.getElementById('vCpu').textContent=d.cpu.toFixed(1)+'%';document.getElementById('cFreq').textContent=d.cpuFreq>0?(d.cpuFreq/1000).toFixed(2)+' GHz':'';document.getElementById('bCpu').style.width=Math.min(100,d.cpu)+'%';"
    "document.getElementById('vRam').textContent=d.ram.toFixed(0)+'%';document.getElementById('bRam').style.width=Math.min(100,d.ram)+'%';"
    "document.getElementById('vGpu').textContent=d.gpu.toFixed(1)+'%';document.getElementById('vVram').textContent=d.vramTotal>0?(d.vramUsed/1024).toFixed(1)+'/'+(d.vramTotal/1024).toFixed(1)+' GB':'';document.getElementById('bGpu').style.width=Math.min(100,d.gpu)+'%';"
    "document.getElementById('vTmp').textContent=d.temp>0?d.temp.toFixed(0)+'\u00b0C':'N/A';document.getElementById('bTmp').style.width=Math.min(100,Math.max(0,d.temp))+'%';"
    "const dTot=d.diskR+d.diskW;document.getElementById('vDsk').textContent=dTot.toFixed(1)+' MB/s';document.getElementById('sDsk').textContent='R '+d.diskR.toFixed(1)+' / W '+d.diskW.toFixed(1)+' MB/s';"
    "const nTot=d.netD+d.netU;document.getElementById('vNet').textContent=nTot.toFixed(2)+' MB/s';document.getElementById('sNet').textContent='D '+d.netD.toFixed(2)+' / U '+d.netU.toFixed(2)+' MB/s';"
    "document.getElementById('vPng').textContent=d.ping>=0?d.ping.toFixed(0)+' ms':'-- ms';"
    "push('cpu',d.cpu);push('ram',d.ram);push('gpu',d.gpu);push('tmp',d.temp>0?d.temp:0);push('dsk',dTot);push('net',nTot);"
    "spark('sCpu',H.cpu,'#3b82f6',100);spark('sRam',H.ram,'#a78bfa',100);spark('sGpu',H.gpu,'#c084fc',100);spark('sTmp',H.tmp,'#f59e0b',100);spark('cDsk',H.dsk,'#38bdf8',0);spark('cNet',H.net,'#34d399',0);"
    "if(d.disks&&d.disks.length){document.getElementById('dkSec').style.display='block';document.getElementById('disks').innerHTML=d.disks.map(k=>`<div class='dk'><b>${esc(k.model)}</b><span style='color:${k.status==2?'#ef4444':k.status==1?'#f59e0b':'#10b981'}'>${esc(k.bus)} \u2022 ${k.health>=0?k.health+'%':'OK'}</span> \u2022 ${k.temp>=0?k.temp+'\u00b0C':'--'}</div>`).join('');}"
    "if(d.alerts&&d.alerts.length){document.getElementById('alSec').style.display='block';document.getElementById('alRows').innerHTML=d.alerts.map(a=>`<div class='row al'><div>${esc(a.t)}</div><div><span class='badge b-risk'>${esc(a.res)}</span></div><div class='pn'>${esc(a.proc||'-')}</div><div>${a.val.toFixed(0)} / ${a.lim.toFixed(0)}</div></div>`).join('');}"
    "if(d.procs){lastProcs=d.procs;renderProcs();}"
    "}"
    "async function apiPost(url){if(!PIN){showGate();return null;}const r=await fetch(url,{method:'POST',headers:{'X-Exocet-Pin':PIN}});if(r.status===401){showGate();return null;}const j=await r.json();toast(j.msg||'Done');return j;}"
    "async function act(cmd){await apiPost('/api/action?cmd='+encodeURIComponent(cmd));if(cmd==='lanscan')setTimeout(fetchNet,2500);}"
    "async function killP(pid,nm){if(!confirm('Terminate '+nm+' (PID '+pid+')?'))return;await apiPost('/api/kill?pid='+pid);setTimeout(fetchNet,800);}"
    "async function fwBlk(pid,nm){await apiPost('/api/firewall?pid='+pid+'&proc='+encodeURIComponent(nm));setTimeout(fetchNet,1500);}"
    "async function fwIp(ip){await apiPost('/api/fwip?ip='+encodeURIComponent(ip));setTimeout(fetchNet,1500);}"
    "async function pingIp(ip){await apiPost('/api/ping?ip='+encodeURIComponent(ip));setTimeout(fetchNet,1200);}"
    "async function fetchNet(){if(!PIN)return;try{const r=await fetch('/api/network',{headers:{'X-Exocet-Pin':PIN}});if(r.status===401){showGate();return;}if(!r.ok)return;netData=await r.json();renderNet();renderMapMeta();}catch(_){}}"
    "async function ensureMapGeo(){if(mapPolys||!PIN)return;try{const r=await fetch('/api/mapgeo',{headers:{'X-Exocet-Pin':PIN}});if(r.ok)mapPolys=await r.json();}catch(_){}}"
    "function renderNet(){if(!netData)return;const w=netData.wifi||{},st=netData.stats||{};"
    "document.getElementById('nWifi').textContent=w.on?(w.ssid+' ('+w.sig+'%)'):(w.ping>=0?'Wired '+w.ping.toFixed(0)+'ms':'Wired');"
    "document.getElementById('nThr').textContent=((st.netD||0)+(st.netU||0)).toFixed(2)+' MB/s';"
    "document.getElementById('nCnt').textContent=(st.estab||0)+' / '+(st.total||0);"
    "document.getElementById('nRsk').textContent=(st.risk||0)+' / '+(st.blocked||0);"
    "const q=(document.getElementById('cxQ').value||'').toLowerCase();"
    "const cs=(netData.conns||[]).filter(c=>(!rskOnly||c.risk)&&(!q||(c.proc+' '+c.rem+' '+c.proto).toLowerCase().includes(q)));"
    "document.getElementById('cxRows').innerHTML=cs.length?cs.map(c=>`<div class='row cx'><div class='pn'>${esc(c.proc)}<span class='pid'>PID ${c.pid}${c.risk?' <span class=\"badge b-risk\">RISK</span>':''}</span></div><div class='pn'>${esc(c.rem)}</div><div>${esc(c.proto)}</div><div><button class='fw${c.blk?' blk':''}' onclick='fwBlk(${c.pid},\"${esc(c.proc)}\")'>${c.blk?'Unblk':'FW'}</button><button class='kill' onclick='killP(${c.pid},\"${esc(c.proc)}\")'>X</button></div></div>`).join(''):'<div class=\"row\"><div class=\"sub\">No matching connections</div></div>';"
    "const ls=netData.lan||[];"
    "document.getElementById('lanRows').innerHTML=ls.length?ls.map(d=>`<div class='row lan'><div class='pn'>${esc(d.host||d.ip)}<span class='pid'>${esc(d.ip)}</span></div><div class='pn'>${esc(d.vendor||'-')}<span class='pid'>${esc(d.mac)}</span></div><div><span class='badge ${d.st==='NOVO'?'b-new':'b-ok'}'>${esc(d.st)}</span></div></div>`).join(''):'<div class=\"row\"><div class=\"sub\">Click Scan LAN to discover devices</div></div>';"
    "}"
    "function mClamp(){M.z=Math.max(1,Math.min(12,M.z));const hl=180/M.z,ha=70/M.z;M.cx=Math.max(-180+hl,Math.min(180-hl,M.cx));M.cy=Math.max(-58+ha,Math.min(82-ha,M.cy));}"
    "function mZoom(f){M.z*=f;mClamp();}"
    "function mReset(){M.z=1;M.cx=0;M.cy=12;fltCc='';renderMapMeta();}"
    "function mFit(){if(!netData||!netData.nodes||!netData.nodes.length){mReset();return;}let x0=netData.home.lon,x1=x0,y0=netData.home.lat,y1=y0;netData.nodes.forEach(n=>{x0=Math.min(x0,n.lon);x1=Math.max(x1,n.lon);y0=Math.min(y0,n.lat);y1=Math.max(y1,n.lat);});M.cx=(x0+x1)/2;M.cy=(y0+y1)/2;M.z=Math.min(5,Math.max(1,Math.min(360/Math.max(30,(x1-x0)*1.35),140/Math.max(20,(y1-y0)*1.45))));mClamp();}"
    "function mTog(k){M[k]=!M[k];document.getElementById(k==='lbl'?'mLb':k==='heat'?'mHt':'mRg').classList.toggle('on',M[k]);}"
    "function mProj(lon,lat,w,h){const hl=180/M.z,ha=70/M.z;return[((lon-(M.cx-hl))/(2*hl))*w,(((M.cy+ha)-lat)/(2*ha))*h];}"
    "function renderMapMeta(){if(!netData)return;const ns=netData.nodes||[],cm={};ns.forEach(n=>{if(n.cc)cm[n.cc]=(cm[n.cc]||0)+n.conns;});const top=Object.entries(cm).sort((a,b)=>b[1]-a[1]).slice(0,8);"
    "document.getElementById('mStat').textContent=ns.length+' endpoints \u2022 '+Object.keys(cm).length+' countries \u2022 '+M.z.toFixed(1)+'x';"
    "document.getElementById('mCtrs').innerHTML=(fltCc?`<span class='pill act' onclick='fltCc=\"\";renderMapMeta()'>${esc(fltCc)} \u00d7</span>`:'')+top.map(([cc,cnt])=>`<span class='pill${fltCc===cc?' act':''}' onclick='fltCc=(fltCc===\"${cc}\"?\"\":\"${cc}\");renderMapMeta()'><b>${esc(cc)}</b> ${cnt}</span>`).join('');"
    "const box=document.getElementById('mSel');if(M.sel){const cur=ns.find(n=>n.ip===M.sel.ip&&n.proc===M.sel.proc)||M.sel;M.sel=cur;box.style.display='block';"
    "const bdg=(cur.ipBlocked?'<span class=\"badge b-new\">IP BLK</span>':'')+(cur.proxy?'<span class=\"badge b-risk\">PROXY/VPN</span>':'')+(cur.hosting?'<span class=\"badge b-info\">HOSTING</span>':'');"
    "box.innerHTML=`<div style='display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap'><div><b>${esc(cur.proc)}</b> (PID ${cur.pid}) &rarr; <b>${esc(cur.city||'?')}, ${esc(cur.country)} (${esc(cur.cc)})</b>${bdg}<div class='sub'>${esc(cur.ip)}${esc(cur.ports)} \u2022 ${esc(cur.asn||cur.isp)} \u2022 ${cur.dist} km \u2022 ${cur.rtt>=0?cur.rtt+' ms':(cur.rtt==-2?'pinging...':'-')} \u2022 ${cur.kbps.toFixed(1)} KB/s</div></div><div><button class='btn' onclick='pingIp(\"${esc(cur.ip)}\")'>Ping</button> <button class='fw${cur.blocked?' blk':''}' onclick='fwBlk(${cur.pid},\"${esc(cur.proc)}\")'>${cur.blocked?'Unblk App':'Block App'}</button><button class='fw${cur.ipBlocked?' blk':''}' onclick='fwIp(\"${esc(cur.ip)}\")'>${cur.ipBlocked?'Unblk IP':'Block IP'}</button><button class='kill' onclick='killP(${cur.pid},\"${esc(cur.proc)}\")'>Kill</button> <button class='btn' onclick='M.sel=null;renderMapMeta()'>\u00d7</button></div></div>`;}else box.style.display='none';}"
    "function resizeMap(){const c=document.getElementById('gmap');if(!c)return;const r=c.getBoundingClientRect();if(r.width>10){c.width=r.width*(devicePixelRatio||1);c.height=r.height*(devicePixelRatio||1);}}"
    "function drawMap(){requestAnimationFrame(drawMap);if(curTab!=='mp')return;const c=document.getElementById('gmap');if(!c||!c.width)return;const g=c.getContext('2d'),w=c.width,h=c.height,dpr=devicePixelRatio||1;M.ph=(M.ph+0.015)%1000;"
    "const gr=g.createLinearGradient(0,0,0,h);gr.addColorStop(0,'#070d18');gr.addColorStop(.5,'#0c1626');gr.addColorStop(1,'#070d18');g.fillStyle=gr;g.fillRect(0,0,w,h);"
    "g.strokeStyle='rgba(56,90,136,.18)';g.lineWidth=1;"
    "for(let lo=-150;lo<=150;lo+=30){const[x]=mProj(lo,0,w,h);g.beginPath();g.moveTo(x,0);g.lineTo(x,h);g.stroke();}"
    "for(let la=-30;la<=60;la+=30){const[,y]=mProj(0,la,w,h);g.beginPath();g.moveTo(0,y);g.lineTo(w,y);g.stroke();}"
    "if(mapPolys){g.fillStyle='#19263a';g.strokeStyle='#344f72';g.lineWidth=1*dpr;mapPolys.forEach(pl=>{if(pl.length<6)return;g.beginPath();for(let i=0;i<pl.length;i+=2){const[x,y]=mProj(pl[i]/10,pl[i+1]/10,w,h);i?g.lineTo(x,y):g.moveTo(x,y);}g.closePath();g.fill();g.stroke();});}"
    "if(!netData||!netData.home)return;const[hx,hy]=mProj(netData.home.lon,netData.home.lat,w,h);"
    "if(M.rings){g.strokeStyle='rgba(16,185,129,.22)';g.setLineDash([4*dpr,4*dpr]);[1000,3000,6000].forEach(km=>{const dLat=km/111,dLon=dLat/Math.max(.3,Math.cos(netData.home.lat*Math.PI/180));const[rx]=mProj(netData.home.lon+dLon,netData.home.lat,w,h),[,ry]=mProj(netData.home.lon,netData.home.lat+dLat,w,h);g.beginPath();g.ellipse(hx,hy,Math.abs(rx-hx),Math.abs(hy-ry),0,0,Math.PI*2);g.stroke();});g.setLineDash([]);}"
    "const ns=(netData.nodes||[]).filter(n=>!fltCc||n.cc===fltCc);"
    "ns.forEach((n,idx)=>{const[nx,ny]=mProj(n.lon,n.lat,w,h);n._x=nx;n._y=ny;const col=(n.blocked||n.ipBlocked)?'#f97316':(n.risk||n.proxy)?'#ef4444':'#38bdf8';"
    "if(M.heat){const rad=(18+n.conns*4)*dpr,hg=g.createRadialGradient(nx,ny,1,nx,ny,rad);hg.addColorStop(0,col+'66');hg.addColorStop(1,col+'00');g.fillStyle=hg;g.beginPath();g.arc(nx,ny,rad,0,Math.PI*2);g.fill();}"
    "const dist=Math.hypot(nx-hx,ny-hy),cx=(hx+nx)/2,cy=(hy+ny)/2-Math.min(140*dpr,Math.max(18*dpr,dist*.24));"
    "const isSel=M.sel&&M.sel.ip===n.ip&&M.sel.proc===n.proc;g.strokeStyle=isSel?col:col+'88';g.lineWidth=(isSel?2.5:1.3)*dpr;g.beginPath();g.moveTo(hx,hy);g.quadraticCurveTo(cx,cy,nx,ny);g.stroke();"
    "const t=(M.ph+idx*.17)%1,u=1-t,px=u*u*hx+2*u*t*cx+t*t*nx,py=u*u*hy+2*u*t*cy+t*t*ny;g.fillStyle='#fff';g.beginPath();g.arc(px,py,(isSel?3.5:2.5)*dpr,0,Math.PI*2);g.fill();"
    "g.fillStyle=col;g.strokeStyle='#fff';g.lineWidth=1.2*dpr;g.beginPath();g.arc(nx,ny,(isSel?6:4)*dpr,0,Math.PI*2);g.fill();g.stroke();"
    "if(M.lbl){g.font=(10*dpr)+'px sans-serif';g.fillStyle='#e8eef8';g.fillText(n.proc+' ('+n.cc+')',nx+7*dpr,ny+3*dpr);}"
    "});"
    "const pr=(6+(M.ph*2%1)*16)*dpr;g.strokeStyle='#10b981';g.lineWidth=1.4*dpr;g.beginPath();g.arc(hx,hy,pr,0,Math.PI*2);g.stroke();g.fillStyle='#10b981';g.beginPath();g.arc(hx,hy,5*dpr,0,Math.PI*2);g.fill();"
    "}"
    "(function(){const c=document.getElementById('gmap');let moved=false;const pts=new Map();let pDist=0;"
    "c.addEventListener('wheel',e=>{e.preventDefault();mZoom(e.deltaY<0?1.25:0.8);renderMapMeta();},{passive:false});"
    "c.addEventListener('pointerdown',e=>{pts.set(e.pointerId,{x:e.clientX,y:e.clientY});c.setPointerCapture(e.pointerId);if(pts.size===1){M.drag=true;moved=false;M.dx=e.clientX;M.dy=e.clientY;M.scx=M.cx;M.scy=M.cy;}else if(pts.size===2){M.drag=false;moved=true;const a=[...pts.values()];pDist=Math.hypot(a[0].x-a[1].x,a[0].y-a[1].y);}});"
    "c.addEventListener('pointermove',e=>{if(!pts.has(e.pointerId))return;pts.set(e.pointerId,{x:e.clientX,y:e.clientY});if(pts.size===2){const a=[...pts.values()],d=Math.hypot(a[0].x-a[1].x,a[0].y-a[1].y);if(pDist>10&&d>10){mZoom(d/pDist);renderMapMeta();}pDist=d;return;}if(!M.drag)return;const r=c.getBoundingClientRect(),ox=e.clientX-M.dx,oy=e.clientY-M.dy;if(ox*ox+oy*oy>25)moved=true;M.cx=M.scx-(ox/r.width)*(360/M.z);M.cy=M.scy+(oy/r.height)*(140/M.z);mClamp();});"
    "c.addEventListener('pointerup',e=>{pts.delete(e.pointerId);if(pts.size<2)pDist=0;if(M.drag){M.drag=false;if(!moved&&netData&&netData.nodes){const r=c.getBoundingClientRect(),dpr=devicePixelRatio||1,mx=(e.clientX-r.left)*dpr,my=(e.clientY-r.top)*dpr;let best=null,bd=24*dpr*24*dpr;netData.nodes.forEach(n=>{const d=(mx-n._x)**2+(my-n._y)**2;if(d<bd){bd=d;best=n;}});M.sel=best;renderMapMeta();}}});"
    "c.addEventListener('pointercancel',e=>{pts.delete(e.pointerId);M.drag=false;pDist=0;});"
    "window.addEventListener('resize',resizeMap);})();"
    "function connect(){if(es){try{es.close();}catch(_){}}if(!PIN){showGate();return;}es=new EventSource('/api/stream?pin='+encodeURIComponent(PIN));es.onmessage=e=>{try{render(JSON.parse(e.data))}catch(_){}};es.onerror=()=>{if(!paused)document.getElementById('dot').className='dot off';document.getElementById('up').textContent='Reconnecting...';es.close();setTimeout(connect,2000);};}"
    "function startLive(){if(!PIN){showGate();return;}fetch('/api/metrics',{headers:{'X-Exocet-Pin':PIN}}).then(r=>{if(r.status===401){showGate();return Promise.reject();}return r.ok?r.json():Promise.reject();}).then(d=>{render(d);connect();}).catch(()=>{});}"
    "startLive();setInterval(()=>{if(curTab!=='ov'&&!paused)fetchNet();},2500);requestAnimationFrame(drawMap);"
    "</script></body></html>";

/* ------------------------------------------------------------------------- */
/* HTTP Helper & Client Worker Thread                                        */
/* ------------------------------------------------------------------------- */
static int RemoteSendAll(SOCKET s, const char *buf, int len)
{
    int sent = 0;
    while (sent < len)
    {
        int r = send(s, buf + sent, len - sent, 0);
        if (r <= 0)
            return 0;
        sent += r;
    }
    return 1;
}

static int RemoteQueryParam(const char *path, const char *key, char *out, size_t outSz)
{
    const char *q = strchr(path, '?');
    size_t klen = strlen(key);
    out[0] = '\0';
    if (!q)
        return 0;
    q++;
    while (*q)
    {
        if (strncmp(q, key, klen) == 0 && q[klen] == '=')
        {
            size_t i = 0;
            q += klen + 1;
            while (*q && *q != '&' && *q != ' ' && i + 1 < outSz)
                out[i++] = *q++;
            out[i] = '\0';
            return 1;
        }
        q = strchr(q, '&');
        if (!q)
            break;
        q++;
    }
    return 0;
}

static int RemoteConstTimeEq(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b), i;
    unsigned char diff = (unsigned char)(la ^ lb);
    size_t m = (la < lb) ? la : lb;
    for (i = 0; i < m; i++)
        diff |= (unsigned char)(a[i] ^ b[i]);
    return (diff == 0 && la > 0);
}

static void RemoteExtractPin(const char *req, const char *path, char *out, size_t outSz)
{
    const char *p;
    out[0] = '\0';
    /* Prefer X-Exocet-Pin HTTP header */
    for (p = req; p && *p; )
    {
        const char *nl = strstr(p, "\r\n");
        if (_strnicmp(p, "X-Exocet-Pin:", 13) == 0)
        {
            const char *v = p + 13;
            size_t i = 0;
            while (*v == ' ' || *v == '\t') v++;
            while (*v && *v != '\r' && *v != '\n' && i + 1 < outSz)
                out[i++] = *v++;
            out[i] = '\0';
            if (out[0])
                return;
        }
        if (!nl || nl == p)
            break;
        p = nl + 2;
    }
    /* Fallback to ?pin= query param (required for EventSource / QR URL) */
    RemoteQueryParam(path, "pin", out, outSz);
}

/* Returns: 1 = authorized, 0 = invalid PIN (401), -1 = rate-limited lockout (429) */
static int RemoteCheckAuth(const char *req, const char *path)
{
    char pin[32];
    ULONGLONG now = GetTickCount64();
    int res;

    RemoteExtractPin(req, path, pin, sizeof(pin));

    RemoteDash_EnsureLock();
    EnterCriticalSection(&g_remLock);
    if (now < g_remLockUntilTick)
    {
        res = -1;
    }
    else if (RemoteConstTimeEq(pin, g_remPin))
    {
        g_remFailCount = 0;
        res = 1;
    }
    else
    {
        g_remFailCount++;
        if (g_remFailCount >= 5)
        {
            g_remLockUntilTick = now + 30000ULL;
            g_remFailCount = 0;
            res = -1;
        }
        else
        {
            res = 0;
        }
    }
    LeaveCriticalSection(&g_remLock);
    return res;
}

static void RemoteSendAuthError(SOCKET cs, int authCode)
{
    const char *resp = (authCode < 0)
        ? "HTTP/1.1 429 Too Many Requests\r\nContent-Type: application/json\r\n"
          "X-Content-Type-Options: nosniff\r\nRetry-After: 30\r\n"
          "Content-Length: 49\r\nConnection: close\r\n\r\n"
          "{\"ok\":false,\"msg\":\"Too many attempts (wait 30s)\"}"
        : "HTTP/1.1 401 Unauthorized\r\nContent-Type: application/json\r\n"
          "X-Content-Type-Options: nosniff\r\n"
          "Content-Length: 34\r\nConnection: close\r\n\r\n"
          "{\"ok\":false,\"msg\":\"Invalid PIN\"}";
    RemoteSendAll(cs, resp, (int)strlen(resp));
}

static DWORD WINAPI RemoteClientThread(LPVOID param)
{
    SOCKET cs = (SOCKET)(uintptr_t)param;
    char req[2048];
    int n;
    DWORD timeout = 5000;

    InterlockedIncrement(&g_remClients);
    if (hRemoteDlg && IsWindow(hRemoteDlg))
        PostMessageA(hRemoteDlg, WM_REMOTE_STATUS_UPD, 0, 0);

    setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    setsockopt(cs, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout, sizeof(timeout));

    n = recv(cs, req, (int)sizeof(req) - 1, 0);
    if (n > 0)
    {
        char method[16] = "", path[512] = "";
        req[n] = '\0';
        sscanf_s(req, "%15s %511s", method, (unsigned)sizeof(method), path, (unsigned)sizeof(path));

        if (strcmp(method, "GET") == 0 && (strcmp(path, "/") == 0 || strncmp(path, "/?", 2) == 0))
        {
            size_t len1 = sizeof(kRemoteHtmlPart1) - 1;
            size_t len2 = sizeof(kRemoteHtmlPart2) - 1;
            size_t len3 = sizeof(kRemoteHtmlPart3) - 1;
            char hdr[320];
            int hlen = snprintf(hdr, sizeof(hdr),
                                "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                                "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n"
                                "Cache-Control: no-store\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                                len1 + len2 + len3);
            if (RemoteSendAll(cs, hdr, hlen) &&
                RemoteSendAll(cs, kRemoteHtmlPart1, (int)len1) &&
                RemoteSendAll(cs, kRemoteHtmlPart2, (int)len2))
                RemoteSendAll(cs, kRemoteHtmlPart3, (int)len3);
        }
        else if (strcmp(method, "GET") == 0 && strncmp(path, "/api/network", 12) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
                RemoteSendAuthError(cs, auth);
            else
            {
                char *snap = (char *)malloc(REMOTE_NET_JSON_MAX);
                if (snap)
                {
                    char hdr[280];
                    int hlen;
                    RemoteDash_EnsureLock();
                    EnterCriticalSection(&g_remLock);
                    strncpy_s(snap, REMOTE_NET_JSON_MAX, g_remNetJson, _TRUNCATE);
                    LeaveCriticalSection(&g_remLock);
                    hlen = snprintf(hdr, sizeof(hdr),
                                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                    "X-Content-Type-Options: nosniff\r\n"
                                    "Cache-Control: no-store\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                                    strlen(snap));
                    if (RemoteSendAll(cs, hdr, hlen))
                        RemoteSendAll(cs, snap, (int)strlen(snap));
                    free(snap);
                }
            }
        }
        else if (strcmp(method, "GET") == 0 && strncmp(path, "/api/mapgeo", 11) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
                RemoteSendAuthError(cs, auth);
            else
            {
                size_t mlen = 0;
                const char *mjson = GeoRadar_GetMapGeoJson(&mlen);
                char hdr[280];
                int hlen = snprintf(hdr, sizeof(hdr),
                                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                    "X-Content-Type-Options: nosniff\r\n"
                                    "Cache-Control: private, max-age=3600\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                                    mlen);
                if (RemoteSendAll(cs, hdr, hlen) && mlen > 0)
                    RemoteSendAll(cs, mjson, (int)mlen);
            }
        }
        else if (strcmp(method, "POST") == 0 && strncmp(path, "/api/ping", 9) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
                RemoteSendAuthError(cs, auth);
            else
            {
                char ip[64] = "", body[160], hdr[280];
                RemoteQueryParam(path, "ip", ip, sizeof(ip));
                if (ip[0])
                {
                    GeoRadar_PingIp(ip);
                    snprintf(body, sizeof(body), "{\"ok\":true,\"msg\":\"Pinging %s...\"}", ip);
                }
                else
                    snprintf(body, sizeof(body), "{\"ok\":false,\"msg\":\"Missing IP\"}");
                {
                    int hlen = snprintf(hdr, sizeof(hdr),
                                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                        "X-Content-Type-Options: nosniff\r\n"
                                        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                                        strlen(body));
                    if (RemoteSendAll(cs, hdr, hlen))
                        RemoteSendAll(cs, body, (int)strlen(body));
                }
            }
        }
        else if (strcmp(method, "POST") == 0 && strncmp(path, "/api/fwip", 9) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
                RemoteSendAuthError(cs, auth);
            else
            {
                char ip[64] = "", body[160], hdr[280];
                RemoteQueryParam(path, "ip", ip, sizeof(ip));
                if (!ip[0])
                {
                    snprintf(body, sizeof(body), "{\"ok\":false,\"msg\":\"Missing IP\"}");
                }
                else
                {
                    RemoteDash_EnsureLock();
                    EnterCriticalSection(&g_remLock);
                    strncpy_s(g_remFwIp, sizeof(g_remFwIp), ip, _TRUNCATE);
                    LeaveCriticalSection(&g_remLock);
                    if (hMainWindow)
                        PostMessageA(hMainWindow, WM_REMOTE_ACTION, REMOTE_ACT_FWIP, 0);
                    snprintf(body, sizeof(body), "{\"ok\":true,\"msg\":\"IP Firewall prompt sent to PC for %s\"}", ip);
                }
                {
                    int hlen = snprintf(hdr, sizeof(hdr),
                                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                        "X-Content-Type-Options: nosniff\r\n"
                                        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                                        strlen(body));
                    if (RemoteSendAll(cs, hdr, hlen))
                        RemoteSendAll(cs, body, (int)strlen(body));
                }
            }
        }
        else if (strcmp(method, "POST") == 0 && strncmp(path, "/api/firewall", 13) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
                RemoteSendAuthError(cs, auth);
            else
            {
                char pidStr[32] = "", proc[64] = "", body[160], hdr[280];
                DWORD pid;
                RemoteQueryParam(path, "pid", pidStr, sizeof(pidStr));
                RemoteQueryParam(path, "proc", proc, sizeof(proc));
                pid = (DWORD)strtoul(pidStr, NULL, 10);
                if (pid <= 4 || !proc[0])
                {
                    snprintf(body, sizeof(body), "{\"ok\":false,\"msg\":\"Protected system process\"}");
                }
                else
                {
                    RemoteDash_EnsureLock();
                    EnterCriticalSection(&g_remLock);
                    strncpy_s(g_remFwProc, sizeof(g_remFwProc), proc, _TRUNCATE);
                    LeaveCriticalSection(&g_remLock);
                    if (hMainWindow)
                        PostMessageA(hMainWindow, WM_REMOTE_ACTION, REMOTE_ACT_FWBLOCK, (LPARAM)pid);
                    snprintf(body, sizeof(body), "{\"ok\":true,\"msg\":\"Firewall prompt sent to PC for %s\"}", proc);
                }
                {
                    int hlen = snprintf(hdr, sizeof(hdr),
                                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                        "X-Content-Type-Options: nosniff\r\n"
                                        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                                        strlen(body));
                    if (RemoteSendAll(cs, hdr, hlen))
                        RemoteSendAll(cs, body, (int)strlen(body));
                }
            }
        }
        else if (strcmp(method, "GET") == 0 && (strncmp(path, "/api/metrics", 12) == 0 || strncmp(path, "/api/v1/metrics", 15) == 0))
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
            {
                RemoteSendAuthError(cs, auth);
            }
            else
            {
                char snap[REMOTE_JSON_MAX];
                char hdr[280];
                int hlen;
                RemoteDash_EnsureLock();
                EnterCriticalSection(&g_remLock);
                strncpy_s(snap, sizeof(snap), g_remJson, _TRUNCATE);
                LeaveCriticalSection(&g_remLock);

                hlen = snprintf(hdr, sizeof(hdr),
                                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                "X-Content-Type-Options: nosniff\r\n"
                                "Cache-Control: no-store\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                                strlen(snap));
                if (RemoteSendAll(cs, hdr, hlen))
                    RemoteSendAll(cs, snap, (int)strlen(snap));
            }
        }
        else if (strcmp(method, "GET") == 0 && (strcmp(path, "/metrics") == 0 || strncmp(path, "/metrics?", 9) == 0))
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
            {
                RemoteSendAuthError(cs, auth);
            }
            else
            {
                char *prom = (char *)malloc(REMOTE_PROM_MAX);
                if (prom)
                {
                    char hdr[280];
                    int hlen;
                    RemoteDash_EnsureLock();
                    EnterCriticalSection(&g_remLock);
                    strncpy_s(prom, REMOTE_PROM_MAX, g_remPromText, _TRUNCATE);
                    LeaveCriticalSection(&g_remLock);
                    hlen = snprintf(hdr, sizeof(hdr),
                                    "HTTP/1.1 200 OK\r\nContent-Type: text/plain; version=0.0.4; charset=utf-8\r\n"
                                    "X-Content-Type-Options: nosniff\r\n"
                                    "Cache-Control: no-store\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                                    strlen(prom));
                    if (RemoteSendAll(cs, hdr, hlen))
                        RemoteSendAll(cs, prom, (int)strlen(prom));
                    free(prom);
                }
            }
        }
        else if (strcmp(method, "GET") == 0 && strncmp(path, "/api/v1/health", 14) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
            {
                RemoteSendAuthError(cs, auth);
            }
            else
            {
                char hjson[REMOTE_HEALTH_MAX];
                char hdr[280];
                int hlen;
                RemoteDash_EnsureLock();
                EnterCriticalSection(&g_remLock);
                strncpy_s(hjson, sizeof(hjson), g_remHealthJson, _TRUNCATE);
                LeaveCriticalSection(&g_remLock);
                hlen = snprintf(hdr, sizeof(hdr),
                                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                "X-Content-Type-Options: nosniff\r\n"
                                "Cache-Control: no-store\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                                strlen(hjson));
                if (RemoteSendAll(cs, hdr, hlen))
                    RemoteSendAll(cs, hjson, (int)strlen(hjson));
            }
        }
        else if (strcmp(method, "GET") == 0 && strncmp(path, "/api/v1/processes", 17) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
            {
                RemoteSendAuthError(cs, auth);
            }
            else
            {
                char *pjson = (char *)malloc(REMOTE_PROCS_MAX);
                if (pjson)
                {
                    char hdr[280];
                    int hlen;
                    RemoteDash_EnsureLock();
                    EnterCriticalSection(&g_remLock);
                    strncpy_s(pjson, REMOTE_PROCS_MAX, g_remProcsJson, _TRUNCATE);
                    LeaveCriticalSection(&g_remLock);
                    hlen = snprintf(hdr, sizeof(hdr),
                                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                    "X-Content-Type-Options: nosniff\r\n"
                                    "Cache-Control: no-store\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                                    strlen(pjson));
                    if (RemoteSendAll(cs, hdr, hlen))
                        RemoteSendAll(cs, pjson, (int)strlen(pjson));
                    free(pjson);
                }
            }
        }
        else if (strcmp(method, "GET") == 0 && strncmp(path, "/api/stream", 11) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
            {
                RemoteSendAuthError(cs, auth);
            }
            else
            {
                const char *sseHdr =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: text/event-stream\r\n"
                    "X-Content-Type-Options: nosniff\r\n"
                    "Cache-Control: no-cache\r\n"
                    "Connection: keep-alive\r\n\r\n";
                if (RemoteSendAll(cs, sseHdr, (int)strlen(sseHdr)))
                {
                    while (g_remRunning)
                    {
                        char snap[REMOTE_JSON_MAX];
                        char frame[REMOTE_JSON_MAX + 32];
                        int flen;
                        RemoteDash_EnsureLock();
                        EnterCriticalSection(&g_remLock);
                        strncpy_s(snap, sizeof(snap), g_remJson, _TRUNCATE);
                        LeaveCriticalSection(&g_remLock);

                        flen = snprintf(frame, sizeof(frame), "data: %s\n\n", snap);
                        if (!RemoteSendAll(cs, frame, flen))
                            break;
                        Sleep(1000);
                    }
                }
            }
        }
        else if (strcmp(method, "POST") == 0 && strncmp(path, "/api/kill", 9) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
            {
                RemoteSendAuthError(cs, auth);
            }
            else
            {
                char pidStr[32] = "";
                char body[160];
                char hdr[280];
                DWORD pid;
                RemoteQueryParam(path, "pid", pidStr, sizeof(pidStr));
                pid = (DWORD)strtoul(pidStr, NULL, 10);
                if (pid <= 4 || pid == GetCurrentProcessId())
                {
                    snprintf(body, sizeof(body), "{\"ok\":false,\"msg\":\"Protected system process\"}");
                }
                else
                {
                    HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                    if (hp && TerminateProcess(hp, 0))
                    {
                        CloseHandle(hp);
                        snprintf(body, sizeof(body), "{\"ok\":true,\"msg\":\"Terminated PID %lu\"}", (unsigned long)pid);
                        if (hMainWindow)
                            PostMessageA(hMainWindow, WM_REMOTE_ACTION, REMOTE_ACT_KILL, (LPARAM)pid);
                    }
                    else
                    {
                        if (hp) CloseHandle(hp);
                        snprintf(body, sizeof(body), "{\"ok\":false,\"msg\":\"Access denied for PID %lu\"}", (unsigned long)pid);
                    }
                }
                {
                    int hlen = snprintf(hdr, sizeof(hdr),
                                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                        "X-Content-Type-Options: nosniff\r\n"
                                        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                                        strlen(body));
                    if (RemoteSendAll(cs, hdr, hlen))
                        RemoteSendAll(cs, body, (int)strlen(body));
                }
            }
        }
        else if (strcmp(method, "POST") == 0 && strncmp(path, "/api/action", 11) == 0)
        {
            int auth = RemoteCheckAuth(req, path);
            if (auth != 1)
            {
                RemoteSendAuthError(cs, auth);
            }
            else
            {
                char cmd[32] = "";
                char body[160];
                char hdr[280];
                RemoteQueryParam(path, "cmd", cmd, sizeof(cmd));
                if (strcmp(cmd, "overlay") == 0)
                {
                    if (hMainWindow) PostMessageA(hMainWindow, WM_REMOTE_ACTION, REMOTE_ACT_OVERLAY, 0);
                    snprintf(body, sizeof(body), "{\"ok\":true,\"msg\":\"Toggled desktop overlay\"}");
                }
                else if (strcmp(cmd, "voice") == 0)
                {
                    if (hMainWindow) PostMessageA(hMainWindow, WM_REMOTE_ACTION, REMOTE_ACT_VOICE, 0);
                    snprintf(body, sizeof(body), "{\"ok\":true,\"msg\":\"Speaking status on PC\"}");
                }
                else if (strcmp(cmd, "lanscan") == 0)
                {
                    if (hMainWindow) PostMessageA(hMainWindow, WM_REMOTE_ACTION, REMOTE_ACT_LANSCAN, 0);
                    snprintf(body, sizeof(body), "{\"ok\":true,\"msg\":\"LAN ARP scan started\"}");
                }
                else
                {
                    snprintf(body, sizeof(body), "{\"ok\":false,\"msg\":\"Unknown command\"}");
                }
                {
                    int hlen = snprintf(hdr, sizeof(hdr),
                                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                        "X-Content-Type-Options: nosniff\r\n"
                                        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                                        strlen(body));
                    if (RemoteSendAll(cs, hdr, hlen))
                        RemoteSendAll(cs, body, (int)strlen(body));
                }
            }
        }
        else
        {
            const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\nConnection: close\r\n\r\nNot Found";
            RemoteSendAll(cs, nf, (int)strlen(nf));
        }
    }

    closesocket(cs);
    InterlockedDecrement(&g_remClients);
    if (hRemoteDlg && IsWindow(hRemoteDlg))
        PostMessageA(hRemoteDlg, WM_REMOTE_STATUS_UPD, 0, 0);
    return 0;
}

static DWORD WINAPI RemoteAcceptThread(LPVOID param)
{
    (void)param;
    while (g_remRunning)
    {
        fd_set rfds;
        struct timeval tv;
        SOCKET ls = g_remListenSock;
        int r;

        if (ls == INVALID_SOCKET)
            break;

        FD_ZERO(&rfds);
        FD_SET(ls, &rfds);
        tv.tv_sec = 0;
        tv.tv_usec = 250000;

        r = select(0, &rfds, NULL, NULL, &tv);
        if (r > 0 && FD_ISSET(ls, &rfds))
        {
            SOCKET cs = accept(ls, NULL, NULL);
            if (cs != INVALID_SOCKET)
            {
                if (InterlockedCompareExchange(&g_remClients, 0, 0) >= REMOTE_MAX_CLIENTS)
                {
                    closesocket(cs);
                }
                else
                {
                    HANDLE th = CreateThread(NULL, 0, RemoteClientThread, (LPVOID)(uintptr_t)cs, 0, NULL);
                    if (th)
                        CloseHandle(th);
                    else
                        closesocket(cs);
                }
            }
        }
    }
    return 0;
}

static void RemoteDash_UpdateButtonUI(void)
{
    if (hBtnRemote)
    {
        SetWindowTextA(hBtnRemote, g_remRunning ? "Remote: ON" : "Remote");
        InvalidateRect(hBtnRemote, NULL, FALSE);
    }
    if (hRemBtnToggle && IsWindow(hRemBtnToggle))
        SetWindowTextA(hRemBtnToggle, g_remRunning ? "Stop Server" : "Start Server");
    if (hRemoteDlg && IsWindow(hRemoteDlg))
        InvalidateRect(hRemoteDlg, NULL, FALSE);
}

static int RemoteDash_Start(void)
{
    struct sockaddr_in addr;
    int opt = 1;
    int portTry;

    if (g_remRunning)
        return 1;

    RemoteDash_EnsureLock();
    RemoteDash_DetectLanIp(g_remLanIp, sizeof(g_remLanIp));
    RemoteDash_GeneratePin();

    g_remListenSock = INVALID_SOCKET;
    for (portTry = REMOTE_DEFAULT_PORT; portTry < REMOTE_DEFAULT_PORT + 10; portTry++)
    {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET)
            continue;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
        ZeroMemory(&addr, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons((u_short)portTry);
        if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) == 0 && listen(s, 8) == 0)
        {
            g_remListenSock = s;
            g_remPort = portTry;
            break;
        }
        closesocket(s);
    }

    if (g_remListenSock == INVALID_SOCKET)
        return 0;

    RemoteDash_RebuildUrlAndQr();
    InterlockedExchange(&g_remRunning, 1);
    RemoteDash_UpdateSnapshot();

    g_remAcceptThread = CreateThread(NULL, 0, RemoteAcceptThread, NULL, 0, NULL);
    if (!g_remAcceptThread)
    {
        InterlockedExchange(&g_remRunning, 0);
        closesocket(g_remListenSock);
        g_remListenSock = INVALID_SOCKET;
        return 0;
    }

    RemoteDash_UpdateButtonUI();
    TtsAnunciarAcao("Remote mobile dashboard started.");
    return 1;
}

static void RemoteDash_Stop(void)
{
    if (!g_remRunning)
        return;

    InterlockedExchange(&g_remRunning, 0);
    if (g_remListenSock != INVALID_SOCKET)
    {
        closesocket(g_remListenSock);
        g_remListenSock = INVALID_SOCKET;
    }
    if (g_remAcceptThread)
    {
        WaitForSingleObject(g_remAcceptThread, 1000);
        CloseHandle(g_remAcceptThread);
        g_remAcceptThread = NULL;
    }
    RemoteDash_UpdateButtonUI();
    TtsAnunciarAcao("Remote mobile dashboard stopped.");
}

void RemoteDash_HandleAction(WPARAM wParam, LPARAM lParam)
{
    if (wParam == REMOTE_ACT_OVERLAY)
    {
        ToggleOverlay();
    }
    else if (wParam == REMOTE_ACT_VOICE)
    {
        TtsLerResumoAgora();
    }
    else if (wParam == REMOTE_ACT_KILL)
    {
        char msg[96];
        snprintf(msg, sizeof(msg), "Remote device terminated process %lu.", (unsigned long)lParam);
        TtsAnunciarAcao(msg);
    }
    else if (wParam == REMOTE_ACT_LANSCAN)
    {
        LanIniciarPesquisa(hMainWindow);
    }
    else if (wParam == REMOTE_ACT_FWBLOCK)
    {
        char proc[64] = "";
        RemoteDash_EnsureLock();
        EnterCriticalSection(&g_remLock);
        strncpy_s(proc, sizeof(proc), g_remFwProc, _TRUNCATE);
        LeaveCriticalSection(&g_remLock);
        if (proc[0])
            FwToggleProcessBlock(hMainWindow, (DWORD)lParam, proc);
    }
    else if (wParam == REMOTE_ACT_FWIP)
    {
        char ip[64] = "";
        RemoteDash_EnsureLock();
        EnterCriticalSection(&g_remLock);
        strncpy_s(ip, sizeof(ip), g_remFwIp, _TRUNCATE);
        LeaveCriticalSection(&g_remLock);
        if (ip[0])
            FwToggleIpBlock(hMainWindow, ip);
    }
}

void RemoteDash_Cleanup(void)
{
    RemoteDash_Stop();
    if (hRemoteDlg && IsWindow(hRemoteDlg))
    {
        DestroyWindow(hRemoteDlg);
        hRemoteDlg = NULL;
    }
    if (g_remLockReady)
    {
        DeleteCriticalSection(&g_remLock);
        g_remLockReady = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Native QR Code & Control Window                                           */
/* ------------------------------------------------------------------------- */
static LRESULT CALLBACK RemoteDashWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandle(NULL);
        hRemBtnToggle = CreateWindowExA(0, "BUTTON", g_remRunning ? "Stop Server" : "Start Server",
                                        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                        24, 388, 120, 32, hwnd, (HMENU)(UINT_PTR)IDC_REM_TOGGLE, hi, NULL);
        hRemBtnCopy = CreateWindowExA(0, "BUTTON", "Copy URL",
                                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                      152, 388, 96, 32, hwnd, (HMENU)(UINT_PTR)IDC_REM_COPY, hi, NULL);
        hRemBtnOpen = CreateWindowExA(0, "BUTTON", "Open Local",
                                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                      256, 388, 96, 32, hwnd, (HMENU)(UINT_PTR)IDC_REM_OPEN, hi, NULL);
        hRemBtnPin = CreateWindowExA(0, "BUTTON", "New PIN",
                                     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                     360, 388, 86, 32, hwnd, (HMENU)(UINT_PTR)IDC_REM_NEWPIN, hi, NULL);
        hRemBtnProm = CreateWindowExA(0, "BUTTON", "Copy /metrics (Prometheus)",
                                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                      24, 428, 210, 30, hwnd, (HMENU)(UINT_PTR)IDC_REM_PROM_COPY, hi, NULL);
        hRemBtnHook = CreateWindowExA(0, "BUTTON", "Webhooks (Discord/Slack)...",
                                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                      242, 428, 204, 30, hwnd, (HMENU)(UINT_PTR)IDC_REM_WEBHOOKS, hi, NULL);
        UiEnableHoverButton(hRemBtnToggle);
        UiEnableHoverButton(hRemBtnCopy);
        UiEnableHoverButton(hRemBtnOpen);
        UiEnableHoverButton(hRemBtnPin);
        UiEnableHoverButton(hRemBtnProm);
        UiEnableHoverButton(hRemBtnHook);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_REMOTE_STATUS_UPD:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int accent = (dis->CtlID == IDC_REM_TOGGLE && g_remRunning);
            UiDrawToolbarButton(dis, accent);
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
        HBITMAP bmp, oldBmp;
        HBRUSH br;
        HFONT oldF;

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

        br = CreateSolidBrush(g_ui.bgWindow);
        FillRect(dc, &rc, br);
        DeleteObject(br);

        SetBkMode(dc, TRANSPARENT);
        oldF = (HFONT)SelectObject(dc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textPrimary);
        {
            RECT t = {24, 16, rc.right - 24, 42};
            DrawTextA(dc, "Remote Mobile Dashboard", -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textSecondary);
        {
            RECT t = {24, 42, rc.right - 24, 62};
            DrawTextA(dc, "Scan with your phone camera on the same Wi-Fi to view live telemetry",
                      -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        /* Status pill */
        {
            char st[128];
            RECT pill = {24, 68, rc.right - 24, 98};
            COLORREF bg = g_remRunning ? g_ui.okBg : g_ui.bgCard;
            COLORREF fg = g_remRunning ? g_ui.okText : g_ui.textSecondary;
            UiDrawRoundedRect(dc, pill, 8, bg, g_ui.border, 1);
            if (g_remRunning)
                snprintf(st, sizeof(st), "LIVE on %s:%d   |   PIN: %s   |   Clients: %ld",
                         g_remLanIp, g_remPort, g_remPin,
                         (long)InterlockedCompareExchange(&g_remClients, 0, 0));
            else
                snprintf(st, sizeof(st), "Server stopped - click Start Server to begin streaming");
            SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(dc, fg);
            DrawTextA(dc, st, -1, &pill, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }

        /* QR Code area */
        {
            RECT qrBox = {24, 112, rc.right - 24, 344};
            if (g_remRunning && g_remQrValid)
            {
                QrDrawGdi(dc, &g_remQr, qrBox);
            }
            else
            {
                UiDrawRoundedRect(dc, qrBox, 12, g_ui.bgCard, g_ui.border, 1);
                SetTextColor(dc, g_ui.textMuted);
                DrawTextA(dc, "QR Code will appear here when server is running",
                          -1, &qrBox, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            }
        }

        /* URL readout */
        {
            RECT uBox = {24, 352, rc.right - 24, 378};
            SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(dc, g_remRunning ? g_ui.accent : g_ui.textMuted);
            DrawTextA(dc, g_remRunning ? g_remUrl : "http://(stopped)", -1, &uBox,
                      DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }

        SelectObject(dc, oldF);
        BitBlt(paint, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wParam) == BN_CLICKED)
        {
            switch (LOWORD(wParam))
            {
            case IDC_REM_TOGGLE:
                if (g_remRunning)
                    RemoteDash_Stop();
                else if (!RemoteDash_Start())
                    MessageBoxA(hwnd, "Could not bind HTTP server port (8765-8774).", "EXOCET", MB_OK | MB_ICONERROR);
                return 0;
            case IDC_REM_COPY:
                if (g_remRunning && g_remUrl[0])
                {
                    CopiarTextoClipboard(hwnd, g_remUrl);
                    TtsAnunciarAcao("Dashboard URL copied.");
                }
                return 0;
            case IDC_REM_OPEN:
                if (g_remRunning)
                {
                    char localUrl[128];
                    snprintf(localUrl, sizeof(localUrl), "http://127.0.0.1:%d/?pin=%s", g_remPort, g_remPin);
                    ShellExecuteA(NULL, "open", localUrl, NULL, NULL, SW_SHOWNORMAL);
                }
                return 0;
            case IDC_REM_NEWPIN:
                RemoteDash_GeneratePin();
                if (g_remRunning)
                {
                    RemoteDash_RebuildUrlAndQr();
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            case IDC_REM_PROM_COPY:
                if (g_remRunning)
                {
                    char pUrl[200];
                    snprintf(pUrl, sizeof(pUrl), "http://%s:%d/metrics?pin=%s", g_remLanIp, g_remPort, g_remPin);
                    CopiarTextoClipboard(hwnd, pUrl);
                    TtsAnunciarAcao("Prometheus metrics URL copied.");
                }
                return 0;
            case IDC_REM_WEBHOOKS:
                Webhook_OpenConfigDialog(hwnd);
                return 0;
            }
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        hRemoteDlg = NULL;
        hRemBtnToggle = hRemBtnCopy = hRemBtnOpen = hRemBtnPin = hRemBtnProm = hRemBtnHook = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void RemoteDash_OpenDialog(HWND hwndPai)
{
    static int clsReg = 0;
    if (!clsReg)
    {
        WNDCLASSA wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = RemoteDashWndProc;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = "ExocetRemoteDashClass";
        if (RegisterClassA(&wc))
            clsReg = 1;
    }

    if (!g_remRunning)
        RemoteDash_Start();

    if (hRemoteDlg && IsWindow(hRemoteDlg))
    {
        ShowWindow(hRemoteDlg, SW_SHOW);
        SetForegroundWindow(hRemoteDlg);
        InvalidateRect(hRemoteDlg, NULL, FALSE);
        return;
    }

    hRemoteDlg = CreateWindowExA(
        WS_EX_DLGMODALFRAME,
        "ExocetRemoteDashClass",
        "EXOCET - Remote Dashboard, Prometheus & Webhooks",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 486, 514,
        hwndPai, NULL, GetModuleHandle(NULL), NULL);
    if (hRemoteDlg)
        UiApplyWindowFrame(hRemoteDlg);
}

/* ========================================================================= */
/* Native Webhooks Engine (Discord / Slack / Telegram / ntfy / Generic JSON) */
/* ========================================================================= */

typedef struct
{
    int enabled;
    int cooldownSec;
    int onAlerts;
    int onAnomalies;
    char url[512];
} WebhookConfig;

static WebhookConfig g_whCfg = {0, 30, 1, 1, ""};
static int g_whLoaded = 0;
static ULONGLONG g_whLastSentTick = 0;
static volatile LONG g_whInFlight = 0;

void Webhook_LoadConfig(void)
{
    char path[MAX_PATH];
    CaminhoDados("exocet.ini", path, sizeof(path));
    g_whCfg.enabled = GetPrivateProfileIntA("Webhooks", "Enabled", 0, path) ? 1 : 0;
    g_whCfg.cooldownSec = GetPrivateProfileIntA("Webhooks", "CooldownSec", 30, path);
    if (g_whCfg.cooldownSec < 5) g_whCfg.cooldownSec = 5;
    if (g_whCfg.cooldownSec > 3600) g_whCfg.cooldownSec = 3600;
    g_whCfg.onAlerts = GetPrivateProfileIntA("Webhooks", "OnAlerts", 1, path) ? 1 : 0;
    g_whCfg.onAnomalies = GetPrivateProfileIntA("Webhooks", "OnAnomalies", 1, path) ? 1 : 0;
    GetPrivateProfileStringA("Webhooks", "Url", "", g_whCfg.url, (DWORD)sizeof(g_whCfg.url), path);
    g_whLoaded = 1;
}

void Webhook_SaveConfig(void)
{
    char path[MAX_PATH], num[32];
    CaminhoDados("exocet.ini", path, sizeof(path));
    WritePrivateProfileStringA("Webhooks", "Enabled", g_whCfg.enabled ? "1" : "0", path);
    snprintf(num, sizeof(num), "%d", g_whCfg.cooldownSec);
    WritePrivateProfileStringA("Webhooks", "CooldownSec", num, path);
    WritePrivateProfileStringA("Webhooks", "OnAlerts", g_whCfg.onAlerts ? "1" : "0", path);
    WritePrivateProfileStringA("Webhooks", "OnAnomalies", g_whCfg.onAnomalies ? "1" : "0", path);
    WritePrivateProfileStringA("Webhooks", "Url", g_whCfg.url, path);
}

typedef struct
{
    char url[512];
    char category[32];
    char title[128];
    char message[512];
} WebhookJob;

static DWORD WINAPI WebhookWorkerThread(LPVOID param)
{
    WebhookJob *job = (WebhookJob *)param;
    wchar_t wUrl[512];
    URL_COMPONENTSW uc;
    wchar_t wHost[256], wPath[512];
    HINTERNET hSess = NULL, hConn = NULL, hReq = NULL;
    char payload[1536];
    char hostName[64] = "Windows PC";
    DWORD hostLen = sizeof(hostName);
    char tEsc[200], mEsc[768], hEsc[96];
    int isDiscord = 0, isSlack = 0, isNtfy = 0;

    if (!job)
    {
        InterlockedDecrement(&g_whInFlight);
        return 0;
    }

    GetComputerNameA(hostName, &hostLen);
    RemoteDash_JsonEscape(job->title, tEsc, sizeof(tEsc));
    RemoteDash_JsonEscape(job->message, mEsc, sizeof(mEsc));
    RemoteDash_JsonEscape(hostName, hEsc, sizeof(hEsc));

    if (strstr(job->url, "discord.com/api/webhooks") || strstr(job->url, "discordapp.com/api/webhooks"))
        isDiscord = 1;
    else if (strstr(job->url, "hooks.slack.com"))
        isSlack = 1;
    else if (strstr(job->url, "ntfy.sh/"))
        isNtfy = 1;

    if (isDiscord)
    {
        snprintf(payload, sizeof(payload),
                 "{\"username\":\"EXOCET (%s)\",\"content\":\"**[%s] %s**\\n%s\\n_CPU %.1f%% | RAM %.1f%%_\"}",
                 hEsc, job->category, tEsc, mEsc, ultimoCpuPercent, ultimoRamPercent);
    }
    else if (isSlack)
    {
        snprintf(payload, sizeof(payload),
                 "{\"text\":\"*EXOCET [%s] %s* (%s)\\n%s (CPU %.1f%% | RAM %.1f%%)\"}",
                 job->category, tEsc, hEsc, mEsc, ultimoCpuPercent, ultimoRamPercent);
    }
    else if (isNtfy)
    {
        snprintf(payload, sizeof(payload),
                 "[%s] %s (%s): %s | CPU %.1f%% RAM %.1f%%",
                 job->category, job->title, hostName, job->message, ultimoCpuPercent, ultimoRamPercent);
    }
    else
    {
        snprintf(payload, sizeof(payload),
                 "{\"source\":\"EXOCET\",\"host\":\"%s\",\"category\":\"%s\",\"title\":\"%s\","
                 "\"message\":\"%s\",\"cpu\":%.1f,\"ram\":%.1f}",
                 hEsc, job->category, tEsc, mEsc, ultimoCpuPercent, ultimoRamPercent);
    }

    if (MultiByteToWideChar(CP_UTF8, 0, job->url, -1, wUrl, (int)(sizeof(wUrl) / sizeof(wUrl[0]))) > 0)
    {
        ZeroMemory(&uc, sizeof(uc));
        uc.dwStructSize = sizeof(uc);
        uc.lpszHostName = wHost;
        uc.dwHostNameLength = (DWORD)(sizeof(wHost) / sizeof(wHost[0]));
        uc.lpszUrlPath = wPath;
        uc.dwUrlPathLength = (DWORD)(sizeof(wPath) / sizeof(wPath[0]));

        if (WinHttpCrackUrl(wUrl, 0, 0, &uc) && wHost[0])
        {
            hSess = WinHttpOpen(L"EXOCET-Webhook/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if (hSess)
            {
                WinHttpSetTimeouts(hSess, 4000, 4000, 4000, 5000);
                hConn = WinHttpConnect(hSess, wHost, uc.nPort, 0);
                if (hConn)
                {
                    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
                    hReq = WinHttpOpenRequest(hConn, L"POST", wPath[0] ? wPath : L"/",
                                              NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
                    if (hReq)
                    {
                        const wchar_t *hdr = isNtfy
                            ? L"Content-Type: text/plain; charset=utf-8\r\nTitle: EXOCET Alert\r\n"
                            : L"Content-Type: application/json; charset=utf-8\r\n";
                        WinHttpSendRequest(hReq, hdr, (DWORD)-1L,
                                           (LPVOID)payload, (DWORD)strlen(payload),
                                           (DWORD)strlen(payload), 0);
                        WinHttpReceiveResponse(hReq, NULL);
                        WinHttpCloseHandle(hReq);
                    }
                    WinHttpCloseHandle(hConn);
                }
                WinHttpCloseHandle(hSess);
            }
        }
    }

    free(job);
    InterlockedDecrement(&g_whInFlight);
    return 0;
}

void Webhook_SendAsync(const char *category, const char *title, const char *message, int forceBypassCooldown)
{
    ULONGLONG now;
    WebhookJob *job;
    HANDLE th;

    if (!g_whLoaded)
        Webhook_LoadConfig();
    if (!forceBypassCooldown && !g_whCfg.enabled)
        return;
    if (strncmp(g_whCfg.url, "http://", 7) != 0 && strncmp(g_whCfg.url, "https://", 8) != 0)
        return;

    now = GetTickCount64();
    if (!forceBypassCooldown && g_whLastSentTick != 0 &&
        (now - g_whLastSentTick) < (ULONGLONG)g_whCfg.cooldownSec * 1000ULL)
        return;

    if (InterlockedCompareExchange(&g_whInFlight, 0, 0) >= 4)
        return;

    job = (WebhookJob *)calloc(1, sizeof(WebhookJob));
    if (!job)
        return;

    strncpy_s(job->url, sizeof(job->url), g_whCfg.url, _TRUNCATE);
    strncpy_s(job->category, sizeof(job->category), category ? category : "ALERT", _TRUNCATE);
    strncpy_s(job->title, sizeof(job->title), title ? title : "EXOCET Alert", _TRUNCATE);
    strncpy_s(job->message, sizeof(job->message), message ? message : "", _TRUNCATE);

    g_whLastSentTick = now;
    InterlockedIncrement(&g_whInFlight);
    th = CreateThread(NULL, 0, WebhookWorkerThread, job, 0, NULL);
    if (th)
        CloseHandle(th);
    else
    {
        InterlockedDecrement(&g_whInFlight);
        free(job);
    }
}

/* Native Win32 Webhook Configuration Dialog */
#define IDC_WH_ENABLE   8620
#define IDC_WH_URL      8621
#define IDC_WH_COOLDOWN 8622
#define IDC_WH_ALERTS   8623
#define IDC_WH_TEST     8624

static INT_PTR CALLBACK WebhookCfgDlgProc(HWND hDlg, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        char cd[16];
        if (!g_whLoaded) Webhook_LoadConfig();
        CheckDlgButton(hDlg, IDC_WH_ENABLE, g_whCfg.enabled ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextA(hDlg, IDC_WH_URL, g_whCfg.url);
        snprintf(cd, sizeof(cd), "%d", g_whCfg.cooldownSec);
        SetDlgItemTextA(hDlg, IDC_WH_COOLDOWN, cd);
        CheckDlgButton(hDlg, IDC_WH_ALERTS, g_whCfg.onAlerts ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }
    case WM_COMMAND:
    {
        int id = LOWORD(wp);
        if (id == IDC_WH_TEST)
        {
            char url[512] = "";
            GetDlgItemTextA(hDlg, IDC_WH_URL, url, (int)sizeof(url));
            if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)
            {
                MessageBoxA(hDlg, "Enter a valid http:// or https:// webhook URL first\n"
                                  "(Discord, Slack, ntfy.sh, or Generic JSON endpoint).",
                            "EXOCET Webhooks", MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            strncpy_s(g_whCfg.url, sizeof(g_whCfg.url), url, _TRUNCATE);
            Webhook_SendAsync("TEST", "EXOCET Webhook Test",
                              "Connection verified from EXOCET Native Workstation.", 1);
            MessageBoxA(hDlg, "Test webhook dispatched asynchronously.", "EXOCET Webhooks", MB_OK | MB_ICONINFORMATION);
            return TRUE;
        }
        if (id == IDOK)
        {
            char cd[16] = "30";
            g_whCfg.enabled = (IsDlgButtonChecked(hDlg, IDC_WH_ENABLE) == BST_CHECKED) ? 1 : 0;
            g_whCfg.onAlerts = (IsDlgButtonChecked(hDlg, IDC_WH_ALERTS) == BST_CHECKED) ? 1 : 0;
            GetDlgItemTextA(hDlg, IDC_WH_URL, g_whCfg.url, (int)sizeof(g_whCfg.url));
            GetDlgItemTextA(hDlg, IDC_WH_COOLDOWN, cd, (int)sizeof(cd));
            g_whCfg.cooldownSec = atoi(cd);
            if (g_whCfg.cooldownSec < 5) g_whCfg.cooldownSec = 5;
            if (g_whCfg.cooldownSec > 3600) g_whCfg.cooldownSec = 3600;
            Webhook_SaveConfig();
            EndDialog(hDlg, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL)
        {
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    case WM_CLOSE:
        EndDialog(hDlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

void Webhook_OpenConfigDialog(HWND hwndParent)
{
    static WORD dlgBuf[768];
    WORD *p = dlgBuf;

#define WH_WRITE_W(s) do { const wchar_t *_w = (s); while (*_w) *p++ = (WORD)*_w++; *p++ = 0; } while (0)
#define WH_ALIGN()    if (((ULONG_PTR)p) & 2) p++
#define WH_ADD(sty, ex, xx, yy, ww, hh, iid, cls, txt) \
    do { WH_ALIGN(); { DLGITEMTEMPLATE *_i = (DLGITEMTEMPLATE *)p; \
         _i->style = (sty); _i->dwExtendedStyle = (ex); _i->x = (xx); _i->y = (yy); \
         _i->cx = (ww); _i->cy = (hh); _i->id = (iid); \
         p += sizeof(DLGITEMTEMPLATE) / sizeof(WORD); } \
         *p++ = 0xFFFF; *p++ = (cls); WH_WRITE_W(txt); *p++ = 0; } while (0)

    DLGTEMPLATE *dt = (DLGTEMPLATE *)p;
    dt->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
    dt->dwExtendedStyle = 0;
    dt->cdit = 9;
    dt->x = 0; dt->y = 0; dt->cx = 276; dt->cy = 136;
    p += sizeof(DLGTEMPLATE) / sizeof(WORD);
    *p++ = 0; *p++ = 0;
    WH_WRITE_W(L"EXOCET - Native Webhooks (Discord / Slack / ntfy / JSON)");
    *p++ = 9;
    WH_WRITE_W(L"Segoe UI");

    WH_ADD(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 10, 10, 240, 12, IDC_WH_ENABLE, 0x0080,
           L"Enable native webhook notifications (WinHTTP)");
    WH_ADD(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 10, 28, 250, 10, -1, 0x0082,
           L"Webhook URL (Discord, Slack, ntfy.sh, or custom JSON endpoint):");
    WH_ADD(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 10, 40, 256, 13, IDC_WH_URL, 0x0081, L"");
    WH_ADD(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 10, 62, 90, 10, -1, 0x0082,
           L"Cooldown (seconds):");
    WH_ADD(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 104, 60, 40, 12, IDC_WH_COOLDOWN, 0x0081, L"30");
    WH_ADD(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 10, 80, 250, 12, IDC_WH_ALERTS, 0x0080,
           L"Dispatch automatically on CPU / RAM / Disk threshold alerts");

    WH_ADD(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 10, 106, 82, 16, IDC_WH_TEST, 0x0080, L"Send Test");
    WH_ADD(WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 0, 146, 106, 56, 16, IDOK, 0x0080, L"Save");
    WH_ADD(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 210, 106, 56, 16, IDCANCEL, 0x0080, L"Cancel");

    DialogBoxIndirectA(GetModuleHandle(NULL), (LPDLGTEMPLATE)dlgBuf, hwndParent, WebhookCfgDlgProc);
#undef WH_WRITE_W
#undef WH_ALIGN
#undef WH_ADD
}
