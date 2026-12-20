/* 17 voice tts: sintese por voz nativa Windows SAPI 5 (assincrona, multi-idioma e seletor de voz) */

#include <sapi.h>

static const CLSID LOCAL_CLSID_SpVoice =
    {0x96749377, 0x3391, 0x11d2, {0x9e, 0xe3, 0x00, 0xc0, 0x4f, 0x79, 0x73, 0x96}};
static const IID LOCAL_IID_ISpVoice =
    {0x6c44df74, 0x72b9, 0x4992, {0xa1, 0xec, 0xef, 0x99, 0x6e, 0x04, 0x22, 0xd4}};
static const CLSID LOCAL_CLSID_SpObjectTokenCategory =
    {0xa910187f, 0x0c7a, 0x45ac, {0x92, 0xcc, 0x59, 0xed, 0xaf, 0xb7, 0x7b, 0x53}};
static const IID LOCAL_IID_ISpObjectTokenCategory =
    {0x2d3d3845, 0x39af, 0x4850, {0xbb, 0xf9, 0x40, 0xb4, 0x97, 0x80, 0x01, 0x1d}};

#define TTS_MAX_VOICES 32

typedef struct
{
    int ativo;
    int falarAlertas;
    int anunciarAbas;
    int velocidade;       /* -5 a +5 */
    int volume;           /* 0 a 100 */
    int resumoIntervaloS; /* 0 = desligado; ex.: 60s */
    char vozNome[128];    /* vazio = voz padrao do Windows */
} VoiceConfig;

static VoiceConfig g_voiceConfig = {
    0,  /* ativo */
    1,  /* falarAlertas */
    0,  /* anunciarAbas */
    1,  /* velocidade */
    85, /* volume */
    60, /* resumoIntervaloS */
    ""  /* vozNome */
};

static CRITICAL_SECTION g_ttsLock;
static int g_ttsLockReady = 0;
static HANDLE g_ttsThread = NULL;
static HANDLE g_ttsEvent = NULL;
static volatile LONG g_ttsStop = 0;

static char g_ttsPendingText[512] = {0};
static int g_ttsPendingUrgent = 0;
static int g_ttsHasPending = 0;
static int g_ttsPendingSilence = 0;

static ULONGLONG g_ttsLastSummaryTick = 0;
static ULONGLONG g_ttsLastAlertTick = 0;

/* Aplica a voz escolhida (ou NULL para a voz padrao do Windows). */
static void TtsAplicarVozNoObjeto(ISpVoice *pVoice, const char *vozAlvo)
{
    ISpObjectTokenCategory *pCat = NULL;
    IEnumSpObjectTokens *pEnum = NULL;

    if (!pVoice)
        return;

    if (!vozAlvo || !vozAlvo[0])
    {
        pVoice->lpVtbl->SetVoice(pVoice, NULL);
        return;
    }

    if (SUCCEEDED(CoCreateInstance(&LOCAL_CLSID_SpObjectTokenCategory, NULL, CLSCTX_ALL,
                                   &LOCAL_IID_ISpObjectTokenCategory, (void **)&pCat)) &&
        pCat)
    {
        if (SUCCEEDED(pCat->lpVtbl->SetId(pCat, L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices", FALSE)) &&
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
                    break;
                }
                pTok->lpVtbl->Release(pTok);
            }
            pEnum->lpVtbl->Release(pEnum);
        }
        pCat->lpVtbl->Release(pCat);
    }
}

/* Enumera nomes amigaveis das vozes SAPI 5 instaladas no Windows. */
static int TtsEnumerarVozes(char nomes[][128], int maxVozes)
{
    HRESULT hrCo;
    ISpObjectTokenCategory *pCat = NULL;
    IEnumSpObjectTokens *pEnum = NULL;
    int count = 0;

    if (!nomes || maxVozes <= 0)
        return 0;

    hrCo = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    if (SUCCEEDED(CoCreateInstance(&LOCAL_CLSID_SpObjectTokenCategory, NULL, CLSCTX_ALL,
                                   &LOCAL_IID_ISpObjectTokenCategory, (void **)&pCat)) &&
        pCat)
    {
        if (SUCCEEDED(pCat->lpVtbl->SetId(pCat, L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices", FALSE)) &&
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
                    if (WideCharToMultiByte(CP_ACP, 0, wDesc, -1, nomes[count], 128, NULL, NULL) > 0 &&
                        nomes[count][0])
                    {
                        count++;
                    }
                    CoTaskMemFree(wDesc);
                }
                pTok->lpVtbl->Release(pTok);
            }
            pEnum->lpVtbl->Release(pEnum);
        }
        pCat->lpVtbl->Release(pCat);
    }

    if (SUCCEEDED(hrCo))
        CoUninitialize();
    return count;
}

static DWORD WINAPI TtsWorkerThread(LPVOID arg)
{
    HRESULT hrCo;
    ISpVoice *pVoice = NULL;
    char lastVoiceName[128] = "\x01"; /* forca aplicar na 1a fala */
    (void)arg;

    hrCo = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(CoCreateInstance(&LOCAL_CLSID_SpVoice, NULL, CLSCTX_ALL,
                                   &LOCAL_IID_ISpVoice, (void **)&pVoice)) &&
        pVoice)
    {
        for (;;)
        {
            char localText[512];
            char localVoice[128];
            int urgent = 0;
            int hasText = 0;
            int doSilence = 0;
            int rate, vol;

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
            vol = g_voiceConfig.volume;
            LeaveCriticalSection(&g_ttsLock);

            if (doSilence)
            {
                pVoice->lpVtbl->Speak(pVoice, L"", SPF_ASYNC | SPF_PURGEBEFORESPEAK, NULL);
                continue;
            }

            if (hasText && localText[0])
            {
                WCHAR wbuf[512];
                if (strcmp(lastVoiceName, localVoice) != 0)
                {
                    TtsAplicarVozNoObjeto(pVoice, localVoice);
                    strncpy_s(lastVoiceName, sizeof(lastVoiceName), localVoice, _TRUNCATE);
                }

                if (rate < -10) rate = -10;
                if (rate > 10)  rate = 10;
                if (vol < 0)    vol = 0;
                if (vol > 100)  vol = 100;

                pVoice->lpVtbl->SetRate(pVoice, (long)rate);
                pVoice->lpVtbl->SetVolume(pVoice, (USHORT)vol);

                if (MultiByteToWideChar(CP_ACP, 0, localText, -1, wbuf, 512) > 0)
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
    GetPrivateProfileStringA("Voz", "Volume", "85", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.volume = atoi(val);
    GetPrivateProfileStringA("Voz", "ResumoIntervaloS", "60", val, sizeof(val), INI_FICHEIRO);
    g_voiceConfig.resumoIntervaloS = atoi(val);
    GetPrivateProfileStringA("Voz", "VozNome", "", g_voiceConfig.vozNome, sizeof(g_voiceConfig.vozNome), INI_FICHEIRO);

    if (g_voiceConfig.velocidade < -5) g_voiceConfig.velocidade = -5;
    if (g_voiceConfig.velocidade > 5)  g_voiceConfig.velocidade = 5;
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
    WVZ("Volume", g_voiceConfig.volume);
    WVZ("ResumoIntervaloS", g_voiceConfig.resumoIntervaloS);
    WritePrivateProfileStringA("Voz", "VozNome", g_voiceConfig.vozNome, INI_FICHEIRO);
#undef WVZ
}

static void TtsLerResumoAgora(void)
{
    char frase[480];
    double temp = ObterTemperaturaMaxima();
    double discoMB = (ultimoDiskRead + ultimoDiskWrite) / 1048576.0;
    double redeMB = (ultimoNetDown + ultimoNetUp) / 1048576.0;

    if (g_uiLang == UI_LANG_EN)
    {
        if (temp > 0.5)
            snprintf(frase, sizeof(frase),
                     "System summary. CPU at %.0f percent. Memory at %.0f percent. "
                     "GPU at %.0f percent. Temperature at %.0f degrees. "
                     "Disk at %.1f megabytes per second. Network at %.1f megabytes per second.",
                     ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent, temp, discoMB, redeMB);
        else
            snprintf(frase, sizeof(frase),
                     "System summary. CPU at %.0f percent. Memory at %.0f percent. "
                     "GPU at %.0f percent. Disk at %.1f megabytes per second. "
                     "Network at %.1f megabytes per second.",
                     ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent, discoMB, redeMB);
    }
    else if (g_uiLang == UI_LANG_ES)
    {
        if (temp > 0.5)
            snprintf(frase, sizeof(frase),
                     "Resumen del sistema. CPU al %.0f por ciento. Memoria RAM al %.0f por ciento. "
                     "GPU al %.0f por ciento. Temperatura en %.0f grados. "
                     "Disco a %.1f megabytes por segundo. Red a %.1f megabytes por segundo.",
                     ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent, temp, discoMB, redeMB);
        else
            snprintf(frase, sizeof(frase),
                     "Resumen del sistema. CPU al %.0f por ciento. Memoria RAM al %.0f por ciento. "
                     "GPU al %.0f por ciento. Disco a %.1f megabytes por segundo. "
                     "Red a %.1f megabytes por segundo.",
                     ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent, discoMB, redeMB);
    }
    else
    {
        if (temp > 0.5)
            snprintf(frase, sizeof(frase),
                     "Resumo do sistema. CPU em %.0f por cento. Memoria RAM em %.0f por cento. "
                     "GPU em %.0f por cento. Temperatura em %.0f graus. "
                     "Disco em %.1f megabytes por segundo. Rede em %.1f megabytes por segundo.",
                     ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent, temp, discoMB, redeMB);
        else
            snprintf(frase, sizeof(frase),
                     "Resumo do sistema. CPU em %.0f por cento. Memoria RAM em %.0f por cento. "
                     "GPU em %.0f por cento. Disco em %.1f megabytes por segundo. "
                     "Rede em %.1f megabytes por segundo.",
                     ultimoCpuPercent, ultimoRamPercent, ultimoGpuPercent, discoMB, redeMB);
    }
    TtsFalar(frase, 1);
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
    static WORD b[1024];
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
    d->cdit = 16;
    d->x = 0;
    d->y = 0;
    d->cx = 264;
    d->cy = 205;
    p += sizeof(DLGTEMPLATE) / sizeof(WORD);
    *p++ = 0;
    *p++ = 0;
    WSTR_V(L"Sintese por voz e Idioma");
    *p++ = 9;
    WSTR_V(L"Segoe UI");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 10, 240, 12, IDC_VOZ_CHK_ATIVO, 0x0080, L"Ativar sintese por voz / Enable voice");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 26, 240, 12, IDC_VOZ_CHK_ALERTAS, 0x0080, L"Falar alertas (CPU / RAM / Disco)");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 12, 42, 240, 12, IDC_VOZ_CHK_ABAS, 0x0080, L"Anunciar mudanca de aba / Announce tabs");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 62, 84, 12, -1, 0x0082, L"Idioma / Language:");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 100, 60, 152, 80, IDC_VOZ_COMBO_IDIOMA, 0x0085, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 84, 84, 12, -1, 0x0082, L"Voz / Voice (SAPI):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 100, 82, 152, 100, IDC_VOZ_COMBO_VOZ, 0x0085, L"");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 108, 136, 12, -1, 0x0082, L"Velocidade / Rate (-5 a 5):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 0, 160, 106, 55, 13, IDC_VOZ_EDIT_RATE, 0x0081, L"1");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 128, 136, 12, -1, 0x0082, L"Volume (0 a 100):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 160, 126, 55, 13, IDC_VOZ_EDIT_VOL, 0x0081, L"85");

    CTRL_V(WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 12, 148, 136, 12, -1, 0x0082, L"Resumo / Summary (s, 0=off):");
    CTRL_V(WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 0, 160, 146, 55, 13, IDC_VOZ_EDIT_INT, 0x0081, L"60");

    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 12, 174, 74, 16, IDC_VOZ_BTN_TEST, 0x0080, L"Testar / Test");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 0, 140, 174, 54, 16, IDOK, 0x0080, L"Guardar");
    CTRL_V(WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 198, 174, 54, 16, IDCANCEL, 0x0080, L"Cancelar");

    DialogBoxIndirectA(GetModuleHandle(NULL), (LPDLGTEMPLATE)b, hwndPai, DialogoConfigVozProc);
#undef WSTR_V
#undef AL_V
#undef CTRL_V
}
