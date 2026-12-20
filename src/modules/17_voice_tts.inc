/* 17 voice tts: native Windows SAPI 5 + OneCore English voice synthesis (async, pitch, quick selector & greeting) */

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

static const wchar_t *kTtsVoiceCategories[2] = {
    L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices",
    L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices"
};

typedef struct
{
    int ativo;
    int falarAlertas;
    int anunciarAbas;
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
    1,  /* velocidade */
    0,  /* tom (pitch) */
    85, /* volume */
    60, /* resumoIntervaloS */
    "", /* vozNome */
    "", /* userName */
    0   /* userNameAsked */
};

static CRITICAL_SECTION g_ttsLock;
static int g_ttsLockReady = 0;
static HANDLE g_ttsThread = NULL;
static HANDLE g_ttsEvent = NULL;
static volatile LONG g_ttsStop = 0;

static char g_ttsPendingText[768] = {0};
static int g_ttsPendingUrgent = 0;
static int g_ttsHasPending = 0;
static int g_ttsPendingSilence = 0;

static ULONGLONG g_ttsLastSummaryTick = 0;
static ULONGLONG g_ttsLastAlertTick = 0;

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

    /* Pass 0: match requested English voice name (if specified).
     * Pass 1: fallback to the first available English voice. */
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
            char localText[768];
            char localVoice[128];
            int urgent = 0;
            int hasText = 0;
            int doSilence = 0;
            int rate, pitch, vol;

            WaitForSingleObject(g_ttsEvent, INFINITE);
            if (InterlockedCompareExchange(&g_ttsStop, 0, 0))
                break;

            EnterCriticalSection(&g_ttsLock);
            doSilence = g_ttsPendingSilence;
            g_ttsPendingSilence = 0;
            if (g_ttsHasPending)
            {
                strncpy_s(localText, sizeof(localText), g_ttsPendingText, _TRUNCATE);
                urgent = g_ttsPendingUrgent;
                g_ttsHasPending = 0;
                hasText = 1;
            }
            strncpy_s(localVoice, sizeof(localVoice), g_voiceConfig.vozNome, _TRUNCATE);
            rate = g_voiceConfig.velocidade;
            pitch = g_voiceConfig.tom;
            vol = g_voiceConfig.volume;
            LeaveCriticalSection(&g_ttsLock);

            if (doSilence)
            {
                pVoice->lpVtbl->Speak(pVoice, L"", SPF_ASYNC | SPF_PURGEBEFORESPEAK, NULL);
                continue;
            }

            if (hasText && localText[0])
            {
                WCHAR wbuf[1024];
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

                if (pitch != 0)
                {
                    char xmlBuf[1024];
                    snprintf(xmlBuf, sizeof(xmlBuf), "<pitch absmiddle=\"%d\">%s</pitch>",
                             pitch * 2, localText);
                    if (MultiByteToWideChar(CP_ACP, 0, xmlBuf, -1, wbuf, 1024) > 0)
                    {
                        DWORD flags = SPF_ASYNC | SPF_IS_XML;
                        if (urgent)
                            flags |= SPF_PURGEBEFORESPEAK;
                        pVoice->lpVtbl->Speak(pVoice, wbuf, flags, NULL);
                    }
                }
                else if (MultiByteToWideChar(CP_ACP, 0, localText, -1, wbuf, 1024) > 0)
                {
                    DWORD flags = SPF_ASYNC | SPF_IS_NOT_XML;
                    if (urgent)
                        flags |= SPF_PURGEBEFORESPEAK;
                    pVoice->lpVtbl->Speak(pVoice, wbuf, flags, NULL);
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

static void TtsIniciar(void)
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

static void TtsTerminar(void)
{
    if (g_ttsThread)
    {
        InterlockedExchange(&g_ttsStop, 1);
        if (g_ttsEvent)
            SetEvent(g_ttsEvent);
        WaitForSingleObject(g_ttsThread, 600);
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

static void TtsFalar(const char *texto, int urgente)
{
    if (!texto || !texto[0])
        return;
    if (!g_ttsThread)
        TtsIniciar();
    if (!g_ttsLockReady || !g_ttsEvent)
        return;

    EnterCriticalSection(&g_ttsLock);
    strncpy_s(g_ttsPendingText, sizeof(g_ttsPendingText), texto, _TRUNCATE);
    g_ttsPendingUrgent = urgente ? 1 : 0;
    g_ttsHasPending = 1;
    g_ttsPendingSilence = 0;
    LeaveCriticalSection(&g_ttsLock);

    SetEvent(g_ttsEvent);
}

static void TtsSilenciar(void)
{
    if (!g_ttsLockReady || !g_ttsEvent)
        return;
    EnterCriticalSection(&g_ttsLock);
    g_ttsHasPending = 0;
    g_ttsPendingSilence = 1;
    LeaveCriticalSection(&g_ttsLock);
    SetEvent(g_ttsEvent);
}

static int TtsEstaAtivo(void)
{
    return g_voiceConfig.ativo ? 1 : 0;
}

static void TtsAtualizarBotaoUI(void)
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
    char msg[128];
    if (g_voiceConfig.userName[0])
        snprintf(msg, sizeof(msg), "Welcome to WinMon: %s", g_voiceConfig.userName);
    else
        snprintf(msg, sizeof(msg), "Welcome to WinMon.");
    TtsFalar(msg, 1);
}

static void TtsCarregarConfig(void)
{
    char val[32];
    GetPrivateProfileStringA("Voz", "Ativo", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.ativo = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "Alertas", "1", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.falarAlertas = atoi(val) != 0;
    GetPrivateProfileStringA("Voz", "AnunciarAbas", "0", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.anunciarAbas = atoi(val) != 0;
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

/* Detailed spoken diagnostics (CPU+clock, RAM, GPU, Temp, Disk, Network, Top process & Battery) */
static void TtsLerResumoAgora(void)
{
    char frase[740];
    char parte[180];
    double temp = ObterTemperaturaMaxima();
    double discoMB = (ultimoDiskRead + ultimoDiskWrite) / 1048576.0;
    double redeMB = (ultimoNetDown + ultimoNetUp) / 1048576.0;
    SYSTEM_POWER_STATUS pwr;

    frase[0] = '\0';

    snprintf(frase, sizeof(frase),
             "%s. CPU %.0f percent",
             alertaGlobalAtivo ? "Alert active" : "System normal",
             ultimoCpuPercent);
    if (ultimoCpuFreqMHz > 0.0)
    {
        snprintf(parte, sizeof(parte), " at %.2f gigahertz", ultimoCpuFreqMHz / 1000.0);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
    }
    snprintf(parte, sizeof(parte), ". Memory %.0f percent. GPU %.0f percent",
             ultimoRamPercent, ultimoGpuPercent);
    strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
    if (temp > 0.5)
    {
        snprintf(parte, sizeof(parte), ". Temperature %.0f degrees", temp);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
    }
    snprintf(parte, sizeof(parte), ". Disk %.1f and network %.1f megabytes per second",
             discoMB, redeMB);
    strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
    if (totalListaProcessos > 0 && processoCpuAtual >= 1.0 && listaProcessos[0].exeFile[0])
    {
        snprintf(parte, sizeof(parte), ". Top process %s at %.0f percent",
                 listaProcessos[0].exeFile, processoCpuAtual);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
    }
    if (GetSystemPowerStatus(&pwr) && pwr.BatteryFlag != 128 && pwr.BatteryLifePercent <= 100)
    {
        snprintf(parte, sizeof(parte), ". Battery %u percent", (unsigned)pwr.BatteryLifePercent);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
    }

    TtsFalar(frase, 1);
}

static void TtsProximaVoz(void)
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
    TtsFalar(msg, 1);
}

static void TtsMostrarMenuVozes(HWND hwndPai)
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
    AppendMenuA(hMenu, MF_STRING, 2, "Read diagnostics now [Ctrl+R]");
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
        TtsFalar("Automatic English voice selected.", 1);
    }
    else if (cmd >= 101 && (int)(cmd - 101) < total)
    {
        char msg[220];
        strncpy_s(g_voiceConfig.vozNome, sizeof(g_voiceConfig.vozNome), vozes[cmd - 101], _TRUNCATE);
        TtsGravarConfig();
        TtsIniciar();
        snprintf(msg, sizeof(msg), "Voice switched to %s.", g_voiceConfig.vozNome);
        TtsFalar(msg, 1);
    }
}

static void TtsToggle(void)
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

static const char *UiNomeAbaLocalizado(int indice)
{
    static const char *en[NUM_ABAS] = {
        "Overview", "CPU", "Memory", "Temperature", "Disk", "Network",
        "GPU", "Processes", "Connections", "Settings", "Local Network",
        "Services", "Battery", "Fans", "System"};

    if (indice < 0 || indice >= NUM_ABAS)
        return "";
    return en[indice];
}

static void TtsAnunciarAba(int indice)
{
    if (!g_voiceConfig.ativo || !g_voiceConfig.anunciarAbas)
        return;
    if (indice >= 0 && indice < NUM_ABAS)
        TtsFalar(UiNomeAbaLocalizado(indice), 1);
}

static void TtsTickMonitor(void)
{
    ULONGLONG agora;
    if (!g_voiceConfig.ativo)
        return;

    agora = GetTickCount64();

    /* Spoken alerts (30-second cooldown) */
    if (g_voiceConfig.falarAlertas && alertaGlobalAtivo)
    {
        if (g_ttsLastAlertTick == 0 || (agora - g_ttsLastAlertTick) >= 30000ULL)
        {
            char msg[256];
            msg[0] = '\0';
            if (ultimoCpuPercent > limiteCpuPercent)
                snprintf(msg, sizeof(msg),
                         "System alert: CPU at %.0f percent.",
                         ultimoCpuPercent);
            else if (ultimoRamPercent > limiteRamPercent)
                snprintf(msg, sizeof(msg),
                         "System alert: memory at %.0f percent.",
                         ultimoRamPercent);
            else if (ultimoDiscoUsoPercent > limiteDiscoPercent)
                snprintf(msg, sizeof(msg),
                         "System alert: disk at %.0f percent.",
                         ultimoDiscoUsoPercent);

            if (msg[0])
            {
                g_ttsLastAlertTick = agora;
                TtsFalar(msg, 1);
                return;
            }
        }
    }

    /* Periodic spoken summary */
    if (g_voiceConfig.resumoIntervaloS >= 10)
    {
        ULONGLONG periodoMs = (ULONGLONG)g_voiceConfig.resumoIntervaloS * 1000ULL;
        if (g_ttsLastSummaryTick == 0)
            g_ttsLastSummaryTick = agora;
        else if ((agora - g_ttsLastSummaryTick) >= periodoMs)
        {
            char frase[256];
            double temp = ObterTemperaturaMaxima();
            g_ttsLastSummaryTick = agora;
            if (temp > 0.5)
                snprintf(frase, sizeof(frase),
                         "CPU %.0f percent, RAM %.0f percent, temperature %.0f degrees.",
                         ultimoCpuPercent, ultimoRamPercent, temp);
            else
                snprintf(frase, sizeof(frase),
                         "CPU %.0f percent, RAM %.0f percent, GPU %.0f percent.",
                         ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent);
            TtsFalar(frase, 0);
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

static void MostrarDialogoConfigVoz(HWND hwndPai)
{
    static WORD b[1280];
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
    d->cdit = 18;
    d->x = 0;
    d->y = 0;
    d->cx = 268;
    d->cy = 225;
    p += sizeof(DLGTEMPLATE) / sizeof(WORD);
    *p++ = 0;
    *p++ = 0;
    WSTR_V(L"Voice Synthesis Settings (English SAPI + OneCore)");
    *p++ = 9;
    WSTR_V(L"Segoe UI");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 10, 244, 12, IDC_VOZ_CHK_ATIVO, 0x0080, L"Enable voice synthesis");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 26, 244, 12, IDC_VOZ_CHK_ALERTAS, 0x0080, L"Speak alerts (CPU / RAM / Disk)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 42, 244, 12, IDC_VOZ_CHK_ABAS, 0x0080, L"Announce tab changes");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 62, 86, 12, -1, 0x0082, L"Username:");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 102, 60, 154, 14, IDC_VOZ_EDIT_USER, 0x0081, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 84, 86, 12, -1, 0x0082, L"English Voice:");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 102, 82, 154, 110, IDC_VOZ_COMBO_VOZ, 0x0085, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 108, 140, 12, -1, 0x0082, L"Speed / Rate (-5 to 5):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 164, 106, 55, 13, IDC_VOZ_EDIT_RATE, 0x0081, L"1");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 128, 140, 12, -1, 0x0082, L"Pitch (-5 to 5):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 164, 126, 55, 13, IDC_VOZ_EDIT_PITCH, 0x0081, L"0");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 148, 140, 12, -1, 0x0082, L"Volume (0 to 100):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 164, 146, 55, 13, IDC_VOZ_EDIT_VOL, 0x0081, L"85");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 168, 140, 12, -1, 0x0082, L"Summary interval (s, 0=off):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 164, 166, 55, 13, IDC_VOZ_EDIT_INT, 0x0081, L"60");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 12, 194, 74, 16, IDC_VOZ_BTN_TEST, 0x0080, L"Test Greeting");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 0, 144, 194, 54, 16, IDOK, 0x0080, L"Save");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 202, 194, 54, 16, IDCANCEL, 0x0080, L"Cancel");

    DialogBoxIndirectA(GetModuleHandle(NULL), (LPDLGTEMPLATE)b, hwndPai, DialogoConfigVozProc);
#undef WSTR_V
#undef AL_V
#undef CTRL_V
}
