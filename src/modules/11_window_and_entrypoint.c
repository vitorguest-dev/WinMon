#include "../winmon.h"

/* 11 window and entrypoint */
/* ------------------------------------------------------------------------- */
/* WindowProc                                                                */
/* ------------------------------------------------------------------------- */

LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg,
                            WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
    case WM_CREATE:
    {
        SYSTEM_INFO sysInfo;
        INITCOMMONCONTROLSEX icc;

        hMainWindow = hwnd;
        UiCreateFonts();
        UiSetPaletteFromMode(UI_THEME_DARK, 1);
        hFontUI = CreateFontA(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
        g_hValueFont = CreateFontA(-22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                   ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");

        CarregarHistoricoAlertas();

        icc.dwSize = sizeof(icc);
        icc.dwICC = ICC_TAB_CLASSES;
        InitCommonControlsEx(&icc);

        GetSystemInfo(&sysInfo);
        numProcessadores = (int)sysInfo.dwNumberOfProcessors;
        if (numProcessadores < 1)
            numProcessadores = 1;

        ZeroMemory(&historico, sizeof(historico));
        SessaoIniciar();
        PingWifiIniciar();

        hRichEditLib = LoadLibraryExW(L"Msftedit.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);

        CriarAbas(hwnd);

        if (PdhOpenQuery(NULL, 0, &hQuery) == ERROR_SUCCESS)
        {
            PdhAddEnglishCounterA(
                hQuery, "\\Processor(_Total)\\% Processor Time",
                0, &hCounterCPU);

            numNucleosMonitorizados =
                (numProcessadores < MAX_CORES)
                    ? numProcessadores
                    : MAX_CORES;

            {
                int i;
                for (i = 0; i < numNucleosMonitorizados; i++)
                {
                    char pathContador[64];

                    snprintf(pathContador, sizeof(pathContador),
                             "\\Processor(%d)\\%% Processor Time", i);

                    PdhAddEnglishCounterA(
                        hQuery, pathContador, 0,
                        &hCounterCoresCPU[i]);
                }
            }

            PdhAddEnglishCounterA(
                hQuery,
                "\\PhysicalDisk(_Total)\\Disk Read Bytes/sec",
                0, &hCounterDiskRead);

            PdhAddEnglishCounterA(
                hQuery,
                "\\PhysicalDisk(_Total)\\Disk Write Bytes/sec",
                0, &hCounterDiskWrite);

            /* Enumerar engines GPU expostos pelo WDDM, separados por tipo.
             * O Gestor de Tarefas mostra 3D, Copy, Encode e Decode somando
             * a utilizacao de todos os engines do mesmo tipo.
             * Os nomes dos tipos no path PDH sao:
             *   engtype_3D, engtype_Copy, engtype_VideoEncode, engtype_VideoDecode
             */
            {
                /* Padroes de filtragem por tipo de engine */
                static const struct
                {
                    int idx;
                    const char *engtype;
                } kEngTypes[GPU_ENG_COUNT] = {
                    {GPU_ENG_3D, "engtype_3D"},
                    {GPU_ENG_COPY, "engtype_Copy"},
                    {GPU_ENG_ENCODE, "engtype_VideoEncode"},
                    {GPU_ENG_DECODE, "engtype_VideoDecode"},
                };
                int t;

                /* Primeiro expandir todos os paths de GPU Engine de uma vez */
                DWORD gpuPathChars = 0;
                DWORD status = PdhExpandWildCardPathA(
                    NULL, "\\GPU Engine(*)\\Utilization Percentage",
                    NULL, &gpuPathChars, 0);
                if ((status == ERROR_SUCCESS || status == PDH_MORE_DATA) &&
                    gpuPathChars > 1 && gpuPathChars <= (1024UL * 1024UL))
                {
                    char *gpuPaths = (char *)malloc((size_t)gpuPathChars);
                    if (gpuPaths)
                    {
                        DWORD chars = gpuPathChars;
                        status = PdhExpandWildCardPathA(
                            NULL, "\\GPU Engine(*)\\Utilization Percentage",
                            gpuPaths, &chars, 0);
                        if (status == ERROR_SUCCESS)
                        {
                            /* Para cada tipo de engine, filtrar os paths
                             * que contem a substring do tipo correspondente */
                            for (t = 0; t < GPU_ENG_COUNT; t++)
                            {
                                const char *filterStr = kEngTypes[t].engtype;
                                int engIdx = kEngTypes[t].idx;
                                char *path = gpuPaths;

                                while (*path && numGpuCounters[engIdx] < MAX_GPU_COUNTERS)
                                {
                                    /* Verificar se este path pertence ao tipo */
                                    if (strstr(path, filterStr) != NULL)
                                    {
                                        PDH_HCOUNTER counter = NULL;
                                        if (PdhAddEnglishCounterA(hQuery, path, 0, &counter) == ERROR_SUCCESS && counter)
                                            hCounterGpu[engIdx][numGpuCounters[engIdx]++] = counter;
                                    }
                                    path += strlen(path) + 1;
                                }
                            }
                        }
                        free(gpuPaths);
                    }
                }
            }

            CpuFreqInicializar();
            GpuMemInicializar();

            PdhCollectQueryData(hQuery);
        }

        InicializarTemperaturaCPU();
        CarregarConfigIni();
        SincronizarUIAgrupamento();
        CarregarConfigVisual();
        AplicarEstiloJanelaPrincipal();
        CarregarConfigTray();
        TtsCarregarConfig();
        AutoPilot_Init();
        AplicarIdiomaInterface();
        AtualizarTextoIntervalo();

        ZeroMemory(&nid, sizeof(nid));
        nid.cbSize = sizeof(NOTIFYICONDATAA);
        nid.hWnd = hwnd;
        nid.uID = ID_TRAY_ICON;
        nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
        nid.uCallbackMessage = WM_TRAYICON;
        nid.hIcon = LoadIconA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(101));
        if (!nid.hIcon)
            nid.hIcon = LoadIcon(NULL, IDI_APPLICATION);
        strncpy_s(nid.szTip, sizeof(nid.szTip),
                  "Hardware Monitor", _TRUNCATE);

        { WSADATA wd; if (WSAStartup(MAKEWORD(2,2),&wd)==0) { InitializeCriticalSection(&g_cxDnsLock); g_cxDnsLockReady=1; } }
        SessaoIniciar();
        SetTimer(hwnd, TIMER_ID, intervaloAtualizacaoMs, NULL);

        /* Registar hotkey global Ctrl+Shift+O para toggle overlay */
        if (!RegisterHotKey(hwnd, HOTKEY_ID_OVERLAY,
                            HOTKEY_MOD_OVERLAY, HOTKEY_VK_OVERLAY))
        {
        }
        if (!RegisterHotKey(hwnd, HOTKEY_ID_COMPACT,
                            HOTKEY_MOD_COMPACT, HOTKEY_VK_COMPACT))
        {
        }
        /* Ctrl+Shift+M cria um marcador temporal na sessao. */
        RegisterHotKey(hwnd, HOTKEY_ID_MARKER, HOTKEY_MOD_MARKER, HOTKEY_VK_MARKER);
        /* Ctrl+Shift+V ativa/desativa a sintese por voz. */
        RegisterHotKey(hwnd, HOTKEY_ID_VOICE, HOTKEY_MOD_VOICE, HOTKEY_VK_VOICE);

        return 0;
    }

    case WM_ERASEBKGND:
    {
        HDC dc = (HDC)wParam;
        RECT rc;
        GetClientRect(hwnd, &rc);

        if (g_compactMode)
        {
            if (g_brWindow)
                FillRect(dc, &rc, g_brWindow);
            return 1;
        }

        /* Main content canvas */
        if (g_brWindow)
            FillRect(dc, &rc, g_brWindow);

        /* Left navigation sidebar */
        {
            RECT rail = {0, 0, NAV_LARGURA, rc.bottom};
            if (g_brSidebar)
                FillRect(dc, &rail, g_brSidebar);
        }

        /* Top header bar */
        {
            RECT hdr = {NAV_LARGURA, 0, rc.right, HEADER_ALTURA};
            if (g_brHeader)
                FillRect(dc, &hdr, g_brHeader);
        }

        /* Subtle 1px dividers (sidebar right & header bottom) */
        {
            HPEN pen = CreatePen(PS_SOLID, 1, g_ui.border);
            HPEN oldPen = (HPEN)SelectObject(dc, pen);
            MoveToEx(dc, NAV_LARGURA, 0, NULL);
            LineTo(dc, NAV_LARGURA, rc.bottom);
            MoveToEx(dc, NAV_LARGURA, HEADER_ALTURA, NULL);
            LineTo(dc, rc.right, HEADER_ALTURA);
            SelectObject(dc, oldPen);
            DeleteObject(pen);
        }

        /* Live status pill badge in header */
        {
            RECT badge = {NAV_LARGURA + 16, (HEADER_ALTURA - 24) / 2,
                          NAV_LARGURA + 158, (HEADER_ALTURA - 24) / 2 + 24};
            UiDrawStatusBadge(dc, badge, alertaGlobalAtivo);
        }

        return 1;
    }

    case WM_SETTINGCHANGE:
        if (g_uiThemeMode == UI_THEME_SYSTEM)
        {
            UiSetPaletteFromMode(UI_THEME_SYSTEM, 1);
            AplicarEstiloJanelaPrincipal();
        }
        return 0;

    case WM_CTLCOLORSTATIC:
    {
        HDC dc = (HDC)wParam;
        HWND ctl = (HWND)lParam;
        if (ctl == hAppTitle || ctl == hAppSubtitle)
        {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, ctl == hAppTitle ? g_ui.textPrimary : g_ui.textMuted);
            return (LRESULT)(g_brSidebar ? g_brSidebar : GetStockObject(NULL_BRUSH));
        }
        if (ctl == hEditEnergia || ctl == hEditVentoinhas || ctl == hEditSistema)
        {
            SetBkColor(dc, g_ui.bgInput);
            SetTextColor(dc, g_ui.textPrimary);
            return (LRESULT)(g_brInput ? g_brInput : GetStockObject(NULL_BRUSH));
        }
        SetBkColor(dc, g_ui.bgWindow);
        SetTextColor(dc, (ctl == hLabelProcCount || ctl == hLabelLigCount ||
                          ctl == hLanStatus || ctl == hTraceStatus || ctl == hDnsStatus ||
                          ctl == hLabelServicosCount || ctl == hLabelServicosDetails)
                             ? g_ui.textSecondary
                             : g_ui.textPrimary);
        return (LRESULT)(g_brWindow ? g_brWindow : GetStockObject(NULL_BRUSH));
    }

    case WM_CTLCOLOREDIT:
    {
        HDC dc = (HDC)wParam;
        SetBkColor(dc, g_ui.bgInput);
        SetTextColor(dc, g_ui.textPrimary);
        return (LRESULT)(g_brInput ? g_brInput : GetStockObject(NULL_BRUSH));
    }

    case WM_CTLCOLORBTN:
    {
        HDC dc = (HDC)wParam;
        SetBkColor(dc, g_ui.bgWindow);
        SetTextColor(dc, g_ui.textPrimary);
        return (LRESULT)(g_brWindow ? g_brWindow : GetStockObject(NULL_BRUSH));
    }

    case WM_SIZE:
        RedimensionarConteudo(hwnd);
        return 0;

    case WM_GETMINMAXINFO:
    {
        MINMAXINFO *mmi = (MINMAXINFO *)lParam;
        mmi->ptMinTrackSize.x = 880;
        mmi->ptMinTrackSize.y = 580;
        return 0;
    }

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;

        if (dis && dis->CtlType == ODT_BUTTON)
        {
            if (dis->CtlID >= TAB_RESUMO && dis->CtlID <= TAB_SISTEMA)
            {
                DesenharBotaoNavegacao(dis);
                return TRUE;
            }
            if (dis->CtlID == ID_TOGGLE_OVERLAY ||
                dis->CtlID == ID_CONFIG_OVERLAY ||
                dis->CtlID == ID_CYCLE_INTERVAL ||
                dis->CtlID == ID_CYCLE_THEME ||
                dis->CtlID == ID_TOGGLE_VOICE ||
                dis->CtlID == ID_REMOTE_DASH ||
                dis->CtlID == ID_SECURITY_INSP ||
                dis->CtlID == ID_NETPRO_SUITE ||
                dis->CtlID == ID_SYSLAB_SUITE ||
                dis->CtlID == ID_AUTOPILOT_SUITE ||
                dis->CtlID == ID_COMMAND_PALETTE ||
                dis->CtlID == IDC_CX_GEO_TOGGLE ||
                dis->CtlID == ID_EXPORT_GRAPH_PNG)
            {
                int isAccent = (dis->CtlID == ID_TOGGLE_OVERLAY && overlayAtivo) ||
                               (dis->CtlID == ID_TOGGLE_VOICE && TtsEstaAtivo()) ||
                               (dis->CtlID == ID_REMOTE_DASH && g_remRunning) ||
                               (dis->CtlID == ID_SECURITY_INSP && (g_secCamActiveCount > 0 || g_secMicActiveCount > 0)) ||
                               (dis->CtlID == ID_AUTOPILOT_SUITE && AutoPilot_IsProBalanceOn()) ||
                               (dis->CtlID == ID_COMMAND_PALETTE) ||
                               (dis->CtlID == IDC_CX_GEO_TOGGLE && g_geoMapMode);
                UiDrawToolbarButton(dis, isAccent);
                return TRUE;
            }
            if (dis->CtlID >= IDC_SETTINGS_HDR_ALERT && dis->CtlID <= IDC_SETTINGS_HDR_VOZ)
            {
                int sec = (int)dis->CtlID - IDC_SETTINGS_HDR_ALERT;
                UiDrawSettingsSectionHeader(dis, (sec >= 0 && sec < SETTINGS_SECTIONS) ? g_settingsOpen[sec] : 1);
                return TRUE;
            }
            if (dis->CtlID >= IDC_SETTINGS_THEME_DARK && dis->CtlID <= IDC_SETTINGS_THEME_SYS)
            {
                int modeMap[4] = {UI_THEME_DARK, UI_THEME_LIGHT, UI_THEME_OLED, UI_THEME_SYSTEM};
                int idx = (int)dis->CtlID - IDC_SETTINGS_THEME_DARK;
                UiDrawToolbarButton(dis, (idx >= 0 && idx < 4 && g_uiThemeMode == modeMap[idx]));
                return TRUE;
            }
            if ((dis->CtlID >= IDC_SETTINGS_ALERT && dis->CtlID <= IDC_SETTINGS_ALERT_HISTORY) ||
                (dis->CtlID >= IDC_SETTINGS_VOZ_TOGGLE && dis->CtlID <= IDC_SETTINGS_VOZ_NEXT) ||
                dis->CtlID == ID_SETTINGS_HELP)
            {
                int isAccent = (dis->CtlID == IDC_SETTINGS_OV_TOGGLE && overlayAtivo) ||
                               (dis->CtlID == IDC_SETTINGS_LOG && logAtivo) ||
                               (dis->CtlID == IDC_SETTINGS_VOZ_TOGGLE && TtsEstaAtivo());
                UiDrawToolbarButton(dis, isAccent);
                return TRUE;
            }
        }
        break;
    }

    case WM_NOTIFY:
    {
        NMHDR *hdr = (NMHDR *)lParam;

        if (!hdr)
            break;

        if (hdr->hwndFrom == hTab && hdr->code == TCN_SELCHANGE)
        {
            int indice = TabCtrl_GetCurSel(hTab);
            MostrarAba(indice);
            return 0;
        }

        /* Notificacoes do ListView de ligacoes */
        if (hListViewLig && hdr->hwndFrom == hListViewLig)
        {
            if (hdr->code == NM_CUSTOMDRAW)
            {
                NMLVCUSTOMDRAW *cd=(NMLVCUSTOMDRAW*)lParam;
                if(cd->nmcd.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if(cd->nmcd.dwDrawStage==CDDS_ITEMPREPAINT) {
                    int vi=(int)cd->nmcd.dwItemSpec;
                    if(vi>=0 && vi<g_cxVisiveis && g_conexoes[g_cxIdx[vi]].portaIncomum) { cd->clrText=g_ui.alertText; cd->clrTextBk=g_ui.alertBg; }
                    return CDRF_DODEFAULT;
                }
            }
            if (hdr->code == LVN_GETDISPINFOA)
            {
                LvLigGetDispInfo((NMLVDISPINFOA *)lParam);
                return 0;
            }
            if (hdr->code == LVN_COLUMNCLICK)
            {
                NMLISTVIEW *pnm = (NMLISTVIEW *)lParam;
                LvLigColumnClick(pnm->iSubItem);
                return 0;
            }
            if (hdr->code == NM_RCLICK)
            {
                NMITEMACTIVATE *pnm = (NMITEMACTIVATE *)lParam;
                if (pnm->iItem >= 0)
                    MenuContextoLigacao(hwnd, pnm->iItem);
                return 0;
            }
            if (hdr->code == NM_DBLCLK)
            {
                NMITEMACTIVATE *pnm = (NMITEMACTIVATE *)lParam;
                AbrirDetalheLigacao(pnm->iItem);
                return 0;
            }
        }

        /* Notificações do ListView de processos */
        if (hListViewProc && hdr->hwndFrom == hListViewProc)
        {
            if (hdr->code == LVN_GETDISPINFOA)
            {
                LvProcGetDispInfo((NMLVDISPINFOA *)lParam);
                return 0;
            }
            if (hdr->code == LVN_COLUMNCLICK)
            {
                NMLISTVIEW *pnm = (NMLISTVIEW *)lParam;
                LvProcColumnClick(pnm->iSubItem);
                return 0;
            }
            if (hdr->code == NM_DBLCLK)
            {
                NMITEMACTIVATE *pnm = (NMITEMACTIVATE *)lParam;
                if (pnm->iItem >= 0 && pnm->iItem < g_lvTotal)
                {
                    if (g_lvAgrupar && g_lvProcessos[pnm->iItem].instancias > 1)
                        MostrarInstanciasGrupo(g_lvProcessos[pnm->iItem].exeFile);
                    else
                        AbrirDetalheProcesso(g_lvProcessos[pnm->iItem].pid,
                                             g_lvProcessos[pnm->iItem].exeFile);
                }
                return 0;
            }

            /* --- NOVO CÓDIGO: Menu de Contexto (Right-Click) --- */
            if (hdr->code == NM_RCLICK)
            {
                NMITEMACTIVATE *pnm = (NMITEMACTIVATE *)lParam;
                if (pnm->iItem != -1 && pnm->iItem < g_lvTotal)
                {
                    if (g_lvAgrupar && g_lvProcessos[pnm->iItem].instancias > 1)
                    {
                        MenuContextoGrupo(hwnd, &g_lvProcessos[pnm->iItem]);
                        return 0;
                    }

                    MenuContextoProcesso(hwnd, &g_lvProcessos[pnm->iItem]);
                }
                return 0;
            }
        }

        break;
    }

    case WM_CLOSE:
        /* Minimiza para tray em vez de terminar */
        ShowWindow(hwnd, SW_HIDE);
        if (!trayIconAtivo)
        {
            Shell_NotifyIconA(NIM_ADD, &nid);
            trayIconAtivo = 1;
            /* Tooltip inicial imediato */
            AtualizarTooltipTray();
        }
        return 0;

    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_MINIMIZE)
        {
            ShowWindow(hwnd, SW_HIDE);

            if (!trayIconAtivo)
            {
                Shell_NotifyIconA(NIM_ADD, &nid);
                trayIconAtivo = 1;
                AtualizarTooltipTray();
            }

            return 0;
        }
        return DefWindowProc(hwnd, uMsg, wParam, lParam);

    case WM_TRAYICON:
        if ((lParam == WM_LBUTTONUP && g_trayConfig.restaurarComClique) ||
            (lParam == WM_LBUTTONDBLCLK && g_trayConfig.restaurarComDuploClique))
        {
            if (trayIconAtivo)
            {
                Shell_NotifyIconA(NIM_DELETE, &nid);
                trayIconAtivo = 0;
            }
            ShowWindow(hwnd, SW_SHOW);
            SetForegroundWindow(hwnd);
        }
        if (lParam == WM_RBUTTONUP)
        {
            HMENU hMenu = CreatePopupMenu();
            if (hMenu)
            {
                char cabecalho[64];
                snprintf(cabecalho, sizeof(cabecalho),
                         "CPU %.1f%% | RAM %.0f%%", ultimoCpuPercent, ultimoRamPercent);
                AppendMenuA(hMenu, MF_STRING | MF_GRAYED, 0, cabecalho);
                AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);

                AppendMenuA(hMenu, MF_STRING, ID_TRAY_RESTORE, "Restore window");
                AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);

                AppendMenuA(hMenu, MF_STRING | (overlayAtivo ? MF_CHECKED : MF_UNCHECKED),
                            ID_TOGGLE_OVERLAY, "Overlay [Ctrl+Shift+O]");
                AppendMenuA(hMenu, MF_STRING | (TtsEstaAtivo() ? MF_CHECKED : MF_UNCHECKED),
                            ID_TOGGLE_VOICE, "Voice synthesis [Ctrl+Shift+V]");
                AppendMenuA(hMenu, MF_STRING, ID_VOICE_READ_NOW, "Read summary now [Ctrl+R]");
                AppendMenuA(hMenu, MF_STRING, ID_CONFIG_ESTILO_MAIN, "Style & colors... [Ctrl+E]");
                AppendMenuA(hMenu, MF_STRING, ID_CONFIG_TRAY, "Configure tray...");
                AppendMenuA(hMenu, MF_STRING, ID_CONFIG_SETTINGS, "Settings... [Ctrl+D]");
                AppendMenuA(hMenu, MF_STRING, ID_REMOTE_DASH,
                            g_remRunning ? "Remote Mobile Dashboard (LIVE)..." : "Remote Mobile Dashboard...");
                AppendMenuA(hMenu, MF_STRING, ID_SECURITY_INSP, "Security & Privacy Inspector...");
                AppendMenuA(hMenu, MF_STRING, ID_NETPRO_SUITE, "NetPro Suite [Ctrl+N]...");
                AppendMenuA(hMenu, MF_STRING, ID_SYSLAB_SUITE, "SysLab Forensics & Benchmarks [Ctrl+F]...");
                AppendMenuA(hMenu, MF_STRING, ID_LATENCY_MONITOR, "Latency Monitor (Micro-Stutter) [Ctrl+J]...");
                AppendMenuA(hMenu, MF_STRING | (AutoPilot_IsProBalanceOn() ? MF_CHECKED : MF_UNCHECKED),
                            ID_AUTOPILOT_SUITE, "AutoPilot Rules & ProBalance [Ctrl+G]...");
                AppendMenuA(hMenu, MF_STRING, ID_COMMAND_PALETTE, "Command Palette [Ctrl+P]...");
                AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);

                AppendMenuA(hMenu, MF_STRING, ID_TOGGLE_LOG,
                            logAtivo ? "Stop CSV log" : "Start CSV log");
                AppendMenuA(hMenu, MF_STRING, ID_EXPORT_SNAPSHOT, "Export snapshot");
                AppendMenuA(hMenu, MF_STRING, ID_TOGGLE_COMPACT,
                            g_compactMode ? "Exit compact mode" : "Compact mode");
                AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);

                AppendMenuA(hMenu, MF_STRING, ID_TRAY_EXIT, "Exit");

                SetForegroundWindow(hwnd);

                POINT pt;
                GetCursorPos(&pt);
                TrackPopupMenu(hMenu,
                               TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RIGHTALIGN,
                               pt.x, pt.y, 0, hwnd, NULL);

                PostMessage(hwnd, WM_NULL, 0, 0);
                DestroyMenu(hMenu);
            }
        }
        return 0;

    case WM_LAN_SCAN_DONE:
    case WM_TRACE_HOP:
    case WM_TRACE_DONE:
    case WM_DNS_RESULT:
        RedeLocalMensagem(uMsg, wParam, lParam);
        return 0;

    case WM_SYSINFO_DONE:
        SistemaInfoMensagem(lParam);
        return 0;

    case WM_REMOTE_ACTION:
        RemoteDash_HandleAction(wParam, lParam);
        return 0;

    case WM_COMMAND:
        if (WM_ServicesCommand(
            hwnd,
            LOWORD(wParam),
            HIWORD(wParam)))
            return 0;
        if (RedeLocalComando(hwnd, LOWORD(wParam), HIWORD(wParam)))
            return 0;
        if (LOWORD(wParam) >= TAB_RESUMO &&
            LOWORD(wParam) <= TAB_SISTEMA &&
            HIWORD(wParam) == BN_CLICKED)
        {
            int indice = LOWORD(wParam) - TAB_RESUMO;
            TabCtrl_SetCurSel(hTab, indice);
            MostrarAba(indice);
            return 0;
        }
        if (LOWORD(wParam) == IDC_CHK_CX_ATIVAS &&
            HIWORD(wParam) == BN_CLICKED)
        {
            AtualizarLigacoes();
            return 0;
        }
        if (LOWORD(wParam) == IDC_CX_GEO_TOGGLE &&
            HIWORD(wParam) == BN_CLICKED)
        {
            GeoRadar_ToggleMode();
            return 0;
        }
        if (LOWORD(wParam) == ID_REMOTE_DASH &&
            HIWORD(wParam) == BN_CLICKED)
        {
            RemoteDash_OpenDialog(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_SECURITY_INSP &&
            HIWORD(wParam) == BN_CLICKED)
        {
            SecurityInspector_Open(hwnd, 0, 0, NULL);
            return 0;
        }
        if (LOWORD(wParam) == ID_NETPRO_SUITE)
        {
            NetPro_Open(hwnd, 0);
            return 0;
        }
        if (LOWORD(wParam) == ID_COMMAND_PALETTE)
        {
            CommandPalette_Open(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_AUTOPILOT_SUITE)
        {
            AutoPilot_Open(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_SYSLAB_SUITE)
        {
            SysLab_Open(hwnd, 0);
            return 0;
        }
        if (LOWORD(wParam) == ID_LATENCY_MONITOR)
        {
            LatencyMonitor_Open(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDC_EDIT_PESQUISA_CX &&
            HIWORD(wParam) == EN_CHANGE)
        {
            char kw[128] = {0};
            AtualizarLigacoes();
            if (hEditLig)
                GetWindowTextA(hEditLig, kw, (int)sizeof(kw));
            TtsAgendarPesquisa("connections", kw, g_cxVisiveis);
            return 0;
        }
        if (LOWORD(wParam) == IDC_CHK_AGRUPAR &&
            HIWORD(wParam) == BN_CLICKED)
        {
            DefinirAgrupamentoProcessos(
                Button_GetCheck(hChkAgrupar) == BST_CHECKED, 1);
            return 0;
        }
        if (LOWORD(wParam) == IDC_CHK_ARVORE &&
            HIWORD(wParam) == BN_CLICKED)
        {
            DefinirArvoreProcessos(
                Button_GetCheck(hChkArvore) == BST_CHECKED, 1);
            return 0;
        }
        if (LOWORD(wParam) == IDC_EDIT_PESQUISA_PROC &&
            HIWORD(wParam) == EN_CHANGE)
        {
            char kw[128] = {0};
            AtualizarListViewProcessos();
            if (hEditPesquisaProc)
                GetWindowTextA(hEditPesquisaProc, kw, (int)sizeof(kw));
            TtsAgendarPesquisa("processes", kw, g_lvTotal);
            return 0;
        }
        if (LOWORD(wParam) >= IDC_SETTINGS_HDR_ALERT &&
            LOWORD(wParam) <= IDC_SETTINGS_HDR_VOZ &&
            HIWORD(wParam) == BN_CLICKED)
        {
            int sec = (int)LOWORD(wParam) - IDC_SETTINGS_HDR_ALERT;
            if (sec >= 0 && sec < SETTINGS_SECTIONS)
            {
                g_settingsOpen[sec] = !g_settingsOpen[sec];
                RedimensionarConteudo(hwnd);
            }
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_ALERT)
        {
            MostrarDialogoAlertas(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_ALERT_HISTORY)
        {
            MostrarDialogoHistoricoAlertas(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_APAR)
        {
            MostrarDialogoEstiloPrincipal(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_OV_CFG)
        {
            MostrarDialogoConfigOverlay(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_OV_TOGGLE)
        {
            ToggleOverlay();
            TtsAnunciarAcao(overlayAtivo ? "Overlay enabled." : "Overlay disabled.");
            AtualizarDefinicoesVisibilidade();
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_TRAY)
        {
            MostrarDialogoConfigTray(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_INTERVAL)
        {
            CiclarIntervaloAtualizacao();
            AtualizarDefinicoesVisibilidade();
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_LOG)
        {
            if (logAtivo)
            {
                FecharLogCSV();
                TtsAnunciarAcao("CSV logging stopped.");
                MessageBoxA(hwnd, "CSV log stopped.", "WinMon", MB_OK | MB_ICONINFORMATION);
            }
            else
            {
                IniciarLogCSV();
                if (logAtivo)
                {
                    char msg[MAX_PATH + 64];
                    TtsAnunciarAcao("CSV logging started.");
                    snprintf(msg, sizeof(msg), "CSV log started:\n%s", logNomeFicheiro);
                    MessageBoxA(hwnd, msg, "WinMon", MB_OK | MB_ICONINFORMATION);
                }
            }
            AtualizarDefinicoesVisibilidade();
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_SNAPSHOT)
        {
            ExportarSnapshot();
            TtsAnunciarAcao("System snapshot exported.");
            return 0;
        }
        if (LOWORD(wParam) == ID_SETTINGS_HELP)
        {
            MostrarAjudaAtalhos(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_COMPACT)
        {
            ToggleCompactMode();
            return 0;
        }
        if (LOWORD(wParam) == ID_EXPORT_GRAPH_PNG)
        {
            if (abaAtual >= 1 && abaAtual <= 6)
            {
                HWND graph = (abaAtual == 1) ? hGraphCPU : (abaAtual == 2) ? hGraphRAM
                                                       : (abaAtual == 3)   ? hGraphTemp
                                                       : (abaAtual == 4)   ? hGraphDisk
                                                       : (abaAtual == 5)   ? hGraphNet
                                                                           : hGraphGPU;
                ExportarGraficoPNG(graph);
            }
            return 0;
        }
        if (LOWORD(wParam) == ID_TOGGLE_COMPACT)
        {
            ToggleCompactMode();
            return 0;
        }
        if (LOWORD(wParam) == ID_EXPORT_SNAPSHOT)
        {
            ExportarSnapshot();
            return 0;
        }
        if (LOWORD(wParam) == ID_SESSION_EXPORT)
        {
            SessaoExportarRelatorio();
            return 0;
        }
        if (LOWORD(wParam) == ID_SESSION_RESET)
        {
            if (MessageBoxA(hwnd, "Reset current session statistics?", "WinMon", MB_YESNO | MB_ICONQUESTION) == IDYES)
                SessaoResetar();
            return 0;
        }
        if (LOWORD(wParam) == ID_TOGGLE_LOG)
        {
            if (logAtivo)
            {
                FecharLogCSV();
                MessageBoxA(hwnd, "CSV log stopped.", "WinMon", MB_OK | MB_ICONINFORMATION);
            }
            else
            {
                IniciarLogCSV();
                if (logAtivo)
                {
                    char msg[MAX_PATH + 64];
                    snprintf(msg, sizeof(msg), "CSV log started:\n%s", logNomeFicheiro);
                    MessageBoxA(hwnd, msg, "WinMon", MB_OK | MB_ICONINFORMATION);
                }
            }
            return 0;
        }
        if (LOWORD(wParam) == ID_CONFIG_SETTINGS)
        {
            /* aba Definicoes (antes abria por engano a aba Processos) */
            TabCtrl_SetCurSel(hTab, 9);
            MostrarAba(9);
            return 0;
        }
        if (LOWORD(wParam) == ID_CONFIG_ALERTAS)
        {
            MostrarDialogoAlertas(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_CONFIG_ESTILO_MAIN)
        {
            MostrarDialogoEstiloPrincipal(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_CONFIG_TRAY)
        {
            MostrarDialogoConfigTray(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_TOGGLE_VOICE || LOWORD(wParam) == IDC_SETTINGS_VOZ_TOGGLE)
        {
            TtsToggle();
            AtualizarDefinicoesVisibilidade();
            return 0;
        }
        if (LOWORD(wParam) == ID_VOICE_READ_NOW || LOWORD(wParam) == IDC_SETTINGS_VOZ_READ)
        {
            TtsIniciar();
            TtsLerResumoAgora();
            return 0;
        }
        if (LOWORD(wParam) == ID_VOICE_NEXT || LOWORD(wParam) == IDC_SETTINGS_VOZ_NEXT)
        {
            TtsProximaVoz();
            return 0;
        }
        if (LOWORD(wParam) == ID_CONFIG_VOICE || LOWORD(wParam) == IDC_SETTINGS_VOZ_CFG)
        {
            MostrarDialogoConfigVoz(hwnd);
            AtualizarDefinicoesVisibilidade();
            return 0;
        }
        if (LOWORD(wParam) == ID_CYCLE_THEME)
        {
            int nextMode = (g_uiThemeMode + 1) % UI_THEME_COUNT;
            UiSetPaletteFromMode(nextMode, 1);
            GravarConfigVisual();
            AplicarEstiloJanelaPrincipal();
            AtualizarDefinicoesVisibilidade();
            return 0;
        }
        if (LOWORD(wParam) >= IDC_SETTINGS_THEME_DARK &&
            LOWORD(wParam) <= IDC_SETTINGS_THEME_SYS)
        {
            int modeMap[4] = {UI_THEME_DARK, UI_THEME_LIGHT, UI_THEME_OLED, UI_THEME_SYSTEM};
            int idx = (int)LOWORD(wParam) - IDC_SETTINGS_THEME_DARK;
            if (idx >= 0 && idx < 4)
            {
                UiSetPaletteFromMode(modeMap[idx], 1);
                GravarConfigVisual();
                AplicarEstiloJanelaPrincipal();
                AtualizarDefinicoesVisibilidade();
            }
            return 0;
        }
        if (LOWORD(wParam) == ID_CYCLE_INTERVAL)
        {
            CiclarIntervaloAtualizacao();
            return 0;
        }
        if (LOWORD(wParam) == ID_TOGGLE_OVERLAY)
        {
            ToggleOverlay();
            TtsAnunciarAcao(overlayAtivo ? "Overlay enabled." : "Overlay disabled.");
            AtualizarDefinicoesVisibilidade();
            return 0;
        }
        if (LOWORD(wParam) == ID_CONFIG_OVERLAY)
        {
            MostrarDialogoConfigOverlay(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_TRAY_RESTORE)
        {
            if (trayIconAtivo)
            {
                Shell_NotifyIconA(NIM_DELETE, &nid);
                trayIconAtivo = 0;
            }
            ShowWindow(hwnd, SW_SHOW);
            SetForegroundWindow(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_TRAY_EXIT)
        {
            DestroyWindow(hwnd);
            return 0;
        }
        return DefWindowProc(hwnd, uMsg, wParam, lParam);

    case WM_HOTKEY:
        if ((int)wParam == HOTKEY_ID_OVERLAY)
        {
            ToggleOverlay();
            TtsAnunciarAcao(overlayAtivo ? "Overlay enabled." : "Overlay disabled.");
            AtualizarDefinicoesVisibilidade();
        }
        else if ((int)wParam == HOTKEY_ID_COMPACT)
        {
            ToggleCompactMode();
            AtualizarDefinicoesVisibilidade();
        }
        else if ((int)wParam == HOTKEY_ID_MARKER)
        {
            SessaoAdicionarMarcador("Manual marker");
            EnviarBalloon("WinMon", "Session marker recorded (Ctrl+Shift+M).");
            TtsAnunciarAcao("Session marker recorded.");
            if (hGraphCPU) InvalidateRect(hGraphCPU, NULL, FALSE);
            if (hGraphRAM) InvalidateRect(hGraphRAM, NULL, FALSE);
            if (hGraphTemp) InvalidateRect(hGraphTemp, NULL, FALSE);
            if (hGraphDisk) InvalidateRect(hGraphDisk, NULL, FALSE);
            if (hGraphNet) InvalidateRect(hGraphNet, NULL, FALSE);
            if (hGraphGPU) InvalidateRect(hGraphGPU, NULL, FALSE);
        }
        else if ((int)wParam == HOTKEY_ID_VOICE)
        {
            TtsToggle();
            AtualizarDefinicoesVisibilidade();
        }
        return 0;

    case WM_DEVICECHANGE:
        if ((wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) && lParam != 0)
        {
            PDEV_BROADCAST_HDR hdr = (PDEV_BROADCAST_HDR)lParam;
            if (hdr->dbch_devicetype == DBT_DEVTYP_VOLUME)
            {
                PDEV_BROADCAST_VOLUME vol = (PDEV_BROADCAST_VOLUME)lParam;
                DWORD mask = vol->dbcv_unitmask;
                char letter = 0;
                int bit;
                for (bit = 0; bit < 26; bit++)
                {
                    if (mask & (1u << bit))
                    {
                        letter = (char)('A' + bit);
                        break;
                    }
                }
                TtsAnunciarDrive(letter, wParam == DBT_DEVICEARRIVAL ? 1 : 0);
            }
        }
        return TRUE;

    case WM_TIMER:
        if (wParam == TIMER_ID)
            AtualizarMonitor();
        else if (wParam == TIMER_ID_SEARCH_TTS)
            TtsExecutarPesquisaPendente();
        return 0;

    case WM_DESTROY:
        UnregisterHotKey(hwnd, HOTKEY_ID_OVERLAY);
        UnregisterHotKey(hwnd, HOTKEY_ID_COMPACT);
        UnregisterHotKey(hwnd, HOTKEY_ID_MARKER);
        UnregisterHotKey(hwnd, HOTKEY_ID_VOICE);
        TtsTerminar();
        RemoteDash_Cleanup();
        GeoRadar_Cleanup();
        SecurityInspector_Cleanup();
        NetPro_Cleanup();
        CommandPalette_Cleanup();
        AutoPilot_Cleanup();
        SysLab_Cleanup();
        LatencyMonitor_Cleanup();
        DeepProcInspector_Cleanup();
        KillTimer(hwnd, TIMER_ID);
        /* Nao destruir a lock nem finalizar Winsock enquanto um DNS inverso
           assíncrono ainda estiver em curso. */
        { int espera=0; while(InterlockedCompareExchange(&g_cxDnsThreads,0,0)>0 && espera<200) { Sleep(10); espera++; } }
        if(g_cxDnsLockReady && InterlockedCompareExchange(&g_cxDnsThreads,0,0)==0) { DeleteCriticalSection(&g_cxDnsLock); g_cxDnsLockReady=0; WSACleanup(); }
        PingWifiParar();
        free(g_sessionSamples); g_sessionSamples = NULL; g_sessionSampleCount = 0;
        if (g_sessionLockReady) { DeleteCriticalSection(&g_sessionLock); g_sessionLockReady = 0; }

        FecharOverlay();
        if (hProcessDetail && IsWindow(hProcessDetail))
            DestroyWindow(hProcessDetail);
        hProcessDetail = NULL;

        if (hQuery)
        {
            PdhCloseQuery(hQuery);
            hQuery = NULL;
        }

        if (hFontMonitor)
        {
            DeleteObject(hFontMonitor);
            hFontMonitor = NULL;
        }

        if (hFontUI)
        {
            DeleteObject(hFontUI);
            hFontUI = NULL;
        }
        UiDestroyResources();

        if (trayIconAtivo)
        {
            Shell_NotifyIconA(NIM_DELETE, &nid);
            trayIconAtivo = 0;
        }

        FecharLogCSV();
        TerminarWMI();

        if (hRichEditLib)
        {
            FreeLibrary(hRichEditLib);
            hRichEditLib = NULL;
        }

        WM_ServicesCleanup();
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

void AplicarVisibilidadeModoNormal(void)
{
    int i, j;

    if (!hMainWindow)
        return;

    for (i = 0; i < NUM_ABAS; i++)
        if (hNav[i])
            ShowWindow(hNav[i], SW_SHOW);

    if (hTab)
        ShowWindow(hTab, SW_SHOW);
    if (hEdit)
        ShowWindow(hEdit, SW_SHOW);
    if (hDashboard)
        ShowWindow(hDashboard, SW_SHOW);
    if (hBtnOverlay)
        ShowWindow(hBtnOverlay, SW_SHOW);
    if (hBtnCfgOverlay)
        ShowWindow(hBtnCfgOverlay, SW_SHOW);
    if (hBtnInterval)
        ShowWindow(hBtnInterval, SW_SHOW);
    if (hBtnTheme)
        ShowWindow(hBtnTheme, SW_SHOW);
    if (hBtnVoice)
        ShowWindow(hBtnVoice, SW_SHOW);
    if (hBtnRemote)
        ShowWindow(hBtnRemote, SW_SHOW);
    if (hBtnSecurity)
        ShowWindow(hBtnSecurity, SW_SHOW);
    if (hBtnNetPro)
        ShowWindow(hBtnNetPro, SW_SHOW);
    if (hBtnSysLab)
        ShowWindow(hBtnSysLab, SW_SHOW);
    if (hBtnAutoPilot)
        ShowWindow(hBtnAutoPilot, SW_SHOW);
    if (hBtnCmdPalette)
        ShowWindow(hBtnCmdPalette, SW_SHOW);
    if (hBtnEstiloMain)
        ShowWindow(hBtnEstiloMain, SW_SHOW);
    if (hBtnGraphPNG)
        ShowWindow(hBtnGraphPNG, SW_SHOW);

    if (hGraphCPU)
        ShowWindow(hGraphCPU, SW_SHOW);
    if (hGraphRAM)
        ShowWindow(hGraphRAM, SW_SHOW);
    if (hGraphTemp)
        ShowWindow(hGraphTemp, SW_SHOW);
    if (hGraphDisk)
        ShowWindow(hGraphDisk, SW_SHOW);
    if (hGraphNet)
        ShowWindow(hGraphNet, SW_SHOW);
    if (hGraphGPU)
        ShowWindow(hGraphGPU, SW_SHOW);
    if (hGraphProcesses)
        ShowWindow(hGraphProcesses, SW_SHOW);

    if (hPainelProcessos)
        ShowWindow(hPainelProcessos, SW_SHOW);
    if (hEditPesquisaProc)
        ShowWindow(hEditPesquisaProc, SW_SHOW);
    if (hLabelProcCount)
        ShowWindow(hLabelProcCount, SW_SHOW);
    if (hChkAgrupar)
        ShowWindow(hChkAgrupar, SW_SHOW);
    if (hChkArvore)
        ShowWindow(hChkArvore, SW_SHOW);
    if (hListViewProc)
        ShowWindow(hListViewProc, SW_SHOW);

    if (hSettingsTitle)
        ShowWindow(hSettingsTitle, SW_SHOW);
    for (i = 0; i < SETTINGS_SECTIONS; i++)
    {
        if (hSettingsHeaders[i])
            ShowWindow(hSettingsHeaders[i], SW_SHOW);
        for (j = 0; j < 4; j++)
            if (hSettingsActions[i][j])
                ShowWindow(hSettingsActions[i][j], SW_SHOW);
    }

    {
        HWND hBtnCfg = GetDlgItem(hMainWindow, ID_CONFIG_OVERLAY);
        if (hBtnCfg)
            ShowWindow(hBtnCfg, SW_SHOW);
    }
}

void ToggleCompactMode(void)
{
    RECT wa;

    if (!hMainWindow)
        return;

    if (!g_compactMode)
    {
        GetWindowRect(hMainWindow, &g_normalRect);
        g_normalStyle = GetWindowLongPtr(hMainWindow, GWL_STYLE);
        g_normalExStyle = GetWindowLongPtr(hMainWindow, GWL_EXSTYLE);

        g_compactMode = 1;
        if (hTab)
            ShowWindow(hTab, SW_HIDE);
        if (hEdit)
            ShowWindow(hEdit, SW_HIDE);
        if (hDashboard)
            ShowWindow(hDashboard, SW_HIDE);
        if (hAppTitle)
            ShowWindow(hAppTitle, SW_HIDE);
        if (hAppSubtitle)
            ShowWindow(hAppSubtitle, SW_HIDE);
        if (hAppStatus)
            ShowWindow(hAppStatus, SW_HIDE);
        if (hBtnOverlay)
            ShowWindow(hBtnOverlay, SW_HIDE);
        if (hBtnCfgOverlay)
            ShowWindow(hBtnCfgOverlay, SW_HIDE);
        if (hBtnInterval)
            ShowWindow(hBtnInterval, SW_HIDE);
        if (hBtnTheme)
            ShowWindow(hBtnTheme, SW_HIDE);
        if (hBtnVoice)
            ShowWindow(hBtnVoice, SW_HIDE);
        if (hBtnRemote)
            ShowWindow(hBtnRemote, SW_HIDE);
        if (hBtnSecurity)
            ShowWindow(hBtnSecurity, SW_HIDE);
        if (hBtnNetPro)
            ShowWindow(hBtnNetPro, SW_HIDE);
        if (hBtnSysLab)
            ShowWindow(hBtnSysLab, SW_HIDE);
        if (hBtnAutoPilot)
            ShowWindow(hBtnAutoPilot, SW_HIDE);
        if (hBtnCmdPalette)
            ShowWindow(hBtnCmdPalette, SW_HIDE);
        if (hBtnEstiloMain)
            ShowWindow(hBtnEstiloMain, SW_HIDE);
        if (hBtnGraphPNG)
            ShowWindow(hBtnGraphPNG, SW_HIDE);
        for (int i = 0; i < 4; i++)
            if (hSettingsThemeBtns[i])
                ShowWindow(hSettingsThemeBtns[i], SW_HIDE);
        for (int i = 0; i < NUM_ABAS; i++)
            if (hNav[i])
                ShowWindow(hNav[i], SW_HIDE);
        if (hGraphCPU)
            ShowWindow(hGraphCPU, SW_HIDE);
        if (hGraphRAM)
            ShowWindow(hGraphRAM, SW_HIDE);
        if (hGraphTemp)
            ShowWindow(hGraphTemp, SW_HIDE);
        if (hGraphDisk)
            ShowWindow(hGraphDisk, SW_HIDE);
        if (hGraphNet)
            ShowWindow(hGraphNet, SW_HIDE);
        if (hGraphGPU)
            ShowWindow(hGraphGPU, SW_HIDE);
        if (hGraphProcesses)
            ShowWindow(hGraphProcesses, SW_HIDE);
        if (hPainelProcessos)
            ShowWindow(hPainelProcessos, SW_HIDE);
        if (hEditPesquisaProc)
            ShowWindow(hEditPesquisaProc, SW_HIDE);
        if (hLabelProcCount)
            ShowWindow(hLabelProcCount, SW_HIDE);
        if (hChkAgrupar)
            ShowWindow(hChkAgrupar, SW_HIDE);
        if (hChkArvore)
            ShowWindow(hChkArvore, SW_HIDE);
        if (hListViewProc)
            ShowWindow(hListViewProc, SW_HIDE);
        if (hPainelLig)
            ShowWindow(hPainelLig, SW_HIDE);
        if (hEditLig)
            ShowWindow(hEditLig, SW_HIDE);
        if (hChkLigAtivas)
            ShowWindow(hChkLigAtivas, SW_HIDE);
        if (hLabelLigCount)
            ShowWindow(hLabelLigCount, SW_HIDE);
        if (hListViewLig)
            ShowWindow(hListViewLig, SW_HIDE);
        if (hBtnGeoToggle)
            ShowWindow(hBtnGeoToggle, SW_HIDE);
        if (hGeoRadarPanel)
            ShowWindow(hGeoRadarPanel, SW_HIDE);
        if (hEditEnergia)
            ShowWindow(hEditEnergia, SW_HIDE);
        if (hEditVentoinhas)
            ShowWindow(hEditVentoinhas, SW_HIDE);
        if (hEditSistema)
            ShowWindow(hEditSistema, SW_HIDE);
        if (hSettingsTitle)
            ShowWindow(hSettingsTitle, SW_HIDE);
        for (int i = 0; i < SETTINGS_SECTIONS; i++)
            for (int j = 0; j < 4; j++)
                if (hSettingsActions[i][j])
                    ShowWindow(hSettingsActions[i][j], SW_HIDE);
        for (int i = 0; i < SETTINGS_SECTIONS; i++)
            if (hSettingsHeaders[i])
                ShowWindow(hSettingsHeaders[i], SW_HIDE);
        {
            HWND hBtnCfg = GetDlgItem(hMainWindow, ID_CONFIG_OVERLAY);
            if (hBtnCfg)
                ShowWindow(hBtnCfg, SW_HIDE);
        }

        SetWindowLongPtr(hMainWindow, GWL_STYLE,
                         WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX);
        SetWindowLongPtr(hMainWindow, GWL_EXSTYLE,
                         g_normalExStyle | WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
        SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
        SetWindowPos(hMainWindow, HWND_TOPMOST,
                     wa.right - COMPACT_WIDTH - 12,
                     wa.bottom - COMPACT_HEIGHT - 12,
                     COMPACT_WIDTH, COMPACT_HEIGHT,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        if (hCompact)
            ShowWindow(hCompact, SW_SHOW);
        SetWindowTextA(hMainWindow, alertaGlobalAtivo ? "WinMon — Compact  [!]" : "WinMon — Compact");
        AtualizarCompacto();
    }
    else
    {
        g_compactMode = 0;
        if (hCompact)
            ShowWindow(hCompact, SW_HIDE);
        SetWindowLongPtr(hMainWindow, GWL_STYLE, g_normalStyle);
        SetWindowLongPtr(hMainWindow, GWL_EXSTYLE, g_normalExStyle);
        SetWindowPos(hMainWindow, NULL,
                     g_normalRect.left, g_normalRect.top,
                     g_normalRect.right - g_normalRect.left,
                     g_normalRect.bottom - g_normalRect.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOZORDER);
        AplicarVisibilidadeModoNormal();
        if (hAppTitle)
            ShowWindow(hAppTitle, SW_SHOW);
        if (hAppSubtitle)
            ShowWindow(hAppSubtitle, SW_SHOW);
        if (hAppStatus)
            ShowWindow(hAppStatus, SW_SHOW);
        SetWindowTextA(hMainWindow,
                       alertaGlobalAtivo ? "WinMon — System Monitor  [!] ALERT" : "WinMon — System Monitor");
        MostrarAba(abaAtual);
        RedimensionarConteudo(hMainWindow);
    }
}

void AtualizarCompacto(void)
{
    if (hCompact && g_compactMode)
        InvalidateRect(hCompact, NULL, FALSE);
}

LRESULT CALLBACK CompactProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)wParam;
    (void)lParam;
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC hdc;
        HBITMAP bmp, oldBmp;
        HBRUSH bg;
        HFONT oldFont;
        int i, cw, ch;
        const char *lab[6] = {"CPU", "RAM", "TEMP", "GPU", "DISK", "NET"};
        COLORREF accents[6] = {
            g_mainConfig.corGraficoCpu,
            g_mainConfig.corGraficoRam,
            RGB(245, 158, 11),
            g_mainConfig.corGraficoGpu,
            g_mainConfig.corGraficoDiscoRead,
            g_mainConfig.corGraficoNetDown};
        char val[6][64];

        GetClientRect(hwnd, &rc);
        hdc = CreateCompatibleDC(paint);
        bmp = CreateCompatibleBitmap(paint, rc.right, rc.bottom);
        if (!hdc || !bmp)
        {
            if (hdc) DeleteDC(hdc);
            if (bmp) DeleteObject(bmp);
            EndPaint(hwnd, &ps);
            return 0;
        }
        oldBmp = (HBITMAP)SelectObject(hdc, bmp);

        bg = CreateSolidBrush(alertaGlobalAtivo ? g_ui.alertBg : g_ui.bgWindow);
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);

        snprintf(val[0], 64, "%.1f%%", ultimoCpuPercent);
        snprintf(val[1], 64, "%.0f%%", ultimoRamPercent);
        snprintf(val[2], 64, "%.1f C", ObterTemperaturaMaxima());
        snprintf(val[3], 64, "%.1f%%", ultimoGpuPercent);
        snprintf(val[4], 64, "%.1f MB/s", (ultimoDiskRead + ultimoDiskWrite) / 1048576.0);
        snprintf(val[5], 64, "%.1f MB/s", (ultimoNetDown + ultimoNetUp) / 1048576.0);

        SetBkMode(hdc, TRANSPARENT);
        oldFont = (HFONT)SelectObject(hdc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(hdc, alertaGlobalAtivo ? g_ui.alertText : g_ui.textPrimary);
        {
            RECT t = {12, 8, rc.right - 120, 28};
            DrawTextA(hdc, alertaGlobalAtivo ? "WinMon  |  ALERT" : "WinMon  |  Compact", -1, &t,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
        SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(hdc, g_ui.textMuted);
        {
            RECT t = {rc.right - 140, 8, rc.right - 12, 28};
            DrawTextA(hdc, "Double-click: open", -1, &t, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        }

        cw = (rc.right - 24 - 12) / 3;
        ch = (rc.bottom - 44 - 8) / 2;
        if (cw < 60) cw = 60;
        if (ch < 38) ch = 38;

        for (i = 0; i < 6; i++)
        {
            int col = i % 3, row = i / 3;
            RECT card = {
                12 + col * (cw + 6),
                34 + row * (ch + 6),
                12 + col * (cw + 6) + cw,
                34 + row * (ch + 6) + ch};
            RECT a = {card.left + 10, card.top + 6, card.right - 8, card.top + 22};
            RECT b = {card.left + 10, card.top + 20, card.right - 8, card.bottom - 6};
            RECT bar = {card.left + 8, card.bottom - 4, card.right - 8, card.bottom - 2};

            UiDrawRoundedRect(hdc, card, 8, g_ui.bgCard, g_ui.border, 1);
            UiDrawRoundedRect(hdc, bar, 2, accents[i], accents[i], 0);

            SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextA(hdc, lab[i], -1, &a, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

            SelectObject(hdc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(hdc, g_ui.textPrimary);
            DrawTextA(hdc, val[i], -1, &b, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        SelectObject(hdc, oldFont);
        BitBlt(paint, 0, 0, rc.right, rc.bottom, hdc, 0, 0, SRCCOPY);
        SelectObject(hdc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONUP:
        ToggleCompactMode();
        return 0;
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

/* ------------------------------------------------------------------------- */
/* Historico de alertas                                                      */
/* ------------------------------------------------------------------------- */
static void PreencherListaAlertas(HWND hList)
{
    int i;
    char linha[192];
    const SYSTEMTIME *t;
    SendMessageA(hList, LB_RESETCONTENT, 0, 0);
    /* mais recentes primeiro */
    for (i = g_alertHistoryCount - 1; i >= 0; i--)
    {
        t = &g_alertHistory[i].timestamp;
        snprintf(linha, sizeof(linha), "%02d/%02d/%04d %02d:%02d:%02d  |  %s  %.1f (limit %.1f) - Culprit: %s",
                 t->wDay, t->wMonth, t->wYear, t->wHour, t->wMinute, t->wSecond,
                 g_alertHistory[i].recurso, g_alertHistory[i].valor, g_alertHistory[i].limite, g_alertHistory[i].culpado);
        SendMessageA(hList, LB_ADDSTRING, 0, (LPARAM)linha);
    }
}

static LRESULT CALLBACK AlertHistoryProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    static HWND hList = NULL;
    static unsigned revMostrada = 0;
    (void)lParam;
    switch (msg)
    {
    case WM_CREATE:
        hList = CreateWindowExA(WS_EX_CLIENTEDGE, "LISTBOX", "",
                                WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOINTEGRALHEIGHT,
                                10, 10, 540, 300, hwnd, NULL, GetModuleHandle(NULL), NULL);
        CreateWindowExA(0, "BUTTON", "Clear history", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                        10, 320, 130, 28, hwnd, (HMENU)(UINT_PTR)IDC_ALERT_HISTORY_CLEAR,
                        GetModuleHandle(NULL), NULL);
        PreencherListaAlertas(hList);
        revMostrada = g_alertHistoryRev;
        SetTimer(hwnd, 1, 1000, NULL);
        return 0;
    case WM_TIMER:
        if (hList && revMostrada != g_alertHistoryRev)
        {
            PreencherListaAlertas(hList);
            revMostrada = g_alertHistoryRev;
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_ALERT_HISTORY_CLEAR && HIWORD(wParam) == BN_CLICKED)
        {
            g_alertHistoryCount = 0;
            g_alertHistoryRev++;
            AlertaLimparFicheiro();
            if (hList)
            {
                PreencherListaAlertas(hList);
                revMostrada = g_alertHistoryRev;
            }
            return 0;
        }
        break;
    case WM_CLOSE:
        KillTimer(hwnd, 1);
        hAlertHistory = NULL;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void MostrarDialogoHistoricoAlertas(HWND hwndPai)
{
    if (hAlertHistory && IsWindow(hAlertHistory))
    {
        ShowWindow(hAlertHistory, SW_SHOW);
        SetForegroundWindow(hAlertHistory);
        return;
    }
    hAlertHistory = CreateWindowExA(WS_EX_DLGMODALFRAME, "WinMonAlertHistoryClass",
                                    "WinMon — Alert History",
                                    WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                    CW_USEDEFAULT, CW_USEDEFAULT, 575, 390,
                                    hwndPai, NULL, GetModuleHandle(NULL), NULL);
    if (hAlertHistory)
        UiApplyWindowFrame(hAlertHistory);
}

/* ------------------------------------------------------------------------- */
/* WinMain                                                                   */
/* ------------------------------------------------------------------------- */

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                   LPSTR lpCmdLine, int nCmdShow)
{
    const char CLASS_NAME[] = "HardwareMonitorClassV6";
    WNDCLASSA wc;
    HWND hwnd;
    ACCEL accels[] = {
        {FVIRTKEY | FCONTROL, 'S', ID_EXPORT_SNAPSHOT},
        {FVIRTKEY | FCONTROL, 'L', ID_TOGGLE_LOG},
        {FVIRTKEY | FCONTROL, 'A', ID_CONFIG_ALERTAS},
        {FVIRTKEY | FCONTROL, 'E', ID_CONFIG_ESTILO_MAIN},
        {FVIRTKEY | FCONTROL, 'O', ID_TOGGLE_OVERLAY},
        {FVIRTKEY | FCONTROL, 'D', ID_CONFIG_SETTINGS},
        {FVIRTKEY | FCONTROL, 'K', ID_TOGGLE_COMPACT},
        {FVIRTKEY | FCONTROL, 'R', ID_VOICE_READ_NOW},
        {FVIRTKEY | FCONTROL, 'N', ID_NETPRO_SUITE},
        {FVIRTKEY | FCONTROL, 'P', ID_COMMAND_PALETTE},
        {FVIRTKEY | FCONTROL, 'G', ID_AUTOPILOT_SUITE},
        {FVIRTKEY | FCONTROL, 'F', ID_SYSLAB_SUITE},
        {FVIRTKEY | FCONTROL, 'J', ID_LATENCY_MONITOR}};
    HACCEL hAccel;
    MSG msg;

    HMODULE hUser32 = GetModuleHandleA("user32.dll");
    HANDLE hInstanceMutex = NULL;

    (void)hPrevInstance;

    /* Restrict DLL search order to System32 to prevent local DLL hijacking */
    {
        HMODULE hK32 = GetModuleHandleA("kernel32.dll");
        if (hK32)
        {
            typedef BOOL(WINAPI * SetDefDllDirFunc)(DWORD);
            SetDefDllDirFunc pSetDef = (SetDefDllDirFunc)(void *)GetProcAddress(hK32, "SetDefaultDllDirectories");
            if (pSetDef)
                pSetDef(LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
    }

    int flagOverlay = (lpCmdLine &&
                       (strstr(lpCmdLine, "--overlay") != NULL ||
                        strstr(lpCmdLine, "-overlay") != NULL));

    hInstanceMutex = CreateMutexW(
        NULL, TRUE, L"Local\\WinMon-HardwareMonitor-V6");

    if (!hInstanceMutex || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (hInstanceMutex)
            CloseHandle(hInstanceMutex);
        return 0;
    }

    if (hUser32)
    {
        typedef BOOL(WINAPI * SetDpiCtxFunc)(DPI_AWARENESS_CONTEXT);
        SetDpiCtxFunc pSetDpiCtx =
            (SetDpiCtxFunc)GetProcAddress(
                hUser32, "SetProcessDpiAwarenessContext");

        if (pSetDpiCtx)
            pSetDpiCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        else
            SetProcessDPIAware();
    }
    else
    {
        SetProcessDPIAware();
    }

    {
        WNDCLASSA compactClass;
        ZeroMemory(&compactClass, sizeof(compactClass));
        compactClass.lpfnWndProc = CompactProc;
        compactClass.hInstance = hInstance;
        compactClass.lpszClassName = "WinMonCompactClass";
        compactClass.hCursor = LoadCursor(NULL, IDC_ARROW);
        compactClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        RegisterClassA(&compactClass);
    }

    {
        WNDCLASSA alertClass;
        ZeroMemory(&alertClass, sizeof(alertClass));
        alertClass.lpfnWndProc = AlertHistoryProc;
        alertClass.hInstance = hInstance;
        alertClass.lpszClassName = "WinMonAlertHistoryClass";
        alertClass.hCursor = LoadCursor(NULL, IDC_ARROW);
        alertClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        RegisterClassA(&alertClass);
    }

    {
        WNDCLASSA graphClass;
        ZeroMemory(&graphClass, sizeof(graphClass));

        graphClass.lpfnWndProc = GraphProc;
        graphClass.hInstance = hInstance;
        graphClass.lpszClassName = "HardwareMonitorGraph";
        graphClass.hCursor = LoadCursor(NULL, IDC_ARROW);
        graphClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

        RegisterClassA(&graphClass);
    }

    {
        WNDCLASSA dashboardClass;
        ZeroMemory(&dashboardClass, sizeof(dashboardClass));

        dashboardClass.lpfnWndProc = DashboardProc;
        dashboardClass.hInstance = hInstance;
        dashboardClass.lpszClassName = "HardwareMonitorDashboard";
        dashboardClass.hCursor = LoadCursor(NULL, IDC_ARROW);
        dashboardClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

        RegisterClassA(&dashboardClass);
    }

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = CLASS_NAME;
    wc.hIcon = LoadIconA(hInstance, MAKEINTRESOURCEA(101));
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);

    RegisterClassA(&wc);

    hwnd = CreateWindowExA(
        0, CLASS_NAME,
        "Hardware & System Monitor (Win32) v6",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
            WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        1180, 780,
        NULL, NULL, hInstance, NULL);

    if (!hwnd)
        return 0;

    hAccel = CreateAcceleratorTableA(accels, (int)(sizeof(accels) / sizeof(accels[0])));

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    if (flagOverlay)
        CriarOverlay();

    ZeroMemory(&msg, sizeof(msg));

    while (GetMessageA(&msg, NULL, 0, 0))
    {
        if (!TranslateAcceleratorA(hwnd, hAccel, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    if (hAccel)
        DestroyAcceleratorTable(hAccel);

    if (hInstanceMutex)
        CloseHandle(hInstanceMutex);

    return (int)msg.wParam;
}