#include "../winmon.h"

/* ========================================================================= */
/* 39_local_copilot.c                                                        */
/*   WinMon Local Telemetry Copilot (Ctrl+Z)                                 */
/*   - Connects to local Ollama (http://127.0.0.1:11434/api/chat) via        */
/*     WinHTTP with live WinMon telemetry injected as system context         */
/*   - Auto-detects installed Ollama models via /api/tags                    */
/*   - Built-in instant Offline Telemetry Engine fallback when Ollama is off */
/* ========================================================================= */

#define COPILOT_WND_CLASS   "WinMonLocalCopilotClass"
#define WM_COPILOT_REPLY    (WM_APP + 72)
#define WM_COPILOT_MODELS   (WM_APP + 73)

enum
{
    IDC_COP_HOST = 9901,
    IDC_COP_MODEL,
    IDC_COP_DETECT,
    IDC_COP_STATUS,
    IDC_COP_Q_SLOW,
    IDC_COP_Q_TOP,
    IDC_COP_Q_GPU,
    IDC_COP_Q_NET,
    IDC_COP_CLEAR,
    IDC_COP_LOG,
    IDC_COP_INPUT,
    IDC_COP_SEND
};

static HWND g_hCopWnd = NULL;
static HWND g_hCopHost = NULL;
static HWND g_hCopModel = NULL;
static HWND g_hCopDetect = NULL;
static HWND g_hCopStatus = NULL;
static HWND g_hCopLog = NULL;
static HWND g_hCopInput = NULL;
static HWND g_hCopSend = NULL;
static volatile LONG g_copBusy = 0;

static char g_copHostStr[96] = "127.0.0.1:11434";
static char g_copModelStr[64] = "llama3.2";

/* ------------------------------------------------------------------------- */
/* Live Telemetry Context Builder & Offline Diagnostic Engine                */
/* ------------------------------------------------------------------------- */
static void CopilotBuildContext(char *out, size_t outSz)
{
    int off = 0, i, j;
    int topIdx[8];
    int topN = 0;
    double maxTemp = ObterTemperaturaMaxima();
    PingEstado pe;
    WifiEstado we;
    SystemHealthSnapshot hs;
    MEMORYSTATUSEX ms;
    double ramUsedGB = 0.0, ramTotGB = 0.0;

    ZeroMemory(&ms, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
    {
        ramTotGB = (double)ms.ullTotalPhys / (1024.0 * 1024.0 * 1024.0);
        ramUsedGB = (double)(ms.ullTotalPhys - ms.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
    }
    PingWifiObter(&pe, &we);
    HealthEngine_GetSnapshot(&hs);

    off += snprintf(out + off, outSz - (size_t)off,
                    "Live WinMon Telemetry Snapshot:\n"
                    "- Health Score: %d/100\n"
                    "- CPU: %.1f%% @ %.2f GHz (%d cores), Max Temp: %.1f C\n"
                    "- RAM: %.1f%% (%.1f / %.1f GB)\n"
                    "- GPU: %.1f%% (Copy %.0f%%, Enc %.0f%%), VRAM: %.0f / %.0f MB\n"
                    "- Disk I/O: Read %.2f MB/s, Write %.2f MB/s (Used %.0f%%)\n"
                    "- Network: Down %.2f MB/s, Up %.2f MB/s, Ping %.0f ms, Active Conns: %d\n"
                    "- Top Processes (CPU/RAM/IO):\n",
                    hs.overallScore,
                    ultimoCpuPercent, ultimoCpuFreqMHz / 1000.0, numNucleosMonitorizados, maxTemp,
                    ultimoRamPercent, ramUsedGB, ramTotGB,
                    ultimoGpuPercent, ultimoGpuCopy, ultimoGpuEncode, ultimaVramUsadaMB, g_vramTotalMB,
                    ultimoDiskRead / 1048576.0, ultimoDiskWrite / 1048576.0, ultimoDiscoUsoPercent,
                    ultimoNetDown / 1048576.0, ultimoNetUp / 1048576.0,
                    (pe.ativo && !pe.semGateway && pe.ultimoMs >= 0.0) ? pe.ultimoMs : -1.0,
                    g_conexoesTotal);

    /* Top 8 processes by combined CPU + RAM + I/O */
    for (i = 0; i < totalListaProcessos && i < MAX_PROCESSES; i++)
    {
        if (listaProcessos[i].pid <= 4) continue;
        if (topN < 8)
            topIdx[topN++] = i;
        else
        {
            int minSlot = 0;
            double minSc = 1e18;
            double curSc = listaProcessos[i].cpuPercent * 5.0 + (double)listaProcessos[i].memUsageMB * 0.03;
            for (j = 0; j < topN; j++)
            {
                double s = listaProcessos[topIdx[j]].cpuPercent * 5.0 + (double)listaProcessos[topIdx[j]].memUsageMB * 0.03;
                if (s < minSc) { minSc = s; minSlot = j; }
            }
            if (curSc > minSc)
                topIdx[minSlot] = i;
        }
    }
    for (i = 0; i < topN && off < (int)outSz - 160; i++)
    {
        const ProcessoInfo *p = &listaProcessos[topIdx[i]];
        off += snprintf(out + off, outSz - (size_t)off,
                        "  * %s (PID %lu): CPU %.1f%%, RAM %lu MB, Disk %.0f KB/s, Net %.0f KB/s\n",
                        p->exeFile, (unsigned long)p->pid, p->cpuPercent, (unsigned long)p->memUsageMB,
                        (p->diskReadBps + p->diskWriteBps) / 1024.0,
                        (p->netDownBps + p->netUpBps) / 1024.0);
    }

    if (g_alertHistoryCount > 0 && off < (int)outSz - 180)
    {
        int start = (g_alertHistoryCount > 3) ? (g_alertHistoryCount - 3) : 0;
        off += snprintf(out + off, outSz - (size_t)off, "- Recent Alerts (%d total):\n", g_alertHistoryCount);
        for (i = start; i < g_alertHistoryCount && off < (int)outSz - 100; i++)
        {
            off += snprintf(out + off, outSz - (size_t)off, "  * %s %.1f (limit %.1f) culprit: %s\n",
                            g_alertHistory[i].recurso, g_alertHistory[i].valor,
                            g_alertHistory[i].limite, g_alertHistory[i].culpado);
        }
    }
}

static void CopilotOfflineAnswer(const char *prompt, char *out, size_t outSz)
{
    char qLow[512];
    int off = 0;
    double maxTemp = ObterTemperaturaMaxima();
    PingEstado pe;
    WifiEstado we;
    SystemHealthSnapshot hs;
    int isPt;

    ParaMinusculas(qLow, sizeof(qLow), prompt);
    isPt = (strstr(qLow, "lento") || strstr(qLow, "porque") || strstr(qLow, "qual") ||
            strstr(qLow, "rede") || strstr(qLow, "temp") || strstr(qLow, "quente") ||
            strstr(qLow, "disco") || strstr(qLow, "processo") || strstr(qLow, "alerta")) ? 1 : 0;

    PingWifiObter(&pe, &we);
    HealthEngine_GetSnapshot(&hs);

    off += snprintf(out + off, outSz - (size_t)off,
                    isPt ? "[Motor Local Offline - Ollama nao detetado]\r\n"
                         : "[Built-in Offline Engine - Ollama not running]\r\n");

    if (strstr(qLow, "slow") || strstr(qLow, "lento") || strstr(qLow, "lag") || strstr(qLow, "stutter") || strstr(qLow, "gargalo"))
    {
        int issues = 0;
        off += snprintf(out + off, outSz - (size_t)off,
                        isPt ? "Diagnostico rapido (Health %d/100):\r\n"
                             : "Instant Bottleneck Diagnosis (Health %d/100):\r\n", hs.overallScore);
        if (ultimoCpuPercent >= 75.0)
        {
            off += snprintf(out + off, outSz - (size_t)off,
                            "- CPU alta (%.1f%%) - principal processo: %s (%.1f%%).\r\n",
                            ultimoCpuPercent, g_topCpuName[0] ? g_topCpuName : "?", g_topCpuVal);
            issues++;
        }
        if (ultimoRamPercent >= 82.0)
        {
            off += snprintf(out + off, outSz - (size_t)off,
                            "- Pressao de RAM (%.1f%%) - maior consumidor: %s (%.0f MB).\r\n",
                            ultimoRamPercent, g_topRamName[0] ? g_topRamName : "?", g_topRamMB);
            issues++;
        }
        if (ultimoGpuPercent >= 85.0)
        {
            off += snprintf(out + off, outSz - (size_t)off,
                            "- GPU saturada (%.1f%%, VRAM %.0f/%.0f MB).\r\n",
                            ultimoGpuPercent, ultimaVramUsadaMB, g_vramTotalMB);
            issues++;
        }
        if ((ultimoDiskRead + ultimoDiskWrite) >= 50.0 * 1048576.0)
        {
            off += snprintf(out + off, outSz - (size_t)off,
                            "- Disco sob carga elevada (R %.1f MB/s, W %.1f MB/s).\r\n",
                            ultimoDiskRead / 1048576.0, ultimoDiskWrite / 1048576.0);
            issues++;
        }
        if (maxTemp >= 85.0)
        {
            off += snprintf(out + off, outSz - (size_t)off,
                            "- Temperatura elevada (%.0f C) - possivel thermal throttling.\r\n", maxTemp);
            issues++;
        }
        if (issues == 0)
        {
            off += snprintf(out + off, outSz - (size_t)off,
                            isPt ? "- Nenhum gargalo critico neste momento! CPU %.1f%%, RAM %.1f%%, GPU %.1f%%.\r\n"
                                   "- Maiores processos: %s (CPU %.1f%%) e %s (RAM %.0f MB).\r\n"
                                 : "- No critical bottleneck right now! CPU %.1f%%, RAM %.1f%%, GPU %.1f%%.\r\n"
                                   "- Top processes: %s (CPU %.1f%%) and %s (RAM %.0f MB).\r\n",
                            ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent,
                            g_topCpuName[0] ? g_topCpuName : "-", g_topCpuVal,
                            g_topRamName[0] ? g_topRamName : "-", g_topRamMB);
        }
    }
    else if (strstr(qLow, "gpu") || strstr(qLow, "temp") || strstr(qLow, "vram") || strstr(qLow, "quente"))
    {
        off += snprintf(out + off, outSz - (size_t)off,
                        "GPU & Thermal Summary:\r\n"
                        "- GPU 3D: %.1f%% | Copy: %.0f%% | Encode: %.0f%% | Decode: %.0f%%\r\n"
                        "- VRAM: %.0f / %.0f MB\r\n"
                        "- CPU Freq: %.2f GHz | Max Temp: %.1f C\r\n",
                        ultimoGpuPercent, ultimoGpuCopy, ultimoGpuEncode, ultimoGpuDecode,
                        ultimaVramUsadaMB, g_vramTotalMB,
                        ultimoCpuFreqMHz / 1000.0, maxTemp);
    }
    else if (strstr(qLow, "net") || strstr(qLow, "rede") || strstr(qLow, "ping") || strstr(qLow, "alert"))
    {
        off += snprintf(out + off, outSz - (size_t)off,
                        "Network & Alerts Summary:\r\n"
                        "- Down: %.2f MB/s | Up: %.2f MB/s | Active Connections: %d\r\n"
                        "- Ping: %.0f ms | Wi-Fi: %s\r\n"
                        "- Recorded Alerts: %d (Active alert: %s)\r\n",
                        ultimoNetDown / 1048576.0, ultimoNetUp / 1048576.0, g_conexoesTotal,
                        (pe.ativo && !pe.semGateway && pe.ultimoMs >= 0.0) ? pe.ultimoMs : -1.0,
                        we.ligado ? we.ssid : "Ethernet",
                        g_alertHistoryCount, alertaGlobalAtivo ? "YES" : "No");
    }
    else
    {
        off += snprintf(out + off, outSz - (size_t)off,
                        "Live System Summary (Health %d/100):\r\n"
                        "- CPU: %.1f%% @ %.2f GHz (Top: %s %.1f%%)\r\n"
                        "- RAM: %.1f%% (Top: %s %.0f MB)\r\n"
                        "- GPU: %.1f%% (VRAM %.0f / %.0f MB)\r\n"
                        "- Disk: R %.2f / W %.2f MB/s | Net: D %.2f / U %.2f MB/s\r\n"
                        "Tip: Start local Ollama (ollama serve) for full conversational AI answers.",
                        hs.overallScore,
                        ultimoCpuPercent, ultimoCpuFreqMHz / 1000.0, g_topCpuName[0] ? g_topCpuName : "-", g_topCpuVal,
                        ultimoRamPercent, g_topRamName[0] ? g_topRamName : "-", g_topRamMB,
                        ultimoGpuPercent, ultimaVramUsadaMB, g_vramTotalMB,
                        ultimoDiskRead / 1048576.0, ultimoDiskWrite / 1048576.0,
                        ultimoNetDown / 1048576.0, ultimoNetUp / 1048576.0);
    }
}

/* ------------------------------------------------------------------------- */
/* WinHTTP Ollama Client (Async)                                             */
/* ------------------------------------------------------------------------- */
static void CopilotParseHostPort(const char *hostPort, wchar_t *wHost, size_t wHostSz, INTERNET_PORT *outPort)
{
    char host[96];
    char *colon;
    int port = 11434;

    strncpy_s(host, sizeof(host), hostPort && hostPort[0] ? hostPort : "127.0.0.1:11434", _TRUNCATE);
    if (strncmp(host, "http://", 7) == 0)
        memmove(host, host + 7, strlen(host + 7) + 1);
    colon = strchr(host, ':');
    if (colon)
    {
        *colon = '\0';
        port = atoi(colon + 1);
        if (port <= 0 || port > 65535) port = 11434;
    }
    MultiByteToWideChar(CP_UTF8, 0, host, -1, wHost, (int)wHostSz);
    *outPort = (INTERNET_PORT)port;
}

static void CopilotJsonEscape(const char *src, char *dst, size_t dstSz)
{
    size_t o = 0;
    while (*src && o + 4 < dstSz)
    {
        unsigned char c = (unsigned char)*src++;
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = (char)c; }
        else if (c == '\n')        { dst[o++] = '\\'; dst[o++] = 'n'; }
        else if (c == '\r')        { /* skip */ }
        else if (c == '\t')        { dst[o++] = '\\'; dst[o++] = 't'; }
        else if (c < 0x20)         { dst[o++] = ' '; }
        else                       { dst[o++] = (char)c; }
    }
    dst[o] = '\0';
}

static int CopilotExtractJsonContent(const char *json, char *out, size_t outSz)
{
    const char *p = strstr(json, "\"content\":\"");
    size_t o = 0;
    if (!p)
        return 0;
    p += 11;
    while (*p && *p != '"' && o + 3 < outSz)
    {
        if (*p == '\\' && p[1])
        {
            p++;
            if (*p == 'n')      { out[o++] = '\r'; out[o++] = '\n'; }
            else if (*p == 't') { out[o++] = ' '; out[o++] = ' '; }
            else if (*p == 'r') { /* skip */ }
            else                { out[o++] = *p; }
            p++;
        }
        else
        {
            out[o++] = *p++;
        }
    }
    out[o] = '\0';
    return (o > 0);
}

static int CopilotHttpCall(const char *hostPort, const wchar_t *method, const wchar_t *path,
                           const char *postBody, char *respOut, size_t respSz, int timeoutMs)
{
    HINTERNET hSess = NULL, hConn = NULL, hReq = NULL;
    wchar_t wHost[96];
    INTERNET_PORT port = 11434;
    DWORD bodyLen = postBody ? (DWORD)strlen(postBody) : 0;
    size_t total = 0;
    int ok = 0;

    respOut[0] = '\0';
    CopilotParseHostPort(hostPort, wHost, 96, &port);

    hSess = WinHttpOpen(L"WinMon-Copilot/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) return 0;
    WinHttpSetTimeouts(hSess, 2000, 2500, timeoutMs, timeoutMs);

    hConn = WinHttpConnect(hSess, wHost, port, 0);
    if (!hConn) goto done;

    hReq = WinHttpOpenRequest(hConn, method, path, NULL, WINHTTP_NO_REFERER,
                              WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hReq) goto done;

    if (postBody)
        WinHttpAddRequestHeaders(hReq, L"Content-Type: application/json\r\n", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);

    if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            (LPVOID)postBody, bodyLen, bodyLen, 0))
        goto done;
    if (!WinHttpReceiveResponse(hReq, NULL))
        goto done;

    for (;;)
    {
        DWORD avail = 0, rd = 0;
        if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0)
            break;
        if (total + avail >= respSz)
            avail = (DWORD)(respSz - 1 - total);
        if (avail == 0)
            break;
        if (!WinHttpReadData(hReq, respOut + total, avail, &rd) || rd == 0)
            break;
        total += rd;
    }
    respOut[total] = '\0';
    ok = (total > 2);

done:
    if (hReq) WinHttpCloseHandle(hReq);
    if (hConn) WinHttpCloseHandle(hConn);
    if (hSess) WinHttpCloseHandle(hSess);
    return ok;
}

typedef struct
{
    char host[96];
    char model[64];
    char prompt[512];
    char context[2400];
} CopilotJob;

static DWORD WINAPI CopilotAskThread(LPVOID param)
{
    CopilotJob *job = (CopilotJob *)param;
    char *body = (char *)malloc(8192);
    char *resp = (char *)malloc(32768);
    char *reply = (char *)calloc(1, 8192);

    if (job && body && resp && reply)
    {
        char sysEsc[3600], usrEsc[1024], modEsc[128];
        CopilotJsonEscape(job->context, sysEsc, sizeof(sysEsc));
        CopilotJsonEscape(job->prompt, usrEsc, sizeof(usrEsc));
        CopilotJsonEscape(job->model, modEsc, sizeof(modEsc));

        snprintf(body, 8192,
                 "{\"model\":\"%s\",\"stream\":false,\"messages\":["
                 "{\"role\":\"system\",\"content\":\"You are WinMon Local System Copilot. Answer concisely using ONLY this live Windows telemetry:\\n%s\"},"
                 "{\"role\":\"user\",\"content\":\"%s\"}]}",
                 modEsc, sysEsc, usrEsc);

        if (CopilotHttpCall(job->host, L"POST", L"/api/chat", body, resp, 32768, 25000) &&
            CopilotExtractJsonContent(resp, reply, 8192))
        {
            /* Ollama reply ready */
        }
        else
        {
            CopilotOfflineAnswer(job->prompt, reply, 8192);
        }

        if (g_hCopWnd && IsWindow(g_hCopWnd))
            PostMessageA(g_hCopWnd, WM_COPILOT_REPLY, 0, (LPARAM)reply);
        else
            free(reply);
    }
    else
    {
        free(reply);
    }

    free(body);
    free(resp);
    free(job);
    InterlockedExchange(&g_copBusy, 0);
    return 0;
}

static DWORD WINAPI CopilotDetectThread(LPVOID param)
{
    char *host = (char *)param;
    char *resp = (char *)malloc(16384);
    char *firstModel = (char *)calloc(1, 128);
    int count = 0;

    if (host && resp && firstModel)
    {
        if (CopilotHttpCall(host, L"GET", L"/api/tags", NULL, resp, 16384, 3000))
        {
            const char *cur = resp;
            while ((cur = strstr(cur, "\"name\":\"")) != NULL)
            {
                const char *s = cur + 8;
                const char *e = strchr(s, '"');
                if (!e) break;
                if (count == 0 && (size_t)(e - s) < 120)
                {
                    memcpy(firstModel, s, (size_t)(e - s));
                    firstModel[e - s] = '\0';
                }
                count++;
                cur = e + 1;
            }
        }
    }

    if (g_hCopWnd && IsWindow(g_hCopWnd))
        PostMessageA(g_hCopWnd, WM_COPILOT_MODELS, (WPARAM)count, (LPARAM)firstModel);
    else
        free(firstModel);

    free(resp);
    free(host);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* UI Helpers & Window Procedure                                             */
/* ------------------------------------------------------------------------- */
static void CopilotAppendLog(const char *text)
{
    int len;
    if (!g_hCopLog || !IsWindow(g_hCopLog) || !text)
        return;
    len = GetWindowTextLengthA(g_hCopLog);
    SendMessageA(g_hCopLog, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageA(g_hCopLog, EM_REPLACESEL, FALSE, (LPARAM)text);
}

static void CopilotSendPrompt(const char *promptText)
{
    CopilotJob *job;
    HANDLE th;
    char hdr[600];

    if (!promptText || !promptText[0])
        return;
    if (InterlockedCompareExchange(&g_copBusy, 1, 0) != 0)
        return;

    if (g_hCopHost)  GetWindowTextA(g_hCopHost, g_copHostStr, (int)sizeof(g_copHostStr));
    if (g_hCopModel) GetWindowTextA(g_hCopModel, g_copModelStr, (int)sizeof(g_copModelStr));

    snprintf(hdr, sizeof(hdr), "You: %s\r\n", promptText);
    CopilotAppendLog(hdr);
    if (g_hCopStatus) SetWindowTextA(g_hCopStatus, "Thinking...");

    job = (CopilotJob *)calloc(1, sizeof(CopilotJob));
    if (!job)
    {
        InterlockedExchange(&g_copBusy, 0);
        return;
    }
    strncpy_s(job->host, sizeof(job->host), g_copHostStr, _TRUNCATE);
    strncpy_s(job->model, sizeof(job->model), g_copModelStr, _TRUNCATE);
    strncpy_s(job->prompt, sizeof(job->prompt), promptText, _TRUNCATE);
    CopilotBuildContext(job->context, sizeof(job->context));

    th = CreateThread(NULL, 0, CopilotAskThread, job, 0, NULL);
    if (th)
        CloseHandle(th);
    else
    {
        free(job);
        InterlockedExchange(&g_copBusy, 0);
    }
}

static HWND CopilotAddBtn(HWND parent, int id, const char *label)
{
    HWND h = CreateWindowExA(0, "BUTTON", label,
                             WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                             0, 0, 80, 24, parent, (HMENU)(UINT_PTR)id, GetModuleHandleA(NULL), NULL);
    if (h)
    {
        SendMessage(h, WM_SETFONT, (WPARAM)(g_fontSmall ? g_fontSmall : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        UiEnableHoverButton(h);
    }
    return h;
}

static void CopilotLayout(HWND hwnd)
{
    RECT rc;
    int w, h, x;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;

    /* Row 1: Ollama endpoint + model + detect + status */
    if (g_hCopHost)   MoveWindow(g_hCopHost,   12, 12, 160, 24, TRUE);
    if (g_hCopModel)  MoveWindow(g_hCopModel, 178, 12, 130, 24, TRUE);
    if (g_hCopDetect) MoveWindow(g_hCopDetect, 314, 12, 86, 24, TRUE);
    if (g_hCopStatus) MoveWindow(g_hCopStatus, 408, 14, w - 420, 20, TRUE);

    /* Row 2: Quick-ask chips */
    x = 12;
    MoveWindow(GetDlgItem(hwnd, IDC_COP_Q_SLOW), x, 44, 118, 24, TRUE); x += 124;
    MoveWindow(GetDlgItem(hwnd, IDC_COP_Q_TOP),  x, 44, 108, 24, TRUE); x += 114;
    MoveWindow(GetDlgItem(hwnd, IDC_COP_Q_GPU),  x, 44, 98,  24, TRUE); x += 104;
    MoveWindow(GetDlgItem(hwnd, IDC_COP_Q_NET),  x, 44, 118, 24, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_COP_CLEAR),  w - 72, 44, 60, 24, TRUE);

    /* Center transcript */
    if (g_hCopLog)
        MoveWindow(g_hCopLog, 12, 76, w - 24, h - 124, TRUE);

    /* Bottom input + Send */
    if (g_hCopInput)
        MoveWindow(g_hCopInput, 12, h - 38, w - 112, 26, TRUE);
    if (g_hCopSend)
        MoveWindow(g_hCopSend, w - 92, h - 38, 80, 26, TRUE);
}

static LRESULT CALLBACK CopilotWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandleA(NULL);
        HFONT fBody = g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HFONT fSmall = g_fontSmall ? g_fontSmall : fBody;

        g_hCopHost = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", g_copHostStr,
                                     WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                     12, 12, 160, 24, hwnd, (HMENU)(UINT_PTR)IDC_COP_HOST, hi, NULL);
        g_hCopModel = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", g_copModelStr,
                                      WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                      178, 12, 130, 24, hwnd, (HMENU)(UINT_PTR)IDC_COP_MODEL, hi, NULL);
        SendMessage(g_hCopHost, WM_SETFONT, (WPARAM)fSmall, TRUE);
        SendMessage(g_hCopModel, WM_SETFONT, (WPARAM)fSmall, TRUE);

        g_hCopDetect = CopilotAddBtn(hwnd, IDC_COP_DETECT, "Detect Ollama");
        g_hCopStatus = CreateWindowExA(0, "STATIC", "Ready (Ollama or Offline Engine)",
                                       WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
                                       408, 14, 300, 20, hwnd, (HMENU)(UINT_PTR)IDC_COP_STATUS, hi, NULL);
        SendMessage(g_hCopStatus, WM_SETFONT, (WPARAM)fSmall, TRUE);

        CopilotAddBtn(hwnd, IDC_COP_Q_SLOW, "Why is PC slow?");
        CopilotAddBtn(hwnd, IDC_COP_Q_TOP,  "Top CPU & RAM");
        CopilotAddBtn(hwnd, IDC_COP_Q_GPU,  "Temp & GPU");
        CopilotAddBtn(hwnd, IDC_COP_Q_NET,  "Network & Alerts");
        CopilotAddBtn(hwnd, IDC_COP_CLEAR,  "Clear");

        g_hCopLog = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
                                    "WinMon Local Telemetry Copilot\r\n"
                                    "Ask anything about your live CPU, RAM, GPU, temperatures, processes or network.\r\n"
                                    "Uses local Ollama if running on 127.0.0.1:11434, or instant built-in Offline Engine.\r\n"
                                    "--------------------------------------------------------------------------------\r\n\r\n",
                                    WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                                    12, 76, 700, 380, hwnd, (HMENU)(UINT_PTR)IDC_COP_LOG, hi, NULL);
        SendMessage(g_hCopLog, WM_SETFONT, (WPARAM)fBody, TRUE);

        g_hCopInput = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                      WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                      12, 466, 600, 26, hwnd, (HMENU)(UINT_PTR)IDC_COP_INPUT, hi, NULL);
        SendMessage(g_hCopInput, WM_SETFONT, (WPARAM)fBody, TRUE);
        SendMessageA(g_hCopInput, EM_SETCUEBANNER, FALSE, (LPARAM)L"Ask about your PC (e.g. 'Why is my PC slow?' or 'Qual processo gasta mais RAM?')...");

        g_hCopSend = CopilotAddBtn(hwnd, IDC_COP_SEND, "Ask");
        CopilotLayout(hwnd);

        /* Auto-probe local Ollama silently on open */
        {
            char *hc = _strdup(g_copHostStr);
            if (hc)
            {
                HANDLE th = CreateThread(NULL, 0, CopilotDetectThread, hc, 0, NULL);
                if (th) CloseHandle(th); else free(hc);
            }
        }
        return 0;
    }

    case WM_SIZE:
        CopilotLayout(hwnd);
        return 0;

    case WM_CTLCOLORSTATIC:
    {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, g_ui.textSecondary);
        SetBkColor(hdc, g_ui.bgWindow);
        return (LRESULT)g_brWindow;
    }

    case WM_CTLCOLOREDIT:
    {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, g_ui.textPrimary);
        SetBkColor(hdc, g_ui.bgInput);
        return (LRESULT)g_brInput;
    }

    case WM_DRAWITEM:
    {
        const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            UiDrawToolbarButton(dis, (dis->CtlID == IDC_COP_SEND) ? 1 : 0);
            return TRUE;
        }
        break;
    }

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(dc, &rc, g_brWindow);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_COPILOT_REPLY:
    {
        char *reply = (char *)lParam;
        if (reply)
        {
            CopilotAppendLog("Copilot:\r\n");
            CopilotAppendLog(reply);
            CopilotAppendLog("\r\n\r\n");
            free(reply);
        }
        if (g_hCopStatus) SetWindowTextA(g_hCopStatus, "Ready");
        return 0;
    }

    case WM_COPILOT_MODELS:
    {
        int cnt = (int)wParam;
        char *first = (char *)lParam;
        if (cnt > 0 && first && first[0])
        {
            char st[128];
            strncpy_s(g_copModelStr, sizeof(g_copModelStr), first, _TRUNCATE);
            if (g_hCopModel) SetWindowTextA(g_hCopModel, g_copModelStr);
            snprintf(st, sizeof(st), "Ollama Online (%d model%s) - %s", cnt, cnt == 1 ? "" : "s", g_copModelStr);
            if (g_hCopStatus) SetWindowTextA(g_hCopStatus, st);
        }
        else if (g_hCopStatus)
        {
            SetWindowTextA(g_hCopStatus, "Offline Engine Active (Ollama not detected)");
        }
        free(first);
        return 0;
    }

    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        if (id == IDC_COP_SEND)
        {
            char q[512] = "";
            if (g_hCopInput)
            {
                GetWindowTextA(g_hCopInput, q, (int)sizeof(q));
                SetWindowTextA(g_hCopInput, "");
            }
            CopilotSendPrompt(q);
            return 0;
        }
        if (id == IDC_COP_DETECT)
        {
            char *hc;
            if (g_hCopHost) GetWindowTextA(g_hCopHost, g_copHostStr, (int)sizeof(g_copHostStr));
            if (g_hCopStatus) SetWindowTextA(g_hCopStatus, "Probing Ollama...");
            hc = _strdup(g_copHostStr);
            if (hc)
            {
                HANDLE th = CreateThread(NULL, 0, CopilotDetectThread, hc, 0, NULL);
                if (th) CloseHandle(th); else free(hc);
            }
            return 0;
        }
        if (id == IDC_COP_Q_SLOW) { CopilotSendPrompt("Why is my PC slow or lagging right now?"); return 0; }
        if (id == IDC_COP_Q_TOP)  { CopilotSendPrompt("What are the top CPU and RAM processes right now?"); return 0; }
        if (id == IDC_COP_Q_GPU)  { CopilotSendPrompt("How are my GPU, VRAM, and temperatures?"); return 0; }
        if (id == IDC_COP_Q_NET)  { CopilotSendPrompt("Summarize my live network traffic, ping, and recent alerts."); return 0; }
        if (id == IDC_COP_CLEAR)  { if (g_hCopLog) SetWindowTextA(g_hCopLog, ""); return 0; }
        break;
    }

    case WM_DESTROY:
        g_hCopWnd = NULL;
        g_hCopHost = NULL;
        g_hCopModel = NULL;
        g_hCopDetect = NULL;
        g_hCopStatus = NULL;
        g_hCopLog = NULL;
        g_hCopInput = NULL;
        g_hCopSend = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void LocalCopilot_Open(HWND hwndParent)
{
    WNDCLASSA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);
    if (g_hCopWnd && IsWindow(g_hCopWnd))
    {
        if (IsIconic(g_hCopWnd)) ShowWindow(g_hCopWnd, SW_RESTORE);
        SetForegroundWindow(g_hCopWnd);
        return;
    }
    if (!GetClassInfoA(hi, COPILOT_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = CopilotWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(101));
        wc.hbrBackground = g_brWindow;
        wc.lpszClassName = COPILOT_WND_CLASS;
        RegisterClassA(&wc);
    }
    g_hCopWnd = CreateWindowExA(0, COPILOT_WND_CLASS, "WinMon - Local Telemetry Copilot (Ctrl+Z)",
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, 780, 560,
                                hwndParent, NULL, hi, NULL);
    if (g_hCopWnd)
    {
        UiApplyWindowFrame(g_hCopWnd);
        ShowWindow(g_hCopWnd, SW_SHOW);
        UpdateWindow(g_hCopWnd);
    }
}

void LocalCopilot_Cleanup(void)
{
    if (g_hCopWnd && IsWindow(g_hCopWnd))
        DestroyWindow(g_hCopWnd);
    g_hCopWnd = NULL;
}
