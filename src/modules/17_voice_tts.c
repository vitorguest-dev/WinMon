#include "../exocet.h"

/* 17 voice tts: advanced native Windows SAPI 5 + OneCore English voice assistant
 *
 * Features:
 *   - English-only voice enumeration & automatic English voice fallback
 *   - Thread-safe priority speech queue (Urgent / Normal / Low) with instant interrupt
 *   - Safe SSML builder with XML escaping, natural sentence pauses & alert tone
 *   - Smart process name normalization for natural speech ("chrome.exe" -> "Chrome")
 *   - Time-of-day greeting with persisted username ("Welcome to EXOCET: <username>")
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
static const CLSID LOCAL_CLSID_SpInprocRecognizer =
    {0x41b89b6b, 0x9399, 0x11d2, {0x96, 0x23, 0x00, 0xc0, 0x4f, 0x8e, 0xe6, 0x28}};
static const IID LOCAL_IID_ISpRecognizer =
    {0xc2b5f241, 0xdaa0, 0x4507, {0x9e, 0x16, 0x5a, 0x1e, 0xaa, 0x2b, 0x7a, 0x5c}};
static const CLSID LOCAL_CLSID_SpMMAudioIn =
    {0xcf3d2e50, 0x53f2, 0x11d2, {0x96, 0x0c, 0x00, 0xc0, 0x4f, 0x8e, 0xe6, 0x28}};
static const IID LOCAL_IID_ISpAudio =
    {0xc05c768f, 0xfae8, 0x4ec2, {0x8e, 0x07, 0x33, 0x83, 0x21, 0xc1, 0x24, 0x52}};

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

enum
{
    TTS_ENGINE_SAPI   = 0, /* Native Windows SAPI 5 / OneCore (Default & Fallback) */
    TTS_ENGINE_HTTP   = 1, /* Neural HTTP (Kokoro-FastAPI / OpenedAI / OpenAI-compatible) */
    TTS_ENGINE_PIPER  = 2  /* Local Piper CLI executable (100% offline pipe) */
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
    int pttAtivo;         /* Push-to-Talk voice commands (Ctrl+Shift+Space), OFF by default */
    int hudCaptions;      /* Show live closed captions ticker on HUD Overlay */
    int engineMode;       /* 0=SAPI5 (default), 1=Neural HTTP, 2=Local Piper CLI */
    int radioFx;          /* 1=apply tactical bandpass radio DSP to PCM output */
    int tacticalBeeps;    /* 1=play pure-C synthesized alert/roger beeps */
    int audioDucking;     /* 1=temporarily lower other apps via WASAPI while speaking */
    int velocidade;       /* -5 to +5 */
    int tom;              /* -5 to +5 (pitch) */
    int volume;           /* 0 to 100 */
    int resumoIntervaloS; /* 0 = off; e.g., 60s */
    char vozNome[128];    /* empty = auto English voice */
    char userName[64];    /* persisted username for greeting */
    int userNameAsked;    /* 1 once user has been prompted */
    char neuralUrl[256];      /* e.g. http://127.0.0.1:8880/v1/audio/speech */
    char neuralModel[64];     /* e.g. kokoro or tts-1 */
    char neuralVoice[64];     /* e.g. am_michael or onyx */
    char neuralApiKey[160];   /* optional BYOK key (DPAPI-encrypted in INI) */
    char piperExePath[MAX_PATH];
    char piperModelPath[MAX_PATH];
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
    0,  /* pttAtivo (Safety-by-Default: OFF until user opts in) */
    1,  /* hudCaptions */
    TTS_ENGINE_SAPI, /* engineMode (Native SAPI 5 default) */
    0,  /* radioFx */
    0,  /* tacticalBeeps */
    0,  /* audioDucking (Safety-by-Default: OFF) */
    1,  /* velocidade */
    0,  /* tom (pitch) */
    85, /* volume */
    60, /* resumoIntervaloS */
    "", /* vozNome */
    "", /* userName */
    0,  /* userNameAsked */
    "http://127.0.0.1:8880/v1/audio/speech", /* neuralUrl */
    "kokoro",     /* neuralModel */
    "am_michael", /* neuralVoice */
    "",           /* neuralApiKey */
    "",           /* piperExePath */
    ""            /* piperModelPath */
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

/* Live speaking telemetry, HUD Closed Captions & Push-to-Talk (Phase 3) */
static volatile LONG g_ttsSpeakingNow = 0;
static volatile LONG g_ttsSpeakWordPos = 0;
static char g_ttsCaptionText[256] = "";
static int g_ttsCaptionIsAlert = 0;
static ULONGLONG g_ttsCaptionExpireTick = 0;

static HANDLE g_ttsPttThread = NULL;
static volatile LONG g_ttsPttListening = 0;
static volatile LONG g_ttsPttSoundActive = 0;
static volatile LONG g_ttsPttCancel = 0;
static char g_ttsPttResultText[160] = "";
static int g_ttsPttResultStatus = 0; /* 0=none, 1=ok, 2=timeout, 3=error */

static void TtsNotifyCaptionChanged(void)
{
    if (hMainWindow && IsWindow(hMainWindow))
        PostMessageA(hMainWindow, WM_TTS_CAPTION_CHANGED, 0, 0);
}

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
    "Five by five, operator. EXOCET tactical comms online.",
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
             st.wHour, st.wMinute, st.wSecond, speaker ? speaker : "EXOCET", text);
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
        {"exocet",         "EXOCET"}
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

/* ========================================================================= */
/* Phase 1: DPAPI Key Protection, PCM Audio/DSP, WASAPI Ducking & Backends   */
/* ========================================================================= */

typedef struct {
    DWORD cbData;
    BYTE *pbData;
} TtsCryptoBlob;

typedef BOOL (WINAPI *PfnCryptProtectData)(TtsCryptoBlob *, LPCWSTR, TtsCryptoBlob *, PVOID, PVOID, DWORD, TtsCryptoBlob *);
typedef BOOL (WINAPI *PfnCryptUnprotectData)(TtsCryptoBlob *, LPWSTR *, TtsCryptoBlob *, PVOID, PVOID, DWORD, TtsCryptoBlob *);

static HMODULE TtsLoadCrypt32(void)
{
    static HMODULE s_hCrypt = NULL;
    static int s_tried = 0;
    if (!s_tried)
    {
        s_tried = 1;
        s_hCrypt = LoadLibraryExA("crypt32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    return s_hCrypt;
}

static void TtsDpapiProtectToHex(const char *plain, char *hexOut, size_t hexOutSz)
{
    HMODULE hC;
    PfnCryptProtectData pProt;
    TtsCryptoBlob inB, outB;
    DWORD i;
    if (!hexOut || hexOutSz < 2)
        return;
    hexOut[0] = '\0';
    if (!plain || !plain[0])
        return;

    hC = TtsLoadCrypt32();
    if (!hC)
        return;
    pProt = (PfnCryptProtectData)(void *)GetProcAddress(hC, "CryptProtectData");
    if (!pProt)
        return;

    inB.cbData = (DWORD)strlen(plain);
    inB.pbData = (BYTE *)plain;
    ZeroMemory(&outB, sizeof(outB));
    if (pProt(&inB, L"ExocetTTS", NULL, NULL, NULL, 0, &outB) && outB.pbData)
    {
        size_t pos = 0;
        for (i = 0; i < outB.cbData && pos + 3 <= hexOutSz; i++)
            pos += (size_t)snprintf(hexOut + pos, hexOutSz - pos, "%02X", (unsigned)outB.pbData[i]);
        LocalFree(outB.pbData);
    }
}

static void TtsDpapiUnprotectFromHex(const char *hexIn, char *plainOut, size_t plainOutSz)
{
    HMODULE hC;
    PfnCryptUnprotectData pUnprot;
    size_t hexLen, byteLen, i;
    BYTE *raw = NULL;
    TtsCryptoBlob inB, outB;

    if (!plainOut || plainOutSz == 0)
        return;
    plainOut[0] = '\0';
    if (!hexIn || !hexIn[0])
        return;

    hexLen = strlen(hexIn);
    if (hexLen < 2 || (hexLen & 1))
        return;
    byteLen = hexLen / 2;
    if (byteLen > 4096)
        return;

    hC = TtsLoadCrypt32();
    if (!hC)
        return;
    pUnprot = (PfnCryptUnprotectData)(void *)GetProcAddress(hC, "CryptUnprotectData");
    if (!pUnprot)
        return;

    raw = (BYTE *)malloc(byteLen);
    if (!raw)
        return;
    for (i = 0; i < byteLen; i++)
    {
        unsigned int b = 0;
        if (sscanf(hexIn + i * 2, "%2x", &b) != 1)
        {
            free(raw);
            return;
        }
        raw[i] = (BYTE)b;
    }

    inB.cbData = (DWORD)byteLen;
    inB.pbData = raw;
    ZeroMemory(&outB, sizeof(outB));
    if (pUnprot(&inB, NULL, NULL, NULL, NULL, 0, &outB) && outB.pbData)
    {
        size_t cp = outB.cbData < (plainOutSz - 1) ? (size_t)outB.cbData : (plainOutSz - 1);
        memcpy(plainOut, outB.pbData, cp);
        plainOut[cp] = '\0';
        LocalFree(outB.pbData);
    }
    free(raw);
}

/* ------------------------------------------------------------------------- */
/* Dynamic winmm.dll waveOut PCM Player + Tactical Radio DSP + Pure-C Beeps  */
/* ------------------------------------------------------------------------- */

typedef MMRESULT (WINAPI *PfnWaveOutOpen)(LPHWAVEOUT, UINT, LPCWAVEFORMATEX, DWORD_PTR, DWORD_PTR, DWORD);
typedef MMRESULT (WINAPI *PfnWaveOutPrepareHeader)(HWAVEOUT, LPWAVEHDR, UINT);
typedef MMRESULT (WINAPI *PfnWaveOutWrite)(HWAVEOUT, LPWAVEHDR, UINT);
typedef MMRESULT (WINAPI *PfnWaveOutUnprepareHeader)(HWAVEOUT, LPWAVEHDR, UINT);
typedef MMRESULT (WINAPI *PfnWaveOutReset)(HWAVEOUT);
typedef MMRESULT (WINAPI *PfnWaveOutClose)(HWAVEOUT);

static struct {
    int ready;
    HMODULE hMod;
    PfnWaveOutOpen open;
    PfnWaveOutPrepareHeader prep;
    PfnWaveOutWrite write;
    PfnWaveOutUnprepareHeader unprep;
    PfnWaveOutReset reset;
    PfnWaveOutClose close;
} g_ttsWaveApi = {0};

static int TtsEnsureWinmm(void)
{
    if (g_ttsWaveApi.ready)
        return g_ttsWaveApi.open != NULL;
    g_ttsWaveApi.ready = 1;
    g_ttsWaveApi.hMod = LoadLibraryExA("winmm.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (g_ttsWaveApi.hMod)
    {
        g_ttsWaveApi.open   = (PfnWaveOutOpen)(void *)GetProcAddress(g_ttsWaveApi.hMod, "waveOutOpen");
        g_ttsWaveApi.prep   = (PfnWaveOutPrepareHeader)(void *)GetProcAddress(g_ttsWaveApi.hMod, "waveOutPrepareHeader");
        g_ttsWaveApi.write  = (PfnWaveOutWrite)(void *)GetProcAddress(g_ttsWaveApi.hMod, "waveOutWrite");
        g_ttsWaveApi.unprep = (PfnWaveOutUnprepareHeader)(void *)GetProcAddress(g_ttsWaveApi.hMod, "waveOutUnprepareHeader");
        g_ttsWaveApi.reset  = (PfnWaveOutReset)(void *)GetProcAddress(g_ttsWaveApi.hMod, "waveOutReset");
        g_ttsWaveApi.close  = (PfnWaveOutClose)(void *)GetProcAddress(g_ttsWaveApi.hMod, "waveOutClose");
    }
    return (g_ttsWaveApi.open && g_ttsWaveApi.prep && g_ttsWaveApi.write &&
            g_ttsWaveApi.unprep && g_ttsWaveApi.reset && g_ttsWaveApi.close) ? 1 : 0;
}

static int TtsShouldAbortAudio(void)
{
    int abortNow = 0;
    if (InterlockedCompareExchange(&g_ttsStop, 0, 0))
        return 1;
    if (g_ttsLockReady)
    {
        EnterCriticalSection(&g_ttsLock);
        if (g_ttsPendingSilence || g_ttsPendingInterrupt)
            abortNow = 1;
        LeaveCriticalSection(&g_ttsLock);
    }
    return abortNow;
}

/* Plays 16-bit signed PCM with optional Tactical Radio Bandpass DSP & interruptibility */
static int TtsPlayPcm16(const short *samples, size_t numSamples, DWORD sampleRate, WORD channels,
                        int applyRadioFx, int volumePct, int allowInterrupt)
{
    WAVEFORMATEX wfx;
    HWAVEOUT hWo = NULL;
    short *buf = NULL;
    size_t i;
    double volScale;
    size_t chunkSamples, offset;

    if (!samples || numSamples == 0 || sampleRate < 8000 || (channels != 1 && channels != 2))
        return 0;
    if (!TtsEnsureWinmm())
        return 0;

    buf = (short *)malloc(numSamples * sizeof(short));
    if (!buf)
        return 0;

    if (volumePct < 0) volumePct = 0;
    if (volumePct > 100) volumePct = 100;
    volScale = (double)volumePct / 100.0;

    if (applyRadioFx)
    {
        /* 1st-order IIR Bandpass (~320 Hz HPF + ~3200 Hz LPF) + soft saturation + subtle comms texture */
        double dt = 1.0 / (double)sampleRate;
        double rcHp = 1.0 / (2.0 * 3.14159265358979 * 320.0);
        double aHp = rcHp / (rcHp + dt);
        double rcLp = 1.0 / (2.0 * 3.14159265358979 * 3200.0);
        double aLp = dt / (rcLp + dt);
        double prevX = 0.0, prevHp = 0.0, prevLp = 0.0;
        unsigned int rng = 0x51A7BEEFu;

        for (i = 0; i < numSamples; i++)
        {
            double x = (double)samples[i] / 32768.0;
            double hp = aHp * (prevHp + x - prevX);
            double lp = prevLp + aLp * (hp - prevLp);
            double sat;
            prevX = x;
            prevHp = hp;
            prevLp = lp;

            /* Soft drive + subtle radio hiss */
            rng = rng * 1664525u + 1013904223u;
            {
                double hiss = (((double)(rng >> 16) / 65535.0) - 0.5) * 0.004;
                double driven = lp * 1.65 + hiss;
                sat = (driven / (1.0 + 0.45 * fabs(driven))) * volScale;
            }
            if (sat > 0.98) sat = 0.98;
            if (sat < -0.98) sat = -0.98;
            buf[i] = (short)(sat * 32767.0);
        }
    }
    else
    {
        for (i = 0; i < numSamples; i++)
        {
            double v = (double)samples[i] * volScale;
            if (v > 32767.0) v = 32767.0;
            if (v < -32768.0) v = -32768.0;
            buf[i] = (short)v;
        }
    }

    ZeroMemory(&wfx, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = channels;
    wfx.nSamplesPerSec = sampleRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = (WORD)(channels * 2);
    wfx.nAvgBytesPerSec = sampleRate * (DWORD)wfx.nBlockAlign;

    if (g_ttsWaveApi.open(&hWo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR || !hWo)
    {
        free(buf);
        return 0;
    }

    /* Stream in ~90ms chunks for fast interruptibility & live waveform updates */
    chunkSamples = (size_t)(sampleRate / 11) * (size_t)channels;
    if (chunkSamples < 512) chunkSamples = 512;

    offset = 0;
    while (offset < numSamples)
    {
        WAVEHDR hdr;
        size_t n = numSamples - offset;
        if (n > chunkSamples) n = chunkSamples;

        if (allowInterrupt && TtsShouldAbortAudio())
        {
            g_ttsWaveApi.reset(hWo);
            break;
        }

        ZeroMemory(&hdr, sizeof(hdr));
        hdr.lpData = (LPSTR)(buf + offset);
        hdr.dwBufferLength = (DWORD)(n * sizeof(short));
        if (g_ttsWaveApi.prep(hWo, &hdr, sizeof(hdr)) == MMSYSERR_NOERROR)
        {
            g_ttsWaveApi.write(hWo, &hdr, sizeof(hdr));
            while (!(hdr.dwFlags & WHDR_DONE))
            {
                if (allowInterrupt && TtsShouldAbortAudio())
                {
                    g_ttsWaveApi.reset(hWo);
                    break;
                }
                Sleep(15);
            }
            g_ttsWaveApi.unprep(hWo, &hdr, sizeof(hdr));
        }

        InterlockedIncrement(&g_ttsSpeakWordPos);
        offset += n;
    }

    g_ttsWaveApi.close(hWo);
    free(buf);
    return 1;
}

/* Pure-C synthesized tactical alert chime (isAlert=1) or subtle roger-beep (isAlert=0) */
static void TtsPlayTacticalBeep(int isAlert, int volumePct)
{
    const DWORD sr = 22050;
    short pcm[4200]; /* ~190ms max */
    size_t n = 0, i;
    int effVol = (volumePct * 55) / 100;
    if (effVol < 10) effVol = 10;

    if (isAlert)
    {
        /* Two crisp ascending tactical alert pulses: 880 Hz (55ms) + 25ms gap + 1175 Hz (75ms) */
        size_t p1 = (sr * 55) / 1000;
        size_t gap = (sr * 25) / 1000;
        size_t p2 = (sr * 75) / 1000;
        n = p1 + gap + p2;
        if (n > sizeof(pcm) / sizeof(pcm[0])) n = sizeof(pcm) / sizeof(pcm[0]);
        for (i = 0; i < n; i++)
        {
            double s = 0.0;
            if (i < p1)
            {
                double env = sin(3.14159265 * (double)i / (double)p1);
                s = env * sin(2.0 * 3.14159265 * 880.0 * (double)i / (double)sr);
            }
            else if (i >= p1 + gap)
            {
                size_t k = i - (p1 + gap);
                double env = sin(3.14159265 * (double)k / (double)p2);
                s = env * sin(2.0 * 3.14159265 * 1175.0 * (double)k / (double)sr);
            }
            pcm[i] = (short)(s * 22000.0);
        }
    }
    else
    {
        /* Crisp short roger-beep: 1050 Hz -> 1400 Hz (65ms) */
        n = (sr * 65) / 1000;
        if (n > sizeof(pcm) / sizeof(pcm[0])) n = sizeof(pcm) / sizeof(pcm[0]);
        for (i = 0; i < n; i++)
        {
            double t = (double)i / (double)n;
            double freq = (t < 0.45) ? 1050.0 : 1400.0;
            double env = sin(3.14159265 * t);
            double s = env * sin(2.0 * 3.14159265 * freq * (double)i / (double)sr);
            pcm[i] = (short)(s * 16500.0);
        }
    }
    TtsPlayPcm16(pcm, n, sr, 1, 0, effVol, 0);
}

/* ------------------------------------------------------------------------- */
/* Smart WASAPI Audio Ducking (minimal pure-C COM, zero extra headers/libs)  */
/* ------------------------------------------------------------------------- */

static const CLSID TTS_CLSID_MMDeviceEnum =
    {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const IID TTS_IID_IMMDeviceEnum =
    {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const IID TTS_IID_IAudioSessionMgr2 =
    {0x77aa99a0, 0x1bd6, 0x484f, {0x8b, 0xc7, 0x2c, 0x65, 0x4c, 0x9a, 0x9b, 0x6f}};
static const IID TTS_IID_IAudioSessionCtrl2 =
    {0xbfb7ff88, 0x7239, 0x4fc9, {0x8f, 0xa2, 0x07, 0xc9, 0x50, 0xbe, 0x9c, 0x6d}};
static const IID TTS_IID_ISimpleAudioVolume =
    {0x87ce5498, 0x68d6, 0x44e5, {0x92, 0x15, 0x6d, 0xa4, 0x7e, 0xf8, 0x83, 0xd8}};

typedef struct _TtsImmDevEnum TtsImmDevEnum;
typedef struct _TtsImmDev TtsImmDev;
typedef struct _TtsAudMgr2 TtsAudMgr2;
typedef struct _TtsAudEnum TtsAudEnum;
typedef struct _TtsAudCtrl TtsAudCtrl;
typedef struct _TtsAudCtrl2 TtsAudCtrl2;
typedef struct _TtsSimpleVol TtsSimpleVol;

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(TtsImmDevEnum *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(TtsImmDevEnum *);
    ULONG   (STDMETHODCALLTYPE *Release)(TtsImmDevEnum *);
    HRESULT (STDMETHODCALLTYPE *EnumAudioEndpoints)(TtsImmDevEnum *, int, DWORD, void **);
    HRESULT (STDMETHODCALLTYPE *GetDefaultAudioEndpoint)(TtsImmDevEnum *, int, int, TtsImmDev **);
} TtsImmDevEnumVtbl;
struct _TtsImmDevEnum { TtsImmDevEnumVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(TtsImmDev *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(TtsImmDev *);
    ULONG   (STDMETHODCALLTYPE *Release)(TtsImmDev *);
    HRESULT (STDMETHODCALLTYPE *Activate)(TtsImmDev *, REFIID, DWORD, void *, void **);
} TtsImmDevVtbl;
struct _TtsImmDev { TtsImmDevVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(TtsAudMgr2 *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(TtsAudMgr2 *);
    ULONG   (STDMETHODCALLTYPE *Release)(TtsAudMgr2 *);
    HRESULT (STDMETHODCALLTYPE *GetAudioSessionControl)(TtsAudMgr2 *, const GUID *, DWORD, void **);
    HRESULT (STDMETHODCALLTYPE *GetSimpleAudioVolume)(TtsAudMgr2 *, const GUID *, DWORD, void **);
    HRESULT (STDMETHODCALLTYPE *GetSessionEnumerator)(TtsAudMgr2 *, TtsAudEnum **);
} TtsAudMgr2Vtbl;
struct _TtsAudMgr2 { TtsAudMgr2Vtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(TtsAudEnum *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(TtsAudEnum *);
    ULONG   (STDMETHODCALLTYPE *Release)(TtsAudEnum *);
    HRESULT (STDMETHODCALLTYPE *GetCount)(TtsAudEnum *, int *);
    HRESULT (STDMETHODCALLTYPE *GetSession)(TtsAudEnum *, int, TtsAudCtrl **);
} TtsAudEnumVtbl;
struct _TtsAudEnum { TtsAudEnumVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(TtsAudCtrl *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(TtsAudCtrl *);
    ULONG   (STDMETHODCALLTYPE *Release)(TtsAudCtrl *);
    HRESULT (STDMETHODCALLTYPE *GetState)(TtsAudCtrl *, int *);
} TtsAudCtrlVtbl;
struct _TtsAudCtrl { TtsAudCtrlVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(TtsAudCtrl2 *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(TtsAudCtrl2 *);
    ULONG   (STDMETHODCALLTYPE *Release)(TtsAudCtrl2 *);
    HRESULT (STDMETHODCALLTYPE *GetState)(TtsAudCtrl2 *, int *);
    HRESULT (STDMETHODCALLTYPE *GetDisplayName)(TtsAudCtrl2 *, LPWSTR *);
    HRESULT (STDMETHODCALLTYPE *SetDisplayName)(TtsAudCtrl2 *, LPCWSTR, LPCGUID);
    HRESULT (STDMETHODCALLTYPE *GetIconPath)(TtsAudCtrl2 *, LPWSTR *);
    HRESULT (STDMETHODCALLTYPE *SetIconPath)(TtsAudCtrl2 *, LPCWSTR, LPCGUID);
    HRESULT (STDMETHODCALLTYPE *GetGroupingParam)(TtsAudCtrl2 *, GUID *);
    HRESULT (STDMETHODCALLTYPE *SetGroupingParam)(TtsAudCtrl2 *, LPCGUID, LPCGUID);
    HRESULT (STDMETHODCALLTYPE *RegisterAudioSessionNotification)(TtsAudCtrl2 *, void *);
    HRESULT (STDMETHODCALLTYPE *UnregisterAudioSessionNotification)(TtsAudCtrl2 *, void *);
    HRESULT (STDMETHODCALLTYPE *GetSessionIdentifier)(TtsAudCtrl2 *, LPWSTR *);
    HRESULT (STDMETHODCALLTYPE *GetSessionInstanceIdentifier)(TtsAudCtrl2 *, LPWSTR *);
    HRESULT (STDMETHODCALLTYPE *GetProcessId)(TtsAudCtrl2 *, DWORD *);
} TtsAudCtrl2Vtbl;
struct _TtsAudCtrl2 { TtsAudCtrl2Vtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(TtsSimpleVol *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(TtsSimpleVol *);
    ULONG   (STDMETHODCALLTYPE *Release)(TtsSimpleVol *);
    HRESULT (STDMETHODCALLTYPE *SetMasterVolume)(TtsSimpleVol *, float, LPCGUID);
    HRESULT (STDMETHODCALLTYPE *GetMasterVolume)(TtsSimpleVol *, float *);
    HRESULT (STDMETHODCALLTYPE *SetMute)(TtsSimpleVol *, BOOL, LPCGUID);
    HRESULT (STDMETHODCALLTYPE *GetMute)(TtsSimpleVol *, BOOL *);
} TtsSimpleVolVtbl;
struct _TtsSimpleVol { TtsSimpleVolVtbl *lpVtbl; };

#define TTS_DUCK_MAX 24
typedef struct {
    TtsSimpleVol *vol;
    float origVol;
} TtsDuckedSession;

typedef struct {
    TtsDuckedSession items[TTS_DUCK_MAX];
    int count;
} TtsDuckState;

static void TtsDuckBegin(TtsDuckState *ds, float duckFactor)
{
    TtsImmDevEnum *pEnum = NULL;
    TtsImmDev *pDev = NULL;
    TtsAudMgr2 *pMgr = NULL;
    TtsAudEnum *pSessEnum = NULL;
    DWORD selfPid = GetCurrentProcessId();
    int count = 0, i, step;

    if (!ds)
        return;
    ZeroMemory(ds, sizeof(*ds));

    if (FAILED(CoCreateInstance(&TTS_CLSID_MMDeviceEnum, NULL, CLSCTX_ALL,
                                &TTS_IID_IMMDeviceEnum, (void **)&pEnum)) || !pEnum)
        return;

    /* eRender = 0, eConsole = 0 */
    if (SUCCEEDED(pEnum->lpVtbl->GetDefaultAudioEndpoint(pEnum, 0, 0, &pDev)) && pDev)
    {
        if (SUCCEEDED(pDev->lpVtbl->Activate(pDev, &TTS_IID_IAudioSessionMgr2, CLSCTX_ALL, NULL, (void **)&pMgr)) && pMgr)
        {
            if (SUCCEEDED(pMgr->lpVtbl->GetSessionEnumerator(pMgr, &pSessEnum)) && pSessEnum)
            {
                if (SUCCEEDED(pSessEnum->lpVtbl->GetCount(pSessEnum, &count)))
                {
                    for (i = 0; i < count && ds->count < TTS_DUCK_MAX; i++)
                    {
                        TtsAudCtrl *pCtrl = NULL;
                        if (SUCCEEDED(pSessEnum->lpVtbl->GetSession(pSessEnum, i, &pCtrl)) && pCtrl)
                        {
                            int st = 0;
                            /* AudioSessionStateActive == 1 */
                            if (SUCCEEDED(pCtrl->lpVtbl->GetState(pCtrl, &st)) && st == 1)
                            {
                                TtsAudCtrl2 *pCtrl2 = NULL;
                                DWORD pid = 0;
                                if (SUCCEEDED(pCtrl->lpVtbl->QueryInterface(pCtrl, &TTS_IID_IAudioSessionCtrl2, (void **)&pCtrl2)) && pCtrl2)
                                {
                                    pCtrl2->lpVtbl->GetProcessId(pCtrl2, &pid);
                                    pCtrl2->lpVtbl->Release(pCtrl2);
                                }
                                if (pid != 0 && pid != selfPid)
                                {
                                    TtsSimpleVol *pVol = NULL;
                                    if (SUCCEEDED(pCtrl->lpVtbl->QueryInterface(pCtrl, &TTS_IID_ISimpleAudioVolume, (void **)&pVol)) && pVol)
                                    {
                                        float cur = 0.0f;
                                        BOOL muted = FALSE;
                                        pVol->lpVtbl->GetMute(pVol, &muted);
                                        if (!muted && SUCCEEDED(pVol->lpVtbl->GetMasterVolume(pVol, &cur)) && cur > 0.05f)
                                        {
                                            ds->items[ds->count].vol = pVol;
                                            ds->items[ds->count].origVol = cur;
                                            ds->count++;
                                            pVol = NULL; /* ownership transferred */
                                        }
                                        if (pVol) pVol->lpVtbl->Release(pVol);
                                    }
                                }
                            }
                            pCtrl->lpVtbl->Release(pCtrl);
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

    /* Smooth 3-step fade down */
    for (step = 1; step <= 3 && ds->count > 0; step++)
    {
        float t = (float)step / 3.0f;
        for (i = 0; i < ds->count; i++)
        {
            float target = ds->items[i].origVol * (1.0f - t * (1.0f - duckFactor));
            ds->items[i].vol->lpVtbl->SetMasterVolume(ds->items[i].vol, target, NULL);
        }
        Sleep(18);
    }
}

static void TtsDuckEnd(TtsDuckState *ds)
{
    int i, step;
    if (!ds || ds->count <= 0)
        return;

    /* Smooth 3-step fade restore back to exact original volume */
    for (step = 1; step <= 3; step++)
    {
        float t = (float)step / 3.0f;
        for (i = 0; i < ds->count; i++)
        {
            if (ds->items[i].vol)
            {
                float cur = ds->items[i].origVol * (0.40f + 0.60f * t);
                if (step == 3) cur = ds->items[i].origVol;
                ds->items[i].vol->lpVtbl->SetMasterVolume(ds->items[i].vol, cur, NULL);
            }
        }
        if (step < 3) Sleep(18);
    }

    for (i = 0; i < ds->count; i++)
    {
        if (ds->items[i].vol)
        {
            ds->items[i].vol->lpVtbl->Release(ds->items[i].vol);
            ds->items[i].vol = NULL;
        }
    }
    ds->count = 0;
}

/* ------------------------------------------------------------------------- */
/* In-Memory PCM LRU Cache + RIFF/WAVE Parser + Neural HTTP & Piper Backends */
/* ------------------------------------------------------------------------- */

#define TTS_CACHE_SLOTS    16
#define TTS_CACHE_MAX_SAMP (22050 * 8) /* ~352 KB max per cached phrase */

typedef struct {
    int used;
    int engineMode;
    char voiceKey[96];
    char text[256];
    short *samples;
    size_t numSamples;
    DWORD sampleRate;
    WORD channels;
    ULONGLONG lastUseTick;
} TtsPcmCacheSlot;

static TtsPcmCacheSlot g_ttsPcmCache[TTS_CACHE_SLOTS];

static void TtsPcmCacheFreeAll(void)
{
    int i;
    for (i = 0; i < TTS_CACHE_SLOTS; i++)
    {
        if (g_ttsPcmCache[i].samples)
        {
            free(g_ttsPcmCache[i].samples);
            g_ttsPcmCache[i].samples = NULL;
        }
        g_ttsPcmCache[i].used = 0;
    }
}

static const TtsPcmCacheSlot *TtsPcmCacheFind(int engineMode, const char *voiceKey, const char *text)
{
    int i;
    if (!text || !text[0] || strlen(text) >= sizeof(g_ttsPcmCache[0].text))
        return NULL;
    for (i = 0; i < TTS_CACHE_SLOTS; i++)
    {
        if (g_ttsPcmCache[i].used &&
            g_ttsPcmCache[i].engineMode == engineMode &&
            _stricmp(g_ttsPcmCache[i].voiceKey, voiceKey ? voiceKey : "") == 0 &&
            _stricmp(g_ttsPcmCache[i].text, text) == 0)
        {
            g_ttsPcmCache[i].lastUseTick = GetTickCount64();
            return &g_ttsPcmCache[i];
        }
    }
    return NULL;
}

static void TtsPcmCacheStore(int engineMode, const char *voiceKey, const char *text,
                             const short *samples, size_t numSamples, DWORD sampleRate, WORD channels)
{
    int i, slot = -1;
    ULONGLONG oldest = ~0ULL;

    if (!samples || numSamples == 0 || numSamples > TTS_CACHE_MAX_SAMP || !text || !text[0])
        return;
    if (strlen(text) >= sizeof(g_ttsPcmCache[0].text))
        return;

    for (i = 0; i < TTS_CACHE_SLOTS; i++)
    {
        if (!g_ttsPcmCache[i].used)
        {
            slot = i;
            break;
        }
        if (g_ttsPcmCache[i].lastUseTick < oldest)
        {
            oldest = g_ttsPcmCache[i].lastUseTick;
            slot = i;
        }
    }
    if (slot < 0)
        return;

    if (g_ttsPcmCache[slot].samples)
    {
        free(g_ttsPcmCache[slot].samples);
        g_ttsPcmCache[slot].samples = NULL;
    }
    g_ttsPcmCache[slot].samples = (short *)malloc(numSamples * sizeof(short));
    if (!g_ttsPcmCache[slot].samples)
    {
        g_ttsPcmCache[slot].used = 0;
        return;
    }
    memcpy(g_ttsPcmCache[slot].samples, samples, numSamples * sizeof(short));
    g_ttsPcmCache[slot].numSamples = numSamples;
    g_ttsPcmCache[slot].sampleRate = sampleRate;
    g_ttsPcmCache[slot].channels = channels;
    g_ttsPcmCache[slot].engineMode = engineMode;
    strncpy_s(g_ttsPcmCache[slot].voiceKey, sizeof(g_ttsPcmCache[slot].voiceKey), voiceKey ? voiceKey : "", _TRUNCATE);
    strncpy_s(g_ttsPcmCache[slot].text, sizeof(g_ttsPcmCache[slot].text), text, _TRUNCATE);
    g_ttsPcmCache[slot].lastUseTick = GetTickCount64();
    g_ttsPcmCache[slot].used = 1;
}

/* Parses RIFF/WAVE 16-bit PCM bytes into a heap-allocated short array */
static int TtsParseWavPcm16(const BYTE *data, size_t len, short **samplesOut,
                            size_t *numSamplesOut, DWORD *sampleRateOut, WORD *channelsOut)
{
    size_t pos = 12;
    WORD audioFmt = 0, ch = 0, bits = 0;
    DWORD sr = 0;

    if (!data || len < 44 || memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WAVE", 4) != 0)
        return 0;

    while (pos + 8 <= len)
    {
        DWORD ckSize = (DWORD)data[pos + 4] | ((DWORD)data[pos + 5] << 8) |
                       ((DWORD)data[pos + 6] << 16) | ((DWORD)data[pos + 7] << 24);
        if (memcmp(data + pos, "fmt ", 4) == 0 && pos + 8 + 16 <= len)
        {
            const BYTE *f = data + pos + 8;
            audioFmt = (WORD)(f[0] | (f[1] << 8));
            ch       = (WORD)(f[2] | (f[3] << 8));
            sr       = (DWORD)f[4] | ((DWORD)f[5] << 8) | ((DWORD)f[6] << 16) | ((DWORD)f[7] << 24);
            bits     = (WORD)(f[14] | (f[15] << 8));
        }
        else if (memcmp(data + pos, "data", 4) == 0)
        {
            size_t avail = len - (pos + 8);
            size_t dataBytes = (ckSize > 0 && (size_t)ckSize < avail) ? (size_t)ckSize : avail;
            if (audioFmt == 1 && bits == 16 && (ch == 1 || ch == 2) && sr >= 8000 && dataBytes >= 2)
            {
                size_t nSamp = dataBytes / 2;
                short *out = (short *)malloc(nSamp * sizeof(short));
                if (!out)
                    return 0;
                memcpy(out, data + pos + 8, nSamp * sizeof(short));
                *samplesOut = out;
                *numSamplesOut = nSamp;
                *sampleRateOut = sr;
                *channelsOut = ch;
                return 1;
            }
            return 0;
        }
        if (ckSize == 0xFFFFFFFFUL || pos + 8 + (size_t)ckSize > len)
            break;
        pos += 8 + (size_t)ckSize + (ckSize & 1U);
    }
    return 0;
}

static void TtsJsonEscape(const char *src, char *dst, size_t dstSz)
{
    size_t pos = 0;
    const char *p;
    if (!dst || dstSz < 2)
        return;
    dst[0] = '\0';
    for (p = src; p && *p && pos + 8 < dstSz; p++)
    {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') { dst[pos++] = '\\'; dst[pos++] = (char)c; }
        else if (c == '\n') { dst[pos++] = '\\'; dst[pos++] = 'n'; }
        else if (c == '\r') { dst[pos++] = '\\'; dst[pos++] = 'r'; }
        else if (c == '\t') { dst[pos++] = '\\'; dst[pos++] = 't'; }
        else if (c >= 32)   { dst[pos++] = (char)c; }
    }
    dst[pos] = '\0';
}

/* Motor 1: Neural HTTP (Kokoro-FastAPI / OpenedAI-Speech / OpenAI TTS) via native WinHTTP */
static int TtsSynthNeuralHttp(const char *url, const char *model, const char *voice,
                              const char *apiKey, int rateVal, const char *text,
                              short **samplesOut, size_t *numSamplesOut, DWORD *srOut, WORD *chOut)
{
    WCHAR wUrl[320], wHost[160], wPath[256], wHeaders[384];
    URL_COMPONENTSW uc;
    HINTERNET hSess = NULL, hConn = NULL, hReq = NULL;
    char escText[1536], escModel[128], escVoice[128], body[2048];
    double speed = 1.0 + (double)rateVal * 0.08;
    BYTE *respBuf = NULL;
    size_t respLen = 0, respCap = 0;
    DWORD statusCode = 0, statusSz = sizeof(statusCode);
    int ok = 0;

    if (!url || !url[0] || !text || !text[0])
        return 0;
    if (speed < 0.65) speed = 0.65;
    if (speed > 1.50) speed = 1.50;

    if (MultiByteToWideChar(CP_UTF8, 0, url, -1, wUrl, 320) <= 0)
        return 0;

    ZeroMemory(&uc, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = wHost;
    uc.dwHostNameLength = 160;
    uc.lpszUrlPath = wPath;
    uc.dwUrlPathLength = 256;
    if (!WinHttpCrackUrl(wUrl, 0, 0, &uc))
        return 0;

    TtsJsonEscape(text, escText, sizeof(escText));
    TtsJsonEscape((model && model[0]) ? model : "kokoro", escModel, sizeof(escModel));
    TtsJsonEscape((voice && voice[0]) ? voice : "am_michael", escVoice, sizeof(escVoice));
    snprintf(body, sizeof(body),
             "{\"model\":\"%s\",\"input\":\"%s\",\"voice\":\"%s\",\"response_format\":\"wav\",\"speed\":%.2f}",
             escModel, escText, escVoice, speed);

    hSess = WinHttpOpen(L"EXOCET-TTS/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess)
        return 0;
    WinHttpSetTimeouts(hSess, 1500, 1500, 3500, 4500);

    hConn = WinHttpConnect(hSess, wHost, uc.nPort, 0);
    if (hConn)
    {
        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        hReq = WinHttpOpenRequest(hConn, L"POST", wPath[0] ? wPath : L"/",
                                  NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (hReq)
        {
            if (apiKey && apiKey[0])
            {
                WCHAR wKey[180];
                MultiByteToWideChar(CP_UTF8, 0, apiKey, -1, wKey, 180);
                _snwprintf(wHeaders, 384, L"Content-Type: application/json\r\nAuthorization: Bearer %ls\r\n", wKey);
            }
            else
            {
                _snwprintf(wHeaders, 384, L"Content-Type: application/json\r\n");
            }

            if (WinHttpSendRequest(hReq, wHeaders, (DWORD)-1L,
                                   (LPVOID)body, (DWORD)strlen(body), (DWORD)strlen(body), 0) &&
                WinHttpReceiveResponse(hReq, NULL))
            {
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSz, WINHTTP_NO_HEADER_INDEX);
                if (statusCode >= 200 && statusCode < 300)
                {
                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0)
                    {
                        DWORD got = 0;
                        if (respLen + avail > 4 * 1024 * 1024)
                            break;
                        if (respLen + avail > respCap)
                        {
                            size_t newCap = (respCap == 0) ? 65536 : respCap * 2;
                            while (newCap < respLen + avail) newCap *= 2;
                            {
                                BYTE *nb = (BYTE *)realloc(respBuf, newCap);
                                if (!nb) break;
                                respBuf = nb;
                                respCap = newCap;
                            }
                        }
                        if (!WinHttpReadData(hReq, respBuf + respLen, avail, &got) || got == 0)
                            break;
                        respLen += got;
                    }
                    if (respBuf && respLen >= 44)
                        ok = TtsParseWavPcm16(respBuf, respLen, samplesOut, numSamplesOut, srOut, chOut);
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConn);
    }
    WinHttpCloseHandle(hSess);
    free(respBuf);
    return ok;
}

/* Motor 2: Local Piper CLI executable (100% offline via stdin/stdout pipe) */
static int TtsSynthPiperCli(const char *exePath, const char *modelPath, const char *text,
                            short **samplesOut, size_t *numSamplesOut, DWORD *srOut, WORD *chOut)
{
    SECURITY_ATTRIBUTES sa;
    HANDLE hInR = NULL, hInW = NULL, hOutR = NULL, hOutW = NULL;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char cmdLine[MAX_PATH * 2 + 64];
    BYTE *wavBuf = NULL;
    size_t wavLen = 0, wavCap = 0;
    int ok = 0;

    if (!exePath || !exePath[0] || !modelPath || !modelPath[0] || !text || !text[0])
        return 0;

    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    if (!CreatePipe(&hInR, &hInW, &sa, 0))
        return 0;
    SetHandleInformation(hInW, HANDLE_FLAG_INHERIT, 0);

    if (!CreatePipe(&hOutR, &hOutW, &sa, 0))
    {
        CloseHandle(hInR); CloseHandle(hInW);
        return 0;
    }
    SetHandleInformation(hOutR, HANDLE_FLAG_INHERIT, 0);

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hInR;
    si.hStdOutput = hOutW;
    si.hStdError = hOutW;

    snprintf(cmdLine, sizeof(cmdLine), "\"%s\" --model \"%s\" --output_file -", exePath, modelPath);
    ZeroMemory(&pi, sizeof(pi));
    if (CreateProcessA(NULL, cmdLine, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        DWORD written = 0, got = 0;
        BYTE chunk[8192];
        CloseHandle(hInR); hInR = NULL;
        CloseHandle(hOutW); hOutW = NULL;

        WriteFile(hInW, text, (DWORD)strlen(text), &written, NULL);
        WriteFile(hInW, "\n", 1, &written, NULL);
        CloseHandle(hInW); hInW = NULL;

        while (ReadFile(hOutR, chunk, sizeof(chunk), &got, NULL) && got > 0)
        {
            if (wavLen + got > 4 * 1024 * 1024)
                break;
            if (wavLen + got > wavCap)
            {
                size_t nc = (wavCap == 0) ? 65536 : wavCap * 2;
                while (nc < wavLen + got) nc *= 2;
                {
                    BYTE *nb = (BYTE *)realloc(wavBuf, nc);
                    if (!nb) break;
                    wavBuf = nb;
                    wavCap = nc;
                }
            }
            memcpy(wavBuf + wavLen, chunk, got);
            wavLen += got;
        }
        WaitForSingleObject(pi.hProcess, 4000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        if (wavBuf && wavLen >= 44)
            ok = TtsParseWavPcm16(wavBuf, wavLen, samplesOut, numSamplesOut, srOut, chOut);
    }

    if (hInR) CloseHandle(hInR);
    if (hInW) CloseHandle(hInW);
    if (hOutR) CloseHandle(hOutR);
    if (hOutW) CloseHandle(hOutW);
    free(wavBuf);
    return ok;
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
            char localUrl[256], localModel[64], localNeuralVoice[64], localApiKey[160];
            char localPiperExe[MAX_PATH], localPiperModel[MAX_PATH];
            int hasItem = 0;
            int doSilence = 0;
            int doInterrupt = 0;
            int rate, pitch, vol;
            int engineMode, radioFx, tacBeeps, ducking;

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
            strncpy_s(localUrl, sizeof(localUrl), g_voiceConfig.neuralUrl, _TRUNCATE);
            strncpy_s(localModel, sizeof(localModel), g_voiceConfig.neuralModel, _TRUNCATE);
            strncpy_s(localNeuralVoice, sizeof(localNeuralVoice), g_voiceConfig.neuralVoice, _TRUNCATE);
            strncpy_s(localApiKey, sizeof(localApiKey), g_voiceConfig.neuralApiKey, _TRUNCATE);
            strncpy_s(localPiperExe, sizeof(localPiperExe), g_voiceConfig.piperExePath, _TRUNCATE);
            strncpy_s(localPiperModel, sizeof(localPiperModel), g_voiceConfig.piperModelPath, _TRUNCATE);
            rate = g_voiceConfig.velocidade;
            pitch = g_voiceConfig.tom;
            vol = g_voiceConfig.volume;
            engineMode = g_voiceConfig.engineMode;
            radioFx = g_voiceConfig.radioFx;
            tacBeeps = g_voiceConfig.tacticalBeeps;
            ducking = g_voiceConfig.audioDucking;
            LeaveCriticalSection(&g_ttsLock);

            if (InterlockedCompareExchange(&g_ttsStop, 0, 0))
                break;

            if (doSilence)
            {
                pVoice->lpVtbl->Speak(pVoice, L"", SPF_ASYNC | SPF_PURGEBEFORESPEAK, NULL);
                InterlockedExchange(&g_ttsSpeakingNow, 0);
                EnterCriticalSection(&g_ttsLock);
                g_ttsCaptionText[0] = '\0';
                g_ttsCaptionExpireTick = 0;
                LeaveCriticalSection(&g_ttsLock);
                TtsNotifyCaptionChanged();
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
                TtsDuckState duckSt;
                int playedExtern = 0;

                if (rate < -10) rate = -10;
                if (rate > 10)  rate = 10;
                if (pitch < -5) pitch = -5;
                if (pitch > 5)  pitch = 5;
                if (vol < 0)    vol = 0;
                if (vol > 100)  vol = 100;

                EnterCriticalSection(&g_ttsLock);
                strncpy_s(g_ttsCaptionText, sizeof(g_ttsCaptionText), item.text, _TRUNCATE);
                g_ttsCaptionIsAlert = item.isAlert;
                g_ttsCaptionExpireTick = GetTickCount64() + 30000ULL;
                LeaveCriticalSection(&g_ttsLock);
                InterlockedExchange(&g_ttsSpeakWordPos, 0);
                InterlockedExchange(&g_ttsSpeakingNow, 1);
                TtsNotifyCaptionChanged();

                ZeroMemory(&duckSt, sizeof(duckSt));
                if (ducking)
                    TtsDuckBegin(&duckSt, 0.40f);

                if (tacBeeps && item.isAlert)
                    TtsPlayTacticalBeep(1, vol);

                /* Attempt Neural HTTP or Local Piper CLI if configured, with PCM LRU cache */
                if (engineMode == TTS_ENGINE_HTTP || engineMode == TTS_ENGINE_PIPER)
                {
                    const char *vKey = (engineMode == TTS_ENGINE_HTTP) ? localNeuralVoice : localPiperModel;
                    const TtsPcmCacheSlot *cached = TtsPcmCacheFind(engineMode, vKey, item.text);
                    if (cached)
                    {
                        playedExtern = TtsPlayPcm16(cached->samples, cached->numSamples,
                                                    cached->sampleRate, cached->channels,
                                                    radioFx, vol, 1);
                    }
                    else
                    {
                        short *pcm = NULL;
                        size_t nSamp = 0;
                        DWORD sr = 0;
                        WORD ch = 0;
                        int synthOk = 0;

                        if (engineMode == TTS_ENGINE_HTTP)
                            synthOk = TtsSynthNeuralHttp(localUrl, localModel, localNeuralVoice,
                                                         localApiKey, rate, item.text,
                                                         &pcm, &nSamp, &sr, &ch);
                        else
                            synthOk = TtsSynthPiperCli(localPiperExe, localPiperModel, item.text,
                                                       &pcm, &nSamp, &sr, &ch);

                        if (synthOk && pcm && nSamp > 0)
                        {
                            TtsPcmCacheStore(engineMode, vKey, item.text, pcm, nSamp, sr, ch);
                            playedExtern = TtsPlayPcm16(pcm, nSamp, sr, ch, radioFx, vol, 1);
                            free(pcm);
                        }
                        else
                        {
                            TtsCommsAppend("FALLBACK", "Neural/Piper engine unavailable - instant fallback to Native SAPI 5.");
                        }
                    }
                }

                /* Default Engine #0 (Native SAPI 5 / OneCore) - also guaranteed automatic fallback */
                if (!playedExtern)
                {
                    char xmlBuf[1536];
                    WCHAR wbuf[1536];

                    if (strcmp(lastVoiceName, localVoice) != 0)
                    {
                        TtsAplicarVozNoObjeto(pVoice, localVoice);
                        strncpy_s(lastVoiceName, sizeof(lastVoiceName), localVoice, _TRUNCATE);
                    }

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
                            SPVOICESTATUS vst;
                            int wake = 0;
                            if (SUCCEEDED(pVoice->lpVtbl->GetStatus(pVoice, &vst, NULL)))
                                InterlockedExchange(&g_ttsSpeakWordPos, (LONG)vst.ulInputWordPos);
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

                if (tacBeeps && !TtsShouldAbortAudio())
                    TtsPlayTacticalBeep(0, vol);

                if (duckSt.count > 0)
                    TtsDuckEnd(&duckSt);

                InterlockedExchange(&g_ttsSpeakingNow, 0);
                EnterCriticalSection(&g_ttsLock);
                if (g_ttsCaptionText[0])
                    g_ttsCaptionExpireTick = GetTickCount64() + 4500ULL;
                LeaveCriticalSection(&g_ttsLock);
                TtsNotifyCaptionChanged();
            }
        }

        pVoice->lpVtbl->Speak(pVoice, L"", SPF_ASYNC | SPF_PURGEBEFORESPEAK, NULL);
        pVoice->lpVtbl->Release(pVoice);
    }

    TtsPcmCacheFreeAll();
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
    if (g_ttsPttThread)
    {
        InterlockedExchange(&g_ttsPttCancel, 1);
        WaitForSingleObject(g_ttsPttThread, 1200);
        CloseHandle(g_ttsPttThread);
        g_ttsPttThread = NULL;
    }
    InterlockedExchange(&g_ttsPttListening, 0);
    InterlockedExchange(&g_ttsPttSoundActive, 0);
    InterlockedExchange(&g_ttsSpeakingNow, 0);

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
    TtsCommsAppend("EXOCET", texto);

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
    WVZ("PttAtivo", g_voiceConfig.pttAtivo);
    WVZ("HudCaptions", g_voiceConfig.hudCaptions);
    WVZ("EngineMode", g_voiceConfig.engineMode);
    WVZ("RadioFx", g_voiceConfig.radioFx);
    WVZ("TacticalBeeps", g_voiceConfig.tacticalBeeps);
    WVZ("AudioDucking", g_voiceConfig.audioDucking);
    WVZ("Velocidade", g_voiceConfig.velocidade);
    WVZ("Tom", g_voiceConfig.tom);
    WVZ("Volume", g_voiceConfig.volume);
    WVZ("ResumoIntervaloS", g_voiceConfig.resumoIntervaloS);
    WVZ("UserNameAsked", g_voiceConfig.userNameAsked);
    WritePrivateProfileStringA("Voz", "VozNome", g_voiceConfig.vozNome, INI_FICHEIRO);
    WritePrivateProfileStringA("Voz", "UserName", g_voiceConfig.userName, INI_FICHEIRO);
    WritePrivateProfileStringA("Voz", "NeuralUrl", g_voiceConfig.neuralUrl, INI_FICHEIRO);
    WritePrivateProfileStringA("Voz", "NeuralModel", g_voiceConfig.neuralModel, INI_FICHEIRO);
    WritePrivateProfileStringA("Voz", "NeuralVoice", g_voiceConfig.neuralVoice, INI_FICHEIRO);
    WritePrivateProfileStringA("Voz", "PiperExe", g_voiceConfig.piperExePath, INI_FICHEIRO);
    WritePrivateProfileStringA("Voz", "PiperModel", g_voiceConfig.piperModelPath, INI_FICHEIRO);
    {
        char hexKey[1024] = "";
        if (g_voiceConfig.neuralApiKey[0])
            TtsDpapiProtectToHex(g_voiceConfig.neuralApiKey, hexKey, sizeof(hexKey));
        WritePrivateProfileStringA("Voz", "NeuralApiKeyEnc", hexKey, INI_FICHEIRO);
    }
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
    WSTR_U(L"EXOCET - Welcome");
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
        "EXOCET tactical telemetry is online and standing by.",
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
    GetPrivateProfileStringA("Voz", "PttAtivo", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.pttAtivo = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "HudCaptions", "1", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.hudCaptions = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "EngineMode", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.engineMode = atoi(val);
    if (g_voiceConfig.engineMode < 0 || g_voiceConfig.engineMode > TTS_ENGINE_PIPER)
        g_voiceConfig.engineMode = TTS_ENGINE_SAPI;
    GetPrivateProfileStringA("Voz", "RadioFx", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.radioFx = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "TacticalBeeps", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.tacticalBeeps = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "AudioDucking", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.audioDucking = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "NeuralUrl", "http://127.0.0.1:8880/v1/audio/speech",
                             g_voiceConfig.neuralUrl, sizeof(g_voiceConfig.neuralUrl), INI_FICHEIRO);
    GetPrivateProfileStringA("Voz", "NeuralModel", "kokoro",
                             g_voiceConfig.neuralModel, sizeof(g_voiceConfig.neuralModel), INI_FICHEIRO);
    GetPrivateProfileStringA("Voz", "NeuralVoice", "am_michael",
                             g_voiceConfig.neuralVoice, sizeof(g_voiceConfig.neuralVoice), INI_FICHEIRO);
    GetPrivateProfileStringA("Voz", "PiperExe", "",
                             g_voiceConfig.piperExePath, sizeof(g_voiceConfig.piperExePath), INI_FICHEIRO);
    GetPrivateProfileStringA("Voz", "PiperModel", "",
                             g_voiceConfig.piperModelPath, sizeof(g_voiceConfig.piperModelPath), INI_FICHEIRO);
    {
        char hexKey[1024] = "";
        GetPrivateProfileStringA("Voz", "NeuralApiKeyEnc", "", hexKey, sizeof(hexKey), INI_FICHEIRO);
        if (hexKey[0])
            TtsDpapiUnprotectFromHex(hexKey, g_voiceConfig.neuralApiKey, sizeof(g_voiceConfig.neuralApiKey));
        else
            g_voiceConfig.neuralApiKey[0] = '\0';
    }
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
    AppendMenuA(hMenu, MF_STRING | (TtsIsPttListening() ? MF_CHECKED : MF_UNCHECKED),
                6, "Push-to-Talk Voice Command [Ctrl+Shift+Space]");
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
    else if (cmd == 6)
    {
        if (!g_voiceConfig.pttAtivo)
        {
            g_voiceConfig.pttAtivo = 1;
            TtsGravarConfig();
        }
        TtsTriggerPtt();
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
        "Services", "Battery", "Fans", "System", "Topology"};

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
#define IDC_VOZ_CHK_PTT       7217
#define IDC_VOZ_CHK_CAPTIONS  7218
#define IDC_VOZ_COMBO_ENGINE  7221
#define IDC_VOZ_CHK_RADIOFX   7222
#define IDC_VOZ_CHK_BEEPS     7223
#define IDC_VOZ_CHK_DUCK      7224
#define IDC_VOZ_BTN_NEURAL    7225

#define IDC_NEU_EDIT_URL      7230
#define IDC_NEU_EDIT_MODEL    7231
#define IDC_NEU_EDIT_VOICE    7232
#define IDC_NEU_EDIT_KEY      7233
#define IDC_NEU_EDIT_PIPEREXE 7234
#define IDC_NEU_EDIT_PIPERMDL 7235

static INT_PTR CALLBACK DialogoConfigNeuralProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg)
    {
    case WM_INITDIALOG:
        UiApplyWindowFrame(hDlg);
        SetDlgItemTextA(hDlg, IDC_NEU_EDIT_URL, g_voiceConfig.neuralUrl);
        SetDlgItemTextA(hDlg, IDC_NEU_EDIT_MODEL, g_voiceConfig.neuralModel);
        SetDlgItemTextA(hDlg, IDC_NEU_EDIT_VOICE, g_voiceConfig.neuralVoice);
        SetDlgItemTextA(hDlg, IDC_NEU_EDIT_KEY, g_voiceConfig.neuralApiKey);
        SetDlgItemTextA(hDlg, IDC_NEU_EDIT_PIPEREXE, g_voiceConfig.piperExePath);
        SetDlgItemTextA(hDlg, IDC_NEU_EDIT_PIPERMDL, g_voiceConfig.piperModelPath);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK)
        {
            GetDlgItemTextA(hDlg, IDC_NEU_EDIT_URL, g_voiceConfig.neuralUrl, (int)sizeof(g_voiceConfig.neuralUrl));
            GetDlgItemTextA(hDlg, IDC_NEU_EDIT_MODEL, g_voiceConfig.neuralModel, (int)sizeof(g_voiceConfig.neuralModel));
            GetDlgItemTextA(hDlg, IDC_NEU_EDIT_VOICE, g_voiceConfig.neuralVoice, (int)sizeof(g_voiceConfig.neuralVoice));
            GetDlgItemTextA(hDlg, IDC_NEU_EDIT_KEY, g_voiceConfig.neuralApiKey, (int)sizeof(g_voiceConfig.neuralApiKey));
            GetDlgItemTextA(hDlg, IDC_NEU_EDIT_PIPEREXE, g_voiceConfig.piperExePath, (int)sizeof(g_voiceConfig.piperExePath));
            GetDlgItemTextA(hDlg, IDC_NEU_EDIT_PIPERMDL, g_voiceConfig.piperModelPath, (int)sizeof(g_voiceConfig.piperModelPath));
            TtsTrimString(g_voiceConfig.neuralUrl);
            TtsTrimString(g_voiceConfig.neuralModel);
            TtsTrimString(g_voiceConfig.neuralVoice);
            TtsTrimString(g_voiceConfig.neuralApiKey);
            TtsTrimString(g_voiceConfig.piperExePath);
            TtsTrimString(g_voiceConfig.piperModelPath);
            TtsGravarConfig();
            EndDialog(hDlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL)
        {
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

static void MostrarDialogoConfigNeural(HWND hwndPai)
{
    static WORD b[1536];
    WORD *p = b;
#define WSTR_N(s) do { const wchar_t *q = (s); while (*q) *p++ = (WORD)*q++; *p++ = 0; } while (0)
#define AL_N()    do { if (((ULONG_PTR)p) & 2) p++; } while (0)
#define CTRL_N(st, ex, xx, yy, ww, hh, iid, cls, txt) \
    do { AL_N(); DLGITEMTEMPLATE *it = (DLGITEMTEMPLATE *)p; \
         it->style = (st); it->dwExtendedStyle = (ex); \
         it->x = (xx); it->y = (yy); it->cx = (ww); it->cy = (hh); it->id = (iid); \
         p += sizeof(DLGITEMTEMPLATE) / sizeof(WORD); \
         *p++ = 0xFFFF; *p++ = (cls); WSTR_N(txt); *p++ = 0; } while (0)

    DLGTEMPLATE *d = (DLGTEMPLATE *)p;
    d->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
    d->dwExtendedStyle = 0;
    d->cdit = 15;
    d->x = 0; d->y = 0; d->cx = 290; d->cy = 186;
    p += sizeof(DLGTEMPLATE) / sizeof(WORD);
    *p++ = 0; *p++ = 0;
    WSTR_N(L"Neural HTTP / Local Piper Setup (Auto-Fallback to SAPI 5)");
    *p++ = 9;
    WSTR_N(L"Segoe UI");

    CTRL_N(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 10, 266, 12, -1, 0x0082, L"Neural HTTP Endpoint (Kokoro / OpenedAI / OpenAI):");
    CTRL_N(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 12, 23, 266, 14, IDC_NEU_EDIT_URL, 0x0081, L"");

    CTRL_N(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 43, 128, 12, -1, 0x0082, L"Model (e.g. kokoro / tts-1):");
    CTRL_N(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 12, 56, 128, 14, IDC_NEU_EDIT_MODEL, 0x0081, L"");

    CTRL_N(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 150, 43, 128, 12, -1, 0x0082, L"Voice (e.g. am_michael / onyx):");
    CTRL_N(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 150, 56, 128, 14, IDC_NEU_EDIT_VOICE, 0x0081, L"");

    CTRL_N(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 76, 266, 12, -1, 0x0082, L"API Key (optional, encrypted with Windows DPAPI):");
    CTRL_N(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL | ES_PASSWORD, 0, 12, 89, 266, 14, IDC_NEU_EDIT_KEY, 0x0081, L"");

    CTRL_N(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 109, 266, 12, -1, 0x0082, L"Local Piper CLI Executable (piper.exe):");
    CTRL_N(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 12, 122, 266, 14, IDC_NEU_EDIT_PIPEREXE, 0x0081, L"");

    CTRL_N(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 141, 266, 12, -1, 0x0082, L"Local Piper Voice Model (.onnx):");
    CTRL_N(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 12, 154, 266, 14, IDC_NEU_EDIT_PIPERMDL, 0x0081, L"");

    CTRL_N(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 171, 150, 10, -1, 0x0082, L"If unreachable, SAPI 5 speaks instantly.");
    CTRL_N(WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 0, 166, 168, 54, 15, IDOK, 0x0080, L"Save");
    CTRL_N(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 224, 168, 54, 15, IDCANCEL, 0x0080, L"Cancel");

    DialogBoxIndirectA(GetModuleHandle(NULL), (LPDLGTEMPLATE)b, hwndPai, DialogoConfigNeuralProc);
#undef WSTR_N
#undef AL_N
#undef CTRL_N
}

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
        CheckDlgButton(hDlg, IDC_VOZ_CHK_PTT, g_voiceConfig.pttAtivo ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_CAPTIONS, g_voiceConfig.hudCaptions ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_RADIOFX, g_voiceConfig.radioFx ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_BEEPS, g_voiceConfig.tacticalBeeps ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_DUCK, g_voiceConfig.audioDucking ? BST_CHECKED : BST_UNCHECKED);
        {
            HWND hEng = GetDlgItem(hDlg, IDC_VOZ_COMBO_ENGINE);
            if (hEng)
            {
                SendMessageA(hEng, CB_ADDSTRING, 0, (LPARAM)"Native SAPI 5 / OneCore (Offline Default)");
                SendMessageA(hEng, CB_ADDSTRING, 0, (LPARAM)"Neural HTTP (Kokoro / OpenAI + Fallback)");
                SendMessageA(hEng, CB_ADDSTRING, 0, (LPARAM)"Local Piper CLI (Offline + Fallback)");
                SendMessageA(hEng, CB_SETCURSEL, (WPARAM)g_voiceConfig.engineMode, 0);
            }
        }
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
        case IDC_VOZ_BTN_NEURAL:
            MostrarDialogoConfigNeural(hDlg);
            return TRUE;
        case IDC_VOZ_BTN_TEST:
        {
            char buf[64];
            HWND hComboVoz = GetDlgItem(hDlg, IDC_VOZ_COMBO_VOZ);
            HWND hEng = GetDlgItem(hDlg, IDC_VOZ_COMBO_ENGINE);
            int selVoz = hComboVoz ? (int)SendMessageA(hComboVoz, CB_GETCURSEL, 0, 0) : 0;
            int selEng = hEng ? (int)SendMessageA(hEng, CB_GETCURSEL, 0, 0) : 0;
            if (selEng >= 0 && selEng <= TTS_ENGINE_PIPER)
                g_voiceConfig.engineMode = selEng;
            g_voiceConfig.radioFx = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_RADIOFX) == BST_CHECKED);
            g_voiceConfig.tacticalBeeps = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_BEEPS) == BST_CHECKED);
            g_voiceConfig.audioDucking = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_DUCK) == BST_CHECKED);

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
            g_voiceConfig.pttAtivo = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_PTT) == BST_CHECKED);
            g_voiceConfig.hudCaptions = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_CAPTIONS) == BST_CHECKED);
            g_voiceConfig.radioFx = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_RADIOFX) == BST_CHECKED);
            g_voiceConfig.tacticalBeeps = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_BEEPS) == BST_CHECKED);
            g_voiceConfig.audioDucking = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_DUCK) == BST_CHECKED);
            {
                HWND hEng = GetDlgItem(hDlg, IDC_VOZ_COMBO_ENGINE);
                int selEng = hEng ? (int)SendMessageA(hEng, CB_GETCURSEL, 0, 0) : 0;
                if (selEng >= 0 && selEng <= TTS_ENGINE_PIPER)
                    g_voiceConfig.engineMode = selEng;
            }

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
            TtsNotifyCaptionChanged();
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
    d->cdit = 32;
    d->x = 0;
    d->y = 0;
    d->cx = 276;
    d->cy = 418;
    p += sizeof(DLGTEMPLATE) / sizeof(WORD);
    *p++ = 0;
    *p++ = 0;
    WSTR_V(L"Voice Synthesis Settings (SAPI 5 + Neural / Piper)");
    *p++ = 9;
    WSTR_V(L"Segoe UI");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 10, 252, 12, IDC_VOZ_CHK_ATIVO, 0x0080, L"Enable voice synthesis");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 25, 252, 12, IDC_VOZ_CHK_ALERTAS, 0x0080, L"Speak alerts & recovery (CPU / RAM / Disk / Temp)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 40, 252, 12, IDC_VOZ_CHK_EVENTOS, 0x0080, L"Announce power, Wi-Fi, USB drives, services & LAN");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 55, 252, 12, IDC_VOZ_CHK_PROCS, 0x0080, L"Announce process started / stopped / restarted");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 70, 252, 12, IDC_VOZ_CHK_CONNS, 0x0080, L"Announce connection alerts (risk ports & new apps)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 24, 85, 240, 12, IDC_VOZ_CHK_CONNS_ALL, 0x0080, L"Also announce all new external connections (verbose)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 100, 252, 12, IDC_VOZ_CHK_SEARCH, 0x0080, L"Announce manual search results");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 115, 252, 12, IDC_VOZ_CHK_ABAS, 0x0080, L"Announce tab changes");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 130, 252, 12, IDC_VOZ_CHK_QUIET, 0x0080, L"Pause chatter in fullscreen / gaming mode");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 145, 252, 12, IDC_VOZ_CHK_PTT, 0x0080, L"Enable Push-to-Talk voice commands [Ctrl+Shift+Space]");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 160, 252, 12, IDC_VOZ_CHK_CAPTIONS, 0x0080, L"Show live voice captions on HUD Overlay");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 175, 252, 12, IDC_VOZ_CHK_RADIOFX, 0x0080, L"Tactical radio audio DSP filter (320-3200 Hz bandpass)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 190, 252, 12, IDC_VOZ_CHK_BEEPS, 0x0080, L"Synthesized tactical alert & roger beeps");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 205, 252, 12, IDC_VOZ_CHK_DUCK, 0x0080, L"Smart WASAPI audio ducking (lower other apps)");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 224, 86, 12, -1, 0x0082, L"Speech Engine:");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 102, 222, 162, 90, IDC_VOZ_COMBO_ENGINE, 0x0085, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 246, 86, 12, -1, 0x0082, L"Username:");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 102, 244, 162, 14, IDC_VOZ_EDIT_USER, 0x0081, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 267, 86, 12, -1, 0x0082, L"SAPI Voice (Fallback):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 102, 265, 162, 110, IDC_VOZ_COMBO_VOZ, 0x0085, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 290, 140, 12, -1, 0x0082, L"Speed / Rate (-5 to 5):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 164, 288, 55, 13, IDC_VOZ_EDIT_RATE, 0x0081, L"1");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 309, 140, 12, -1, 0x0082, L"Pitch (-5 to 5):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 164, 307, 55, 13, IDC_VOZ_EDIT_PITCH, 0x0081, L"0");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 328, 140, 12, -1, 0x0082, L"Volume (0 to 100):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 164, 326, 55, 13, IDC_VOZ_EDIT_VOL, 0x0081, L"85");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 347, 140, 12, -1, 0x0082, L"Summary interval (s, 0=off):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 164, 345, 55, 13, IDC_VOZ_EDIT_INT, 0x0081, L"60");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 12, 369, 112, 16, IDC_VOZ_BTN_NEURAL, 0x0080, L"Neural / Piper Setup...");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 12, 392, 74, 16, IDC_VOZ_BTN_TEST, 0x0080, L"Test Greeting");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 0, 152, 392, 54, 16, IDOK, 0x0080, L"Save");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 210, 392, 54, 16, IDCANCEL, 0x0080, L"Cancel");

    DialogBoxIndirectA(GetModuleHandle(NULL), (LPDLGTEMPLATE)b, hwndPai, DialogoConfigVozProc);
#undef WSTR_V
#undef AL_V
#undef CTRL_V
}

/* ========================================================================= */
/* Phase 3: Native SAPI 5 Push-to-Talk, HUD Captions & Comms Console 2.0     */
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
#define IDC_COMMS_PTT       7269

static HWND g_hCommsLog = NULL;
static HWND g_hCommsInput = NULL;
static HWND g_hCommsBtn[8] = {NULL};
static unsigned long g_commsDisplayedRev = 0;
static UiBackBuffer g_ttsWaveBB = {0};
static int g_ttsWaveTick = 0;
static double g_ttsWaveBars[32] = {0};
static int g_ttsWaveFastTimer = 0;

int TtsIsPttListening(void)
{
    return InterlockedCompareExchange(&g_ttsPttListening, 0, 0) != 0 ? 1 : 0;
}

int TtsGetHudCaption(char *outBuf, size_t outSize, int *isListeningOut, int *isAlertOut)
{
    int listening = TtsIsPttListening();
    int speaking = (InterlockedCompareExchange(&g_ttsSpeakingNow, 0, 0) != 0);
    ULONGLONG now = GetTickCount64();

    if (outBuf && outSize > 0)
        outBuf[0] = '\0';
    if (isListeningOut)
        *isListeningOut = listening;
    if (isAlertOut)
        *isAlertOut = 0;

    if (!g_voiceConfig.hudCaptions)
        return 0;

    if (listening)
    {
        if (outBuf && outSize > 0)
        {
            int snd = (InterlockedCompareExchange(&g_ttsPttSoundActive, 0, 0) != 0);
            strncpy_s(outBuf, outSize,
                      snd ? "Listening... voice detected (speak command)"
                          : "Listening... speak a command (sitrep, cpu, ram, threats, trim, stand down)",
                      _TRUNCATE);
        }
        return 1;
    }

    if (!g_ttsLockReady)
        return 0;

    EnterCriticalSection(&g_ttsLock);
    if (g_ttsCaptionText[0] && (speaking || now < g_ttsCaptionExpireTick))
    {
        if (outBuf && outSize > 0)
            strncpy_s(outBuf, outSize, g_ttsCaptionText, _TRUNCATE);
        if (isAlertOut)
            *isAlertOut = g_ttsCaptionIsAlert;
        LeaveCriticalSection(&g_ttsLock);
        return 1;
    }
    LeaveCriticalSection(&g_ttsLock);
    return 0;
}

int TtsHasActiveHudCaption(void)
{
    return TtsGetHudCaption(NULL, 0, NULL, NULL);
}

static void TtsCommsRefreshLog(void);
static void TtsCommsExecuteDirective(const char *rawCmd);

/* Native Windows SAPI 5 In-Process Push-to-Talk worker thread (zero external deps).
 * Opens microphone ONLY during the short 6-second PTT window and releases COM immediately. */
static DWORD WINAPI TtsPttListenThread(LPVOID arg)
{
    static const wchar_t *kPttPhrases[] = {
        L"sitrep", L"status", L"status report", L"report",
        L"threats", L"threat check", L"security", L"perimeter",
        L"culprits", L"top culprits", L"top processes",
        L"trim", L"trim ram", L"clean memory", L"free ram",
        L"stand down", L"radio silence", L"silence", L"quiet",
        L"resume", L"unmute",
        L"radio check", L"check",
        L"cpu", L"processor",
        L"ram", L"memory",
        L"temperature", L"thermals",
        L"gpu", L"fps", L"graphics",
        L"network", L"ping", L"wifi",
        L"battery", L"power",
        L"help"
    };
    HRESULT hrCo;
    ISpRecognizer *pRecog = NULL;
    ISpAudio *pAudio = NULL;
    ISpRecoContext *pCtx = NULL;
    ISpRecoGrammar *pGram = NULL;
    SPSTATEHANDLE hRule = NULL;
    HANDLE hNotify = NULL;
    int status = 3; /* default: error/unavailable */
    char recognized[160] = "";
    (void)arg;

    hrCo = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(CoCreateInstance(&LOCAL_CLSID_SpInprocRecognizer, NULL, CLSCTX_ALL,
                                   &LOCAL_IID_ISpRecognizer, (void **)&pRecog)) && pRecog)
    {
        if (SUCCEEDED(CoCreateInstance(&LOCAL_CLSID_SpMMAudioIn, NULL, CLSCTX_ALL,
                                       &LOCAL_IID_ISpAudio, (void **)&pAudio)) && pAudio)
        {
            if (SUCCEEDED(pRecog->lpVtbl->SetInput(pRecog, (IUnknown *)pAudio, TRUE)) &&
                SUCCEEDED(pRecog->lpVtbl->CreateRecoContext(pRecog, &pCtx)) && pCtx)
            {
                if (SUCCEEDED(pCtx->lpVtbl->SetNotifyWin32Event(pCtx)) &&
                    SUCCEEDED(pCtx->lpVtbl->SetInterest(
                        pCtx,
                        SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_SOUND_START) | SPFEI(SPEI_SOUND_END),
                        SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_SOUND_START) | SPFEI(SPEI_SOUND_END))) &&
                    SUCCEEDED(pCtx->lpVtbl->CreateGrammar(pCtx, 1ULL, &pGram)) && pGram)
                {
                    if (SUCCEEDED(pGram->lpVtbl->GetRule(pGram, L"ExocetCmd", 1,
                                                         SPRAF_TopLevel | SPRAF_Active, TRUE, &hRule)) && hRule)
                    {
                        size_t i;
                        for (i = 0; i < sizeof(kPttPhrases) / sizeof(kPttPhrases[0]); i++)
                        {
                            pGram->lpVtbl->AddWordTransition(pGram, hRule, NULL, kPttPhrases[i],
                                                             L" ", SPWT_LEXICAL, 1.0f, NULL);
                        }
                        if (SUCCEEDED(pGram->lpVtbl->Commit(pGram, 0)) &&
                            SUCCEEDED(pGram->lpVtbl->SetRuleState(pGram, NULL, NULL, SPRS_ACTIVE)))
                        {
                            ULONGLONG startTick = GetTickCount64();
                            hNotify = pCtx->lpVtbl->GetNotifyEventHandle(pCtx);
                            status = 2; /* timeout unless recognized */

                            while ((GetTickCount64() - startTick) < 6000ULL)
                            {
                                SPEVENT ev;
                                ULONG fetched = 0;
                                if (InterlockedCompareExchange(&g_ttsPttCancel, 0, 0) ||
                                    InterlockedCompareExchange(&g_ttsStop, 0, 0))
                                {
                                    status = 0;
                                    break;
                                }
                                if (hNotify)
                                    WaitForSingleObject(hNotify, 80);
                                else
                                    Sleep(80);

                                ZeroMemory(&ev, sizeof(ev));
                                while (pCtx->lpVtbl->GetEvents(pCtx, 1, &ev, &fetched) == S_OK && fetched == 1)
                                {
                                    if (ev.eEventId == SPEI_SOUND_START)
                                    {
                                        InterlockedExchange(&g_ttsPttSoundActive, 1);
                                        TtsNotifyCaptionChanged();
                                    }
                                    else if (ev.eEventId == SPEI_SOUND_END)
                                    {
                                        InterlockedExchange(&g_ttsPttSoundActive, 0);
                                    }
                                    else if (ev.eEventId == SPEI_RECOGNITION && ev.lParam != 0)
                                    {
                                        ISpRecoResult *pRes = (ISpRecoResult *)(ULONG_PTR)ev.lParam;
                                        LPWSTR wText = NULL;
                                        if (SUCCEEDED(pRes->lpVtbl->GetText(pRes, SP_GETWHOLEPHRASE,
                                                                            SP_GETWHOLEPHRASE, TRUE,
                                                                            &wText, NULL)) && wText)
                                        {
                                            WideCharToMultiByte(CP_ACP, 0, wText, -1,
                                                                recognized, (int)sizeof(recognized), NULL, NULL);
                                            CoTaskMemFree(wText);
                                            TtsTrimString(recognized);
                                            if (recognized[0])
                                                status = 1;
                                        }
                                        pRes->lpVtbl->Release(pRes);
                                    }
                                    else if (ev.elParamType == SPET_LPARAM_IS_OBJECT && ev.lParam != 0)
                                    {
                                        IUnknown *pUnk = (IUnknown *)(ULONG_PTR)ev.lParam;
                                        pUnk->lpVtbl->Release(pUnk);
                                    }
                                    else if ((ev.elParamType == SPET_LPARAM_IS_STRING ||
                                              ev.elParamType == SPET_LPARAM_IS_POINTER) && ev.lParam != 0)
                                    {
                                        CoTaskMemFree((void *)(ULONG_PTR)ev.lParam);
                                    }
                                    if (status == 1)
                                        break;
                                    ZeroMemory(&ev, sizeof(ev));
                                }
                                if (status == 1)
                                    break;
                            }
                            pGram->lpVtbl->SetRuleState(pGram, NULL, NULL, SPRS_INACTIVE);
                        }
                    }
                    pGram->lpVtbl->Release(pGram);
                }
                pCtx->lpVtbl->Release(pCtx);
            }
            pAudio->lpVtbl->Release(pAudio);
        }
        pRecog->lpVtbl->Release(pRecog);
    }

    if (SUCCEEDED(hrCo))
        CoUninitialize();

    InterlockedExchange(&g_ttsPttSoundActive, 0);
    InterlockedExchange(&g_ttsPttListening, 0);

    if (g_ttsLockReady)
    {
        EnterCriticalSection(&g_ttsLock);
        strncpy_s(g_ttsPttResultText, sizeof(g_ttsPttResultText), recognized, _TRUNCATE);
        g_ttsPttResultStatus = status;
        LeaveCriticalSection(&g_ttsLock);
    }

    if (hMainWindow && IsWindow(hMainWindow))
    {
        PostMessageA(hMainWindow, WM_TTS_PTT_RESULT, 0, 0);
        PostMessageA(hMainWindow, WM_TTS_CAPTION_CHANGED, 0, 0);
    }
    return 0;
}

void TtsTriggerPtt(void)
{
    if (!g_ttsLockReady)
        TtsIniciar();

    /* Toggle off if already listening */
    if (InterlockedCompareExchange(&g_ttsPttListening, 0, 0) != 0)
    {
        InterlockedExchange(&g_ttsPttCancel, 1);
        return;
    }

    /* Safety-by-Default: hotkey requires explicit opt-in in Voice Settings */
    if (!g_voiceConfig.pttAtivo)
    {
        if (g_hTtsCommsWnd && IsWindow(g_hTtsCommsWnd))
        {
            TtsCommsAppend("COMMS", "Push-to-Talk is disabled. Enable it in Voice Settings or click PTT Listen.");
            TtsCommsRefreshLog();
        }
        return;
    }

    if (g_ttsPttThread)
    {
        WaitForSingleObject(g_ttsPttThread, 200);
        CloseHandle(g_ttsPttThread);
        g_ttsPttThread = NULL;
    }

    /* Pause ongoing speech so microphone does not pick up EXOCET's own voice */
    TtsSilenciar();

    InterlockedExchange(&g_ttsPttCancel, 0);
    InterlockedExchange(&g_ttsPttSoundActive, 0);
    InterlockedExchange(&g_ttsPttListening, 1);

    TtsCommsAppend("PTT", "Microphone live (6s) - speak a directive (sitrep, cpu, ram, threats, trim, stand down)...");
    if (g_hTtsCommsWnd && IsWindow(g_hTtsCommsWnd))
    {
        TtsCommsRefreshLog();
        InvalidateRect(g_hTtsCommsWnd, NULL, FALSE);
    }
    TtsNotifyCaptionChanged();

    g_ttsPttThread = CreateThread(NULL, 0, TtsPttListenThread, NULL, 0, NULL);
    if (!g_ttsPttThread)
    {
        InterlockedExchange(&g_ttsPttListening, 0);
        TtsNotifyCaptionChanged();
    }
}

void TtsOnPttResult(void)
{
    char cmd[160] = "";
    int st = 0;

    if (g_ttsPttThread)
    {
        WaitForSingleObject(g_ttsPttThread, 300);
        CloseHandle(g_ttsPttThread);
        g_ttsPttThread = NULL;
    }

    if (g_ttsLockReady)
    {
        EnterCriticalSection(&g_ttsLock);
        strncpy_s(cmd, sizeof(cmd), g_ttsPttResultText, _TRUNCATE);
        st = g_ttsPttResultStatus;
        g_ttsPttResultText[0] = '\0';
        g_ttsPttResultStatus = 0;
        LeaveCriticalSection(&g_ttsLock);
    }

    if (st == 1 && cmd[0])
    {
        char note[200];
        snprintf(note, sizeof(note), "Voice command recognized: \"%s\"", cmd);
        TtsCommsAppend("PTT", note);
        TtsCommsExecuteDirective(cmd);
    }
    else if (st == 2)
    {
        TtsCommsAppend("PTT", "No voice command detected (timed out).");
    }
    else if (st == 3)
    {
        TtsCommsAppend("PTT", "Speech recognition unavailable (check Windows Speech / microphone).");
    }

    if (g_hTtsCommsWnd && IsWindow(g_hTtsCommsWnd))
    {
        TtsCommsRefreshLog();
        InvalidateRect(g_hTtsCommsWnd, NULL, FALSE);
    }
    TtsNotifyCaptionChanged();
}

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
                 "[COMMS] EXOCET Tactical Voice Officer standing by.\r\n"
                 "[COMMS] Type a directive below, click [PTT Listen], or press Ctrl+Shift+Space (when enabled in Voice Settings).\r\n");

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
    else if (strstr(low, "trim") || strstr(low, "limpar ram") || strstr(low, "free ram") || strstr(low, "clean memory"))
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
    else if (strstr(low, "fps") || strstr(low, "gpu") || strstr(low, "gam") || strstr(low, "jogo") || strstr(low, "graph"))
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

static void TtsCommsDrawWaveform(HDC hdc, RECT card)
{
    int speaking = (InterlockedCompareExchange(&g_ttsSpeakingNow, 0, 0) != 0);
    int listening = TtsIsPttListening();
    int sndActive = (InterlockedCompareExchange(&g_ttsPttSoundActive, 0, 0) != 0);
    int silent = TtsIsRadioSilent();
    LONG wordPos = InterlockedCompareExchange(&g_ttsSpeakWordPos, 0, 0);
    COLORREF barCol = listening ? g_ui.okText : (speaking ? g_ui.accent : (silent ? g_ui.warnText : g_ui.textMuted));
    const char *stateLabel = listening ? (sndActive ? "MIC LIVE [VOICE]" : "MIC LIVE [LISTEN]")
                                       : (speaking ? "TRANSMITTING"
                                                   : (silent ? "RADIO SILENCE" : "STANDBY"));
    char cap[256] = "";
    int capAlert = 0, capListen = 0;
    int i;
    int barsX = card.left + 148;
    int barsW = (card.right - 14) - barsX;
    int midY = (card.top + card.bottom) / 2;
    int maxHalfH = (card.bottom - card.top) / 2 - 7;

    if (maxHalfH < 6)
        maxHalfH = 6;

    UiDrawRoundedRect(hdc, card, 8, g_ui.bgCard, listening ? g_ui.okText : (speaking ? g_ui.accent : g_ui.border), 1);

    /* Left status pill + state dot */
    {
        RECT pill = {card.left + 10, card.top + 11, card.left + 138, card.top + 35};
        HBRUSH db = CreateSolidBrush(barCol);
        HBRUSH ob = (HBRUSH)SelectObject(hdc, db);
        HPEN op = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
        UiDrawRoundedRect(hdc, pill, 6, UiBlendColor(barCol, g_ui.bgCard, 36), barCol, 1);
        Ellipse(hdc, pill.left + 8, pill.top + 8, pill.left + 16, pill.top + 16);
        SelectObject(hdc, op);
        SelectObject(hdc, ob);
        DeleteObject(db);

        pill.left += 20;
        SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(hdc, barCol);
        DrawTextA(hdc, stateLabel, -1, &pill, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }

    /* Animated 32-bar symmetric spectrum / waveform */
    if (barsW > 80)
    {
        int nBars = 32;
        int step = barsW / nBars;
        int barW = step - 3;
        if (barW < 2) barW = 2;

        /* Subtle center baseline */
        {
            HPEN bp = CreatePen(PS_SOLID, 1, UiBlendColor(barCol, g_ui.bgCard, 55));
            HPEN obp = (HPEN)SelectObject(hdc, bp);
            MoveToEx(hdc, barsX, midY, NULL);
            LineTo(hdc, barsX + nBars * step, midY);
            SelectObject(hdc, obp);
            DeleteObject(bp);
        }

        for (i = 0; i < nBars; i++)
        {
            double env = 1.0 - fabs(((double)i - 15.5) / 16.5);
            double target = 0.08;
            if (listening)
            {
                double phase = (double)g_ttsWaveTick * 0.42 + (double)i * 0.55;
                double base = sndActive ? 0.85 : 0.40;
                target = base * env * (0.45 + 0.55 * fabs(sin(phase) * cos(phase * 0.47)));
            }
            else if (speaking)
            {
                double phase = (double)g_ttsWaveTick * 0.52 + (double)wordPos * 0.31 + (double)i * 0.62;
                target = 0.92 * env * (0.30 + 0.70 * fabs(sin(phase) * sin(phase * 0.37 + 1.1)));
            }
            else
            {
                double phase = (double)g_ttsWaveTick * 0.14 + (double)i * 0.32;
                target = 0.08 + 0.07 * env * (0.5 + 0.5 * sin(phase));
            }

            g_ttsWaveBars[i] = g_ttsWaveBars[i] * 0.55 + target * 0.45;
            {
                int halfH = (int)(g_ttsWaveBars[i] * (double)maxHalfH);
                if (halfH < 1) halfH = 1;
                {
                    RECT br = {barsX + i * step, midY - halfH, barsX + i * step + barW, midY + halfH + 1};
                    HBRUSH fbr = CreateSolidBrush(UiBlendColor(barCol, g_ui.bgCard, speaking || listening ? 235 : 130));
                    FillRect(hdc, &br, fbr);
                    DeleteObject(fbr);
                }
            }
        }
    }

    /* Bottom caption strip inside waveform card if space permits */
    if (TtsGetHudCaption(cap, sizeof(cap), &capListen, &capAlert) && cap[0])
    {
        RECT cr = {card.left + 12, card.bottom - 16, card.right - 12, card.bottom - 2};
        SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(hdc, capAlert ? g_ui.alertText : g_ui.textSecondary);
        DrawTextA(hdc, cap, -1, &cr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }
}

static LRESULT CALLBACK TtsCommsWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandle(NULL);
        const char *btnLabels[7] = {"PTT Listen", "Full Sitrep", "Threat Check", "Top Culprits", "Trim RAM", "Stand Down 5m", "Radio Check"};
        int btnIds[7] = {IDC_COMMS_PTT, IDC_COMMS_SITREP, IDC_COMMS_THREATS, IDC_COMMS_CULPRITS, IDC_COMMS_TRIM, IDC_COMMS_SILENCE, IDC_COMMS_RADIOCHK};
        int i;

        for (i = 0; i < 7; i++)
        {
            g_hCommsBtn[i] = CreateWindowExA(0, "BUTTON", btnLabels[i],
                                             WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                             16 + i * 100, 114, 94, 28, hwnd, (HMENU)(UINT_PTR)btnIds[i], hi, NULL);
            UiEnableHoverButton(g_hCommsBtn[i]);
        }

        g_hCommsLog = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                      WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
                                      16, 152, 696, 260, hwnd, (HMENU)(UINT_PTR)IDC_COMMS_LOG, hi, NULL);
        if (g_hCommsLog && hFontMonitor)
            SendMessageA(g_hCommsLog, WM_SETFONT, (WPARAM)hFontMonitor, TRUE);

        g_hCommsInput = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                        16, 422, 576, 28, hwnd, (HMENU)(UINT_PTR)IDC_COMMS_INPUT, hi, NULL);
        if (g_hCommsInput && g_fontBody)
            SendMessageA(g_hCommsInput, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

        g_hCommsBtn[7] = CreateWindowExA(0, "BUTTON", "Transmit",
                                         WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | BS_OWNERDRAW,
                                         600, 421, 112, 30, hwnd, (HMENU)(UINT_PTR)IDC_COMMS_SEND, hi, NULL);
        UiEnableHoverButton(g_hCommsBtn[7]);

        TtsCommsRefreshLog();
        g_ttsWaveFastTimer = 0;
        SetTimer(hwnd, 1, 300, NULL);
        SetFocus(g_hCommsInput);
        return 0;
    }
    case WM_TIMER:
    {
        int active = (InterlockedCompareExchange(&g_ttsSpeakingNow, 0, 0) != 0) || TtsIsPttListening();
        g_ttsWaveTick++;
        if (active && !g_ttsWaveFastTimer)
        {
            g_ttsWaveFastTimer = 1;
            SetTimer(hwnd, 1, 60, NULL);
        }
        else if (!active && g_ttsWaveFastTimer)
        {
            g_ttsWaveFastTimer = 0;
            SetTimer(hwnd, 1, 300, NULL);
        }
        if (g_commsDisplayedRev != g_ttsCommsRev)
            TtsCommsRefreshLog();
        {
            RECT rc, wr;
            GetClientRect(hwnd, &rc);
            SetRect(&wr, 0, 0, rc.right, 110);
            InvalidateRect(hwnd, &wr, FALSE);
        }
        return 0;
    }
    case WM_SIZE:
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (g_hCommsLog) MoveWindow(g_hCommsLog, 16, 152, rc.right - 32, rc.bottom - 206, TRUE);
        if (g_hCommsInput) MoveWindow(g_hCommsInput, 16, rc.bottom - 44, rc.right - 152, 28, TRUE);
        if (g_hCommsBtn[7]) MoveWindow(g_hCommsBtn[7], rc.right - 128, rc.bottom - 45, 112, 30, TRUE);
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
                      (dis->CtlID == IDC_COMMS_PTT && TtsIsPttListening()) ||
                      (dis->CtlID == IDC_COMMS_SILENCE && TtsIsRadioSilent());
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
        dc = UiBackBufferBegin(&g_ttsWaveBB, paint, rc.right, rc.bottom);
        if (!dc) dc = paint;

        br = CreateSolidBrush(g_ui.bgWindow);
        FillRect(dc, &rc, br);
        DeleteObject(br);
        SetBkMode(dc, TRANSPARENT);
        {
            char hdr[220];
            const char *engName = (g_voiceConfig.engineMode == TTS_ENGINE_HTTP) ? "Neural HTTP"
                                : (g_voiceConfig.engineMode == TTS_ENGINE_PIPER) ? "Piper CLI"
                                : "SAPI 5";
            RECT tr = {16, 10, rc.right - 16, 36};
            snprintf(hdr, sizeof(hdr), "EXOCET Tactical Comms  |  %s  |  Engine: %s%s%s  |  %s",
                     TtsCallsign(), engName,
                     g_voiceConfig.radioFx ? " [FX]" : "",
                     g_voiceConfig.audioDucking ? " [DUCK]" : "",
                     TtsIsPttListening() ? "PTT LISTENING"
                                         : (TtsIsRadioSilent() ? "RADIO SILENCE" : "CHANNEL OPEN"));
            SelectObject(dc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(dc, TtsIsPttListening() ? g_ui.okText : (TtsIsRadioSilent() ? g_ui.warnText : g_ui.textPrimary));
            DrawTextA(dc, hdr, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        /* Live Double-Buffered Waveform Visualizer Card */
        {
            RECT waveRc = {16, 42, rc.right - 16, 104};
            TtsCommsDrawWaveform(dc, waveRc);
        }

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
            case IDC_COMMS_SEND:
            {
                char cmd[160] = "";
                GetWindowTextA(g_hCommsInput, cmd, (int)sizeof(cmd));
                SetWindowTextA(g_hCommsInput, "");
                if (cmd[0]) TtsCommsExecuteDirective(cmd);
                SetFocus(g_hCommsInput);
                return 0;
            }
            case IDC_COMMS_PTT:
                if (!g_voiceConfig.pttAtivo)
                {
                    g_voiceConfig.pttAtivo = 1;
                    TtsGravarConfig();
                }
                TtsTriggerPtt();
                InvalidateRect(g_hCommsBtn[0], NULL, FALSE);
                return 0;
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
        UiBackBufferFree(&g_ttsWaveBB);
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
        wc.lpszClassName = "ExocetTtsCommsClass";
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
        0, "ExocetTtsCommsClass",
        "EXOCET - Tactical Comms Console",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 744, 520,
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
    UiBackBufferFree(&g_ttsWaveBB);
}
