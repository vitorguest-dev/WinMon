#include "../exocet.h"

/* 07 panels and events */
/* ------------------------------------------------------------------------- */
/* Painel: criacao, visibilidade, layout e despacho de eventos               */
/* ------------------------------------------------------------------------- */

static HWND hRedeExtras = NULL; /* botao que abre as ferramentas de rede (12_network_extras.inc) */
static HWND hRedeNetPro = NULL; /* botao que abre o EXOCET NetPro Suite (22_netpro_suite.c) */

void RedeLocalMostrar(int visivel)
{
    int m = g_redeModo;
    int i;

    g_redeVisivel = visivel;
    for (i = 0; i < 3; i++)
        RedeMostrarCtl(hRedeModo[i], visivel);
    RedeMostrarCtl(hRedeExtras, visivel);
    RedeMostrarCtl(hRedeNetPro, visivel);
    RedeMostrarCtl(hLanScan, visivel && m == REDE_MODO_LAN);
    RedeMostrarCtl(hLanAceitar, visivel && m == REDE_MODO_LAN);
    RedeMostrarCtl(hLanStatus, visivel && m == REDE_MODO_LAN);
    RedeMostrarCtl(hLanList, visivel && m == REDE_MODO_LAN);
    RedeMostrarCtl(hTraceLbl, visivel && m == REDE_MODO_TRACE);
    RedeMostrarCtl(hTraceHost, visivel && m == REDE_MODO_TRACE);
    RedeMostrarCtl(hTraceGo, visivel && m == REDE_MODO_TRACE);
    RedeMostrarCtl(hTraceNomes, visivel && m == REDE_MODO_TRACE);
    RedeMostrarCtl(hTraceStatus, visivel && m == REDE_MODO_TRACE);
    RedeMostrarCtl(hTraceList, visivel && m == REDE_MODO_TRACE);
    RedeMostrarCtl(hDnsLbl, visivel && m == REDE_MODO_DNS);
    RedeMostrarCtl(hDnsDominio, visivel && m == REDE_MODO_DNS);
    RedeMostrarCtl(hDnsGo, visivel && m == REDE_MODO_DNS);
    RedeMostrarCtl(hDnsStatus, visivel && m == REDE_MODO_DNS);
    RedeMostrarCtl(hDnsList, visivel && m == REDE_MODO_DNS);
}

static void RedeDefinirModo(int modo)
{
    int i;

    g_redeModo = modo;
    for (i = 0; i < 3; i++)
        if (hRedeModo[i])
            Button_SetCheck(hRedeModo[i], i == modo ? BST_CHECKED : BST_UNCHECKED);
    RedeLocalMostrar(g_redeVisivel);
}

void RedeLocalRedimensionar(int x, int y, int w, int h)
{
    int yBarra = y + 34;
    int yLista = y + 66;
    int hLista = h - 66;

    if (hLista < 20)
        hLista = 20;
    if (hRedeModo[0])
        MoveWindow(hRedeModo[0], x + 4, y + 3, 150, 26, TRUE);
    if (hRedeModo[1])
        MoveWindow(hRedeModo[1], x + 160, y + 3, 150, 26, TRUE);
    if (hRedeModo[2])
        MoveWindow(hRedeModo[2], x + 316, y + 3, 150, 26, TRUE);
    if (hRedeExtras)
        MoveWindow(hRedeExtras, x + 472, y + 3, 150, 26, TRUE);
    if (hRedeNetPro)
        MoveWindow(hRedeNetPro, x + 628, y + 3, 150, 26, TRUE);

    /* Dispositivos */
    if (hLanScan)
        MoveWindow(hLanScan, x + 4, yBarra, 150, 26, TRUE);
    if (hLanAceitar)
        MoveWindow(hLanAceitar, x + 162, yBarra, 190, 26, TRUE);
    if (hLanStatus)
        MoveWindow(hLanStatus, x + 360, yBarra + 1, w - 364 > 60 ? w - 364 : 60, 24, TRUE);
    if (hLanList)
        MoveWindow(hLanList, x, yLista, w, hLista, TRUE);

    /* Traceroute */
    if (hTraceLbl)
        MoveWindow(hTraceLbl, x + 4, yBarra + 1, 52, 24, TRUE);
    if (hTraceHost)
        MoveWindow(hTraceHost, x + 60, yBarra, 240, 26, TRUE);
    if (hTraceGo)
        MoveWindow(hTraceGo, x + 308, yBarra, 120, 26, TRUE);
    if (hTraceNomes)
        MoveWindow(hTraceNomes, x + 436, yBarra + 1, 140, 24, TRUE);
    if (hTraceStatus)
        MoveWindow(hTraceStatus, x + 584, yBarra + 1, w - 588 > 60 ? w - 588 : 60, 24, TRUE);
    if (hTraceList)
        MoveWindow(hTraceList, x, yLista, w, hLista, TRUE);

    /* DNS */
    if (hDnsLbl)
        MoveWindow(hDnsLbl, x + 4, yBarra + 1, 60, 24, TRUE);
    if (hDnsDominio)
        MoveWindow(hDnsDominio, x + 68, yBarra, 240, 26, TRUE);
    if (hDnsGo)
        MoveWindow(hDnsGo, x + 316, yBarra, 120, 26, TRUE);
    if (hDnsStatus)
        MoveWindow(hDnsStatus, x + 444, yBarra + 1, w - 448 > 60 ? w - 448 : 60, 24, TRUE);
    if (hDnsList)
        MoveWindow(hDnsList, x, yLista, w, hLista, TRUE);
}

void CriarPainelRedeLocal(HWND pai)
{
    hRedeModo[0] = RedeCriarCtl(pai, "BUTTON", "Devices", BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP, 0, IDC_REDE_MODO_LAN);
    hRedeModo[1] = RedeCriarCtl(pai, "BUTTON", "Traceroute", BS_AUTORADIOBUTTON | BS_PUSHLIKE, 0, IDC_REDE_MODO_TRACE);
    hRedeModo[2] = RedeCriarCtl(pai, "BUTTON", "DNS Test", BS_AUTORADIOBUTTON | BS_PUSHLIKE, 0, IDC_REDE_MODO_DNS);
    hRedeExtras = RedeCriarCtl(pai, "BUTTON", "Network tools...", BS_PUSHBUTTON, 0, ID_NET_EXTRAS);
    hRedeNetPro = RedeCriarCtl(pai, "BUTTON", "NetPro Suite...", BS_PUSHBUTTON, 0, ID_NETPRO_SUITE);

    /* --- Devices --- */
    hLanScan = RedeCriarCtl(pai, "BUTTON", "Scan devices", BS_PUSHBUTTON, 0, IDC_LAN_SCAN);
    hLanAceitar = RedeCriarCtl(pai, "BUTTON", "Mark as known", BS_PUSHBUTTON, 0, IDC_LAN_ACEITAR);
    hLanStatus = RedeCriarCtl(pai, "STATIC", "Active ARP scan on local subnet; new devices are flagged.",
                              SS_LEFT | SS_CENTERIMAGE, 0, IDC_LAN_STATUS);
    hLanList = RedeCriarLista(pai, IDC_LAN_LIST);
    if (hLanAceitar)
        EnableWindow(hLanAceitar, FALSE);
    if (hLanList)
    {
        RedeAddCol(hLanList, 0, "IPv4 Address", 130, LVCFMT_LEFT);
        RedeAddCol(hLanList, 1, "MAC Address", 150, LVCFMT_LEFT);
        RedeAddCol(hLanList, 2, "Vendor", 190, LVCFMT_LEFT);
        RedeAddCol(hLanList, 3, "Hostname", 220, LVCFMT_LEFT);
        RedeAddCol(hLanList, 4, "Status", 90, LVCFMT_LEFT);
    }

    /* --- Traceroute --- */
    hTraceLbl = RedeCriarCtl(pai, "STATIC", "Target", SS_LEFT | SS_CENTERIMAGE, 0, 0);
    hTraceHost = RedeCriarCtl(pai, "EDIT", "8.8.8.8", ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, IDC_TRACE_HOST);
    hTraceGo = RedeCriarCtl(pai, "BUTTON", "Trace route", BS_PUSHBUTTON, 0, IDC_TRACE_GO);
    hTraceNomes = RedeCriarCtl(pai, "BUTTON", "Resolve names", BS_AUTOCHECKBOX, 0, IDC_TRACE_NOMES);
    hTraceStatus = RedeCriarCtl(pai, "STATIC", "Latency per hop (3 ICMP probes per hop, up to 30 hops).",
                                SS_LEFT | SS_CENTERIMAGE, 0, IDC_TRACE_STATUS);
    hTraceList = RedeCriarLista(pai, IDC_TRACE_LIST);
    if (hTraceNomes)
        Button_SetCheck(hTraceNomes, BST_CHECKED);
    if (hTraceList)
    {
        RedeAddCol(hTraceList, 0, "Hop", 50, LVCFMT_RIGHT);
        RedeAddCol(hTraceList, 1, "Address", 130, LVCFMT_LEFT);
        RedeAddCol(hTraceList, 2, "Hostname", 260, LVCFMT_LEFT);
        RedeAddCol(hTraceList, 3, "Probe 1", 80, LVCFMT_RIGHT);
        RedeAddCol(hTraceList, 4, "Probe 2", 80, LVCFMT_RIGHT);
        RedeAddCol(hTraceList, 5, "Probe 3", 80, LVCFMT_RIGHT);
        RedeAddCol(hTraceList, 6, "Avg", 80, LVCFMT_RIGHT);
        RedeAddCol(hTraceList, 7, "Loss", 60, LVCFMT_RIGHT);
    }

    /* --- DNS Test --- */
    hDnsLbl = RedeCriarCtl(pai, "STATIC", "Domain", SS_LEFT | SS_CENTERIMAGE, 0, 0);
    hDnsDominio = RedeCriarCtl(pai, "EDIT", "example.com", ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, IDC_DNS_DOMINIO);
    hDnsGo = RedeCriarCtl(pai, "BUTTON", "Test DNS", BS_PUSHBUTTON, 0, IDC_DNS_GO);
    hDnsStatus = RedeCriarCtl(pai, "STATIC", "Resolution time per DNS server (system and public).",
                              SS_LEFT | SS_CENTERIMAGE, 0, IDC_DNS_STATUS);
    hDnsList = RedeCriarLista(pai, IDC_DNS_LIST);
    if (hDnsList)
    {
        RedeAddCol(hDnsList, 0, "Server", 130, LVCFMT_LEFT);
        RedeAddCol(hDnsList, 1, "Source", 100, LVCFMT_LEFT);
        RedeAddCol(hDnsList, 2, "1st query", 90, LVCFMT_RIGHT);
        RedeAddCol(hDnsList, 3, "Avg", 80, LVCFMT_RIGHT);
        RedeAddCol(hDnsList, 4, "Min", 80, LVCFMT_RIGHT);
        RedeAddCol(hDnsList, 5, "Max", 80, LVCFMT_RIGHT);
        RedeAddCol(hDnsList, 6, "Failures", 70, LVCFMT_RIGHT);
        RedeAddCol(hDnsList, 7, "Response", 160, LVCFMT_LEFT);
    }

    g_redeModo = REDE_MODO_LAN;
    if (hRedeModo[0])
        Button_SetCheck(hRedeModo[0], BST_CHECKED);
    RedeLocalMostrar(0);
    NetExtras_Tick(); /* regista o consumo de dados desde a ultima execucao */
}

/* Devolve 1 se o comando pertencia ao painel. */
int RedeLocalComando(HWND hwnd, UINT id, UINT codigo)
{
    if (codigo != BN_CLICKED)
        return 0;
    switch (id)
    {
    case IDC_REDE_MODO_LAN:
        RedeDefinirModo(REDE_MODO_LAN);
        return 1;
    case IDC_REDE_MODO_TRACE:
        RedeDefinirModo(REDE_MODO_TRACE);
        return 1;
    case IDC_REDE_MODO_DNS:
        RedeDefinirModo(REDE_MODO_DNS);
        return 1;
    case IDC_LAN_SCAN:
        LanIniciarPesquisa(hwnd);
        return 1;
    case IDC_LAN_ACEITAR:
        LanAceitarNovos();
        return 1;
    case IDC_TRACE_GO:
        TraceIniciarOuParar(hwnd);
        return 1;
    case IDC_DNS_GO:
        DnsIniciar(hwnd);
        return 1;
    case ID_NET_EXTRAS:
        NetExtras_Open(hwnd);
        return 1;
    case ID_NETPRO_SUITE:
        NetPro_Open(hwnd, 0);
        return 1;
    }
    return 0;
}

void RedeLocalMensagem(UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_LAN_SCAN_DONE:
        LanScanConcluido();
        break;
    case WM_TRACE_HOP:
        if (lParam)
        {
            TraceMostrarHop((const TraceHopMsg *)lParam);
            free((void *)lParam);
        }
        break;
    case WM_TRACE_DONE:
        TraceConcluido((int)wParam);
        break;
    case WM_DNS_RESULT:
        DnsMostrarResultado((DnsResultado *)lParam);
        break;
    }
}

void CriarPainelLigacoes(HWND hwndPai)
{
    LVCOLUMNA lvc;
    HINSTANCE hInst = GetModuleHandle(NULL);
    static const struct
    {
        const char *nome;
        int larg;
        int fmt;
    } cols[] = {
        {"Process", 170, LVCFMT_LEFT},
        {"PID", 60, LVCFMT_RIGHT},
        {"Proto", 56, LVCFMT_LEFT},
        {"Local address", 220, LVCFMT_LEFT},
        {"Remote address", 220, LVCFMT_LEFT},
        {"Status", 110, LVCFMT_LEFT},
        {"Reverse DNS", 210, LVCFMT_LEFT}};
    int i;

    hPainelLig = CreateWindowExA(0, "STATIC", "Filter connections",
                                 WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
                                 0, 0, 104, 24, hwndPai, NULL, hInst, NULL);

    hEditLig = CreateWindowExA(0, "EDIT", "",
                               WS_CHILD | WS_BORDER | ES_AUTOHSCROLL,
                               0, 0, 220, 24, hwndPai,
                               (HMENU)(UINT_PTR)IDC_EDIT_PESQUISA_CX, hInst, NULL);

    hChkLigAtivas = CreateWindowExA(0, "BUTTON", "Established only",
                                    WS_CHILD | BS_AUTOCHECKBOX,
                                    0, 0, 165, 24, hwndPai,
                                    (HMENU)(UINT_PTR)IDC_CHK_CX_ATIVAS, hInst, NULL);

    hLabelLigCount = CreateWindowExA(0, "STATIC", "0 connections",
                                     WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
                                     0, 0, 260, 24, hwndPai,
                                     (HMENU)(UINT_PTR)IDC_LABEL_CX_COUNT, hInst, NULL);

    /* sem LVS_NOSORTHEADER: os cabecalhos tem de ser clicaveis para ordenar */
    hListViewLig = CreateWindowExA(0, WC_LISTVIEWA, "",
                                   WS_CHILD | WS_BORDER | WS_VSCROLL |
                                       LVS_REPORT | LVS_SINGLESEL | LVS_OWNERDATA |
                                       LVS_SHOWSELALWAYS,
                                   0, 0, 100, 100, hwndPai,
                                   (HMENU)(UINT_PTR)IDC_LISTVIEW_CX, hInst, NULL);
    if (!hListViewLig)
        return;

    if (g_fontBody)
    {
        SendMessage(hPainelLig, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        SendMessage(hEditLig, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        SendMessage(hChkLigAtivas, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        SendMessage(hLabelLigCount, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        SendMessage(hListViewLig, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
    }

    ListView_SetExtendedListViewStyle(hListViewLig,
                                      LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    UiApplyListViewTheme(hListViewLig);

    ZeroMemory(&lvc, sizeof(lvc));
    lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    for (i = 0; i < (int)(sizeof(cols) / sizeof(cols[0])); i++)
    {
        lvc.pszText = (LPSTR)cols[i].nome;
        lvc.cx = cols[i].larg;
        lvc.fmt = cols[i].fmt;
        ListView_InsertColumn(hListViewLig, i, &lvc);
    }
    GeoRadar_CreateControls(hwndPai);
}

/* Cria o painel de processos.
 * Todos os controlos são filhos DIRECTOS de hwndPai (a janela principal),
 * para que o WM_NOTIFY com LVN_GETDISPINFO chegue ao WindowProc sem
 * ser intercepado por um container intermédio. O "painel" é apenas
 * o próprio hListViewProc + controlos de barra de pesquisa; usamos
 * hPainelProcessos como sentinela NULL/não-NULL para saber se foi criado.
 */
void CriarPainelProcessos(HWND hwndPai)
{
    LVCOLUMNA lvc;
    HINSTANCE hInst = GetModuleHandle(NULL);

    /* Label "Pesquisar:" - filho directo da janela principal */
    hPainelProcessos = CreateWindowExA(/* reutilizamos como label */
                                       0, "STATIC", "Search processes",
                                       WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
                                       0, 0, 112, 24,
                                       hwndPai, NULL, hInst, NULL);

    /* Edit de pesquisa */
    hEditPesquisaProc = CreateWindowExA(
        0, "EDIT", "",
        WS_CHILD | WS_BORDER | ES_AUTOHSCROLL,
        0, 0, 220, 24,
        hwndPai,
        (HMENU)(UINT_PTR)IDC_EDIT_PESQUISA_PROC,
        hInst, NULL);

    /* Label de contagem */
    hLabelProcCount = CreateWindowExA(
        0, "STATIC", "0 processes",
        WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
        0, 0, 260, 24,
        hwndPai,
        (HMENU)(UINT_PTR)IDC_LABEL_PROC_COUNT,
        hInst, NULL);

    /* Checkbox "Group" */
    hChkAgrupar = CreateWindowExA(
        0, "BUTTON", "Group",
        WS_CHILD | BS_AUTOCHECKBOX,
        0, 0, 86, 24,
        hwndPai,
        (HMENU)(UINT_PTR)IDC_CHK_AGRUPAR,
        hInst, NULL);

    /* Checkbox "Tree" (parent/child) */
    hChkArvore = CreateWindowExA(
        0, "BUTTON", "Tree",
        WS_CHILD | BS_AUTOCHECKBOX,
        0, 0, 86, 24,
        hwndPai,
        (HMENU)(UINT_PTR)IDC_CHK_ARVORE,
        hInst, NULL);

    /* ListView virtual - filho directo da janela principal */
    {
        INITCOMMONCONTROLSEX icc2;
        icc2.dwSize = sizeof(icc2);
        icc2.dwICC = ICC_LISTVIEW_CLASSES;
        InitCommonControlsEx(&icc2);
    }

    hListViewProc = CreateWindowExA(
        0,
        WC_LISTVIEWA, "",
        WS_CHILD | WS_BORDER | WS_VSCROLL |
            LVS_REPORT | LVS_SINGLESEL | LVS_OWNERDATA |
            LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
        0, 0, 100, 100,
        hwndPai,
        (HMENU)(UINT_PTR)IDC_LISTVIEW_PROC,
        hInst, NULL);

    if (!hListViewProc)
        return;

    if (g_fontBody)
    {
        SendMessage(hPainelProcessos, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        SendMessage(hEditPesquisaProc, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        SendMessage(hLabelProcCount, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        SendMessage(hChkAgrupar, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        SendMessage(hChkArvore, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        SendMessage(hListViewProc, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
    }

    ListView_SetExtendedListViewStyle(hListViewProc,
                                      LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    UiApplyListViewTheme(hListViewProc);

    /* Colunas */
    ZeroMemory(&lvc, sizeof(lvc));
    lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;

    lvc.pszText = "Name";
    lvc.cx = 220;
    lvc.fmt = LVCFMT_LEFT;
    ListView_InsertColumn(hListViewProc, 0, &lvc);

    lvc.pszText = "PID";
    lvc.cx = 70;
    lvc.fmt = LVCFMT_RIGHT;
    ListView_InsertColumn(hListViewProc, 1, &lvc);

    lvc.pszText = "CPU (%)";
    lvc.cx = 90;
    lvc.fmt = LVCFMT_RIGHT;
    ListView_InsertColumn(hListViewProc, 2, &lvc);

    lvc.pszText = "RAM (MB)";
    lvc.cx = 90; lvc.fmt = LVCFMT_RIGHT;
    ListView_InsertColumn(hListViewProc, 3, &lvc);

    lvc.pszText = "Download TCP"; lvc.cx = 105; lvc.fmt = LVCFMT_RIGHT;
    ListView_InsertColumn(hListViewProc, 4, &lvc);
    lvc.pszText = "Upload TCP"; lvc.cx = 105; lvc.fmt = LVCFMT_RIGHT;
    ListView_InsertColumn(hListViewProc, 5, &lvc);
    lvc.pszText = "Disk R/W"; lvc.cx = 96; lvc.fmt = LVCFMT_RIGHT;
    ListView_InsertColumn(hListViewProc, 6, &lvc);
}

/* Stub mantido para compatibilidade - posicionamento é feito em RedimensionarConteudo */
void RedimensionarPainelProcessos(HWND hwndPai)
{
    (void)hwndPai;
}

HWND hSettingsThemeBtns[4] = {NULL, NULL, NULL, NULL};

static int SettingsSectionActionCount(int sec)
{
    switch (sec)
    {
    case 0: return 2;
    case 1: return 1;
    case 2: return 3;
    case 3: return 1;
    case 4: return 4;
    default: return 4;
    }
}

void AtualizarDefinicoesVisibilidade(void)
{
    int i, j;

    if (hSettingsTitle)
        ShowWindow(hSettingsTitle, abaAtual == 9 ? SW_SHOW : SW_HIDE);

    for (i = 0; i < SETTINGS_SECTIONS; i++)
    {
        if (hSettingsHeaders[i])
        {
            const char *nome;
            switch (i)
            {
            case 0: nome = "Alerts & thresholds"; break;
            case 1: nome = "Appearance & theme"; break;
            case 2: nome = "Overlay & compact mode"; break;
            case 3: nome = "System tray"; break;
            case 4: nome = "Refresh & data"; break;
            default: nome = "Voice synthesis (TTS)"; break;
            }
            SetWindowTextA(hSettingsHeaders[i], nome);
            ShowWindow(hSettingsHeaders[i], abaAtual == 9 ? SW_SHOW : SW_HIDE);
            InvalidateRect(hSettingsHeaders[i], NULL, FALSE);
        }

        for (j = 0; j < 4; j++)
        {
            if (hSettingsActions[i][j])
            {
                ShowWindow(hSettingsActions[i][j],
                           (abaAtual == 9 && g_settingsOpen[i] && j < SettingsSectionActionCount(i))
                               ? SW_SHOW
                               : SW_HIDE);
                InvalidateRect(hSettingsActions[i][j], NULL, FALSE);
            }
        }
    }

    for (i = 0; i < 4; i++)
    {
        if (hSettingsThemeBtns[i])
        {
            const char *tNames[4] = {
                "Theme: Dark",
                "Theme: Light",
                "Theme: OLED",
                "Theme: System"};
            SetWindowTextA(hSettingsThemeBtns[i], tNames[i]);
            ShowWindow(hSettingsThemeBtns[i],
                       (abaAtual == 9 && g_settingsOpen[1]) ? SW_SHOW : SW_HIDE);
            InvalidateRect(hSettingsThemeBtns[i], NULL, FALSE);
        }
    }

    if (hSettingsActions[0][0]) SetWindowTextA(hSettingsActions[0][0], "Configure alert thresholds");
    if (hSettingsActions[0][1]) SetWindowTextA(hSettingsActions[0][1], "Alert history");
    if (hSettingsActions[1][0]) SetWindowTextA(hSettingsActions[1][0], "Custom colors & fonts...");
    if (hSettingsActions[2][0]) SetWindowTextA(hSettingsActions[2][0], "Configure overlay");
    if (hSettingsActions[2][1]) SetWindowTextA(hSettingsActions[2][1], overlayAtivo ? "Disable overlay" : "Enable overlay");
    if (hSettingsActions[2][2]) SetWindowTextA(hSettingsActions[2][2], g_compactMode ? "Exit compact mode" : "Compact mode");
    if (hSettingsActions[3][0]) SetWindowTextA(hSettingsActions[3][0], "Customize tray icon");
    if (hSettingsActions[4][0]) SetWindowTextA(hSettingsActions[4][0], "Change interval");
    if (hSettingsActions[4][1]) SetWindowTextA(hSettingsActions[4][1], logAtivo ? "Stop CSV log" : "Start CSV log");
    if (hSettingsActions[4][2]) SetWindowTextA(hSettingsActions[4][2], "Export snapshot");
    if (hSettingsActions[4][3]) SetWindowTextA(hSettingsActions[4][3], "Shortcuts & help");
    if (hSettingsActions[5][0]) SetWindowTextA(hSettingsActions[5][0], TtsEstaAtivo() ? "Disable voice synthesis" : "Enable voice synthesis");
    if (hSettingsActions[5][1]) SetWindowTextA(hSettingsActions[5][1], "Read summary now [Ctrl+R]");
    if (hSettingsActions[5][2]) SetWindowTextA(hSettingsActions[5][2], "Switch voice (next)");
    if (hSettingsActions[5][3]) SetWindowTextA(hSettingsActions[5][3], "Voice settings...");
    if (hBtnSettingsCredits)
    {
        ShowWindow(hBtnSettingsCredits, (abaAtual == 9) ? SW_SHOW : SW_HIDE);
        InvalidateRect(hBtnSettingsCredits, NULL, FALSE);
    }
    if (hBtnSettingsExit)
    {
        ShowWindow(hBtnSettingsExit, (abaAtual == 9) ? SW_SHOW : SW_HIDE);
        InvalidateRect(hBtnSettingsExit, NULL, FALSE);
    }
    if (hSettingsFeaturesTitle)
    {
        ShowWindow(hSettingsFeaturesTitle, (abaAtual == 9) ? SW_SHOW : SW_HIDE);
        InvalidateRect(hSettingsFeaturesTitle, NULL, TRUE);
    }
    if (hSettingsFeaturesEdit)
    {
        ShowWindow(hSettingsFeaturesEdit, (abaAtual == 9) ? SW_SHOW : SW_HIDE);
        InvalidateRect(hSettingsFeaturesEdit, NULL, TRUE);
    }
}

void RedimensionarDefinicoes(const RECT *content)
{
    int i, j;
    int y;
    int x = content->left + 20;
    int totalW = content->right - content->left - 40;
    int twoCol;
    int leftW;
    int topY = content->top + 52;

    if (totalW < 260)
        totalW = 260;

    twoCol = (totalW >= 760);
    if (twoCol)
    {
        leftW = (totalW - 20) * 54 / 100;
        if (leftW < 450) leftW = 450;
        if (leftW > 560) leftW = 560;
    }
    else
    {
        leftW = totalW;
    }

    if (hSettingsTitle)
        MoveWindow(hSettingsTitle, x, content->top + 14, totalW - 230 > 120 ? totalW - 230 : 120, 30, TRUE);
    if (hBtnSettingsCredits)
        MoveWindow(hBtnSettingsCredits, x + totalW - 218, content->top + 14, 96, 28, TRUE);
    if (hBtnSettingsExit)
        MoveWindow(hBtnSettingsExit, x + totalW - 114, content->top + 14, 114, 28, TRUE);

    y = topY;
    for (i = 0; i < SETTINGS_SECTIONS; i++)
    {
        if (hSettingsHeaders[i])
            MoveWindow(hSettingsHeaders[i], x, y, leftW, 30, TRUE);
        y += 34;

        if (g_settingsOpen[i])
        {
            if (i == 1)
            {
                /* Quick theme preset pills row */
                int tw = (leftW - 32 - 24) / 4;
                if (tw < 84) tw = 84;
                if (tw > 140) tw = 140;
                for (j = 0; j < 4; j++)
                {
                    if (hSettingsThemeBtns[j])
                        MoveWindow(hSettingsThemeBtns[j], x + 16 + j * (tw + 8), y, tw, 26, TRUE);
                }
                y += 32;
            }

            {
                int cnt = SettingsSectionActionCount(i);
                int bx = x + 16;
                int bw = 204;
                for (j = 0; j < cnt; j++)
                {
                    if (bx + bw > x + leftW - 8 && bx > x + 16)
                    {
                        bx = x + 16;
                        y += 30;
                    }
                    if (hSettingsActions[i][j])
                        MoveWindow(hSettingsActions[i][j], bx, y, bw, 26, TRUE);
                    bx += bw + 8;
                }
                y += 32;
            }
        }
        y += 4;
    }

    if (twoCol)
    {
        int rightX = x + leftW + 20;
        int rightW = totalW - leftW - 20;
        int panelH = content->bottom - topY - 16;
        if (panelH < 120) panelH = 120;
        if (hSettingsFeaturesTitle)
            MoveWindow(hSettingsFeaturesTitle, rightX, topY, rightW, 24, TRUE);
        if (hSettingsFeaturesEdit)
            MoveWindow(hSettingsFeaturesEdit, rightX, topY + 28, rightW, panelH - 28, TRUE);
    }
    else
    {
        int remH = content->bottom - y - 16;
        if (remH < 140) remH = 140;
        if (hSettingsFeaturesTitle)
            MoveWindow(hSettingsFeaturesTitle, x, y + 6, leftW, 24, TRUE);
        if (hSettingsFeaturesEdit)
            MoveWindow(hSettingsFeaturesEdit, x, y + 34, leftW, remH - 34, TRUE);
    }

    AtualizarDefinicoesVisibilidade();
}

void CriarPainelDefinicoes(HWND hwndPai)
{
    HINSTANCE hInst = GetModuleHandle(NULL);
    const char *headers[SETTINGS_SECTIONS] = {
        "Alerts & thresholds", "Appearance & theme", "Overlay & compact mode",
        "System tray", "Refresh & data", "Voice synthesis (TTS)"};
    const char *actions[SETTINGS_SECTIONS][4] = {
        {"Configure alert thresholds", "Alert history", NULL, NULL},
        {"Custom colors & fonts...", NULL, NULL, NULL},
        {"Configure overlay", "Enable overlay", "Compact mode", NULL},
        {"Customize tray icon", NULL, NULL, NULL},
        {"Change interval", "Start/stop CSV log", "Export snapshot", "Shortcuts & help"},
        {"Enable voice synthesis", "Read summary now [Ctrl+R]", "Switch voice (next)", "Voice settings..."}};
    const int headerIds[SETTINGS_SECTIONS] = {
        IDC_SETTINGS_HDR_ALERT, IDC_SETTINGS_HDR_APAR, IDC_SETTINGS_HDR_OVER,
        IDC_SETTINGS_HDR_TRAY, IDC_SETTINGS_HDR_DADOS, IDC_SETTINGS_HDR_VOZ};
    const int actionIds[SETTINGS_SECTIONS][4] = {
        {IDC_SETTINGS_ALERT, IDC_SETTINGS_ALERT_HISTORY, 0, 0},
        {IDC_SETTINGS_APAR, 0, 0, 0},
        {IDC_SETTINGS_OV_CFG, IDC_SETTINGS_OV_TOGGLE, IDC_SETTINGS_COMPACT, 0},
        {IDC_SETTINGS_TRAY, 0, 0, 0},
        {IDC_SETTINGS_INTERVAL, IDC_SETTINGS_LOG, IDC_SETTINGS_SNAPSHOT, ID_SETTINGS_HELP},
        {IDC_SETTINGS_VOZ_TOGGLE, IDC_SETTINGS_VOZ_READ, IDC_SETTINGS_VOZ_NEXT, IDC_SETTINGS_VOZ_CFG}};
    const char *themeNames[4] = {"Theme: Dark", "Theme: Light", "Theme: OLED", "Theme: System"};
    const int themeIds[4] = {
        IDC_SETTINGS_THEME_DARK, IDC_SETTINGS_THEME_LIGHT,
        IDC_SETTINGS_THEME_OLED, IDC_SETTINGS_THEME_SYS};
    int i, j;

    hSettingsTitle = CreateWindowExA(
        0, "STATIC", "EXOCET Settings",
        WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
        0, 0, 300, 30, hwndPai,
        (HMENU)(UINT_PTR)IDC_SETTINGS_TITLE, hInst, NULL);
    if (hSettingsTitle && g_fontHeading)
        SendMessage(hSettingsTitle, WM_SETFONT, (WPARAM)g_fontHeading, TRUE);

    hBtnSettingsCredits = CreateWindowExA(
        0, "BUTTON", "Credits",
        WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 96, 28, hwndPai,
        (HMENU)(UINT_PTR)IDC_SETTINGS_CREDITS, hInst, NULL);
    UiEnableHoverButton(hBtnSettingsCredits);

    hBtnSettingsExit = CreateWindowExA(
        0, "BUTTON", "Exit EXOCET",
        WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 114, 28, hwndPai,
        (HMENU)(UINT_PTR)IDC_SETTINGS_EXIT, hInst, NULL);
    UiEnableHoverButton(hBtnSettingsExit);

    hSettingsFeaturesTitle = CreateWindowExA(
        0, "STATIC", "EXOCET Features & Capabilities",
        WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
        0, 0, 300, 24, hwndPai,
        (HMENU)(UINT_PTR)IDC_SETTINGS_FEATURES_TITLE, hInst, NULL);
    if (hSettingsFeaturesTitle && g_fontSubheading)
        SendMessage(hSettingsFeaturesTitle, WM_SETFONT, (WPARAM)g_fontSubheading, TRUE);

    hSettingsFeaturesEdit = CreateWindowExA(
        0, "EDIT",
        "EXOCET - EXtended Operational Control and Evaluation Tool\r\n"
        "Native C11 / Win32 Workstation (zero external dependencies)\r\n"
        "========================================================\r\n\r\n"
        "CORE TABS (16 Views)\r\n"
        "- Overview: 6 live KPI cards, sparklines, Health Score pill & Quick Suite Dock\r\n"
        "- CPU / Memory / Temp / Disk / Network / GPU: interactive double-buffered charts\r\n"
        "  (Smooth curves, MA, P95 & Peak callout, Freeze, Zoom/Pan, Shift+Drag measure,\r\n"
        "  right-click PNG/CSV export & clipboard stats)\r\n"
        "- Processes: filter, sort, group, tree view, TCP Net & Disk R/W, Deep Inspector\r\n"
        "- Connections: TCP/UDP monitor, async rDNS, 3D Geo-Radar Globe & 2D Map,\r\n"
        "  IP/ASN/VPN intel, multi-hop traceroute, 1-click Windows Firewall block/unblock\r\n"
        "- Local Network: ARP LAN discovery (OUI), Traceroute & DNS resolver\r\n"
        "- Services / Battery / Fans / System: Windows services, power/wear, WMI sensors\r\n"
        "- Topology: interactive system/service/network graph (.mmd / .dot export)\r\n\r\n"
        "WORKSTATIONS & SUITES (Shortcuts)\r\n"
        "- Command Palette & Health Engine [Ctrl+P]: fuzzy launcher, Welford Z-score\r\n"
        "  anomaly detection & memory leak detector\r\n"
        "- NetPro Suite [Ctrl+N]: MTR, Raw Packet Sniffer (.pcap), Wi-Fi Spectrum,\r\n"
        "  DNS Pro, HTTP/TLS Waterfall, Bufferbloat/iPerf, ARP Guard, Recon & Subnetter\r\n"
        "- AutoPilot [Ctrl+G]: rule engine, Smart ProBalance, RAM optimizer, Power Plans\r\n"
        "  (Safe Mode ON by default)\r\n"
        "- SysLab Forensics [Ctrl+F]: Health report, Startup Manager, Event Log/Crash\r\n"
        "  forensics, Disk Space Treemap & CPU/RAM/Disk Benchmark Lab\r\n"
        "- Latency Monitor [Ctrl+J]: QPC micro-stutter & OS scheduler jitter monitor\r\n"
        "- Time-Travel DVR [Ctrl+T]: 1-hour 4-lane flight recorder & frame delta diff\r\n"
        "- Windows Internals Control Center [Ctrl+U]: Drivers, Tasks, USB/PnP & Security\r\n"
        "- Workload Profiles & Bottleneck Lab [Ctrl+B]: auto profiles & 5-axis radar\r\n"
        "- File Watcher & Storage Cleanup [Ctrl+H]: live folder watcher & safe cleanup\r\n"
        "- Gaming, Power & Audio Lab [Ctrl+Y]: ETW FPS/Frame-Time, Wattmeter, Audio VU,\r\n"
        "  Mouse Polling Rate (Hz)\r\n"
        "- Forensics Pro [Ctrl+I]: ETW DNS logger, Baseline Drift, BSOD Minidump & Handles\r\n"
        "- Window Manager [Ctrl+W]: Snap, Auto-Tile, Always-on-Top [Ctrl+Shift+T], Solo\r\n"
        "- PC X-Ray Blueprint [Ctrl+X]: animated live hardware PCB cockpit\r\n"
        "- Process Constellation [Ctrl+Q]: interactive 2D resource-to-process graph\r\n"
        "- Local Telemetry Copilot [Ctrl+Z]: private Ollama assistant + offline engine\r\n"
        "- Security & Privacy Inspector: Cam/Mic radar, Authenticode, SHA-256 & locks\r\n"
        "- Remote Dashboard: HTTP/SSE mobile UI + QR code, Prometheus & Webhooks\r\n\r\n"
        "EXTRAS & PRODUCTIVITY\r\n"
        "- Pop-Out Tabs [Ctrl+M or right-click tab]: detach tabs into floating windows\r\n"
        "- HUD Overlay [Ctrl+Shift+O] & Compact Mini-Mode [Ctrl+K]\r\n"
        "- Voice Assistant (TTS) [Ctrl+R], 8 Themes, Portable Mode (portable.txt)\r\n"
        "- Headless CLI: --version, --help, --health, --audit <file.html>\r\n\r\n"
        "NOTE: Closing the window (X) minimizes to System Tray. Use 'Exit EXOCET'\r\n"
        "above (or Tray -> Exit) to fully terminate EXOCET.exe.",
        WS_CHILD | WS_VSCROLL | WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        0, 0, 300, 300, hwndPai,
        (HMENU)(UINT_PTR)IDC_SETTINGS_FEATURES_EDIT, hInst, NULL);
    if (hSettingsFeaturesEdit && (g_fontSmall || g_fontBody))
        SendMessage(hSettingsFeaturesEdit, WM_SETFONT, (WPARAM)(g_fontSmall ? g_fontSmall : g_fontBody), TRUE);

    for (i = 0; i < 4; i++)
    {
        hSettingsThemeBtns[i] = CreateWindowExA(
            0, "BUTTON", themeNames[i],
            WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
            0, 0, 120, 28, hwndPai,
            (HMENU)(UINT_PTR)themeIds[i], hInst, NULL);
        UiEnableHoverButton(hSettingsThemeBtns[i]);
    }

    for (i = 0; i < SETTINGS_SECTIONS; i++)
    {
        hSettingsHeaders[i] = CreateWindowExA(
            0, "BUTTON", headers[i],
            WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
            0, 0, 100, 34, hwndPai,
            (HMENU)(UINT_PTR)headerIds[i], hInst, NULL);
        UiEnableHoverButton(hSettingsHeaders[i]);

        for (j = 0; j < 4; j++)
        {
            if (!actions[i][j])
                continue;
            hSettingsActions[i][j] = CreateWindowExA(
                0, "BUTTON", actions[i][j],
                WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
                0, 0, 210, 28, hwndPai,
                (HMENU)(UINT_PTR)actionIds[i][j], hInst, NULL);
            UiEnableHoverButton(hSettingsActions[i][j]);
        }
    }
}

void CriarAbas(HWND hwnd)
{
    TCITEMA item;
    const char *nomes[] = {
        "Overview", "CPU", "Memory", "Temperature", "Disk", "Network", "GPU", "Processes", "Connections", "Settings", "Local Network", "Services", "Battery", "Fans", "System", "Topology"};
    int i;

    hTab = CreateWindowExA(
        0, WC_TABCONTROLA, "",
        WS_CHILD | WS_CLIPSIBLINGS,
        0, 0, 100, 100,
        hwnd, NULL, GetModuleHandle(NULL), NULL);

    ZeroMemory(&item, sizeof(item));
    item.mask = TCIF_TEXT;

    for (i = 0; i < NUM_ABAS; i++)
    {
        item.pszText = (LPSTR)nomes[i];
        TabCtrl_InsertItem(hTab, i, &item);
    }

    {
        const char *navNomes[] = {
            "Overview", "CPU", "Memory", "Temperature", "Disk", "Network", "GPU", "Processes", "Connections", "Settings", "Local Network", "Services", "Battery", "Fans", "System", "Topology"};

        for (i = 0; i < NUM_ABAS; i++)
        {
            hNav[i] = CreateWindowExA(
                0, "BUTTON", navNomes[i],
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                10, 72 + i * 32, NAV_LARGURA - 20, 30,
                hwnd, (HMENU)(UINT_PTR)(TAB_RESUMO + i),
                GetModuleHandle(NULL), NULL);

            if (hNav[i] && g_fontBody)
                SendMessage(hNav[i], WM_SETFONT, (WPARAM)g_fontBody, TRUE);
            UiEnableHoverButton(hNav[i]);
        }
    }

    ShowWindow(hTab, SW_HIDE);

    hAppTitle = CreateWindowExA(
        0, "STATIC", "EXOCET",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        18, 14, NAV_LARGURA - 36, 26,
        hwnd, NULL, GetModuleHandle(NULL), NULL);

    hAppSubtitle = CreateWindowExA(
        0, "STATIC", "Operational Control",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        18, 38, NAV_LARGURA - 36, 18,
        hwnd, NULL, GetModuleHandle(NULL), NULL);

    /* Status badge is drawn directly in the header bar; keep hAppStatus hidden for compat */
    hAppStatus = CreateWindowExA(
        0, "STATIC", "[OK] System normal",
        WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
        0, 0, 1, 1,
        hwnd, NULL, GetModuleHandle(NULL), NULL);

    if (hAppTitle && g_fontBrand)
        SendMessage(hAppTitle, WM_SETFONT, (WPARAM)g_fontBrand, TRUE);
    if (hAppSubtitle && g_fontSmall)
        SendMessage(hAppSubtitle, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

    hEdit = CreateWindowExA(
        0, "RICHEDIT50W", "Collecting system data...",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_BORDER |
            ES_MULTILINE | ES_READONLY,
        0, 0, 100, 100,
        hwnd, NULL, NULL, NULL);

    hDashboard = CreateWindowExA(
        0, "HardwareMonitorDashboard", "",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, 100, 266,
        hwnd, NULL, GetModuleHandle(NULL), NULL);

    AplicarEstiloJanelaPrincipal();

    SendMessage(hEdit, EM_EXLIMITTEXT, 0, (LPARAM)(BUFFER_SIZE * 2));

    hGraphCPU = CriarGrafico(hwnd, GRAPH_CPU);
    hGraphRAM = CriarGrafico(hwnd, GRAPH_RAM);
    hGraphTemp = CriarGrafico(hwnd, GRAPH_TEMP);
    hGraphDisk = CriarGrafico(hwnd, GRAPH_DISK);
    hGraphNet = CriarGrafico(hwnd, GRAPH_NET);
    hGraphGPU = CriarGrafico(hwnd, GRAPH_GPU);
    hGraphProcesses = CriarGrafico(hwnd, GRAPH_PROCESS);

    CriarPainelProcessos(hwnd);
    CriarPainelLigacoes(hwnd);
    CriarPainelRedeLocal(hwnd);
    CriarPainelDefinicoes(hwnd);

    WM_ServicesCreatePanel(hwnd);
    HardwareExtrasCriar(hwnd);
    SistemaInfoCriar(hwnd);
    Topology_CreatePanel(hwnd);

    hCompact = CreateWindowExA(
        0, "ExocetCompactClass", "",
        WS_CHILD | WS_VISIBLE,
        0, 0, COMPACT_WIDTH, COMPACT_HEIGHT,
        hwnd, NULL, GetModuleHandle(NULL), NULL);
    ShowWindow(hCompact, SW_HIDE);

    hBtnOverlay = CreateWindowExA(
        0, "BUTTON", "Overlay [Ctrl+Shift+O]",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 128, 28,
        hwnd, (HMENU)(UINT_PTR)ID_TOGGLE_OVERLAY,
        GetModuleHandle(NULL), NULL);

    hBtnInterval = CreateWindowExA(
        0, "BUTTON", "Refresh: 1 s",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 120, 28,
        hwnd, (HMENU)(UINT_PTR)ID_CYCLE_INTERVAL,
        GetModuleHandle(NULL), NULL);

    hBtnTheme = CreateWindowExA(
        0, "BUTTON", "Theme: Dark",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 104, 28,
        hwnd, (HMENU)(UINT_PTR)ID_CYCLE_THEME,
        GetModuleHandle(NULL), NULL);

    hBtnVoice = CreateWindowExA(
        0, "BUTTON", "Voice: OFF",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 80, 28,
        hwnd, (HMENU)(UINT_PTR)ID_TOGGLE_VOICE,
        GetModuleHandle(NULL), NULL);

    hBtnRemote = CreateWindowExA(
        0, "BUTTON", "Remote",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 88, 28,
        hwnd, (HMENU)(UINT_PTR)ID_REMOTE_DASH,
        GetModuleHandle(NULL), NULL);

    hBtnSecurity = CreateWindowExA(
        0, "BUTTON", "Security",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 74, 28,
        hwnd, (HMENU)(UINT_PTR)ID_SECURITY_INSP,
        GetModuleHandle(NULL), NULL);

    hBtnNetPro = CreateWindowExA(
        0, "BUTTON", "NetPro",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 68, 28,
        hwnd, (HMENU)(UINT_PTR)ID_NETPRO_SUITE,
        GetModuleHandle(NULL), NULL);

    hBtnSysLab = CreateWindowExA(
        0, "BUTTON", "SysLab",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 68, 28,
        hwnd, (HMENU)(UINT_PTR)ID_SYSLAB_SUITE,
        GetModuleHandle(NULL), NULL);

    hBtnAutoPilot = CreateWindowExA(
        0, "BUTTON", "AutoPilot",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 78, 28,
        hwnd, (HMENU)(UINT_PTR)ID_AUTOPILOT_SUITE,
        GetModuleHandle(NULL), NULL);

    hBtnCmdPalette = CreateWindowExA(
        0, "BUTTON", "Cmd [Ctrl+P]",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 96, 28,
        hwnd, (HMENU)(UINT_PTR)ID_COMMAND_PALETTE,
        GetModuleHandle(NULL), NULL);

    hBtnCfgOverlay = CreateWindowExA(
        0, "BUTTON", "Setup",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
        0, 0, 68, 28,
        hwnd, (HMENU)(UINT_PTR)ID_CONFIG_OVERLAY,
        GetModuleHandle(NULL), NULL);

    UiEnableHoverButton(hBtnOverlay);
    UiEnableHoverButton(hBtnInterval);
    UiEnableHoverButton(hBtnTheme);
    UiEnableHoverButton(hBtnVoice);
    UiEnableHoverButton(hBtnRemote);
    UiEnableHoverButton(hBtnSecurity);
    UiEnableHoverButton(hBtnNetPro);
    UiEnableHoverButton(hBtnSysLab);
    UiEnableHoverButton(hBtnAutoPilot);
    UiEnableHoverButton(hBtnCmdPalette);
    UiEnableHoverButton(hBtnCfgOverlay);

    MostrarAba(0);
}

