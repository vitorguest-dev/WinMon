/* 17 voice tts: sintese por voz nativa Windows SAPI 5 + OneCore (assincrona, multi-idioma, pitch e seletor rapido) */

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
    int velocidade;       /* -5 a +5 */
    int tom;              /* -5 a +5 (pitch) */
    int volume;           /* 0 a 100 */
    int resumoIntervaloS; /* 0 = desligado; ex.: 60s */
    char vozNome[128];    /* vazio = voz padrao do Windows */
} VoiceConfig;

static VoiceConfig g_voiceConfig = {
    0,  /* ativo */
    1,  /* falarAlertas */
    0,  /* anunciarAbas */
    1,  /* velocidade */
    0,  /* tom (pitch) */
    85, /* volume */
    60, /* resumoIntervaloS */
    ""  /* vozNome */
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

/* Procura e aplica a voz nas categorias Desktop e OneCore (ou NULL para padrao). */
static void TtsAplicarVozNoObjeto(ISpVoice *pVoice, const char *vozAlvo)
{
    int catIdx;

    if (!pVoice)
        return;

    if (!vozAlvo || !vozAlvo[0])
    {
        pVoice->lpVtbl->SetVoice(pVoice, NULL);
        return;
    }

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
                    LPWSTR wDesc = NULL;
                    int matched = 0;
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

/* Enumera todas as vozes SAPI 5 (Desktop + Windows 10/11 OneCore), sem duplicados. */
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
        snprintf(txt, sizeof(txt), "%s: %s",
                 UiTr("Voz", "Voice", "Voz"),
                 g_voiceConfig.ativo ? "ON" : "OFF");
        SetWindowTextA(hBtnVoice, txt);
        InvalidateRect(hBtnVoice, NULL, FALSE);
    }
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

    if (g_voiceConfig.velocidade < -5) g_voiceConfig.velocidade = -5;
    if (g_voiceConfig.velocidade > 5)  g_voiceConfig.velocidade = 5;
    if (g_voiceConfig.tom < -5)        g_voiceConfig.tom = -5;
    if (g_voiceConfig.tom > 5)         g_voiceConfig.tom = 5;
    if (g_voiceConfig.volume < 0)      g_voiceConfig.volume = 0;
    if (g_voiceConfig.volume > 100)    g_voiceConfig.volume = 100;
    if (g_voiceConfig.resumoIntervaloS < 0) g_voiceConfig.resumoIntervaloS = 0;

    if (g_voiceConfig.ativo)
        TtsIniciar();
    TtsAtualizarBotaoUI();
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
    WritePrivateProfileStringA("Voz", "VozNome", g_voiceConfig.vozNome, INI_FICHEIRO);
#undef WVZ
}

/* Diagnostico detalhado falado (CPU+clock, RAM, GPU+VRAM, Temp, Disco, Rede, Processo lider e Bateria) */
static void TtsLerResumoAgora(void)
{
    char frase[740];
    char parte[180];
    double temp = ObterTemperaturaMaxima();
    double discoMB = (ultimoDiskRead + ultimoDiskWrite) / 1048576.0;
    double redeMB = (ultimoNetDown + ultimoNetUp) / 1048576.0;
    SYSTEM_POWER_STATUS pwr;

    frase[0] = '\0';

    if (g_uiLang == UI_LANG_EN)
    {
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
    }
    else if (g_uiLang == UI_LANG_ES)
    {
        snprintf(frase, sizeof(frase),
                 "%s. CPU al %.0f por ciento",
                 alertaGlobalAtivo ? "Alerta activa" : "Sistema normal",
                 ultimoCpuPercent);
        if (ultimoCpuFreqMHz > 0.0)
        {
            snprintf(parte, sizeof(parte), " a %.2f gigahercios", ultimoCpuFreqMHz / 1000.0);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        snprintf(parte, sizeof(parte), ". Memoria al %.0f por ciento. GPU al %.0f por ciento",
                 ultimoRamPercent, ultimoGpuPercent);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        if (temp > 0.5)
        {
            snprintf(parte, sizeof(parte), ". Temperatura en %.0f grados", temp);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        snprintf(parte, sizeof(parte), ". Disco %.1f y red %.1f megabytes por segundo",
                 discoMB, redeMB);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        if (totalListaProcessos > 0 && processoCpuAtual >= 1.0 && listaProcessos[0].exeFile[0])
        {
            snprintf(parte, sizeof(parte), ". Proceso principal %s al %.0f por ciento",
                     listaProcessos[0].exeFile, processoCpuAtual);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        if (GetSystemPowerStatus(&pwr) && pwr.BatteryFlag != 128 && pwr.BatteryLifePercent <= 100)
        {
            snprintf(parte, sizeof(parte), ". Bateria al %u por ciento", (unsigned)pwr.BatteryLifePercent);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
    }
    else
    {
        snprintf(frase, sizeof(frase),
                 "%s. CPU em %.0f por cento",
                 alertaGlobalAtivo ? "Alerta ativo" : "Sistema normal",
                 ultimoCpuPercent);
        if (ultimoCpuFreqMHz > 0.0)
        {
            snprintf(parte, sizeof(parte), " a %.2f gigahertz", ultimoCpuFreqMHz / 1000.0);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        snprintf(parte, sizeof(parte), ". Memoria RAM em %.0f por cento. GPU em %.0f por cento",
                 ultimoRamPercent, ultimoGpuPercent);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        if (temp > 0.5)
        {
            snprintf(parte, sizeof(parte), ". Temperatura em %.0f graus", temp);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        snprintf(parte, sizeof(parte), ". Disco em %.1f e rede em %.1f megabytes por segundo",
                 discoMB, redeMB);
        strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        if (totalListaProcessos > 0 && processoCpuAtual >= 1.0 && listaProcessos[0].exeFile[0])
        {
            snprintf(parte, sizeof(parte), ". Processo lider %s com %.0f por cento",
                     listaProcessos[0].exeFile, processoCpuAtual);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
        if (GetSystemPowerStatus(&pwr) && pwr.BatteryFlag != 128 && pwr.BatteryLifePercent <= 100)
        {
            snprintf(parte, sizeof(parte), ". Bateria em %u por cento", (unsigned)pwr.BatteryLifePercent);
            strncat_s(frase, sizeof(frase), parte, _TRUNCATE);
        }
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

    snprintf(msg, sizeof(msg),
             UiTr("Voz alterada para %s.", "Voice switched to %s.", "Voz cambiada a %s."),
             g_voiceConfig.vozNome);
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
                1, UiTr("Ativar sintese por voz [Ctrl+Shift+V]",
                        "Enable voice synthesis [Ctrl+Shift+V]",
                        "Activar sintesis por voz [Ctrl+Shift+V]"));
    AppendMenuA(hMenu, MF_STRING, 2,
                UiTr("Ler diagnostico agora [Ctrl+R]",
                     "Read diagnostics now [Ctrl+R]",
                     "Leer diagnostico ahora [Ctrl+R]"));
    AppendMenuA(hMenu, MF_STRING, 3,
                UiTr("Configurar voz e idioma...",
                     "Voice & language settings...",
                     "Configurar voz e idioma..."));
    AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);

    AppendMenuA(hMenu, MF_STRING | (!g_voiceConfig.vozNome[0] ? MF_CHECKED : MF_UNCHECKED),
                100, UiTr("(Padrao do Windows)", "(Windows Default)", "(Predeterminada de Windows)"));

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
        TtsFalar(UiTr("Voz padrao do Windows selecionada.",
                      "Windows default voice selected.",
                      "Voz predeterminada de Windows seleccionada."),
                 1);
    }
    else if (cmd >= 101 && (int)(cmd - 101) < total)
    {
        char msg[220];
        strncpy_s(g_voiceConfig.vozNome, sizeof(g_voiceConfig.vozNome), vozes[cmd - 101], _TRUNCATE);
        TtsGravarConfig();
        TtsIniciar();
        snprintf(msg, sizeof(msg),
                 UiTr("Voz alterada para %s.", "Voice switched to %s.", "Voz cambiada a %s."),
                 g_voiceConfig.vozNome);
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
        TtsIniciar();
        TtsFalar(UiTr("Modo de sintese por voz ativado.",
                      "Voice synthesis mode enabled.",
                      "Modo de sintesis por voz activado."),
                 1);
    }
    else
    {
        TtsSilenciar();
    }
}

static const char *UiNomeAbaLocalizado(int indice)
{
    static const char *pt[NUM_ABAS] = {
        "Visao geral", "CPU", "Memoria", "Temperatura", "Disco", "Rede",
        "GPU", "Processos", "Ligacoes", "Definicoes", "Rede Local",
        "Servicos", "Bateria", "Ventoinhas", "Sistema"};
    static const char *en[NUM_ABAS] = {
        "Overview", "CPU", "Memory", "Temperature", "Disk", "Network",
        "GPU", "Processes", "Connections", "Settings", "Local Network",
        "Services", "Battery", "Fans", "System"};
    static const char *es[NUM_ABAS] = {
        "Resumen", "CPU", "Memoria", "Temperatura", "Disco", "Red",
        "GPU", "Procesos", "Conexiones", "Ajustes", "Red Local",
        "Servicios", "Bateria", "Ventiladores", "Sistema"};

    if (indice < 0 || indice >= NUM_ABAS)
        return "";
    return UiTr(pt[indice], en[indice], es[indice]);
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

    /* Alertas falados (com cooldown de 30 segundos) */
    if (g_voiceConfig.falarAlertas && alertaGlobalAtivo)
    {
        if (g_ttsLastAlertTick == 0 || (agora - g_ttsLastAlertTick) >= 30000ULL)
        {
            char msg[256];
            msg[0] = '\0';
            if (ultimoCpuPercent > limiteCpuPercent)
                snprintf(msg, sizeof(msg),
                         UiTr("Alerta de sistema: CPU em %.0f por cento.",
                              "System alert: CPU at %.0f percent.",
                              "Alerta del sistema: CPU al %.0f por ciento."),
                         ultimoCpuPercent);
            else if (ultimoRamPercent > limiteRamPercent)
                snprintf(msg, sizeof(msg),
                         UiTr("Alerta de sistema: memoria RAM em %.0f por cento.",
                              "System alert: memory at %.0f percent.",
                              "Alerta del sistema: memoria RAM al %.0f por ciento."),
                         ultimoRamPercent);
            else if (ultimoDiscoUsoPercent > limiteDiscoPercent)
                snprintf(msg, sizeof(msg),
                         UiTr("Alerta de sistema: disco em %.0f por cento.",
                              "System alert: disk at %.0f percent.",
                              "Alerta del sistema: disco al %.0f por ciento."),
                         ultimoDiscoUsoPercent);

            if (msg[0])
            {
                g_ttsLastAlertTick = agora;
                TtsFalar(msg, 1);
                return;
            }
        }
    }

    /* Resumo periodico falado */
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
                         UiTr("CPU %.0f por cento, RAM %.0f por cento, temperatura %.0f graus.",
                              "CPU %.0f percent, RAM %.0f percent, temperature %.0f degrees.",
                              "CPU %.0f por ciento, RAM %.0f por ciento, temperatura %.0f grados."),
                         ultimoCpuPercent, ultimoRamPercent, temp);
            else
                snprintf(frase, sizeof(frase),
                         UiTr("CPU %.0f por cento, RAM %.0f por cento, GPU %.0f por cento.",
                              "CPU %.0f percent, RAM %.0f percent, GPU %.0f percent.",
                              "CPU %.0f por ciento, RAM %.0f por ciento, GPU %.0f por ciento."),
                         ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent);
            TtsFalar(frase, 0);
        }
    }
}

/* Dialogo de configuracao da sintese por voz e idioma */
#define IDC_VOZ_CHK_ATIVO    7201
#define IDC_VOZ_CHK_ALERTAS  7202
#define IDC_VOZ_CHK_ABAS     7203
#define IDC_VOZ_EDIT_RATE    7204
#define IDC_VOZ_EDIT_VOL     7205
#define IDC_VOZ_EDIT_INT     7206
#define IDC_VOZ_BTN_TEST     7207
#define IDC_VOZ_COMBO_VOZ    7208
#define IDC_VOZ_COMBO_IDIOMA 7209
#define IDC_VOZ_EDIT_PITCH   7210

static char g_ttsVoicesList[TTS_MAX_VOICES][128];
static int g_ttsVoicesCount = 0;

static void TtsAplicarIdiomaSelecionado(int novoLang)
{
    if (novoLang >= 0 && novoLang < UI_LANG_COUNT && novoLang != g_uiLang)
    {
        g_uiLang = novoLang;
        GravarConfigVisual();
        AplicarIdiomaInterface();
    }
}

static INT_PTR CALLBACK DialogoConfigVozProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        char buf[32];
        HWND hComboVoz = GetDlgItem(hDlg, IDC_VOZ_COMBO_VOZ);
        HWND hComboLang = GetDlgItem(hDlg, IDC_VOZ_COMBO_IDIOMA);
        int i, selIdx = 0;

        UiApplyWindowFrame(hDlg);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_ATIVO, g_voiceConfig.ativo ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_ALERTAS, g_voiceConfig.falarAlertas ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hDlg, IDC_VOZ_CHK_ABAS, g_voiceConfig.anunciarAbas ? BST_CHECKED : BST_UNCHECKED);
        snprintf(buf, sizeof(buf), "%d", g_voiceConfig.velocidade);
        SetDlgItemTextA(hDlg, IDC_VOZ_EDIT_RATE, buf);
        snprintf(buf, sizeof(buf), "%d", g_voiceConfig.tom);
        SetDlgItemTextA(hDlg, IDC_VOZ_EDIT_PITCH, buf);
        snprintf(buf, sizeof(buf), "%d", g_voiceConfig.volume);
        SetDlgItemTextA(hDlg, IDC_VOZ_EDIT_VOL, buf);
        snprintf(buf, sizeof(buf), "%d", g_voiceConfig.resumoIntervaloS);
        SetDlgItemTextA(hDlg, IDC_VOZ_EDIT_INT, buf);

        if (hComboLang)
        {
            SendMessageA(hComboLang, CB_ADDSTRING, 0, (LPARAM)"Portugues (PT)");
            SendMessageA(hComboLang, CB_ADDSTRING, 0, (LPARAM)"English (EN)");
            SendMessageA(hComboLang, CB_ADDSTRING, 0, (LPARAM)"Espanol (ES)");
            SendMessageA(hComboLang, CB_SETCURSEL, (WPARAM)g_uiLang, 0);
        }

        if (hComboVoz)
        {
            SendMessageA(hComboVoz, CB_ADDSTRING, 0,
                         (LPARAM)UiTr("(Padrao do Windows)", "(Windows Default)", "(Predeterminada de Windows)"));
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
            char buf[32];
            HWND hComboVoz = GetDlgItem(hDlg, IDC_VOZ_COMBO_VOZ);
            HWND hComboLang = GetDlgItem(hDlg, IDC_VOZ_COMBO_IDIOMA);
            int selVoz = hComboVoz ? (int)SendMessageA(hComboVoz, CB_GETCURSEL, 0, 0) : 0;
            int selLang = hComboLang ? (int)SendMessageA(hComboLang, CB_GETCURSEL, 0, 0) : g_uiLang;

            TtsAplicarIdiomaSelecionado(selLang);
            if (selVoz > 0 && selVoz - 1 < g_ttsVoicesCount)
                strncpy_s(g_voiceConfig.vozNome, sizeof(g_voiceConfig.vozNome), g_ttsVoicesList[selVoz - 1], _TRUNCATE);
            else
                g_voiceConfig.vozNome[0] = '\0';

            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_RATE, buf, sizeof(buf));
            g_voiceConfig.velocidade = atoi(buf);
            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_PITCH, buf, sizeof(buf));
            g_voiceConfig.tom = atoi(buf);
            GetDlgItemTextA(hDlg, IDC_VOZ_EDIT_VOL, buf, sizeof(buf));
            g_voiceConfig.volume = atoi(buf);
            TtsIniciar();
            TtsLerResumoAgora();
            return TRUE;
        }
        case IDOK:
        {
            char buf[32];
            HWND hComboVoz = GetDlgItem(hDlg, IDC_VOZ_COMBO_VOZ);
            HWND hComboLang = GetDlgItem(hDlg, IDC_VOZ_COMBO_IDIOMA);
            int selVoz = hComboVoz ? (int)SendMessageA(hComboVoz, CB_GETCURSEL, 0, 0) : 0;
            int selLang = hComboLang ? (int)SendMessageA(hComboLang, CB_GETCURSEL, 0, 0) : g_uiLang;

            g_voiceConfig.ativo = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_ATIVO) == BST_CHECKED);
            g_voiceConfig.falarAlertas = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_ALERTAS) == BST_CHECKED);
            g_voiceConfig.anunciarAbas = (IsDlgButtonChecked(hDlg, IDC_VOZ_CHK_ABAS) == BST_CHECKED);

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

            TtsAplicarIdiomaSelecionado(selLang);
            TtsGravarConfig();
            TtsAtualizarBotaoUI();
            if (g_voiceConfig.ativo)
                TtsIniciar();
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
    WSTR_V(L"Sintese por voz e Idioma (SAPI + OneCore)");
    *p++ = 9;
    WSTR_V(L"Segoe UI");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 10, 244, 12, IDC_VOZ_CHK_ATIVO, 0x0080, L"Ativar sintese por voz / Enable voice");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 26, 244, 12, IDC_VOZ_CHK_ALERTAS, 0x0080, L"Falar alertas (CPU / RAM / Disco)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 42, 244, 12, IDC_VOZ_CHK_ABAS, 0x0080, L"Anunciar mudanca de aba / Announce tabs");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 62, 86, 12, -1, 0x0082, L"Idioma / Language:");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 102, 60, 154, 80, IDC_VOZ_COMBO_IDIOMA, 0x0085, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 84, 86, 12, -1, 0x0082, L"Voz / Voice:");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 102, 82, 154, 110, IDC_VOZ_COMBO_VOZ, 0x0085, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 108, 140, 12, -1, 0x0082, L"Velocidade / Rate (-5 a 5):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 164, 106, 55, 13, IDC_VOZ_EDIT_RATE, 0x0081, L"1");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 128, 140, 12, -1, 0x0082, L"Tom / Pitch (-5 a 5):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 164, 126, 55, 13, IDC_VOZ_EDIT_PITCH, 0x0081, L"0");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 148, 140, 12, -1, 0x0082, L"Volume (0 a 100):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 164, 146, 55, 13, IDC_VOZ_EDIT_VOL, 0x0081, L"85");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 168, 140, 12, -1, 0x0082, L"Resumo / Summary (s, 0=off):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 164, 166, 55, 13, IDC_VOZ_EDIT_INT, 0x0081, L"60");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 12, 194, 74, 16, IDC_VOZ_BTN_TEST, 0x0080, L"Testar / Test");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 0, 144, 194, 54, 16, IDOK, 0x0080, L"Guardar");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 202, 194, 54, 16, IDCANCEL, 0x0080, L"Cancelar");

    DialogBoxIndirectA(GetModuleHandle(NULL), (LPDLGTEMPLATE)b, hwndPai, DialogoConfigVozProc);
#undef WSTR_V
#undef AL_V
#undef CTRL_V
}
