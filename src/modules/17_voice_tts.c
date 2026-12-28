#include "../winmon.h"

/* 17 voice tts: advanced native Windows SAPI 5 + OneCore English voice assistant
 *
 * Features:
 *   - English-only voice enumeration & automatic English voice fallback
 *   - Thread-safe priority speech queue (Urgent / Normal / Low) with instant interrupt
 *   - Safe SSML builder with XML escaping, natural sentence pauses & alert tone
 *   - Smart process name normalization for natural speech ("chrome.exe" -> "Chrome")
 *   - Time-of-day greeting with persisted username ("Welcome to WinMon: <username>")
 *   - Smart alerts with culprit process + hysteresis recovery announcements
 *   - Power, battery, thermal, network latency/loss & LAN new-device announcements
 *   - Context-aware diagnostics (Ctrl+R adapts to the active tab)
 *   - Automatic Fullscreen / Gaming Quiet Mode (SHQueryUserNotificationState)
 */

#include <sapi.h>

static const CLSID LOCAL_CLSID_SpVoice =
    {0x96749377, 0x3391, 0x11d2, {0x9e, 0xe3, 0x00, 0xc0, 0x4f, 0x79, 0x73, 0x96}};
static const IID LOCAL_IID_ISpVoice =
    {0x6c44df74, 0x72b9, 0x4992, {0xa1, 0xec, 0xef, 0x99, 0x6e, 0x04, 0x22, 0xd4}};
static const CLSID LOCAL_CLSID_SpObjectTokenCategory =
    {0xa910187f, 0x0c7a, 0x45ac, {0x92, 0xcc, 0x59, 0xed, 0xaf, 0xb7, 0x7b, 0x53}};
static const IID LOCAL_IID_ISpObjectTokenCategory =
    {0x2d3d3845, 0x39af, 0x4850, {0xbb, 0xf9, 0x40, 0xb4, 0x97, 0x80, 0x01, 0x1d}};

#define TTS_MAX_VOICES 48
#define TTS_QUEUE_MAX  8
#define TTS_TEXT_MAX   768

enum
{
    TTS_PRIO_LOW    = 0, /* periodic summaries */
    TTS_PRIO_NORMAL = 1, /* tab announcements, power/network/recovery events */
    TTS_PRIO_URGENT = 2  /* critical alerts, welcome greeting, manual read */
};

static const wchar_t *kTtsVoiceCategories[2] = {
    L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices",
    L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices"
};

typedef struct
{
    int ativo;
    int falarAlertas;
    int anunciarAbas;
    int falarEventos;     /* power, battery, Wi-Fi, USB drives, services, LAN & actions */
    int falarProcessos;      /* process started / stopped / restarted */
    int falarConexoes;       /* connection alerts (unusual ports & first external connection per app) */
    int falarConexoesTodas;  /* verbose: announce all new deduplicated external connections */
    int falarPesquisas;      /* manual search result counts */
    int pausarFullscreen; /* suppress periodic chatter during fullscreen / gaming */
    int velocidade;       /* -5 to +5 */
    int tom;              /* -5 to +5 (pitch) */
    int volume;           /* 0 to 100 */
    int resumoIntervaloS; /* 0 = off; e.g., 60s */
    char vozNome[128];    /* empty = auto English voice */
    char userName[64];    /* persisted username for greeting */
    int userNameAsked;    /* 1 once user has been prompted */
} VoiceConfig;

static VoiceConfig g_voiceConfig = {
    0,  /* ativo */
    1,  /* falarAlertas */
    0,  /* anunciarAbas */
    1,  /* falarEventos */
    1,  /* falarProcessos */
    1,  /* falarConexoes */
    0,  /* falarConexoesTodas (Option A: quiet by default) */
    1,  /* falarPesquisas */
    1,  /* pausarFullscreen */
    1,  /* velocidade */
    0,  /* tom (pitch) */
    85, /* volume */
    60, /* resumoIntervaloS */
    "", /* vozNome */
    "", /* userName */
    0   /* userNameAsked */
};

typedef struct
{
    char text[TTS_TEXT_MAX];
    int priority;
    int isAlert;
} TtsQueueItem;

static CRITICAL_SECTION g_ttsLock;
static int g_ttsLockReady = 0;
static HANDLE g_ttsThread = NULL;
static HANDLE g_ttsEvent = NULL;
static volatile LONG g_ttsStop = 0;

static TtsQueueItem g_ttsQueue[TTS_QUEUE_MAX];
static int g_ttsQueueCount = 0;
static int g_ttsPendingSilence = 0;
static int g_ttsPendingInterrupt = 0;

static ULONGLONG g_ttsLastSummaryTick = 0;
static ULONGLONG g_ttsLastAlertTick = 0;
static ULONGLONG g_ttsLastNetAlertTick = 0;

/* State tracking for hysteresis recovery & hardware/power/network transitions */
static int g_ttsAlertCpuActive = 0;
static int g_ttsAlertRamActive = 0;
static int g_ttsAlertDiskActive = 0;
static int g_ttsAlertTempActive = 0;
static int g_ttsNetIssueActive = 0;
static int g_ttsLastAcLine = -1;
static int g_ttsBattLowWarned = 0;
static int g_ttsBattCritWarned = 0;
static int g_ttsLastWifiConnected = -1;
static char g_ttsLastWifiSsid[64] = "";

/* Process lifecycle tracking (started / stopped / restarted) */
typedef struct
{
    DWORD pid;
    char exeFile[MAX_PATH];
} TtsProcSnap;

typedef struct
{
    char exeFile[MAX_PATH];
    ULONGLONG stopTickMs;
} TtsRecentStop;

#define TTS_RECENT_STOPS_MAX 64
static TtsProcSnap g_ttsPrevProcs[MAX_PROCESSES];
static int g_ttsPrevProcCount = 0;
static int g_ttsProcInit = 0;
static TtsRecentStop g_ttsRecentStops[TTS_RECENT_STOPS_MAX];
static int g_ttsRecentStopCount = 0;
static ULONGLONG g_ttsLastProcSpeakTick = 0;

/* Connection & search announcement state */
#define TTS_KNOWN_NET_PROCS_MAX 256
typedef struct
{
    char proc[64];
    ULONGLONG lastSeenTick;
} TtsKnownNetProc;
static TtsKnownNetProc g_ttsKnownNetProcs[TTS_KNOWN_NET_PROCS_MAX];
static int g_ttsKnownNetProcCount = 0;
static ULONGLONG g_ttsLastConnSpeakTick = 0;
static ULONGLONG g_ttsLastRiskConnSpeakTick = 0;
static int g_ttsSearchPending = 0;
static char g_ttsSearchKeyword[128] = "";
static int g_ttsSearchCount = 0;

/* ------------------------------------------------------------------------- */
/* Tactical Military Phrase Engine, Anti-Repeat & Interactive Comms Log      */
/* ------------------------------------------------------------------------- */
#define TTS_POOL_MAX      12
#define TTS_COMMS_LOG_MAX 64

static int g_ttsLastPoolIdx[TTS_POOL_MAX] = {-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
static ULONGLONG g_ttsMutedUntilTick = 0;
static char g_ttsLastSpokenText[TTS_TEXT_MAX] = "";
static ULONGLONG g_ttsLastSpokenTick = 0;
static double g_ttsPrevSummaryCpu = -1.0;
static double g_ttsPrevSummaryRam = -1.0;
static double g_ttsPrevSummaryTemp = -1.0;
static int g_ttsQuietSummaryStreak = 0;

static char g_ttsCommsLog[TTS_COMMS_LOG_MAX][320];
static int g_ttsCommsLogCount = 0;
static unsigned long g_ttsCommsRev = 0;
static HWND g_hTtsCommsWnd = NULL;

enum
{
    POOL_ALERT_PREFIX = 0,
    POOL_ACK_PREFIX   = 1,
    POOL_ALL_CLEAR    = 2,
    POOL_GREETING     = 3,
    POOL_SITREP_OPEN  = 4,
    POOL_RADIO_CHECK  = 5,
    POOL_STEADY_CALM  = 6,
    POOL_LAN_CONTACT  = 7,
    POOL_PROC_START   = 8,
    POOL_PROC_STOP    = 9,
    POOL_SEARCH_HIT   = 10,
    POOL_SEARCH_MISS  = 11
};

static const char *kPoolAlertPrefix[] = {
    "Be advised.",
    "Command, be advised.",
    "Heads up, operator.",
    "Priority alert.",
    "Tactical warning.",
    "Alert condition."
};
static const char *kPoolAckPrefix[] = {
    "Roger that.",
    "Copy that.",
    "Solid copy.",
    "Affirmative.",
    "Wilco.",
    "Oscar Mike.",
    "Understood."
};
static const char *kPoolAllClear[] = {
    "All clear.",
    "Standing down.",
    "Back in the green.",
    "Green across the board.",
    "Telemetry nominal.",
    "Condition green."
};
static const char *kPoolSitrepOpen[] = {
    "Solid copy. Situation report.",
    "Roger that. Pulling live telemetry.",
    "Copy. Here is your sitrep.",
    "Standing by with live status.",
    "Tactical briefing ready."
};
static const char *kPoolRadioCheck[] = {
    "Loud and clear, Commander. All sensors locked and standing by.",
    "Five by five, operator. WinMon tactical comms online.",
    "Solid copy. Telemetry grid is green and awaiting orders.",
    "Roger that. Comms check good, ready for tasking."
};
static const char *kPoolSteadyCalm[] = {
    "Radio check. All systems holding steady and green.",
    "Sitrep. Telemetry nominal, zero anomalies detected.",
    "Standing by. Hardware load remains stable.",
    "All quiet on the wire. Sensors nominal."
};

static const char *TtsPick(int poolId, const char *const *pool, int count)
{
    int idx;
    ULONGLONG salt;
    if (!pool || count <= 0)
        return "";
    if (count == 1)
        return pool[0];
    salt = GetTickCount64() ^ ((ULONGLONG)g_ttsCommsRev * 2654435761ULL);
    idx = (int)(salt % (ULONGLONG)count);
    if (poolId >= 0 && poolId < TTS_POOL_MAX && idx == g_ttsLastPoolIdx[poolId])
        idx = (idx + 1 + (int)((salt >> 7) % (ULONGLONG)(count - 1))) % count;
    if (poolId >= 0 && poolId < TTS_POOL_MAX)
        g_ttsLastPoolIdx[poolId] = idx;
    return pool[idx];
}

static const char *TtsCallsign(void)
{
    return g_voiceConfig.userName[0] ? g_voiceConfig.userName : "Commander";
}

static void TtsCommsAppend(const char *speaker, const char *text)
{
    SYSTEMTIME st;
    char line[320];
    if (!text || !text[0])
        return;
    GetLocalTime(&st);
    snprintf(line, sizeof(line), "[%02u:%02u:%02u] [%s] %s",
             st.wHour, st.wMinute, st.wSecond, speaker ? speaker : "WINMON", text);
    if (g_ttsCommsLogCount < TTS_COMMS_LOG_MAX)
    {
        strncpy_s(g_ttsCommsLog[g_ttsCommsLogCount++], sizeof(g_ttsCommsLog[0]), line, _TRUNCATE);
    }
    else
    {
        memmove(&g_ttsCommsLog[0], &g_ttsCommsLog[1], (TTS_COMMS_LOG_MAX - 1) * sizeof(g_ttsCommsLog[0]));
        strncpy_s(g_ttsCommsLog[TTS_COMMS_LOG_MAX - 1], sizeof(g_ttsCommsLog[0]), line, _TRUNCATE);
    }
    g_ttsCommsRev++;
}

static int TtsIsRadioSilent(void)
{
    if (g_ttsMutedUntilTick == 0)
        return 0;
    if (GetTickCount64() >= g_ttsMutedUntilTick)
    {
        g_ttsMutedUntilTick = 0;
        return 0;
    }
    return 1;
}

static void TtsTrimString(char *s)
{
    char *start;
    size_t len;

    if (!s)
        return;
    start = s;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n')
        start++;
    if (start != s)
        memmove(s, start, strlen(start) + 1);
    len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n'))
        s[--len] = '\0';
}

/* Converts executable names like "chrome.exe" or "svchost.exe" into natural spoken names. */
static void TtsFormatProcessName(const char *exe, char *out, size_t outSize)
{
    static const struct
    {
        const char *raw;
        const char *spoken;
    } kFriendly[] = {
        {"svchost",        "Windows Service Host"},
        {"dwm",            "Desktop Window Manager"},
        {"msedge",         "Microsoft Edge"},
        {"msedgewebview2", "Edge WebView"},
        {"explorer",       "Windows Explorer"},
        {"csrss",          "Client Server Runtime"},
        {"lsass",          "Local Security Authority"},
        {"wininit",        "Windows Initialization"},
        {"taskmgr",        "Task Manager"},
        {"audiodg",        "Windows Audio"},
        {"conhost",        "Console Host"},
        {"cmd",            "Command Prompt"},
        {"powershell",     "PowerShell"},
        {"pwsh",           "PowerShell"},
        {"wsl",            "Windows Subsystem for Linux"},
        {"nvcontainer",    "NVIDIA Container"},
        {"chrome",         "Chrome"},
        {"firefox",        "Firefox"},
        {"code",           "VS Code"},
        {"discord",        "Discord"},
        {"spotify",        "Spotify"},
        {"steam",          "Steam"},
        {"winmon",         "WinMon"}
    };
    char base[128];
    size_t len, i;

    if (!out || outSize == 0)
        return;
    out[0] = '\0';
    if (!exe || !exe[0])
    {
        strncpy_s(out, outSize, "unknown process", _TRUNCATE);
        return;
    }

    strncpy_s(base, sizeof(base), exe, _TRUNCATE);
    len = strlen(base);
    if (len > 4 && _stricmp(base + len - 4, ".exe") == 0)
        base[len - 4] = '\0';

    for (i = 0; i < sizeof(kFriendly) / sizeof(kFriendly[0]); i++)
    {
        if (_stricmp(base, kFriendly[i].raw) == 0)
        {
            strncpy_s(out, outSize, kFriendly[i].spoken, _TRUNCATE);
            return;
        }
    }

    for (i = 0; base[i]; i++)
    {
        if (base[i] == '_' || base[i] == '-')
            base[i] = ' ';
    }
    strncpy_s(out, outSize, base, _TRUNCATE);
}

/* Checks if the user is in a fullscreen app, D3D game, or presentation mode. */
static int TtsIsFullscreenOrQuiet(void)
{
    typedef HRESULT(WINAPI *PfnQueryNotificationState)(int *);
    static HMODULE hShell = NULL;
    static PfnQueryNotificationState pQuery = NULL;
    static int tried = 0;
    int state = 0;

    if (!g_voiceConfig.pausarFullscreen)
        return 0;

    if (!tried)
    {
        tried = 1;
        hShell = GetModuleHandleA("shell32.dll");
        if (!hShell)
            hShell = LoadLibraryExA("shell32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (hShell)
            pQuery = (PfnQueryNotificationState)(void *)GetProcAddress(hShell, "SHQueryUserNotificationState");
    }
    if (pQuery && SUCCEEDED(pQuery(&state)))
    {
        /* 2 = QUNS_BUSY, 3 = QUNS_RUNNING_D3D_FULL_SCREEN, 4 = QUNS_PRESENTATION_MODE */
        if (state == 2 || state == 3 || state == 4)
            return 1;
    }
    return 0;
}

/* Builds safe SAPI 5 XML with escaped entities, natural sentence pauses and optional pitch/alert emphasis. */
static void TtsBuildSsml(const char *text, int pitch, int isAlert, char *out, size_t outSize)
{
    size_t pos = 0;
    const char *p;
    int effPitch = pitch + (isAlert ? 1 : 0);

    if (effPitch < -5) effPitch = -5;
    if (effPitch > 5)  effPitch = 5;

    if (!out || outSize < 64)
        return;
    out[0] = '\0';

    pos += (size_t)snprintf(out + pos, outSize - pos, "<pitch absmiddle=\"%d\">", effPitch * 2);
    if (isAlert && pos + 8 < outSize)
        pos += (size_t)snprintf(out + pos, outSize - pos, "<emph>");

    for (p = text; p && *p && pos + 32 < outSize; p++)
    {
        if (*p == '&')
            pos += (size_t)snprintf(out + pos, outSize - pos, "&amp;");
        else if (*p == '<')
            pos += (size_t)snprintf(out + pos, outSize - pos, "&lt;");
        else if (*p == '>')
            pos += (size_t)snprintf(out + pos, outSize - pos, "&gt;");
        else if (*p == '"')
            pos += (size_t)snprintf(out + pos, outSize - pos, "&quot;");
        else if (*p == '\'' )
            pos += (size_t)snprintf(out + pos, outSize - pos, "&apos;");
        else if (*p == '.' && p[1] == ' ')
        {
            pos += (size_t)snprintf(out + pos, outSize - pos, ". <silence msec=\"160\"/>");
            p++; /* skip space */
        }
        else
        {
            out[pos++] = *p;
            out[pos] = '\0';
        }
    }

    if (isAlert && pos + 8 < outSize)
        pos += (size_t)snprintf(out + pos, outSize - pos, "</emph>");
    if (pos + 10 < outSize)
        snprintf(out + pos, outSize - pos, "</pitch>");
}

/* Returns 1 if the SAPI/OneCore voice token is an English voice (primary LANGID == 0x09). */
static int TtsTokenIsEnglish(ISpObjectToken *pTok)
{
    ISpDataKey *pAttr = NULL;
    int isEn = 0;

    if (!pTok)
        return 0;

    if (SUCCEEDED(pTok->lpVtbl->OpenKey(pTok, L"Attributes", &pAttr)) && pAttr)
    {
        LPWSTR wLang = NULL;
        if (SUCCEEDED(pAttr->lpVtbl->GetStringValue(pAttr, L"Language", &wLang)) && wLang)
        {
            const wchar_t *p = wLang;
            while (*p)
            {
                wchar_t *end = NULL;
                unsigned long lcid;
                while (*p == L' ' || *p == L';' || *p == L',')
                    p++;
                if (!*p)
                    break;
                lcid = wcstoul(p, &end, 16);
                if (end > p)
                {
                    if ((lcid & 0x3FFUL) == 0x09UL) /* LANG_ENGLISH */
                    {
                        isEn = 1;
                        break;
                    }
                    p = end;
                }
                else
                {
                    p++;
                }
            }
            CoTaskMemFree(wLang);
        }
        pAttr->lpVtbl->Release(pAttr);
        return isEn;
    }

    /* Fallback if Attributes\Language is unavailable: check description text */
    {
        LPWSTR wDesc = NULL;
        if (SUCCEEDED(pTok->lpVtbl->GetStringValue(pTok, NULL, &wDesc)) && wDesc)
        {
            char desc[128];
            if (WideCharToMultiByte(CP_ACP, 0, wDesc, -1, desc, sizeof(desc), NULL, NULL) > 0)
            {
                char low[128];
                size_t i;
                for (i = 0; desc[i] && i + 1 < sizeof(low); i++)
                    low[i] = (char)tolower((unsigned char)desc[i]);
                low[i] = '\0';
                if (strstr(low, "english") != NULL)
                    isEn = 1;
            }
            CoTaskMemFree(wDesc);
        }
    }
    return isEn;
}

/* Finds and applies an English voice across Desktop and OneCore categories.
 * If vozAlvo is empty or not found among English voices, selects the first English voice. */
static void TtsAplicarVozNoObjeto(ISpVoice *pVoice, const char *vozAlvo)
{
    int catIdx;
    int pass;

    if (!pVoice)
        return;

    for (pass = (vozAlvo && vozAlvo[0]) ? 0 : 1; pass < 2; pass++)
    {
        for (catIdx = 0; catIdx < 2; catIdx++)
        {
            ISpObjectTokenCategory *pCat = NULL;
            IEnumSpObjectTokens *pEnum = NULL;
            int found = 0;

            if (SUCCEEDED(CoCreateInstance(&LOCAL_CLSID_SpObjectTokenCategory, NULL, CLSCTX_ALL,
                                           &LOCAL_IID_ISpObjectTokenCategory, (void **)&pCat)) &&
                pCat)
            {
                if (SUCCEEDED(pCat->lpVtbl->SetId(pCat, kTtsVoiceCategories[catIdx], FALSE)) &&
                    SUCCEEDED(pCat->lpVtbl->EnumTokens(pCat, NULL, NULL, &pEnum)) && pEnum)
                {
                    ISpObjectToken *pTok = NULL;
                    ULONG fetched = 0;
                    while (pEnum->lpVtbl->Next(pEnum, 1, &pTok, &fetched) == S_OK && fetched == 1 && pTok)
                    {
                        int matched = 0;
                        if (TtsTokenIsEnglish(pTok))
                        {
                            if (pass == 1)
                            {
                                matched = 1;
                            }
                            else
                            {
                                LPWSTR wDesc = NULL;
                                if (SUCCEEDED(pTok->lpVtbl->GetStringValue(pTok, NULL, &wDesc)) && wDesc)
                                {
                                    char desc[128];
                                    if (WideCharToMultiByte(CP_ACP, 0, wDesc, -1, desc, sizeof(desc), NULL, NULL) > 0)
                                    {
                                        if (_stricmp(desc, vozAlvo) == 0)
                                            matched = 1;
                                    }
                                    CoTaskMemFree(wDesc);
                                }
                            }
                        }
                        if (matched)
                        {
                            pVoice->lpVtbl->SetVoice(pVoice, pTok);
                            pTok->lpVtbl->Release(pTok);
                            found = 1;
                            break;
                        }
                        pTok->lpVtbl->Release(pTok);
                    }
                    pEnum->lpVtbl->Release(pEnum);
                }
                pCat->lpVtbl->Release(pCat);
            }
            if (found)
                return;
        }
    }

    pVoice->lpVtbl->SetVoice(pVoice, NULL);
}

/* Enumerates only English SAPI 5 voices (Desktop + Windows 10/11 OneCore), deduplicated. */
static int TtsEnumerarVozes(char nomes[][128], int maxVozes)
{
    HRESULT hrCo;
    int count = 0;
    int catIdx;

    if (!nomes || maxVozes <= 0)
        return 0;

    hrCo = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    for (catIdx = 0; catIdx < 2 && count < maxVozes; catIdx++)
    {
        ISpObjectTokenCategory *pCat = NULL;
        IEnumSpObjectTokens *pEnum = NULL;

        if (SUCCEEDED(CoCreateInstance(&LOCAL_CLSID_SpObjectTokenCategory, NULL, CLSCTX_ALL,
                                       &LOCAL_IID_ISpObjectTokenCategory, (void **)&pCat)) &&
            pCat)
        {
            if (SUCCEEDED(pCat->lpVtbl->SetId(pCat, kTtsVoiceCategories[catIdx], FALSE)) &&
                SUCCEEDED(pCat->lpVtbl->EnumTokens(pCat, NULL, NULL, &pEnum)) && pEnum)
            {
                ISpObjectToken *pTok = NULL;
                ULONG fetched = 0;
                while (count < maxVozes &&
                       pEnum->lpVtbl->Next(pEnum, 1, &pTok, &fetched) == S_OK && fetched == 1 && pTok)
                {
                    if (TtsTokenIsEnglish(pTok))
                    {
                        LPWSTR wDesc = NULL;
                        if (SUCCEEDED(pTok->lpVtbl->GetStringValue(pTok, NULL, &wDesc)) && wDesc)
                        {
                            char desc[128];
                            if (WideCharToMultiByte(CP_ACP, 0, wDesc, -1, desc, sizeof(desc), NULL, NULL) > 0 &&
                                desc[0])
                            {
                                int dup = 0, k;
                                for (k = 0; k < count; k++)
                                    if (_stricmp(nomes[k], desc) == 0) { dup = 1; break; }
                                if (!dup)
                                {
                                    strncpy_s(nomes[count], 128, desc, _TRUNCATE);
                                    count++;
                                }
                            }
                            CoTaskMemFree(wDesc);
                        }
                    }
                    pTok->lpVtbl->Release(pTok);
                }
                pEnum->lpVtbl->Release(pEnum);
            }
            pCat->lpVtbl->Release(pCat);
        }
    }

    if (SUCCEEDED(hrCo))
        CoUninitialize();
    return count;
}

static DWORD WINAPI TtsWorkerThread(LPVOID arg)
{
    HRESULT hrCo;
    ISpVoice *pVoice = NULL;
    char lastVoiceName[128] = "\x01";
    (void)arg;

    hrCo = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(CoCreateInstance(&LOCAL_CLSID_SpVoice, NULL, CLSCTX_ALL,
                                   &LOCAL_IID_ISpVoice, (void **)&pVoice)) &&
        pVoice)
    {
        for (;;)
        {
            TtsQueueItem item;
            char localVoice[128];
            int hasItem = 0;
            int doSilence = 0;
            int doInterrupt = 0;
            int rate, pitch, vol;

            EnterCriticalSection(&g_ttsLock);
            doSilence = g_ttsPendingSilence;
            g_ttsPendingSilence = 0;
            doInterrupt = g_ttsPendingInterrupt;
            g_ttsPendingInterrupt = 0;
            if (!doSilence && g_ttsQueueCount > 0)
            {
                int i;
                item = g_ttsQueue[0];
                for (i = 1; i < g_ttsQueueCount; i++)
                    g_ttsQueue[i - 1] = g_ttsQueue[i];
                g_ttsQueueCount--;
                hasItem = 1;
            }
            strncpy_s(localVoice, sizeof(localVoice), g_voiceConfig.vozNome, _TRUNCATE);
            rate = g_voiceConfig.velocidade;
            pitch = g_voiceConfig.tom;
            vol = g_voiceConfig.volume;
            LeaveCriticalSection(&g_ttsLock);

            if (InterlockedCompareExchange(&g_ttsStop, 0, 0))
                break;

            if (doSilence)
            {
                pVoice->lpVtbl->Speak(pVoice, L"", SPF_ASYNC | SPF_PURGEBEFORESPEAK, NULL);
                continue;
            }

            if (!hasItem)
            {
                WaitForSingleObject(g_ttsEvent, INFINITE);
                if (InterlockedCompareExchange(&g_ttsStop, 0, 0))
                    break;
                continue;
            }

            if (item.text[0])
            {
                char xmlBuf[1536];
                WCHAR wbuf[1536];

                if (strcmp(lastVoiceName, localVoice) != 0)
                {
                    TtsAplicarVozNoObjeto(pVoice, localVoice);
                    strncpy_s(lastVoiceName, sizeof(lastVoiceName), localVoice, _TRUNCATE);
                }

                if (rate < -10) rate = -10;
                if (rate > 10)  rate = 10;
                if (pitch < -5) pitch = -5;
                if (pitch > 5)  pitch = 5;
                if (vol < 0)    vol = 0;
                if (vol > 100)  vol = 100;

                pVoice->lpVtbl->SetRate(pVoice, (long)rate);
                pVoice->lpVtbl->SetVolume(pVoice, (USHORT)vol);

                TtsBuildSsml(item.text, pitch, item.isAlert, xmlBuf, sizeof(xmlBuf));
                if (MultiByteToWideChar(CP_ACP, 0, xmlBuf, -1, wbuf, 1536) > 0)
                {
                    DWORD flags = SPF_ASYNC | SPF_IS_XML;
                    if (doInterrupt)
                        flags |= SPF_PURGEBEFORESPEAK;
                    pVoice->lpVtbl->Speak(pVoice, wbuf, flags, NULL);

                    /* Wait until speech finishes, waking immediately on stop, silence, or urgent interrupt */
                    while (pVoice->lpVtbl->WaitUntilDone(pVoice, 50) == S_FALSE)
                    {
                        int wake = 0;
                        if (InterlockedCompareExchange(&g_ttsStop, 0, 0))
                            break;
                        EnterCriticalSection(&g_ttsLock);
                        if (g_ttsPendingSilence || g_ttsPendingInterrupt)
                            wake = 1;
                        LeaveCriticalSection(&g_ttsLock);
                        if (wake)
                            break;
                    }
                }
            }
        }

        pVoice->lpVtbl->Speak(pVoice, L"", SPF_ASYNC | SPF_PURGEBEFORESPEAK, NULL);
        pVoice->lpVtbl->Release(pVoice);
    }

    if (SUCCEEDED(hrCo))
        CoUninitialize();
    return 0;
}

void TtsIniciar(void)
{
    if (!g_ttsLockReady)
    {
        InitializeCriticalSection(&g_ttsLock);
        g_ttsLockReady = 1;
    }
    if (!g_ttsEvent)
        g_ttsEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!g_ttsThread && g_ttsEvent)
    {
        InterlockedExchange(&g_ttsStop, 0);
        g_ttsThread = CreateThread(NULL, 0, TtsWorkerThread, NULL, 0, NULL);
    }
}

void TtsTerminar(void)
{
    if (g_ttsThread)
    {
        InterlockedExchange(&g_ttsStop, 1);
        if (g_ttsEvent)
            SetEvent(g_ttsEvent);
        WaitForSingleObject(g_ttsThread, 800);
        CloseHandle(g_ttsThread);
        g_ttsThread = NULL;
    }
    if (g_ttsEvent)
    {
        CloseHandle(g_ttsEvent);
        g_ttsEvent = NULL;
    }
    if (g_ttsLockReady)
    {
        DeleteCriticalSection(&g_ttsLock);
        g_ttsLockReady = 0;
    }
}

/* Enqueues text with priority. If interrupt != 0, clears lower-priority queued items and interrupts playback. */
static void TtsEnfileirar(const char *texto, int priority, int isAlert, int interrupt)
{
    int i, insertPos;
    ULONGLONG now;

    if (!texto || !texto[0])
        return;

    now = GetTickCount64();
    /* Respect Radio Silence for non-manual / non-urgent chatter */
    if (!interrupt && priority < TTS_PRIO_URGENT && TtsIsRadioSilent())
        return;

    /* Anti-repeat deduplication: skip identical phrasing within 12 seconds unless forced */
    if (!interrupt && g_ttsLastSpokenText[0] &&
        _stricmp(g_ttsLastSpokenText, texto) == 0 &&
        (now - g_ttsLastSpokenTick) < 12000ULL)
        return;

    strncpy_s(g_ttsLastSpokenText, sizeof(g_ttsLastSpokenText), texto, _TRUNCATE);
    g_ttsLastSpokenTick = now;
    TtsCommsAppend("WINMON", texto);

    if (!g_ttsThread)
        TtsIniciar();
    if (!g_ttsLockReady || !g_ttsEvent)
        return;

    EnterCriticalSection(&g_ttsLock);
    g_ttsPendingSilence = 0;

    if (interrupt)
    {
        /* Keep only queued items with strictly higher priority, drop the rest */
        int kept = 0;
        for (i = 0; i < g_ttsQueueCount; i++)
        {
            if (g_ttsQueue[i].priority > priority)
                g_ttsQueue[kept++] = g_ttsQueue[i];
        }
        g_ttsQueueCount = kept;
        g_ttsPendingInterrupt = 1;
    }

    /* Drop lowest-priority item if queue is full */
    if (g_ttsQueueCount >= TTS_QUEUE_MAX)
    {
        if (g_ttsQueue[TTS_QUEUE_MAX - 1].priority <= priority)
            g_ttsQueueCount = TTS_QUEUE_MAX - 1;
        else
        {
            LeaveCriticalSection(&g_ttsLock);
            return;
        }
    }

    /* Insert ordered by descending priority (FIFO within same priority) */
    insertPos = g_ttsQueueCount;
    while (insertPos > 0 && g_ttsQueue[insertPos - 1].priority < priority)
    {
        g_ttsQueue[insertPos] = g_ttsQueue[insertPos - 1];
        insertPos--;
    }
    strncpy_s(g_ttsQueue[insertPos].text, sizeof(g_ttsQueue[insertPos].text), texto, _TRUNCATE);
    g_ttsQueue[insertPos].priority = priority;
    g_ttsQueue[insertPos].isAlert = isAlert ? 1 : 0;
    g_ttsQueueCount++;
    LeaveCriticalSection(&g_ttsLock);

    SetEvent(g_ttsEvent);
}

static void TtsFalar(const char *texto, int urgente)
{
    TtsEnfileirar(texto,
                  urgente ? TTS_PRIO_URGENT : TTS_PRIO_LOW,
                  0,
                  urgente ? 1 : 0);
}

static void TtsSilenciar(void)
{
    if (!g_ttsLockReady || !g_ttsEvent)
        return;
    EnterCriticalSection(&g_ttsLock);
    g_ttsQueueCount = 0;
    g_ttsPendingInterrupt = 0;
    g_ttsPendingSilence = 1;
    LeaveCriticalSection(&g_ttsLock);
    SetEvent(g_ttsEvent);
}

int TtsEstaAtivo(void)
{
    return g_voiceConfig.ativo ? 1 : 0;
}

void TtsAtualizarBotaoUI(void)
{
    if (hBtnVoice)
    {
        char txt[32];
        snprintf(txt, sizeof(txt), "Voice: %s", g_voiceConfig.ativo ? "ON" : "OFF");
        SetWindowTextA(hBtnVoice, txt);
        InvalidateRect(hBtnVoice, NULL, FALSE);
    }
}

static void TtsGravarConfig(void)
{
    char val[32];
#define WVZ(k, v)                                                \
    do                                                           \
    {                                                            \
        snprintf(val, sizeof(val), "%d", (int)(v));              \
        WritePrivateProfileStringA("Voz", k, val, INI_FICHEIRO); \
    } while (0)
    WVZ("Ativo", g_voiceConfig.ativo);
    WVZ("Alertas", g_voiceConfig.falarAlertas);
    WVZ("AnunciarAbas", g_voiceConfig.anunciarAbas);
    WVZ("Eventos", g_voiceConfig.falarEventos);
    WVZ("Processos", g_voiceConfig.falarProcessos);
    WVZ("Conexoes", g_voiceConfig.falarConexoes);
    WVZ("ConexoesTodas", g_voiceConfig.falarConexoesTodas);
    WVZ("Pesquisas", g_voiceConfig.falarPesquisas);
    WVZ("PausarFullscreen", g_voiceConfig.pausarFullscreen);
    WVZ("Velocidade", g_voiceConfig.velocidade);
    WVZ("Tom", g_voiceConfig.tom);
    WVZ("Volume", g_voiceConfig.volume);
    WVZ("ResumoIntervaloS", g_voiceConfig.resumoIntervaloS);
    WVZ("UserNameAsked", g_voiceConfig.userNameAsked);
    WritePrivateProfileStringA("Voz", "VozNome", g_voiceConfig.vozNome, INI_FICHEIRO);
    WritePrivateProfileStringA("Voz", "UserName", g_voiceConfig.userName, INI_FICHEIRO);
#undef WVZ
}

/* First-time username prompt dialog for voice greetings */
#define IDC_VOZ_PROMPT_USER 7220

static INT_PTR CALLBACK DialogoNomeUtilizadorProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        char defName[64] = {0};
        DWORD len = (DWORD)sizeof(defName);
        UiApplyWindowFrame(hDlg);
        if (g_voiceConfig.userName[0])
            strncpy_s(defName, sizeof(defName), g_voiceConfig.userName, _TRUNCATE);
        else if (!GetUserNameA(defName, &len))
            defName[0] = '\0';
        SetDlgItemTextA(hDlg, IDC_VOZ_PROMPT_USER, defName);
        SendDlgItemMessageA(hDlg, IDC_VOZ_PROMPT_USER, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(hDlg, IDC_VOZ_PROMPT_USER));
        return FALSE;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK)
        {
            char buf[64] = {0};
            GetDlgItemTextA(hDlg, IDC_VOZ_PROMPT_USER, buf, sizeof(buf));
            TtsTrimString(buf);
            strncpy_s(g_voiceConfig.userName, sizeof(g_voiceConfig.userName), buf, _TRUNCATE);
            g_voiceConfig.userNameAsked = 1;
            TtsGravarConfig();
            EndDialog(hDlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL)
        {
            g_voiceConfig.userNameAsked = 1;
            TtsGravarConfig();
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        break;
    case WM_CLOSE:
        g_voiceConfig.userNameAsked = 1;
        TtsGravarConfig();
        EndDialog(hDlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

static void MostrarDialogoNomeUtilizador(HWND hwndPai)
{
    static WORD b[512];
    WORD *p = b;
#define WSTR_U(s)                \
    do                           \
    {                            \
        const wchar_t *q = (s);  \
        while (*q)               \
            *p++ = (WORD) * q++; \
        *p++ = 0;                \
    } while (0)
#define AL_U()                  \
    do                          \
    {                           \
        if (((ULONG_PTR)p) & 2) \
            p++;                \
    } while (0)
#define CTRL_U(st, ex, xx, yy, ww, hh, iid, cls, txt) \
    do                                                \
    {                                                 \
        AL_U();                                       \
        DLGITEMTEMPLATE *it = (DLGITEMTEMPLATE *)p;   \
        it->style = (st);                             \
        it->dwExtendedStyle = (ex);                   \
        it->x = (xx);                                 \
        it->y = (yy);                                 \
        it->cx = (ww);                                \
        it->cy = (hh);                                \
        it->id = (iid);                               \
        p += sizeof(DLGITEMTEMPLATE) / sizeof(WORD);  \
        *p++ = 0xFFFF;                                \
        *p++ = (cls);                                 \
        WSTR_U(txt);                                  \
        *p++ = 0;                                     \
    } while (0)

    DLGTEMPLATE *d = (DLGTEMPLATE *)p;
    d->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
    d->dwExtendedStyle = 0;
    d->cdit = 4;
    d->x = 0;
    d->y = 0;
    d->cx = 220;
    d->cy = 82;
    p += sizeof(DLGTEMPLATE) / sizeof(WORD);
    *p++ = 0;
    *p++ = 0;
    WSTR_U(L"WinMon - Welcome");
    *p++ = 9;
    WSTR_U(L"Segoe UI");

    CTRL_U(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 12, 196, 12, -1, 0x0082, L"Enter your username for voice greetings:");
    CTRL_U(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 12, 28, 196, 14, IDC_VOZ_PROMPT_USER, 0x0081, L"");
    CTRL_U(WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 96, 54, 54, 16, IDOK, 0x0080, L"Save");
    CTRL_U(WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 154, 54, 54, 16, IDCANCEL, 0x0080, L"Skip");

    DialogBoxIndirectA(GetModuleHandle(NULL), (LPDLGTEMPLATE)b, hwndPai, DialogoNomeUtilizadorProc);
#undef WSTR_U
#undef AL_U
#undef CTRL_U
}

static void TtsFalarSaudacao(void)
{
    static const char *kGreetTail[] = {
        "WinMon tactical telemetry is online and standing by.",
        "All sensors locked and green. Ready for orders.",
        "Command center active. Hardware and perimeter monitoring engaged.",
        "Telemetry grid online. Standing by for tasking."
    };
    SYSTEMTIME st;
    const char *tod;
    const char *tail = TtsPick(POOL_GREETING, kGreetTail, (int)(sizeof(kGreetTail) / sizeof(kGreetTail[0])));
    char msg[240];

    GetLocalTime(&st);
    if (st.wHour >= 5 && st.wHour < 12)
        tod = "Good morning";
    else if (st.wHour >= 12 && st.wHour < 18)
        tod = "Good afternoon";
    else
        tod = "Good evening";

    snprintf(msg, sizeof(msg), "%s, %s. %s", tod, TtsCallsign(), tail);
    TtsEnfileirar(msg, TTS_PRIO_URGENT, 0, 1);
}

void TtsCarregarConfig(void)
{
    char val[32];
    GetPrivateProfileStringA("Voz", "Ativo", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.ativo = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "Alertas", "1", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.falarAlertas = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "AnunciarAbas", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.anunciarAbas = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "Eventos", "1", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.falarEventos = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "Processos", "1", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.falarProcessos = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "Conexoes", "1", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.falarConexoes = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "ConexoesTodas", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.falarConexoesTodas = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "Pesquisas", "1", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.falarPesquisas = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "PausarFullscreen", "1", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.pausarFullscreen = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "Velocidade", "1", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.velocidade = atoi(val);
    GetPrivateProfileStringA("Voz", "Tom", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.tom = atoi(val);
    GetPrivateProfileStringA("Voz", "Volume", "85", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.volume = atoi(val);
    GetPrivateProfileStringA("Voz", "ResumoIntervaloS", "60", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.resumoIntervaloS = atoi(val);
    GetPrivateProfileStringA("Voz", "VozNome", "", g_voiceConfig.vozNome, sizeof(g_voiceConfig.vozNome), INI_FICHEIRO);
    GetPrivateProfileStringA("Voz", "UserName", "", g_voiceConfig.userName, sizeof(g_voiceConfig.userName), INI_FICHEIRO);
    TtsTrimString(g_voiceConfig.userName);
    GetPrivateProfileStringA("Voz", "UserNameAsked", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.userNameAsked = (atoi(val) != 0) || (g_voiceConfig.userName[0] != '\0');

    if (g_voiceConfig.velocidade < -5) g_voiceConfig.velocidade = -5;
    if (g_voiceConfig.velocidade > 5)  g_voiceConfig.velocidade = 5;
    if (g_voiceConfig.tom < -5)        g_voiceConfig.tom = -5;
    if (g_voiceConfig.tom > 5)         g_voiceConfig.tom = 5;
    if (g_voiceConfig.volume < 0)      g_voiceConfig.volume = 0;
    if (g_voiceConfig.volume > 100)    g_voiceConfig.volume = 100;
    if (g_voiceConfig.resumoIntervaloS < 0) g_voiceConfig.resumoIntervaloS = 0;

    if (g_voiceConfig.ativo)
    {
        TtsIniciar();
        TtsFalarSaudacao();
    }
    TtsAtualizarBotaoUI();
}

/* Finds the current top CPU process name (spoken format) and percent. */
static int TtsFindTopCpuProcess(char *spokenOut, size_t outSize, double *pctOut)
{
    int i, best = -1;
    for (i = 0; i < totalListaProcessos; i++)
    {
        if (best < 0 || listaProcessos[i].cpuPercent > listaProcessos[best].cpuPercent)
            best = i;
    }
    if (best >= 0 && listaProcessos[best].exeFile[0])
    {
        TtsFormatProcessName(listaProcessos[best].exeFile, spokenOut, outSize);
        if (pctOut)
            *pctOut = listaProcessos[best].cpuPercent;
        return 1;
    }
    return 0;
}

/* Finds the current top RAM process name (spoken format) and MB. */
static int TtsFindTopRamProcess(char *spokenOut, size_t outSize, SIZE_T *mbOut)
{
    int i, best = -1;
    for (i = 0; i < totalListaProcessos; i++)
    {
        if (best < 0 || listaProcessos[i].memUsageMB > listaProcessos[best].memUsageMB)
            best = i;
    }
    if (best >= 0 && listaProcessos[best].exeFile[0])
    {
        TtsFormatProcessName(listaProcessos[best].exeFile, spokenOut, outSize);
        if (mbOut)
            *mbOut = listaProcessos[best].memUsageMB;
        return 1;
    }
    return 0;
}

/* Context-aware spoken diagnostics (Ctrl+R): adapts to the active tab */
void TtsLerResumoAgora(void)
{
    char frase[740];
    char parte[200];
    char procName[96];
    double temp = ObterTemperaturaMaxima();
    double discoMB = (ultimoDiskRead + ultimoDiskWrite) / 1048576.0;
    double redeMB = (ultimoNetDown + ultimoNetUp) / 1048576.0;
    SYSTEM_POWER_STATUS pwr;

    frase[0] = '\0';

    if (abaAtual == 1) /* CPU */
    {
        double topCpu = 0.0;
        snprintf(frase, sizeof(frase), "CPU status. Total usage %.0f percent", ultimoCpuPercent);
        if (ultimoCpuFreqMHz > 0.0)
        {
            snprintf(parte, sizeof(parte), " at %.2f gigahertz", ultimoCpuFreqMHz / 1000.0);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        snprintf(parte, sizeof(parte), " across %d logical cores", numProcessadores);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        if (TtsFindTopCpuProcess(procName, sizeof(procName), &topCpu) && topCpu >= 1.0)
        {
            snprintf(parte, sizeof(parte), ". Top process is %s at %.0f percent", procName, topCpu);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        strncat_s(frase, sizeof(frase), ".", _TRUNCATE);
    }
    else if (abaAtual == 2) /* Memory */
    {
        MEMORYSTATUSEX ms;
        SIZE_T topMb = 0;
        ms.dwLength = sizeof(ms);
        snprintf(frase, sizeof(frase), "Memory status. RAM usage is %.0f percent", ultimoRamPercent);
        if (GlobalMemoryStatusEx(&ms))
        {
            double totGB = (double)ms.ullTotalPhys / 1073741824.0;
            double usedGB = (double)(ms.ullTotalPhys - ms.ullAvailPhys) / 1073741824.0;
            snprintf(parte, sizeof(parte), ", %.1f of %.1f gigabytes used", usedGB, totGB);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        if (TtsFindTopRamProcess(procName, sizeof(procName), &topMb) && topMb > 0)
        {
            snprintf(parte, sizeof(parte), ". Top consumer is %s using %lu megabytes", procName, (unsigned long)topMb);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        strncat_s(frase, sizeof(frase), ".", _TRUNCATE);
    }
    else if (abaAtual == 3) /* Temperature */
    {
        if (temp > 0.5)
            snprintf(frase, sizeof(frase), "Temperature status. Maximum temperature is %.0f degrees across %d thermal zones.",
                     temp, numZonasTemp);
        else
            snprintf(frase, sizeof(frase), "Temperature sensors are currently unavailable.");
    }
    else if (abaAtual == 4) /* Disk */
    {
        snprintf(frase, sizeof(frase),
                 "Disk status. Reading %.1f and writing %.1f megabytes per second.",
                 ultimoDiskRead / 1048576.0, ultimoDiskWrite / 1048576.0);
    }
    else if (abaAtual == 5) /* Network */
    {
        PingEstado pe;
        WifiEstado we;
        PingWifiObter(&pe, &we);
        snprintf(frase, sizeof(frase),
                 "Network status. Download %.1f and upload %.1f megabytes per second",
                 ultimoNetDown / 1048576.0, ultimoNetUp / 1048576.0);
        if (pe.ativo && !pe.semGateway && !isnan(pe.ultimoMs))
        {
            if (pe.ultimoMs < 0.0)
                snprintf(parte, sizeof(parte), ". Ping packet lost");
            else
                snprintf(parte, sizeof(parte), ". Ping %.0f milliseconds, loss %.0f percent",
                         pe.ultimoMs, pe.perdaJanela);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        if (we.adaptador && we.ligado)
        {
            snprintf(parte, sizeof(parte), ". Connected to Wi-Fi %s at %d percent signal",
                     we.ssid, we.qualidade);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        strncat_s(frase, sizeof(frase), ".", _TRUNCATE);
    }
    else if (abaAtual == 6) /* GPU */
    {
        snprintf(frase, sizeof(frase),
                 "GPU status. 3D at %.0f percent, copy %.0f, encode %.0f, decode %.0f percent",
                 ultimoGpuPercent, ultimoGpuCopy, ultimoGpuEncode, ultimoGpuDecode);
        if (ultimaVramUsadaMB >= 0.0)
        {
            if (g_vramTotalMB >= 1024.0)
                snprintf(parte, sizeof(parte), ". Video memory %.1f of %.1f gigabytes",
                         ultimaVramUsadaMB / 1024.0, g_vramTotalMB / 1024.0);
            else
                snprintf(parte, sizeof(parte), ". Video memory %.0f megabytes", ultimaVramUsadaMB);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        strncat_s(frase, sizeof(frase), ".", _TRUNCATE);
    }
    else if (abaAtual == 7) /* Processes */
    {
        double topCpu = 0.0;
        SIZE_T topMb = 0;
        snprintf(frase, sizeof(frase), "Processes status. %d active processes", totalListaProcessos);
        if (TtsFindTopCpuProcess(procName, sizeof(procName), &topCpu) && topCpu >= 0.5)
        {
            snprintf(parte, sizeof(parte), ". Highest CPU is %s at %.0f percent", procName, topCpu);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        if (TtsFindTopRamProcess(procName, sizeof(procName), &topMb) && topMb > 0)
        {
            snprintf(parte, sizeof(parte), ". Highest memory is %s at %lu megabytes", procName, (unsigned long)topMb);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        strncat_s(frase, sizeof(frase), ".", _TRUNCATE);
    }
    else if (abaAtual == 12) /* Battery */
    {
        if (GetSystemPowerStatus(&pwr) && pwr.BatteryFlag != 128 && pwr.BatteryLifePercent <= 100)
        {
            snprintf(frase, sizeof(frase), "Battery at %u percent, %s",
                     (unsigned)pwr.BatteryLifePercent,
                     pwr.ACLineStatus == 1 ? "plugged in" : "on battery");
            if (pwr.BatteryLifeTime != (DWORD)-1)
            {
                DWORD mins = pwr.BatteryLifeTime / 60;
                snprintf(parte, sizeof(parte), ", about %lu hours and %lu minutes remaining",
                         (unsigned long)(mins / 60), (unsigned long)(mins % 60));
                strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
            }
            strncat_s(frase, sizeof(frase), ".", _TRUNCATE);
        }
        else
            snprintf(frase, sizeof(frase), "No battery detected. Desktop power connected.");
    }
    else /* Overview & other tabs: full tactical sitrep */
    {
        double topCpu = 0.0;
        SystemHealthSnapshot hs;
        GamingFpsSnapshot fpsSnap;
        PowerBatterySnapshot pwrSnap;
        const char *opener = TtsPick(POOL_SITREP_OPEN, kPoolSitrepOpen, (int)(sizeof(kPoolSitrepOpen) / sizeof(kPoolSitrepOpen[0])));

        HealthEngine_GetSnapshot(&hs);
        GamingPower_GetFpsSnapshot(&fpsSnap);
        GamingPower_GetPowerSnapshot(&pwrSnap);

        snprintf(frase, sizeof(frase),
                 "%s %s. Health grade %s, score %d. CPU at %.0f percent",
                 opener,
                 alertaGlobalAtivo ? "Be advised, alert active" : "Condition green",
                 hs.grade[0] ? hs.grade : "A", hs.overallScore,
                 ultimoCpuPercent);
        if (ultimoCpuFreqMHz > 0.0)
        {
            snprintf(parte, sizeof(parte), " at %.2f gigahertz", ultimoCpuFreqMHz / 1000.0);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        snprintf(parte, sizeof(parte), ". Memory %.0f percent, GPU %.0f percent",
                 ultimoRamPercent, ultimoGpuPercent);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        if (fpsSnap.active && fpsSnap.fps > 1.0)
        {
            snprintf(parte, sizeof(parte), ", running %.0f frames per second", fpsSnap.fps);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        if (temp > 0.5)
        {
            snprintf(parte, sizeof(parte), ". Thermals %.0f degrees", temp);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        if (TtsFindTopCpuProcess(procName, sizeof(procName), &topCpu) && topCpu >= 3.0)
        {
            snprintf(parte, sizeof(parte), ". Primary load is %s at %.0f percent", procName, topCpu);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        if (pwrSnap.hasBattery)
        {
            snprintf(parte, sizeof(parte), ". Battery %d percent", pwrSnap.percent);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
            if (fabs(pwrSnap.watts) > 0.5)
            {
                snprintf(parte, sizeof(parte), " drawing %.1f watts", fabs(pwrSnap.watts));
                strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
            }
        }
        snprintf(parte, sizeof(parte), ". Disk %.1f, network %.1f megabytes per second. Standing by.",
                 discoMB, redeMB);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
    }

    TtsEnfileirar(frase, TTS_PRIO_URGENT, 0, 1);
}

void TtsAnunciarNovoDispositivoLan(int count)
{
    static const char *kLanAlert[] = {
        "Be advised. Unidentified contact on local subnet.",
        "Perimeter alert. New host detected on the LAN.",
        "Heads up, operator. Fresh device spotted on local network."
    };
    char msg[180];
    if (!g_voiceConfig.ativo || !g_voiceConfig.falarEventos || count <= 0)
        return;
    if (count == 1)
        snprintf(msg, sizeof(msg), "%s One new device online.",
                 TtsPick(POOL_LAN_CONTACT, kLanAlert, (int)(sizeof(kLanAlert) / sizeof(kLanAlert[0]))));
    else
        snprintf(msg, sizeof(msg), "%s %d new devices online.",
                 TtsPick(POOL_LAN_CONTACT, kLanAlert, (int)(sizeof(kLanAlert) / sizeof(kLanAlert[0]))), count);
    TtsEnfileirar(msg, TTS_PRIO_NORMAL, 1, 0);
}

static const char *TtsPortServiceName(WORD port)
{
    switch (port)
    {
    case 21:    return "FTP";
    case 22:    return "SSH";
    case 23:    return "Telnet";
    case 25:    return "SMTP";
    case 53:    return "DNS";
    case 80:    return "HTTP";
    case 110:   return "POP3";
    case 143:   return "IMAP";
    case 443:   return "HTTPS";
    case 445:   return "SMB";
    case 1433:  return "SQL Server";
    case 3306:  return "MySQL";
    case 3389:  return "Remote Desktop";
    case 5432:  return "PostgreSQL";
    case 5900:  return "VNC";
    case 6379:  return "Redis";
    case 8080:  return "HTTP proxy";
    case 8443:  return "HTTPS alternate";
    case 27017: return "MongoDB";
    default:    return NULL;
    }
}

/* Tracks processes that have already established external network connections.
 * Returns 1 if this is the first external connection seen for this process. */
int TtsRegistrarProcessoRede(const char *proc)
{
    int i, slot;
    ULONGLONG now;

    if (!proc || !proc[0])
        return 0;

    now = GetTickCount64();
    for (i = 0; i < g_ttsKnownNetProcCount; i++)
    {
        if (_stricmp(g_ttsKnownNetProcs[i].proc, proc) == 0)
        {
            g_ttsKnownNetProcs[i].lastSeenTick = now;
            return 0;
        }
    }

    if (g_ttsKnownNetProcCount < TTS_KNOWN_NET_PROCS_MAX)
    {
        slot = g_ttsKnownNetProcCount++;
    }
    else
    {
        int oldest = 0;
        for (i = 1; i < g_ttsKnownNetProcCount; i++)
        {
            if (g_ttsKnownNetProcs[i].lastSeenTick < g_ttsKnownNetProcs[oldest].lastSeenTick)
                oldest = i;
        }
        slot = oldest;
    }
    strncpy_s(g_ttsKnownNetProcs[slot].proc, sizeof(g_ttsKnownNetProcs[slot].proc), proc, _TRUNCATE);
    g_ttsKnownNetProcs[slot].lastSeenTick = now;
    return 1;
}

static int TtsFilaPendente(void)
{
    int count = 0;
    if (!g_ttsLockReady)
        return 0;
    EnterCriticalSection(&g_ttsLock);
    count = g_ttsQueueCount;
    LeaveCriticalSection(&g_ttsLock);
    return count;
}

void TtsAnunciarNovasConexoes(const char *proc, DWORD pid, const char *remoto,
                                     int portaIncomum, int novoApp, int extraCount)
{
    ULONGLONG agora;
    char ip[64];
    char procSpoken[96];
    char msg[320];
    char extra[64];
    const char *colon;
    const char *svc;
    WORD port = 0;

    (void)pid;

    if (!g_voiceConfig.ativo || !g_voiceConfig.falarConexoes)
        return;
    if (!remoto || !remoto[0] || strcmp(remoto, "*") == 0)
        return;

    /* Option A (default): only announce unusual/high-risk ports or the first
     * external connection of an app. Verbose mode announces all deduplicated
     * external connections with stricter rate-limiting. */
    if (!portaIncomum && !novoApp && !g_voiceConfig.falarConexoesTodas)
        return;

    if (!portaIncomum && TtsIsFullscreenOrQuiet())
        return;

    /* Avoid piling up stale normal connection announcements when speech queue is busy */
    if (!portaIncomum && TtsFilaPendente() >= 2)
        return;

    agora = GetTickCount64();
    if (portaIncomum)
    {
        if (g_ttsLastRiskConnSpeakTick != 0 && (agora - g_ttsLastRiskConnSpeakTick) < 15000ULL)
            return;
        g_ttsLastRiskConnSpeakTick = agora;
    }
    else
    {
        ULONGLONG cooldown = g_voiceConfig.falarConexoesTodas ? 20000ULL : 15000ULL;
        if (g_ttsLastConnSpeakTick != 0 && (agora - g_ttsLastConnSpeakTick) < cooldown)
            return;
        g_ttsLastConnSpeakTick = agora;
    }

    if (!CxExtrairIP(remoto, ip, sizeof(ip)))
        strncpy_s(ip, sizeof(ip), remoto, _TRUNCATE);
    colon = strrchr(remoto, ':');
    if (colon && colon[1])
        port = (WORD)atoi(colon + 1);

    TtsFormatProcessName(proc, procSpoken, sizeof(procSpoken));
    svc = TtsPortServiceName(port);
    extra[0] = '\0';

    if (portaIncomum)
    {
        if (extraCount > 0)
            snprintf(extra, sizeof(extra), " Plus %d more.", extraCount);
        if (svc)
            snprintf(msg, sizeof(msg),
                     "Warning. %s connected to %s on unusual port %u, %s.%s",
                     procSpoken, ip, (unsigned)port, svc, extra);
        else
            snprintf(msg, sizeof(msg),
                     "Warning. %s connected to %s on unusual port %u.%s",
                     procSpoken, ip, (unsigned)port, extra);
        TtsEnfileirar(msg, TTS_PRIO_URGENT, 1, 0);
    }
    else
    {
        if (extraCount > 0)
        {
            if (novoApp && !g_voiceConfig.falarConexoesTodas)
                snprintf(extra, sizeof(extra), ", plus %d more %s", extraCount, extraCount == 1 ? "app" : "apps");
            else
                snprintf(extra, sizeof(extra), ", plus %d more %s", extraCount, extraCount == 1 ? "connection" : "connections");
        }
        if (svc)
            snprintf(msg, sizeof(msg), "%s connected on %s%s.", procSpoken, svc, extra);
        else if (port > 0)
            snprintf(msg, sizeof(msg), "%s connected on port %u%s.", procSpoken, (unsigned)port, extra);
        else
            snprintf(msg, sizeof(msg), "%s opened a new connection%s.", procSpoken, extra);
        TtsEnfileirar(msg, TTS_PRIO_NORMAL, 0, 0);
    }
}

void TtsAgendarPesquisa(const char *area, const char *keyword, int count)
{
    char clean[128];
    (void)area;

    if (!g_voiceConfig.ativo || !g_voiceConfig.falarPesquisas)
        return;

    clean[0] = '\0';
    if (keyword)
    {
        strncpy_s(clean, sizeof(clean), keyword, _TRUNCATE);
        TtsTrimString(clean);
    }

    if (!clean[0])
    {
        g_ttsSearchPending = 0;
        g_ttsSearchKeyword[0] = '\0';
        if (hMainWindow)
            KillTimer(hMainWindow, TIMER_ID_SEARCH_TTS);
        return;
    }

    strncpy_s(g_ttsSearchKeyword, sizeof(g_ttsSearchKeyword), clean, _TRUNCATE);
    g_ttsSearchCount = count;
    g_ttsSearchPending = 1;
    if (hMainWindow)
        SetTimer(hMainWindow, TIMER_ID_SEARCH_TTS, 750, NULL);
}

void TtsExecutarPesquisaPendente(void)
{
    char msg[240];

    if (hMainWindow)
        KillTimer(hMainWindow, TIMER_ID_SEARCH_TTS);
    if (!g_ttsSearchPending)
        return;
    g_ttsSearchPending = 0;

    if (!g_voiceConfig.ativo || !g_voiceConfig.falarPesquisas || !g_ttsSearchKeyword[0])
        return;

    if (g_ttsSearchCount <= 0)
        snprintf(msg, sizeof(msg), "Negative, operator. Zero contacts matching %s.", g_ttsSearchKeyword);
    else if (g_ttsSearchCount == 1)
        snprintf(msg, sizeof(msg), "Copy that. Located one match for %s.", g_ttsSearchKeyword);
    else
        snprintf(msg, sizeof(msg), "Solid copy. Acquired %d matches for %s.", g_ttsSearchCount, g_ttsSearchKeyword);

    TtsEnfileirar(msg, TTS_PRIO_NORMAL, 0, 1);
}

void TtsAnunciarServico(const char *serviceName, const char *action)
{
    char msg[240];
    if (!g_voiceConfig.ativo || !g_voiceConfig.falarEventos || !serviceName || !serviceName[0] || !action)
        return;
    snprintf(msg, sizeof(msg), "%s Service %s is now %s.",
             TtsPick(POOL_ACK_PREFIX, kPoolAckPrefix, (int)(sizeof(kPoolAckPrefix) / sizeof(kPoolAckPrefix[0]))),
             serviceName, action);
    TtsEnfileirar(msg, TTS_PRIO_NORMAL, 0, 0);
}

void TtsAnunciarDrive(char letter, int connected)
{
    char msg[140];
    if (!g_voiceConfig.ativo || !g_voiceConfig.falarEventos)
        return;
    if (letter >= 'A' && letter <= 'Z')
        snprintf(msg, sizeof(msg), "%s Drive %c %s.",
                 TtsPick(POOL_ACK_PREFIX, kPoolAckPrefix, (int)(sizeof(kPoolAckPrefix) / sizeof(kPoolAckPrefix[0]))),
                 letter, connected ? "mounted and online" : "detached");
    else
        snprintf(msg, sizeof(msg), "%s Removable storage %s.",
                 TtsPick(POOL_ACK_PREFIX, kPoolAckPrefix, (int)(sizeof(kPoolAckPrefix) / sizeof(kPoolAckPrefix[0]))),
                 connected ? "mounted" : "detached");
    TtsEnfileirar(msg, TTS_PRIO_NORMAL, 0, 0);
}

void TtsAnunciarAcao(const char *text)
{
    char msg[TTS_TEXT_MAX];
    if (!g_voiceConfig.ativo || !g_voiceConfig.falarEventos || !text || !text[0])
        return;
    if (_strnicmp(text, "Roger", 5) == 0 || _strnicmp(text, "Copy", 4) == 0 ||
        _strnicmp(text, "Be advised", 10) == 0 || _strnicmp(text, "Affirmative", 11) == 0 ||
        _strnicmp(text, "Solid", 5) == 0 || _strnicmp(text, "Wilco", 5) == 0)
    {
        TtsEnfileirar(text, TTS_PRIO_NORMAL, 0, 0);
    }
    else
    {
        snprintf(msg, sizeof(msg), "%s %s",
                 TtsPick(POOL_ACK_PREFIX, kPoolAckPrefix, (int)(sizeof(kPoolAckPrefix) / sizeof(kPoolAckPrefix[0]))),
                 text);
        TtsEnfileirar(msg, TTS_PRIO_NORMAL, 0, 0);
    }
}

/* Tracks process starts, stops and restarts between ticks with anti-burst throttling. */
static void TtsMonitorarProcessos(ULONGLONG agora, int quiet)
{
    int i, j;
    int currN = totalListaProcessos;
    int stoppedIdx[64];
    int stoppedCount = 0;
    int startedIdx[64];
    int startedCount = 0;
    int totalEvents = 0;
    int primaryKind = 0; /* 1=stopped, 2=started, 3=restarted */
    DWORD primaryPid = 0;
    char primaryExe[MAX_PATH] = "";

    if (currN > MAX_PROCESSES)
        currN = MAX_PROCESSES;

    if (!g_ttsProcInit)
    {
        for (i = 0; i < currN; i++)
        {
            g_ttsPrevProcs[i].pid = listaProcessos[i].pid;
            strncpy_s(g_ttsPrevProcs[i].exeFile, sizeof(g_ttsPrevProcs[i].exeFile),
                      listaProcessos[i].exeFile, _TRUNCATE);
        }
        g_ttsPrevProcCount = currN;
        g_ttsProcInit = 1;
        return;
    }

    /* Prune old recent-stop entries (> 10 seconds) */
    {
        int w = 0;
        for (i = 0; i < g_ttsRecentStopCount; i++)
        {
            if (agora - g_ttsRecentStops[i].stopTickMs <= 10000ULL)
                g_ttsRecentStops[w++] = g_ttsRecentStops[i];
        }
        g_ttsRecentStopCount = w;
    }

    /* Find stopped processes (present in prev, absent in curr) */
    for (i = 0; i < g_ttsPrevProcCount; i++)
    {
        int found = 0;
        for (j = 0; j < currN; j++)
        {
            if (listaProcessos[j].pid == g_ttsPrevProcs[i].pid &&
                _stricmp(listaProcessos[j].exeFile, g_ttsPrevProcs[i].exeFile) == 0)
            {
                found = 1;
                break;
            }
        }
        if (!found && g_ttsPrevProcs[i].pid > 4 && g_ttsPrevProcs[i].exeFile[0])
        {
            if (stoppedCount < 64)
                stoppedIdx[stoppedCount++] = i;
        }
    }

    /* Find started processes (present in curr, absent in prev) */
    for (i = 0; i < currN; i++)
    {
        int found = 0;
        for (j = 0; j < g_ttsPrevProcCount; j++)
        {
            if (g_ttsPrevProcs[j].pid == listaProcessos[i].pid &&
                _stricmp(g_ttsPrevProcs[j].exeFile, listaProcessos[i].exeFile) == 0)
            {
                found = 1;
                break;
            }
        }
        if (!found && listaProcessos[i].pid > 4 && listaProcessos[i].exeFile[0])
        {
            if (startedCount < 64)
                startedIdx[startedCount++] = i;
        }
    }

    /* Match started processes against same-tick stops or recent stops => "restarted" */
    for (i = 0; i < startedCount; i++)
    {
        const ProcessoInfo *p = &listaProcessos[startedIdx[i]];
        int isRestart = 0;

        for (j = 0; j < stoppedCount; j++)
        {
            if (stoppedIdx[j] >= 0 &&
                _stricmp(g_ttsPrevProcs[stoppedIdx[j]].exeFile, p->exeFile) == 0)
            {
                stoppedIdx[j] = -1; /* consumed as restart */
                isRestart = 1;
                break;
            }
        }
        if (!isRestart)
        {
            for (j = 0; j < g_ttsRecentStopCount; j++)
            {
                if (_stricmp(g_ttsRecentStops[j].exeFile, p->exeFile) == 0)
                {
                    g_ttsRecentStops[j] = g_ttsRecentStops[--g_ttsRecentStopCount];
                    isRestart = 1;
                    break;
                }
            }
        }

        totalEvents++;
        {
            int kind = isRestart ? 3 : 2;
            if (kind > primaryKind)
            {
                primaryKind = kind;
                primaryPid = p->pid;
                strncpy_s(primaryExe, sizeof(primaryExe), p->exeFile, _TRUNCATE);
            }
        }
    }

    /* Record remaining stops into recent-stop buffer */
    for (i = 0; i < stoppedCount; i++)
    {
        if (stoppedIdx[i] < 0)
            continue;
        {
            const TtsProcSnap *s = &g_ttsPrevProcs[stoppedIdx[i]];
            if (g_ttsRecentStopCount < TTS_RECENT_STOPS_MAX)
            {
                strncpy_s(g_ttsRecentStops[g_ttsRecentStopCount].exeFile,
                          sizeof(g_ttsRecentStops[g_ttsRecentStopCount].exeFile),
                          s->exeFile, _TRUNCATE);
                g_ttsRecentStops[g_ttsRecentStopCount].stopTickMs = agora;
                g_ttsRecentStopCount++;
            }
            totalEvents++;
            if (primaryKind < 1)
            {
                primaryKind = 1;
                primaryPid = s->pid;
                strncpy_s(primaryExe, sizeof(primaryExe), s->exeFile, _TRUNCATE);
            }
        }
    }

    /* Update previous snapshot */
    for (i = 0; i < currN; i++)
    {
        g_ttsPrevProcs[i].pid = listaProcessos[i].pid;
        strncpy_s(g_ttsPrevProcs[i].exeFile, sizeof(g_ttsPrevProcs[i].exeFile),
                  listaProcessos[i].exeFile, _TRUNCATE);
    }
    g_ttsPrevProcCount = currN;

    /* Announce if enabled, not quiet, and outside cooldown */
    if (!quiet && g_voiceConfig.falarProcessos && totalEvents > 0 && primaryKind > 0 &&
        (g_ttsLastProcSpeakTick == 0 || (agora - g_ttsLastProcSpeakTick) >= 4500ULL))
    {
        char spokenName[96];
        char msg[260];
        const char *verb = (primaryKind == 3) ? "recycled" : (primaryKind == 2) ? "deployed" : "stood down";

        g_ttsLastProcSpeakTick = agora;
        TtsFormatProcessName(primaryExe, spokenName, sizeof(spokenName));
        if (totalEvents > 1)
            snprintf(msg, sizeof(msg),
                     "Be advised. %s %s, plus %d more process %s.",
                     spokenName, verb,
                     totalEvents - 1, (totalEvents - 1 == 1) ? "shift" : "shifts");
        else
            snprintf(msg, sizeof(msg),
                     "Contact update. %s %s, PID %lu.",
                     spokenName, verb, (unsigned long)primaryPid);
        TtsEnfileirar(msg, TTS_PRIO_NORMAL, 0, 0);
    }
}

void TtsProximaVoz(void)
{
    char vozes[TTS_MAX_VOICES][128];
    int total = TtsEnumerarVozes(vozes, TTS_MAX_VOICES);
    int atual = -1, prox, i;
    char msg[220];

    if (total <= 0)
        return;

    for (i = 0; i < total; i++)
    {
        if (g_voiceConfig.vozNome[0] && _stricmp(vozes[i], g_voiceConfig.vozNome) == 0)
        {
            atual = i;
            break;
        }
    }

    prox = (atual + 1) % total;
    strncpy_s(g_voiceConfig.vozNome, sizeof(g_voiceConfig.vozNome), vozes[prox], _TRUNCATE);
    TtsGravarConfig();
    TtsIniciar();

    snprintf(msg, sizeof(msg), "Voice switched to %s.", g_voiceConfig.vozNome);
    TtsEnfileirar(msg, TTS_PRIO_URGENT, 0, 1);
}

void TtsMostrarMenuVozes(HWND hwndPai)
{
    char vozes[TTS_MAX_VOICES][128];
    int total = TtsEnumerarVozes(vozes, TTS_MAX_VOICES);
    HMENU hMenu = CreatePopupMenu();
    POINT pt;
    UINT cmd;
    int i;

    if (!hMenu)
        return;

    AppendMenuA(hMenu, MF_STRING | (g_voiceConfig.ativo ? MF_CHECKED : MF_UNCHECKED),
                1, "Enable voice synthesis [Ctrl+Shift+V]");
    AppendMenuA(hMenu, MF_STRING, 2, "Tactical Sitrep now [Ctrl+R]");
    AppendMenuA(hMenu, MF_STRING, 5, "Open Tactical Comms Console...");
    AppendMenuA(hMenu, MF_STRING, 4, "Radio Silence / Stop speaking");
    AppendMenuA(hMenu, MF_STRING, 3, "Voice settings...");
    AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);

    AppendMenuA(hMenu, MF_STRING | (!g_voiceConfig.vozNome[0] ? MF_CHECKED : MF_UNCHECKED),
                100, "(Auto English Voice)");

    for (i = 0; i < total; i++)
    {
        int sel = (g_voiceConfig.vozNome[0] && _stricmp(vozes[i], g_voiceConfig.vozNome) == 0);
        AppendMenuA(hMenu, MF_STRING | (sel ? MF_CHECKED : MF_UNCHECKED),
                    (UINT)(101 + i), vozes[i]);
    }

    GetCursorPos(&pt);
    SetForegroundWindow(hwndPai);
    cmd = (UINT)TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                               pt.x, pt.y, 0, hwndPai, NULL);
    PostMessageA(hwndPai, WM_NULL, 0, 0);
    DestroyMenu(hMenu);

    if (cmd == 1)
    {
        TtsToggle();
        AtualizarDefinicoesVisibilidade();
    }
    else if (cmd == 2)
    {
        TtsIniciar();
        TtsLerResumoAgora();
    }
    else if (cmd == 4)
    {
        TtsSilenciar();
    }
    else if (cmd == 5)
    {
        TtsAbrirCommsConsole(hwndPai);
    }
    else if (cmd == 3)
    {
        MostrarDialogoConfigVoz(hwndPai);
        AtualizarDefinicoesVisibilidade();
    }
    else if (cmd == 100)
    {
        g_voiceConfig.vozNome[0] = '\0';
        TtsGravarConfig();
        TtsIniciar();
        TtsEnfileirar("Automatic English voice selected.", TTS_PRIO_URGENT, 0, 1);
    }
    else if (cmd >= 101 && (int)(cmd - 101) < total)
    {
        char msg[220];
        strncpy_s(g_voiceConfig.vozNome, sizeof(g_voiceConfig.vozNome), vozes[cmd - 101], _TRUNCATE);
        TtsGravarConfig();
        TtsIniciar();
        snprintf(msg, sizeof(msg), "Voice switched to %s.", g_voiceConfig.vozNome);
        TtsEnfileirar(msg, TTS_PRIO_URGENT, 0, 1);
    }
}

void TtsToggle(void)
{
    g_voiceConfig.ativo = !g_voiceConfig.ativo;
    TtsGravarConfig();
    TtsAtualizarBotaoUI();
    g_ttsLastSummaryTick = GetTickCount64();

    if (g_voiceConfig.ativo)
    {
        if (!g_voiceConfig.userNameAsked && !g_voiceConfig.userName[0])
            MostrarDialogoNomeUtilizador(hMainWindow);
        TtsIniciar();
        TtsFalarSaudacao();
    }
    else
    {
        TtsSilenciar();
    }
}

const char *UiNomeAbaLocalizado(int indice)
{
    static const char *en[NUM_ABAS] = {
        "Overview", "CPU", "Memory", "Temperature", "Disk", "Network",
        "GPU", "Processes", "Connections", "Settings", "Local Network",
        "Services", "Battery", "Fans", "System"};

    if (indice < 0 || indice >= NUM_ABAS)
        return "";
    return en[indice];
}

void TtsAnunciarAba(int indice)
{
    if (!g_voiceConfig.ativo || !g_voiceConfig.anunciarAbas)
        return;
    if (TtsIsFullscreenOrQuiet())
        return;
    if (indice >= 0 && indice < NUM_ABAS)
        TtsEnfileirar(UiNomeAbaLocalizado(indice), TTS_PRIO_NORMAL, 0, 1);
}

void TtsTickMonitor(void)
{
    ULONGLONG agora;
    double temp;
    int quiet;

    if (!g_voiceConfig.ativo)
        return;

    agora = GetTickCount64();
    temp = ObterTemperaturaMaxima();
    quiet = TtsIsFullscreenOrQuiet();

    /* 1. Smart alerts with culprit + hysteresis recovery */
    if (g_voiceConfig.falarAlertas)
    {
        int cpuOver  = (ultimoCpuPercent > limiteCpuPercent);
        int ramOver  = (ultimoRamPercent > limiteRamPercent);
        int diskOver = (ultimoDiscoUsoPercent > limiteDiscoPercent);
        int tempOver = (temp >= 85.0);

        if ((cpuOver || ramOver || diskOver || tempOver) &&
            (g_ttsLastAlertTick == 0 || (agora - g_ttsLastAlertTick) >= 35000ULL))
        {
            char msg[280];
            char procName[96];
            const char *pfx = TtsPick(POOL_ALERT_PREFIX, kPoolAlertPrefix,
                                      (int)(sizeof(kPoolAlertPrefix) / sizeof(kPoolAlertPrefix[0])));
            msg[0] = '\0';

            if (cpuOver)
            {
                double topCpu = 0.0;
                if (TtsFindTopCpuProcess(procName, sizeof(procName), &topCpu) && topCpu >= 5.0)
                    snprintf(msg, sizeof(msg),
                             "%s CPU load spiked to %.0f percent, driven by %s. Recommend checking Processes.",
                             pfx, ultimoCpuPercent, procName);
                else
                    snprintf(msg, sizeof(msg),
                             "%s CPU saturation at %.0f percent.", pfx, ultimoCpuPercent);
                g_ttsAlertCpuActive = 1;
            }
            else if (ramOver)
            {
                SIZE_T topMb = 0;
                if (TtsFindTopRamProcess(procName, sizeof(procName), &topMb) && topMb > 0)
                    snprintf(msg, sizeof(msg),
                             "%s Memory pressure at %.0f percent, led by %s. Standing by for RAM trim.",
                             pfx, ultimoRamPercent, procName);
                else
                    snprintf(msg, sizeof(msg),
                             "%s Memory usage critical at %.0f percent.", pfx, ultimoRamPercent);
                g_ttsAlertRamActive = 1;
            }
            else if (tempOver)
            {
                snprintf(msg, sizeof(msg),
                         "%s Thermal warning. Core temperature reached %.0f degrees.", pfx, temp);
                g_ttsAlertTempActive = 1;
            }
            else if (diskOver)
            {
                snprintf(msg, sizeof(msg),
                         "%s Storage utilization at %.0f percent.", pfx, ultimoDiscoUsoPercent);
                g_ttsAlertDiskActive = 1;
            }

            if (msg[0])
            {
                g_ttsLastAlertTick = agora;
                TtsEnfileirar(msg, TTS_PRIO_URGENT, 1, 1);
                return;
            }
        }

        /* Recovery announcements (with hysteresis & varied military all-clear phrasing) */
        if (g_ttsAlertCpuActive && ultimoCpuPercent < limiteCpuPercent - 8.0)
        {
            char rmsg[140];
            g_ttsAlertCpuActive = 0;
            snprintf(rmsg, sizeof(rmsg), "%s CPU load is back in the green at %.0f percent.",
                     TtsPick(POOL_ALL_CLEAR, kPoolAllClear, (int)(sizeof(kPoolAllClear) / sizeof(kPoolAllClear[0]))),
                     ultimoCpuPercent);
            if (!quiet)
                TtsEnfileirar(rmsg, TTS_PRIO_NORMAL, 0, 0);
        }
        if (g_ttsAlertRamActive && ultimoRamPercent < limiteRamPercent - 5.0)
        {
            char rmsg[140];
            g_ttsAlertRamActive = 0;
            snprintf(rmsg, sizeof(rmsg), "%s Memory pressure stabilized at %.0f percent.",
                     TtsPick(POOL_ALL_CLEAR, kPoolAllClear, (int)(sizeof(kPoolAllClear) / sizeof(kPoolAllClear[0]))),
                     ultimoRamPercent);
            if (!quiet)
                TtsEnfileirar(rmsg, TTS_PRIO_NORMAL, 0, 0);
        }
        if (g_ttsAlertTempActive && temp > 0.5 && temp < 78.0)
        {
            char rmsg[140];
            g_ttsAlertTempActive = 0;
            snprintf(rmsg, sizeof(rmsg), "%s Thermals cooled down to %.0f degrees.",
                     TtsPick(POOL_ALL_CLEAR, kPoolAllClear, (int)(sizeof(kPoolAllClear) / sizeof(kPoolAllClear[0]))),
                     temp);
            if (!quiet)
                TtsEnfileirar(rmsg, TTS_PRIO_NORMAL, 0, 0);
        }
        if (g_ttsAlertDiskActive && ultimoDiscoUsoPercent < limiteDiscoPercent - 3.0)
        {
            char rmsg[140];
            g_ttsAlertDiskActive = 0;
            snprintf(rmsg, sizeof(rmsg), "%s Disk activity back to nominal.",
                     TtsPick(POOL_ALL_CLEAR, kPoolAllClear, (int)(sizeof(kPoolAllClear) / sizeof(kPoolAllClear[0]))));
            if (!quiet)
                TtsEnfileirar(rmsg, TTS_PRIO_NORMAL, 0, 0);
        }
    }

    /* 2. Power, battery & network anomaly events */
    if (g_voiceConfig.falarEventos)
    {
        SYSTEM_POWER_STATUS pwr;
        if (GetSystemPowerStatus(&pwr) && pwr.BatteryFlag != 128 && pwr.BatteryLifePercent <= 100)
        {
            int ac = (int)pwr.ACLineStatus;
            if (g_ttsLastAcLine >= 0 && ac != g_ttsLastAcLine && (ac == 0 || ac == 1))
            {
                TtsEnfileirar(ac == 1 ? "Power adapter connected." : "Switched to battery power.",
                              TTS_PRIO_NORMAL, 0, 0);
            }
            g_ttsLastAcLine = ac;

            if (ac == 0)
            {
                if (pwr.BatteryLifePercent <= 10 && !g_ttsBattCritWarned)
                {
                    char bmsg[96];
                    g_ttsBattCritWarned = 1;
                    g_ttsBattLowWarned = 1;
                    snprintf(bmsg, sizeof(bmsg), "Critical battery warning. %u percent remaining.",
                             (unsigned)pwr.BatteryLifePercent);
                    TtsEnfileirar(bmsg, TTS_PRIO_URGENT, 1, 1);
                }
                else if (pwr.BatteryLifePercent <= 20 && !g_ttsBattLowWarned)
                {
                    char bmsg[96];
                    g_ttsBattLowWarned = 1;
                    snprintf(bmsg, sizeof(bmsg), "Battery low. %u percent remaining.",
                             (unsigned)pwr.BatteryLifePercent);
                    TtsEnfileirar(bmsg, TTS_PRIO_NORMAL, 1, 0);
                }
            }
            else if (pwr.BatteryLifePercent > 25)
            {
                g_ttsBattLowWarned = 0;
                g_ttsBattCritWarned = 0;
            }
        }

        /* Network latency / packet loss monitor */
        {
            PingEstado pe;
            WifiEstado we;
            PingWifiObter(&pe, &we);
            if (pe.ativo && !pe.semGateway && pe.enviados >= 5)
            {
                int badNet = (pe.perdaJanela >= 25.0) || (!isnan(pe.ultimoMs) && pe.ultimoMs >= 180.0);
                if (badNet && !g_ttsNetIssueActive &&
                    (g_ttsLastNetAlertTick == 0 || (agora - g_ttsLastNetAlertTick) >= 60000ULL))
                {
                    char nmsg[140];
                    g_ttsNetIssueActive = 1;
                    g_ttsLastNetAlertTick = agora;
                    if (pe.perdaJanela >= 25.0)
                        snprintf(nmsg, sizeof(nmsg), "Network warning. %.0f percent packet loss detected.",
                                 pe.perdaJanela);
                    else
                        snprintf(nmsg, sizeof(nmsg), "High network latency detected. %.0f milliseconds.",
                                 pe.ultimoMs);
                    if (!quiet)
                        TtsEnfileirar(nmsg, TTS_PRIO_NORMAL, 1, 0);
                }
                else if (g_ttsNetIssueActive && pe.perdaJanela < 5.0 &&
                         !isnan(pe.ultimoMs) && pe.ultimoMs >= 0.0 && pe.ultimoMs < 100.0)
                {
                    g_ttsNetIssueActive = 0;
                    if (!quiet)
                        TtsEnfileirar("Network latency has stabilized.", TTS_PRIO_NORMAL, 0, 0);
                }
            }

            /* Wi-Fi connection / SSID transition monitor */
            if (we.adaptador)
            {
                int conn = we.ligado ? 1 : 0;
                if (g_ttsLastWifiConnected >= 0)
                {
                    if (conn && !g_ttsLastWifiConnected)
                    {
                        char wmsg[128];
                        if (we.ssid[0])
                            snprintf(wmsg, sizeof(wmsg), "Connected to Wi-Fi network %s.", we.ssid);
                        else
                            snprintf(wmsg, sizeof(wmsg), "Wi-Fi connected.");
                        TtsEnfileirar(wmsg, TTS_PRIO_NORMAL, 0, 0);
                    }
                    else if (!conn && g_ttsLastWifiConnected)
                    {
                        TtsEnfileirar("Wi-Fi disconnected.", TTS_PRIO_NORMAL, 1, 0);
                    }
                    else if (conn && we.ssid[0] && g_ttsLastWifiSsid[0] &&
                             _stricmp(we.ssid, g_ttsLastWifiSsid) != 0)
                    {
                        char wmsg[128];
                        snprintf(wmsg, sizeof(wmsg), "Wi-Fi switched to %s.", we.ssid);
                        TtsEnfileirar(wmsg, TTS_PRIO_NORMAL, 0, 0);
                    }
                }
                g_ttsLastWifiConnected = conn;
                strncpy_s(g_ttsLastWifiSsid, sizeof(g_ttsLastWifiSsid), conn ? we.ssid : "", _TRUNCATE);
            }
        }
    }

    /* 2b. Process lifecycle events (started / stopped / restarted) */
    TtsMonitorarProcessos(agora, quiet);

    /* 3. Smart delta-aware periodic sitrep (less repetitive when steady) */
    if (!quiet && g_voiceConfig.resumoIntervaloS >= 10)
    {
        ULONGLONG periodoMs = (ULONGLONG)g_voiceConfig.resumoIntervaloS * 1000ULL;
        if (g_ttsLastSummaryTick == 0)
            g_ttsLastSummaryTick = agora;
        else if ((agora - g_ttsLastSummaryTick) >= periodoMs)
        {
            char frase[280];
            char topName[96];
            double topCpu = 0.0;
            double dCpu = (g_ttsPrevSummaryCpu >= 0.0) ? (ultimoCpuPercent - g_ttsPrevSummaryCpu) : 0.0;
            double dRam = (g_ttsPrevSummaryRam >= 0.0) ? (ultimoRamPercent - g_ttsPrevSummaryRam) : 0.0;
            double dTmp = (g_ttsPrevSummaryTemp > 0.5 && temp > 0.5) ? (temp - g_ttsPrevSummaryTemp) : 0.0;
            int bigShift = (fabs(dCpu) >= 12.0 || fabs(dRam) >= 8.0 || fabs(dTmp) >= 6.0);

            g_ttsLastSummaryTick = agora;
            g_ttsPrevSummaryCpu = ultimoCpuPercent;
            g_ttsPrevSummaryRam = ultimoRamPercent;
            g_ttsPrevSummaryTemp = temp;

            if (bigShift)
            {
                g_ttsQuietSummaryStreak = 0;
                if (dCpu >= 12.0 && TtsFindTopCpuProcess(topName, sizeof(topName), &topCpu) && topCpu >= 5.0)
                    snprintf(frase, sizeof(frase),
                             "Be advised. CPU load climbed to %.0f percent, led by %s. RAM at %.0f percent.",
                             ultimoCpuPercent, topName, ultimoRamPercent);
                else if (dTmp >= 6.0 && temp > 0.5)
                    snprintf(frase, sizeof(frase),
                             "Be advised. Thermals rose to %.0f degrees. CPU %.0f percent, RAM %.0f percent.",
                             temp, ultimoCpuPercent, ultimoRamPercent);
                else
                    snprintf(frase, sizeof(frase),
                             "Sitrep update. CPU %.0f percent, RAM %.0f percent, GPU %.0f percent.",
                             ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent);
                TtsEnfileirar(frase, TTS_PRIO_LOW, 0, 0);
            }
            else
            {
                g_ttsQuietSummaryStreak++;
                if ((g_ttsQuietSummaryStreak % 3) == 1)
                {
                    SystemHealthSnapshot hs;
                    HealthEngine_GetSnapshot(&hs);
                    snprintf(frase, sizeof(frase), "%s Health grade %s.",
                             TtsPick(POOL_STEADY_CALM, kPoolSteadyCalm,
                                     (int)(sizeof(kPoolSteadyCalm) / sizeof(kPoolSteadyCalm[0]))),
                             hs.grade[0] ? hs.grade : "A");
                    TtsEnfileirar(frase, TTS_PRIO_LOW, 0, 0);
                }
                else if ((g_ttsQuietSummaryStreak % 3) == 2)
                {
                    /* Stay silent on intermediate steady intervals to avoid robotic repetition */
                }
                else
                {
                    if (temp > 0.5)
                        snprintf(frase, sizeof(frase),
                                 "Sitrep. CPU %.0f percent, RAM %.0f percent, thermals %.0f degrees.",
                                 ultimoCpuPercent, ultimoRamPercent, temp);
                    else
                        snprintf(frase, sizeof(frase),
                                 "Sitrep. CPU %.0f percent, RAM %.0f percent, GPU %.0f percent.",
                                 ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent);
                    TtsEnfileirar(frase, TTS_PRIO_LOW, 0, 0);
                }
            }
        }
    }
}

/* Voice synthesis configuration dialog */
#define IDC_VOZ_CHK_ATIVO    7201
#define IDC_VOZ_CHK_ALERTAS  7202
#define IDC_VOZ_CHK_ABAS     7203
#define IDC_VOZ_EDIT_RATE    7204
#define IDC_VOZ_EDIT_VOL     7205
#define IDC_VOZ_EDIT_INT     7206
#define IDC_VOZ_BTN_TEST     7207
#define IDC_VOZ_COMBO_VOZ    7208
#define IDC_VOZ_EDIT_USER    7209
#define IDC_VOZ_EDIT_PITCH   7210
#define IDC_VOZ_CHK_EVENTOS  7211
#define IDC_VOZ_CHK_QUIET    7212
#define IDC_VOZ_CHK_PROCS     7213
#define IDC_VOZ_CHK_CONNS     7214
#define IDC_VOZ_CHK_SEARCH    7215
#define IDC_VOZ_CHK_CONNS_ALL 7216

static char g_ttsVoicesList[TTS_MAX_VOICES][128];
static int g_ttsVoicesCount = 0;

static INT_PTR CALLBACK DialogoConfigVozProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        char buf[32];
        HWND hComboVoz = GetDlgItem(hDlg, IDC_VOZ_COMBO_VOZ);
        int i, selIdx = 0;

        UiApplyWindowFrame(hDlg);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_ATIVO, g_voiceConfig.ativo ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_ALERTAS, g_voiceConfig.falarAlertas ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_ABAS, g_voiceConfig.anunciarAbas ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_EVENTOS, g_voiceConfig.falarEventos ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_PROCS, g_voiceConfig.falarProcessos ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_CONNS, g_voiceConfig.falarConexoes ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_CONNS_ALL, g_voiceConfig.falarConexoesTodas ? BST_CHECKED : BST_UNCHECKED);
        EnableWindow(GetDlgItem(hDlg, IDC_VOZ_CHK_CONNS_ALL), g_voiceConfig.falarConexoes ? TRUE : FALSE);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_SEARCH, g_voiceConfig.falarPesquisas ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_QUIET, g_voiceConfig.pausarFullscreen ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextA(hDlg, IDC_VOZ_EDIT_USER, g_voiceConfig.userName);
        snprintf(buf, sizeof(buf), "%d", g_voiceConfig.velocidade);
        SetDlgItemTextA(hDlg, IDC_VOZ_EDIT_RATE, buf);
        snprintf(buf, sizeof(buf), "%d", g_voiceConfig.tom);
        SetDlgItemTextA(hDlg, IDC_VOZ_EDIT_PITCH, buf);
        snprintf(buf, sizeof(buf), "%d", g_voiceConfig.volume);
        SetDlgItemTextA(hDlg, IDC_VOZ_EDIT_VOL, buf);
        snprintf(buf, sizeof(buf), "%d", g_voiceConfig.resumoIntervaloS);
        SetDlgItemTextA(hDlg, IDC_VOZ_EDIT_INT, buf);

        if (hComboVoz)
        {
            SendMessageA(hComboVoz, CB_ADDSTRING, 0, (LPARAM)"(Auto English Voice)");
            g_ttsVoicesCount = TtsEnumerarVozes(g_ttsVoicesList, TTS_MAX_VOICES);
            for (i = 0; i < g_ttsVoicesCount; i++)
            {
                SendMessageA(hComboVoz, CB_ADDSTRING, 0, (LPARAM)g_ttsVoicesList[i]);
                if (g_voiceConfig.vozNome[0] && _stricmp(g_ttsVoicesList[i], g_voiceConfig.vozNome) == 0)
                    selIdx = i + 1;
            }
            SendMessageA(hComboVoz, CB_SETCURSEL, (WPARAM)selIdx, 0);
        }
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_VOZ_CHK_CONNS:
            EnableWindow(GetDlgItem(hDlg, IDC_VOZ_CHK_CONNS_ALL),
                         IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_CONNS) == BST_CHECKED ? TRUE : FALSE);
            return TRUE;
        case IDC_VOZ_BTN_TEST:
        {
            char buf[64];
            HWND hComboVoz = GetDlgItem(hDlg, IDC_VOZ_COMBO_VOZ);
            int selVoz = hComboVoz ? (int)SendMessageA(hComboVoz, CB_GETCURSEL, 0, 0) : 0;

            if (selVoz > 0 && selVoz - 1 < g_ttsVoicesCount)
                strncpy_s(g_voiceConfig.vozNome, sizeof(g_voiceConfig.vozNome), g_ttsVoicesList[selVoz - 1], _TRUNCATE);
            else
                g_voiceConfig.vozNome[0] = '\0';

            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_USER, buf, sizeof(buf));
            TtsTrimString(buf);
            strncpy_s(g_voiceConfig.userName, sizeof(g_voiceConfig.userName), buf, _TRUNCATE);

            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_RATE, buf, sizeof(buf));
            g_voiceConfig.velocidade = atoi(buf);
            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_PITCH, buf, sizeof(buf));
            g_voiceConfig.tom = atoi(buf);
            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_VOL, buf, sizeof(buf));
            g_voiceConfig.volume = atoi(buf);
            TtsIniciar();
            TtsFalarSaudacao();
            return TRUE;
        }
        case IDOK:
        {
            char buf[64];
            HWND hComboVoz = GetDlgItem(hDlg, IDC_VOZ_COMBO_VOZ);
            int selVoz = hComboVoz ? (int)SendMessageA(hComboVoz, CB_GETCURSEL, 0, 0) : 0;
            int eraAtivo = g_voiceConfig.ativo;

            g_voiceConfig.ativo = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_ATIVO) == BST_CHECKED);
            g_voiceConfig.falarAlertas = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_ALERTAS) == BST_CHECKED);
            g_voiceConfig.anunciarAbas = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_ABAS) == BST_CHECKED);
            g_voiceConfig.falarEventos = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_EVENTOS) == BST_CHECKED);
            g_voiceConfig.falarProcessos = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_PROCS) == BST_CHECKED);
            g_voiceConfig.falarConexoes = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_CONNS) == BST_CHECKED);
            g_voiceConfig.falarConexoesTodas = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_CONNS_ALL) == BST_CHECKED);
            g_voiceConfig.falarPesquisas = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_SEARCH) == BST_CHECKED);
            g_voiceConfig.pausarFullscreen = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_QUIET) == BST_CHECKED);

            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_USER, buf, sizeof(buf));
            TtsTrimString(buf);
            strncpy_s(g_voiceConfig.userName, sizeof(g_voiceConfig.userName), buf, _TRUNCATE);
            if (g_voiceConfig.userName[0])
                g_voiceConfig.userNameAsked = 1;

            if (selVoz > 0 && selVoz - 1 < g_ttsVoicesCount)
                strncpy_s(g_voiceConfig.vozNome, sizeof(g_voiceConfig.vozNome), g_ttsVoicesList[selVoz - 1], _TRUNCATE);
            else
                g_voiceConfig.vozNome[0] = '\0';

            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_RATE, buf, sizeof(buf));
            g_voiceConfig.velocidade = atoi(buf);
            if (g_voiceConfig.velocidade < -5) g_voiceConfig.velocidade = -5;
            if (g_voiceConfig.velocidade > 5)  g_voiceConfig.velocidade = 5;
            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_PITCH, buf, sizeof(buf));
            g_voiceConfig.tom = atoi(buf);
            if (g_voiceConfig.tom < -5) g_voiceConfig.tom = -5;
            if (g_voiceConfig.tom > 5)  g_voiceConfig.tom = 5;
            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_VOL, buf, sizeof(buf));
            g_voiceConfig.volume = atoi(buf);
            if (g_voiceConfig.volume < 0)   g_voiceConfig.volume = 0;
            if (g_voiceConfig.volume > 100) g_voiceConfig.volume = 100;
            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_INT, buf, sizeof(buf));
            g_voiceConfig.resumoIntervaloS = atoi(buf);
            if (g_voiceConfig.resumoIntervaloS < 0) g_voiceConfig.resumoIntervaloS = 0;

            TtsGravarConfig();
            TtsAtualizarBotaoUI();
            if (g_voiceConfig.ativo)
            {
                if (!eraAtivo && !g_voiceConfig.userNameAsked && !g_voiceConfig.userName[0])
                    MostrarDialogoNomeUtilizador(hDlg);
                TtsIniciar();
                if (!eraAtivo)
                    TtsFalarSaudacao();
            }
            else
                TtsSilenciar();
            EndDialog(hDlg, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        break;
    case WM_CLOSE:
        EndDialog(hDlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

void MostrarDialogoConfigVoz(HWND hwndPai)
{
    static WORD b[2048];
    WORD *p = b;
#define WSTR_V(s)                \
    do                           \
    {                            \
        const wchar_t *q = (s);  \
        while (*q)               \
            *p++ = (WORD) * q++; \
        *p++ = 0;                \
    } while (0)
#define AL_V()                  \
    do                          \
    {                           \
        if (((ULONG_PTR)p) & 2) \
            p++;                \
    } while (0)
#define CTRL_V(st, ex, xx, yy, ww, hh, iid, cls, txt) \
    do                                                \
    {                                                 \
        AL_V();                                       \
        DLGITEMTEMPLATE *it = (DLGITEMTEMPLATE *)p;   \
        it->style = (st);                             \
        it->dwExtendedStyle = (ex);                   \
        it->x = (xx);                                 \
        it->y = (yy);                                 \
        it->cx = (ww);                                \
        it->cy = (hh);                                \
        it->id = (iid);                               \
        p += sizeof(DLGITEMTEMPLATE) / sizeof(WORD);  \
        *p++ = 0xFFFF;                                \
        *p++ = (cls);                                 \
        WSTR_V(txt);                                  \
        *p++ = 0;                                     \
    } while (0)

    DLGTEMPLATE *d = (DLGTEMPLATE *)p;
    d->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
    d->dwExtendedStyle = 0;
    d->cdit = 24;
    d->x = 0;
    d->y = 0;
    d->cx = 268;
    d->cy = 321;
    p += sizeof(DLGTEMPLATE) / sizeof(WORD);
    *p++ = 0;
    *p++ = 0;
    WSTR_V(L"Voice Synthesis Settings (English SAPI + OneCore)");
    *p++ = 9;
    WSTR_V(L"Segoe UI");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 10, 244, 12, IDC_VOZ_CHK_ATIVO, 0x0080, L"Enable voice synthesis");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 26, 244, 12, IDC_VOZ_CHK_ALERTAS, 0x0080, L"Speak alerts & recovery (CPU / RAM / Disk / Temp)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 42, 244, 12, IDC_VOZ_CHK_EVENTOS, 0x0080, L"Announce power, Wi-Fi, USB drives, services & LAN");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 58, 244, 12, IDC_VOZ_CHK_PROCS, 0x0080, L"Announce process started / stopped / restarted");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 74, 244, 12, IDC_VOZ_CHK_CONNS, 0x0080, L"Announce connection alerts (risk ports & new apps)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 24, 90, 232, 12, IDC_VOZ_CHK_CONNS_ALL, 0x0080, L"Also announce all new external connections (verbose)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 106, 244, 12, IDC_VOZ_CHK_SEARCH, 0x0080, L"Announce manual search results");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 122, 244, 12, IDC_VOZ_CHK_ABAS, 0x0080, L"Announce tab changes");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 138, 244, 12, IDC_VOZ_CHK_QUIET, 0x0080, L"Pause chatter in fullscreen / gaming mode");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 158, 86, 12, -1, 0x0082, L"Username:");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 102, 156, 154, 14, IDC_VOZ_EDIT_USER, 0x0081, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 180, 86, 12, -1, 0x0082, L"English Voice:");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 102, 178, 154, 110, IDC_VOZ_COMBO_VOZ, 0x0085, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 204, 140, 12, -1, 0x0082, L"Speed / Rate (-5 to 5):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 164, 202, 55, 13, IDC_VOZ_EDIT_RATE, 0x0081, L"1");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 224, 140, 12, -1, 0x0082, L"Pitch (-5 to 5):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 164, 222, 55, 13, IDC_VOZ_EDIT_PITCH, 0x0081, L"0");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 244, 140, 12, -1, 0x0082, L"Volume (0 to 100):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 164, 242, 55, 13, IDC_VOZ_EDIT_VOL, 0x0081, L"85");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 264, 140, 12, -1, 0x0082, L"Summary interval (s, 0=off):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 164, 262, 55, 13, IDC_VOZ_EDIT_INT, 0x0081, L"60");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 12, 290, 74, 16, IDC_VOZ_BTN_TEST, 0x0080, L"Test Greeting");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 0, 144, 290, 54, 16, IDOK, 0x0080, L"Save");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 202, 290, 54, 16, IDCANCEL, 0x0080, L"Cancel");

    DialogBoxIndirectA(GetModuleHandle(NULL), (LPDLGTEMPLATE)b, hwndPai, DialogoConfigVozProc);
#undef WSTR_V
#undef AL_V
#undef CTRL_V
}

/* ========================================================================= */
/* Interactive Tactical Comms Console (Natural-Language & Quick Directives)  */
/* ========================================================================= */

#define IDC_COMMS_LOG       7260
#define IDC_COMMS_INPUT     7261
#define IDC_COMMS_SEND      7262
#define IDC_COMMS_SITREP    7263
#define IDC_COMMS_THREATS   7264
#define IDC_COMMS_CULPRITS  7265
#define IDC_COMMS_TRIM      7266
#define IDC_COMMS_SILENCE   7267
#define IDC_COMMS_RADIOCHK  7268

static HWND g_hCommsLog = NULL;
static HWND g_hCommsInput = NULL;
static HWND g_hCommsBtn[7] = {NULL};
static unsigned long g_commsDisplayedRev = 0;

static void TtsCommsRefreshLog(void)
{
    static char buf[24576];
    size_t off = 0;
    int i;
    if (!g_hCommsLog || !IsWindow(g_hCommsLog))
        return;

    buf[0] = '\0';
    for (i = 0; i < g_ttsCommsLogCount && off < sizeof(buf) - 340; i++)
        off += (size_t)snprintf(buf + off, sizeof(buf) - off, "%s\r\n", g_ttsCommsLog[i]);
    if (g_ttsCommsLogCount == 0)
        snprintf(buf, sizeof(buf),
                 "[COMMS] WinMon Tactical Voice Officer standing by.\r\n"
                 "[COMMS] Type a directive below (sitrep, cpu, ram, temp, fps, net, threats, battery, trim, stand down, help) or use the quick-comms buttons.\r\n");

    SetWindowTextA(g_hCommsLog, buf);
    SendMessageA(g_hCommsLog, EM_SETSEL, (WPARAM)off, (LPARAM)off);
    SendMessageA(g_hCommsLog, EM_SCROLLCARET, 0, 0);
    g_commsDisplayedRev = g_ttsCommsRev;
}

static void TtsCommsExecuteDirective(const char *rawCmd)
{
    char low[160];
    char resp[512];
    char procName[96];

    if (!rawCmd || !rawCmd[0])
        return;

    TtsCommsAppend("YOU", rawCmd);
    ParaMinusculas(low, sizeof(low), rawCmd);
    TtsTrimString(low);

    if (!g_voiceConfig.ativo)
        TtsIniciar();

    if (strstr(low, "sitrep") || strstr(low, "status") || strstr(low, "resumo") || strstr(low, "estado") || strstr(low, "report"))
    {
        TtsLerResumoAgora();
    }
    else if (strstr(low, "radio") || strstr(low, "check") || strstr(low, "teste") || strstr(low, "ping me"))
    {
        TtsEnfileirar(TtsPick(POOL_RADIO_CHECK, kPoolRadioCheck, (int)(sizeof(kPoolRadioCheck) / sizeof(kPoolRadioCheck[0]))),
                      TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "stand down") || strstr(low, "quiet") || strstr(low, "silence") || strstr(low, "silencio") || strstr(low, "mute"))
    {
        g_ttsMutedUntilTick = GetTickCount64() + 5ULL * 60ULL * 1000ULL;
        TtsEnfileirar("Roger that, Commander. Going radio silent for five minutes. Urgent alerts remain armed.",
                      TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "resume") || strstr(low, "unmute") || strstr(low, "voltar") || strstr(low, "online"))
    {
        g_ttsMutedUntilTick = 0;
        TtsEnfileirar("Copy that. Tactical comms restored. Standing by.", TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "trim") || strstr(low, "limpar ram") || strstr(low, "free ram"))
    {
        double freed = AutoPilot_TrimIdleWorkingSets();
        snprintf(resp, sizeof(resp),
                 "Roger that. Working set trim complete. Reclaimed %.1f megabytes of physical memory.",
                 freed > 0.0 ? freed : 0.0);
        TtsEnfileirar(resp, TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "culprit") || strstr(low, "hog") || strstr(low, "quem") || strstr(low, "top"))
    {
        double topCpu = 0.0;
        SIZE_T topMb = 0;
        char ramName[96] = "none";
        if (!TtsFindTopCpuProcess(procName, sizeof(procName), &topCpu))
            strcpy_s(procName, sizeof(procName), "none");
        TtsFindTopRamProcess(ramName, sizeof(ramName), &topMb);
        snprintf(resp, sizeof(resp),
                 "Solid copy. Top CPU consumer is %s at %.0f percent. Top memory consumer is %s using %lu megabytes.",
                 procName, topCpu, ramName, (unsigned long)topMb);
        TtsEnfileirar(resp, TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "threat") || strstr(low, "sec") || strstr(low, "ameaca") || strstr(low, "perim"))
    {
        SystemHealthSnapshot hs;
        int risk = 0, i;
        HealthEngine_GetSnapshot(&hs);
        for (i = 0; i < g_conexoesTotal; i++)
            if (g_conexoes[i].portaIncomum) risk++;
        snprintf(resp, sizeof(resp),
                 "Perimeter sitrep. Health grade %s, score %d. %d active connections, %d flagged on unusual ports, %d LAN devices tracked. %s",
                 hs.grade[0] ? hs.grade : "A", hs.overallScore,
                 g_conexoesTotal, risk, g_lanDeviceCount,
                 (risk == 0 && !alertaGlobalAtivo) ? "Perimeter secure." : "Be advised, recommend inspecting Connections or Forensics Pro.");
        TtsEnfileirar(resp, TTS_PRIO_URGENT, risk > 0 ? 1 : 0, 1);
    }
    else if (strstr(low, "cpu") || strstr(low, "proc"))
    {
        double topCpu = 0.0;
        TtsFindTopCpuProcess(procName, sizeof(procName), &topCpu);
        snprintf(resp, sizeof(resp),
                 "Copy that. CPU load is %.0f percent at %.2f gigahertz across %d logical cores. Lead process is %s at %.0f percent.",
                 ultimoCpuPercent, ultimoCpuFreqMHz / 1000.0, numProcessadores, procName, topCpu);
        TtsEnfileirar(resp, TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "ram") || strstr(low, "mem"))
    {
        SIZE_T topMb = 0;
        TtsFindTopRamProcess(procName, sizeof(procName), &topMb);
        snprintf(resp, sizeof(resp),
                 "Roger that. Physical memory is at %.0f percent. Top consumer is %s at %lu megabytes. Type trim to reclaim idle memory.",
                 ultimoRamPercent, procName, (unsigned long)topMb);
        TtsEnfileirar(resp, TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "temp") || strstr(low, "calor") || strstr(low, "therm"))
    {
        double temp = ObterTemperaturaMaxima();
        if (temp > 0.5)
            snprintf(resp, sizeof(resp), "Copy. Peak thermal sensor reads %.0f degrees Celsius. %s",
                     temp, temp >= 82.0 ? "Be advised, running hot." : "Cooling nominal.");
        else
            snprintf(resp, sizeof(resp), "Negative. Thermal sensors are not exposed by WMI on this hardware.");
        TtsEnfileirar(resp, TTS_PRIO_URGENT, temp >= 82.0 ? 1 : 0, 1);
    }
    else if (strstr(low, "fps") || strstr(low, "gpu") || strstr(low, "gam") || strstr(low, "jogo"))
    {
        GamingFpsSnapshot fs;
        GamingPower_GetFpsSnapshot(&fs);
        if (fs.active && fs.fps > 1.0)
            snprintf(resp, sizeof(resp),
                     "Solid copy. GPU 3D at %.0f percent. Live ETW telemetry shows %.0f frames per second, 1 percent low at %.0f.",
                     ultimoGpuPercent, fs.fps, fs.fps1PctLow);
        else
            snprintf(resp, sizeof(resp),
                     "Copy that. GPU 3D load is %.0f percent. ETW FPS capture is currently idle; press Control Y to engage.",
                     ultimoGpuPercent);
        TtsEnfileirar(resp, TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "net") || strstr(low, "rede") || strstr(low, "ping") || strstr(low, "wifi"))
    {
        PingEstado pe;
        WifiEstado we;
        PingWifiObter(&pe, &we);
        snprintf(resp, sizeof(resp),
                 "Network sitrep. Down %.1f, up %.1f megabytes per second. Gateway latency %.0f milliseconds, loss %.0f percent.",
                 ultimoNetDown / 1048576.0, ultimoNetUp / 1048576.0,
                 (pe.ativo && !pe.semGateway && pe.ultimoMs >= 0.0) ? pe.ultimoMs : 0.0,
                 pe.ativo ? pe.perdaJanela : 0.0);
        TtsEnfileirar(resp, TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "bat") || strstr(low, "pwr") || strstr(low, "power") || strstr(low, "energ"))
    {
        PowerBatterySnapshot ps;
        GamingPower_GetPowerSnapshot(&ps);
        if (ps.hasBattery)
            snprintf(resp, sizeof(resp),
                     "Power sitrep. Battery at %d percent, %s, rate %.1f watts, wear %.0f percent.",
                     ps.percent, ps.charging ? "charging" : (ps.acOnline ? "AC connected" : "discharging"),
                     fabs(ps.watts), ps.wearPct);
        else
            snprintf(resp, sizeof(resp), "Copy that. Running on desktop AC power, no battery pack present.");
        TtsEnfileirar(resp, TTS_PRIO_URGENT, 0, 1);
    }
    else if (strstr(low, "help") || strstr(low, "ajuda") || strstr(low, "?"))
    {
        TtsEnfileirar("Available directives: sitrep, cpu, ram, temp, fps, net, threats, battery, culprits, trim, radio check, stand down, or resume.",
                      TTS_PRIO_URGENT, 0, 1);
    }
    else
    {
        TtsEnfileirar("Negative, operator. Directive not recognized. Try sitrep, cpu, ram, temp, fps, net, threats, trim, or stand down.",
                      TTS_PRIO_URGENT, 0, 1);
    }

    TtsCommsRefreshLog();
}

static LRESULT CALLBACK TtsCommsWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandle(NULL);
        const char *btnLabels[6] = {"Full Sitrep", "Threat Check", "Top Culprits", "Trim RAM", "Stand Down 5m", "Radio Check"};
        int btnIds[6] = {IDC_COMMS_SITREP, IDC_COMMS_THREATS, IDC_COMMS_CULPRITS, IDC_COMMS_TRIM, IDC_COMMS_SILENCE, IDC_COMMS_RADIOCHK};
        int i;

        for (i = 0; i < 6; i++)
        {
            g_hCommsBtn[i] = CreateWindowExA(0, "BUTTON", btnLabels[i],
                                             WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                             16 + i * 114, 52, 108, 30, hwnd, (HMENU)(UINT_PTR)btnIds[i], hi, NULL);
            UiEnableHoverButton(g_hCommsBtn[i]);
        }

        g_hCommsLog = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                      WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
                                      16, 94, 680, 310, hwnd, (HMENU)(UINT_PTR)IDC_COMMS_LOG, hi, NULL);
        if (g_hCommsLog && hFontMonitor)
            SendMessageA(g_hCommsLog, WM_SETFONT, (WPARAM)hFontMonitor, TRUE);

        g_hCommsInput = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                        16, 414, 560, 28, hwnd, (HMENU)(UINT_PTR)IDC_COMMS_INPUT, hi, NULL);
        if (g_hCommsInput && g_fontBody)
            SendMessageA(g_hCommsInput, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

        g_hCommsBtn[6] = CreateWindowExA(0, "BUTTON", "Transmit",
                                         WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | BS_OWNERDRAW,
                                         584, 413, 112, 30, hwnd, (HMENU)(UINT_PTR)IDC_COMMS_SEND, hi, NULL);
        UiEnableHoverButton(g_hCommsBtn[6]);

        TtsCommsRefreshLog();
        SetTimer(hwnd, 1, 500, NULL);
        SetFocus(g_hCommsInput);
        return 0;
    }
    case WM_TIMER:
        if (g_commsDisplayedRev != g_ttsCommsRev)
            TtsCommsRefreshLog();
        return 0;
    case WM_SIZE:
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (g_hCommsLog) MoveWindow(g_hCommsLog, 16, 94, rc.right - 32, rc.bottom - 148, TRUE);
        if (g_hCommsInput) MoveWindow(g_hCommsInput, 16, rc.bottom - 44, rc.right - 152, 28, TRUE);
        if (g_hCommsBtn[6]) MoveWindow(g_hCommsBtn[6], rc.right - 128, rc.bottom - 45, 112, 30, TRUE);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lp;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int acc = (dis->CtlID == IDC_COMMS_SEND) ||
                      (dis->CtlID == IDC_COMMS_SILENCE && TtsIsRadioSilent());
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
            char hdr[160];
            RECT tr = {16, 12, rc.right - 16, 40};
            snprintf(hdr, sizeof(hdr), "WinMon Tactical Comms  |  Callsign: %s  |  %s",
                     TtsCallsign(), TtsIsRadioSilent() ? "RADIO SILENCE" : "CHANNEL OPEN");
            SelectObject(dc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(dc, TtsIsRadioSilent() ? g_ui.warnText : g_ui.textPrimary);
            DrawTextA(dc, hdr, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wp) == BN_CLICKED)
        {
            switch (LOWORD(wp))
            {
            case IDC_COMMS_SEND:
            {
                char cmd[160] = "";
                GetWindowTextA(g_hCommsInput, cmd, (int)sizeof(cmd));
                SetWindowTextA(g_hCommsInput, "");
                if (cmd[0]) TtsCommsExecuteDirective(cmd);
                SetFocus(g_hCommsInput);
                return 0;
            }
            case IDC_COMMS_SITREP:   TtsCommsExecuteDirective("sitrep"); return 0;
            case IDC_COMMS_THREATS:  TtsCommsExecuteDirective("threats"); return 0;
            case IDC_COMMS_CULPRITS: TtsCommsExecuteDirective("culprits"); return 0;
            case IDC_COMMS_TRIM:     TtsCommsExecuteDirective("trim"); return 0;
            case IDC_COMMS_SILENCE:
                TtsCommsExecuteDirective(TtsIsRadioSilent() ? "resume" : "stand down");
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            case IDC_COMMS_RADIOCHK: TtsCommsExecuteDirective("radio check"); return 0;
            }
        }
        break;
    case WM_CLOSE:
        KillTimer(hwnd, 1);
        DestroyWindow(hwnd);
        g_hTtsCommsWnd = NULL;
        return 0;
    case WM_DESTROY:
        g_hTtsCommsWnd = NULL;
        g_hCommsLog = g_hCommsInput = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

void TtsAbrirCommsConsole(HWND hwndPai)
{
    static int clsReg = 0;
    if (!clsReg)
    {
        WNDCLASSA wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = TtsCommsWndProc;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = "WinMonTtsCommsClass";
        if (RegisterClassA(&wc))
            clsReg = 1;
    }

    if (g_hTtsCommsWnd && IsWindow(g_hTtsCommsWnd))
    {
        ShowWindow(g_hTtsCommsWnd, SW_SHOW);
        SetForegroundWindow(g_hTtsCommsWnd);
        TtsCommsRefreshLog();
        return;
    }

    g_hTtsCommsWnd = CreateWindowExA(
        0, "WinMonTtsCommsClass",
        "WinMon — Tactical Comms Console",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 728, 496,
        hwndPai, NULL, GetModuleHandle(NULL), NULL);
    if (g_hTtsCommsWnd)
        UiApplyWindowFrame(g_hTtsCommsWnd);
}

void TtsCommsCleanup(void)
{
    if (g_hTtsCommsWnd && IsWindow(g_hTtsCommsWnd))
    {
        DestroyWindow(g_hTtsCommsWnd);
        g_hTtsCommsWnd = NULL;
    }
}
