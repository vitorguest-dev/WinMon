#include "../exocet.h"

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
        /* Ctrl+Shift+Space ativa o Push-to-Talk de comandos por voz (quando ativado). */
        RegisterHotKey(hwnd, HOTKEY_ID_PTT, HOTKEY_MOD_PTT, HOTKEY_VK_PTT);
        /* Ctrl+Shift+T fixa/desafixa a janela ativa no topo (Always-on-Top). */
        RegisterHotKey(hwnd, HOTKEY_ID_PIN_WIN, HOTKEY_MOD_PIN_WIN, HOTKEY_VK_PIN_WIN);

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
        if (ctl == hEditEnergia || ctl == hEditVentoinhas || ctl == hEditSistema ||
            ctl == hSettingsFeaturesEdit)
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
        if (g_compactMode)
        {
            mmi->ptMinTrackSize.x = 320;
            mmi->ptMinTrackSize.y = 160;
        }
        else
        {
            mmi->ptMinTrackSize.x = 880;
            mmi->ptMinTrackSize.y = 580;
        }
        return 0;
    }

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;

        if (dis && dis->CtlType == ODT_BUTTON)
        {
            if (dis->CtlID >= TAB_RESUMO && dis->CtlID <= TAB_TOPOLOGIA)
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
                dis->CtlID == ID_SETTINGS_HELP ||
                dis->CtlID == IDC_SETTINGS_EXIT)
            {
                int isAccent = (dis->CtlID == IDC_SETTINGS_EXIT) ? 2
                               : ((dis->CtlID == IDC_SETTINGS_OV_TOGGLE && overlayAtivo) ||
                                  (dis->CtlID == IDC_SETTINGS_LOG && logAtivo) ||
                                  (dis->CtlID == IDC_SETTINGS_VOZ_TOGGLE && TtsEstaAtivo()));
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
        if (!Popout_IsTabDetached(0)) UiBackBufferFree(&g_uiDashBB);
        if (!Popout_AnyGraphDetached()) UiBackBufferFree(&g_uiGraphBB);
        UiBackBufferFree(&g_uiBtnBB);
        if (!Popout_IsTabDetached(8)) GeoRadar_ReleaseGdiBuffers();
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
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
            if (!Popout_IsTabDetached(0)) UiBackBufferFree(&g_uiDashBB);
            if (!Popout_AnyGraphDetached()) UiBackBufferFree(&g_uiGraphBB);
            UiBackBufferFree(&g_uiBtnBB);
            if (!Popout_IsTabDetached(8)) GeoRadar_ReleaseGdiBuffers();
            SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);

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
            if (!g_compactMode && abaAtual == 8)
                GeoRadar_SetVisible(1);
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
            LOWORD(wParam) <= TAB_TOPOLOGIA &&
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
        if (LOWORD(wParam) == ID_TIMETRAVEL_DVR)
        {
            Dvr_Open(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_CONTROL_CENTER)
        {
            ControlCenter_Open(hwnd, 0);
            return 0;
        }
        if (LOWORD(wParam) == ID_PROFILES_LAB)
        {
            ProfilesLab_Open(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_STORAGE_LAB)
        {
            StorageLab_Open(hwnd, 0);
            return 0;
        }
        if (LOWORD(wParam) == ID_GAMING_POWER_LAB)
        {
            GamingPower_Open(hwnd, 0);
            return 0;
        }
        if (LOWORD(wParam) == ID_FORENSICS_PRO)
        {
            ForensicsPro_Open(hwnd, 0);
            return 0;
        }
        if (LOWORD(wParam) == ID_WINDOW_MANAGER)
        {
            WindowManager_Open(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_WM_AUTOTILE_CMD)
        {
            WindowManager_AutoTileCurrentMonitor();
            return 0;
        }
        if (LOWORD(wParam) == ID_WM_SOLO_CMD)
        {
            WindowManager_FocusModeSolo(NULL);
            return 0;
        }
        if (LOWORD(wParam) == ID_POPOUT_CURRENT)
        {
            Popout_ToggleTab(abaAtual);
            return 0;
        }
        if (LOWORD(wParam) == ID_POPOUT_REDOCK_ALL)
        {
            Popout_RedockAll();
            return 0;
        }
        if (LOWORD(wParam) >= ID_POPOUT_TAB_BASE && LOWORD(wParam) < ID_POPOUT_TAB_BASE + 9)
        {
            Popout_ToggleTab((int)(LOWORD(wParam) - ID_POPOUT_TAB_BASE));
            return 0;
        }
        if (LOWORD(wParam) == ID_PC_XRAY)
        {
            PcXray_Open(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_CONSTELLATION)
        {
            Constellation_Open(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_LOCAL_COPILOT)
        {
            LocalCopilot_Open(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_WEBHOOK_CONFIG)
        {
            Webhook_OpenConfigDialog(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_VOICE_COMMS)
        {
            TtsAbrirCommsConsole(hwnd);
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
                MessageBoxA(hwnd, "CSV log stopped.", "EXOCET", MB_OK | MB_ICONINFORMATION);
            }
            else
            {
                IniciarLogCSV();
                if (logAtivo)
                {
                    char msg[MAX_PATH + 64];
                    TtsAnunciarAcao("CSV logging started.");
                    snprintf(msg, sizeof(msg), "CSV log started:\n%s", logNomeFicheiro);
                    MessageBoxA(hwnd, msg, "EXOCET", MB_OK | MB_ICONINFORMATION);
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
        if (LOWORD(wParam) == IDC_SETTINGS_CREDITS)
        {
            MostrarDialogoCreditos(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDC_SETTINGS_EXIT)
        {
            DestroyWindow(hwnd);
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
            if (MessageBoxA(hwnd, "Reset current session statistics?", "EXOCET", MB_YESNO | MB_ICONQUESTION) == IDYES)
                SessaoResetar();
            return 0;
        }
        if (LOWORD(wParam) == ID_TOGGLE_LOG)
        {
            if (logAtivo)
            {
                FecharLogCSV();
                MessageBoxA(hwnd, "CSV log stopped.", "EXOCET", MB_OK | MB_ICONINFORMATION);
            }
            else
            {
                IniciarLogCSV();
                if (logAtivo)
                {
                    char msg[MAX_PATH + 64];
                    snprintf(msg, sizeof(msg), "CSV log started:\n%s", logNomeFicheiro);
                    MessageBoxA(hwnd, msg, "EXOCET", MB_OK | MB_ICONINFORMATION);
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
            if (!g_compactMode && abaAtual == 8)
                GeoRadar_SetVisible(1);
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
            EnviarBalloon("EXOCET", "Session marker recorded (Ctrl+Shift+M).");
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
        else if ((int)wParam == HOTKEY_ID_PTT)
        {
            TtsTriggerPtt();
        }
        else if ((int)wParam == HOTKEY_ID_PIN_WIN)
        {
            WindowManager_TogglePinForeground();
        }
        return 0;

    case WM_TTS_PTT_RESULT:
        TtsOnPttResult();
        return 0;

    case WM_TTS_CAPTION_CHANGED:
        if (overlayAtivo && hOverlay)
        {
            RecalcOverlaySize();
            InvalidateRect(hOverlay, NULL, FALSE);
        }
        return 0;

    case WM_DEVICECHANGE:
        ControlCenter_OnDeviceChange(wParam, lParam);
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

    case WM_CONTEXTMENU:
        Popout_HandleNavContextMenu(hwnd, (HWND)wParam, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_DESTROY:
        UnregisterHotKey(hwnd, HOTKEY_ID_OVERLAY);
        UnregisterHotKey(hwnd, HOTKEY_ID_COMPACT);
        UnregisterHotKey(hwnd, HOTKEY_ID_MARKER);
        UnregisterHotKey(hwnd, HOTKEY_ID_VOICE);
        UnregisterHotKey(hwnd, HOTKEY_ID_PTT);
        UnregisterHotKey(hwnd, HOTKEY_ID_PIN_WIN);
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
        Dvr_Cleanup();
        ControlCenter_Cleanup();
        ProfilesLab_Cleanup();
        StorageLab_Cleanup();
        GamingPower_Cleanup();
        ForensicsPro_Cleanup();
        WindowManager_Cleanup();
        Popout_Cleanup();
        PcXray_Cleanup();
        Constellation_Cleanup();
        LocalCopilot_Cleanup();
        TtsCommsCleanup();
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
        Topology_Cleanup();
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

static int g_normalWasMaximized = 0;

static BOOL CALLBACK CompactHideChildProc(HWND child, LPARAM lParam)
{
    HWND keep = (HWND)lParam;
    if (GetParent(child) == hMainWindow && child != keep)
        ShowWindow(child, SW_HIDE);
    return TRUE;
}

void AplicarVisibilidadeModoNormal(void)
{
    int i;

    if (!hMainWindow)
        return;

    /* Show ONLY persistent chrome (sidebar + top header buttons).
       Active tab content is restored cleanly by MostrarAba(abaAtual). */
    for (i = 0; i < NUM_ABAS; i++)
        if (hNav[i])
            ShowWindow(hNav[i], SW_SHOW);

    if (hAppTitle)      ShowWindow(hAppTitle, SW_SHOW);
    if (hAppSubtitle)   ShowWindow(hAppSubtitle, SW_SHOW);
    if (hBtnOverlay)    ShowWindow(hBtnOverlay, SW_SHOW);
    if (hBtnCfgOverlay) ShowWindow(hBtnCfgOverlay, SW_SHOW);
    if (hBtnInterval)   ShowWindow(hBtnInterval, SW_SHOW);
    if (hBtnTheme)      ShowWindow(hBtnTheme, SW_SHOW);
    if (hBtnVoice)      ShowWindow(hBtnVoice, SW_SHOW);
    if (hBtnRemote)     ShowWindow(hBtnRemote, SW_SHOW);
    if (hBtnSecurity)   ShowWindow(hBtnSecurity, SW_SHOW);
    if (hBtnNetPro)     ShowWindow(hBtnNetPro, SW_SHOW);
    if (hBtnSysLab)     ShowWindow(hBtnSysLab, SW_SHOW);
    if (hBtnAutoPilot)  ShowWindow(hBtnAutoPilot, SW_SHOW);
    if (hBtnCmdPalette) ShowWindow(hBtnCmdPalette, SW_SHOW);
    if (hTab)           ShowWindow(hTab, SW_HIDE);
    if (hBtnEstiloMain) ShowWindow(hBtnEstiloMain, SW_HIDE);
    if (hGraphProcesses) ShowWindow(hGraphProcesses, SW_HIDE);
}

void ToggleCompactMode(void)
{
    RECT wa;

    if (!hMainWindow)
        return;

    if (!g_compactMode)
    {
        WINDOWPLACEMENT wp;
        ZeroMemory(&wp, sizeof(wp));
        wp.length = sizeof(wp);
        if (GetWindowPlacement(hMainWindow, &wp))
        {
            g_normalRect = wp.rcNormalPosition;
            g_normalWasMaximized = (wp.showCmd == SW_SHOWMAXIMIZED) ? 1 : 0;
        }
        else
        {
            GetWindowRect(hMainWindow, &g_normalRect);
            g_normalWasMaximized = IsZoomed(hMainWindow) ? 1 : 0;
        }

        /* Validate saved normal rect so it is never collapsed or off-screen */
        if ((g_normalRect.right - g_normalRect.left) < 880 ||
            (g_normalRect.bottom - g_normalRect.top) < 580)
        {
            SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
            g_normalRect.left   = wa.left + 80;
            g_normalRect.top    = wa.top + 60;
            g_normalRect.right  = g_normalRect.left + 1140;
            g_normalRect.bottom = g_normalRect.top + 740;
        }

        g_normalStyle = (GetWindowLongPtr(hMainWindow, GWL_STYLE) | WS_OVERLAPPEDWINDOW | WS_VISIBLE) &
                        ~(LONG_PTR)(WS_MINIMIZE | WS_MAXIMIZE);
        g_normalExStyle = GetWindowLongPtr(hMainWindow, GWL_EXSTYLE) &
                          ~(LONG_PTR)(WS_EX_TOPMOST | WS_EX_TOOLWINDOW);

        /* Must set g_compactMode = 1 BEFORE SetWindowPos so WM_GETMINMAXINFO allows compact size */
        g_compactMode = 1;
        EnumChildWindows(hMainWindow, CompactHideChildProc, (LPARAM)hCompact);

        /* Restore from maximized/minimized before switching to frameless compact popup */
        if (IsZoomed(hMainWindow) || IsIconic(hMainWindow))
            ShowWindow(hMainWindow, SW_RESTORE);

        SetWindowLongPtr(hMainWindow, GWL_STYLE, WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE);
        SetWindowLongPtr(hMainWindow, GWL_EXSTYLE, g_normalExStyle | WS_EX_TOPMOST | WS_EX_TOOLWINDOW);

        SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
        SetWindowPos(hMainWindow, HWND_TOPMOST,
                     wa.right - COMPACT_WIDTH - 14,
                     wa.bottom - COMPACT_HEIGHT - 14,
                     COMPACT_WIDTH, COMPACT_HEIGHT,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        if (hCompact)
        {
            MoveWindow(hCompact, 0, 0, COMPACT_WIDTH, COMPACT_HEIGHT, TRUE);
            ShowWindow(hCompact, SW_SHOW);
        }
        SetForegroundWindow(hMainWindow);
        SetWindowTextA(hMainWindow, alertaGlobalAtivo ? "EXOCET Compact [!]" : "EXOCET Compact");
        AtualizarCompacto();
    }
    else
    {
        int nw = g_normalRect.right - g_normalRect.left;
        int nh = g_normalRect.bottom - g_normalRect.top;
        if (nw < 880) nw = 1140;
        if (nh < 580) nh = 740;

        g_compactMode = 0;
        if (hCompact)
            ShowWindow(hCompact, SW_HIDE);

        /* Remove tray icon if we exited compact mode from tray */
        if (trayIconAtivo)
        {
            Shell_NotifyIconA(NIM_DELETE, &nid);
            trayIconAtivo = 0;
        }

        SetWindowLongPtr(hMainWindow, GWL_STYLE, g_normalStyle | WS_VISIBLE);
        SetWindowLongPtr(hMainWindow, GWL_EXSTYLE, g_normalExStyle);
        SetWindowPos(hMainWindow, HWND_NOTOPMOST,
                     g_normalRect.left, g_normalRect.top, nw, nh,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        if (g_normalWasMaximized)
            ShowWindow(hMainWindow, SW_MAXIMIZE);

        UiApplyWindowFrame(hMainWindow);
        AplicarVisibilidadeModoNormal();
        MostrarAba(abaAtual);
        RedimensionarConteudo(hMainWindow);
        AtualizarTituloJanela();
        SetForegroundWindow(hMainWindow);
        RedrawWindow(hMainWindow, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
}

void AtualizarCompacto(void)
{
    if (hCompact && g_compactMode)
        InvalidateRect(hCompact, NULL, FALSE);
}

static int g_cmpHoverCard = -1;
static int g_cmpHoverBtn  = -1; /* 0 = Cmd, 1 = Expand */
static int g_cmpTracking  = 0;
static RECT g_cmpCardRc[6] = {{0}};
static RECT g_cmpBtnCmdRc = {0, 0, 0, 0};
static RECT g_cmpBtnExpRc = {0, 0, 0, 0};

static void CompactDrawMiniSpark(HDC hdc, RECT sr, const double *data, double maxScale, COLORREF col, COLORREF bg)
{
    int total = historico.count;
    int show = total < 24 ? total : 24;
    int start, i, n = 0;
    POINT pts[26];
    double scale = maxScale;

    if (show < 2 || !data || (sr.right - sr.left) < 16 || (sr.bottom - sr.top) < 8)
        return;

    start = total - show;
    if (scale <= 0.0)
    {
        scale = 1.0;
        for (i = 0; i < show; i++)
        {
            double v = data[HistoricoIndex(start + i)];
            if (!isnan(v) && v > scale) scale = v;
        }
        scale *= 1.15;
    }

    for (i = 0; i < show; i++)
    {
        double v = data[HistoricoIndex(start + i)];
        if (isnan(v) || v < 0.0) v = 0.0;
        if (v > scale) v = scale;
        pts[n].x = sr.left + (int)(((double)i / (double)(show - 1)) * (sr.right - sr.left));
        pts[n].y = sr.bottom - (int)((v / scale) * (sr.bottom - sr.top));
        n++;
    }
    if (n >= 2)
    {
        HPEN pen = CreatePen(PS_SOLID, 1, UiBlendColor(col, bg, 220));
        HPEN op = (HPEN)SelectObject(hdc, pen);
        Polyline(hdc, pts, n);
        SelectObject(hdc, op);
        DeleteObject(pen);
    }
}

LRESULT CALLBACK CompactProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)wParam;
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEMOVE:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int hc = -1, hb = -1, i;
        if (PtInRect(&g_cmpBtnCmdRc, pt)) hb = 0;
        else if (PtInRect(&g_cmpBtnExpRc, pt)) hb = 1;
        else
        {
            for (i = 0; i < 6; i++)
                if (PtInRect(&g_cmpCardRc[i], pt)) { hc = i; break; }
        }
        if (hc != g_cmpHoverCard || hb != g_cmpHoverBtn)
        {
            g_cmpHoverCard = hc;
            g_cmpHoverBtn = hb;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        if (!g_cmpTracking)
        {
            TRACKMOUSEEVENT tme;
            g_cmpTracking = 1;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g_cmpTracking = 0;
        if (g_cmpHoverCard != -1 || g_cmpHoverBtn != -1)
        {
            g_cmpHoverCard = -1;
            g_cmpHoverBtn = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_SETCURSOR:
        if (g_cmpHoverCard >= 0 || g_cmpHoverBtn >= 0)
        {
            SetCursor(LoadCursor(NULL, IDC_HAND));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        /* Drag anywhere on the top header bar (outside buttons) to move the compact widget */
        if (pt.y < 34 && !PtInRect(&g_cmpBtnCmdRc, pt) && !PtInRect(&g_cmpBtnExpRc, pt))
        {
            ReleaseCapture();
            SendMessageA(hMainWindow, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
        return 0;
    }

    case WM_LBUTTONUP:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        static const int kCardTabs[6] = {1, 2, 3, 6, 4, 5}; /* CPU, RAM, Temp, GPU, Disk, Net */
        int i;

        if (PtInRect(&g_cmpBtnExpRc, pt))
        {
            ToggleCompactMode();
            return 0;
        }
        if (PtInRect(&g_cmpBtnCmdRc, pt))
        {
            CommandPalette_Open(hMainWindow);
            return 0;
        }
        for (i = 0; i < 6; i++)
        {
            if (PtInRect(&g_cmpCardRc[i], pt))
            {
                abaAtual = kCardTabs[i];
                ToggleCompactMode();
                return 0;
            }
        }
        return 0;
    }

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC hdc;
        HBITMAP bmp, oldBmp;
        HFONT oldFont;
        HFONT fSmall = g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HFONT fSub   = g_fontSubheading ? g_fontSubheading : fSmall;
        SystemHealthSnapshot hs;
        PingEstado pe;
        WifiEstado we;
        int i, cw, ch;
        const char *lab[6] = {"CPU", "RAM", "TEMP", "GPU", "DISK", "NET"};
        COLORREF accents[6] = {
            g_mainConfig.corGraficoCpu,
            g_mainConfig.corGraficoRam,
            RGB(245, 158, 11),
            g_mainConfig.corGraficoGpu,
            g_mainConfig.corGraficoDiscoRead,
            g_mainConfig.corGraficoNetDown};
        const double *series[6] = {
            historico.cpu, historico.ram, historico.temp,
            historico.gpu, historico.diskRead, historico.netDown};
        double scales[6] = {100.0, 100.0, 100.0, 100.0, 0.0, 0.0};
        double pcts[6];
        char val[6][48];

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

        /* Crisp floating rounded widget background with accent/alert border */
        UiDrawRoundedRect(hdc, rc, 10,
                          alertaGlobalAtivo ? g_ui.alertBg : g_ui.bgWindow,
                          alertaGlobalAtivo ? g_ui.alertText : g_ui.accent, 2);

        HealthEngine_GetSnapshot(&hs);
        PingWifiObter(&pe, &we);

        pcts[0] = ultimoCpuPercent / 100.0;
        pcts[1] = ultimoRamPercent / 100.0;
        pcts[2] = ObterTemperaturaMaxima() / 100.0;
        pcts[3] = ultimoGpuPercent / 100.0;
        pcts[4] = ((ultimoDiskRead + ultimoDiskWrite) / 1048576.0) / 300.0;
        pcts[5] = ((ultimoNetDown + ultimoNetUp) / 1048576.0) / 50.0;

        snprintf(val[0], sizeof(val[0]), "%.1f%%", ultimoCpuPercent);
        snprintf(val[1], sizeof(val[1]), "%.0f%%", ultimoRamPercent);
        snprintf(val[2], sizeof(val[2]), "%.0f C", ObterTemperaturaMaxima());
        snprintf(val[3], sizeof(val[3]), "%.0f%%", ultimoGpuPercent);
        snprintf(val[4], sizeof(val[4]), "%.1f MB/s", (ultimoDiskRead + ultimoDiskWrite) / 1048576.0);
        snprintf(val[5], sizeof(val[5]), "%.1f MB/s", (ultimoNetDown + ultimoNetUp) / 1048576.0);

        SetBkMode(hdc, TRANSPARENT);
        oldFont = (HFONT)SelectObject(hdc, fSub);

        /* Header strip: Status dot + EXOCET + Health Badge + [Cmd] [Expand] buttons */
        {
            COLORREF stCol = alertaGlobalAtivo ? g_ui.alertText : g_ui.okText;
            HBRUSH db = CreateSolidBrush(stCol);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, db);
            HPEN op = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
            Ellipse(hdc, 12, 13, 20, 21);
            SelectObject(hdc, op);
            SelectObject(hdc, ob);
            DeleteObject(db);

            {
                RECT tr = {25, 7, 135, 27};
                SetTextColor(hdc, alertaGlobalAtivo ? g_ui.alertText : g_ui.textPrimary);
                DrawTextA(hdc, alertaGlobalAtivo ? "EXOCET ALERT" : "EXOCET Mini", -1, &tr,
                          DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            }

            /* Health grade pill */
            {
                char hTxt[32];
                COLORREF hCol = (hs.overallScore >= 85) ? g_ui.okText : (hs.overallScore >= 65 ? g_ui.warnText : g_ui.alertText);
                RECT hr = {126, 8, 218, 26};
                snprintf(hTxt, sizeof(hTxt), "Health %s (%d)", hs.grade, hs.overallScore);
                UiDrawRoundedRect(hdc, hr, 5, UiBlendColor(hCol, g_ui.bgWindow, 34), hCol, 1);
                SelectObject(hdc, fSmall);
                SetTextColor(hdc, hCol);
                DrawTextA(hdc, hTxt, -1, &hr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            }

            /* Header action pills: [Cmd] and [Expand] */
            SetRect(&g_cmpBtnExpRc, rc.right - 66, 7, rc.right - 10, 27);
            SetRect(&g_cmpBtnCmdRc, rc.right - 116, 7, rc.right - 70, 27);

            UiDrawRoundedRect(hdc, g_cmpBtnCmdRc, 5,
                              g_cmpHoverBtn == 0 ? g_ui.accent : g_ui.bgCard,
                              g_cmpHoverBtn == 0 ? g_ui.accent : g_ui.border, 1);
            SetTextColor(hdc, g_cmpHoverBtn == 0 ? RGB(255, 255, 255) : g_ui.textSecondary);
            DrawTextA(hdc, "Cmd", -1, &g_cmpBtnCmdRc, DT_CENTER | DT_SINGLELINE | DT_VCENTER);

            UiDrawRoundedRect(hdc, g_cmpBtnExpRc, 5,
                              g_cmpHoverBtn == 1 ? g_ui.accent : UiBlendColor(g_ui.accent, g_ui.bgWindow, 45),
                              g_ui.accent, 1);
            SetTextColor(hdc, g_cmpHoverBtn == 1 ? RGB(255, 255, 255) : g_ui.textPrimary);
            DrawTextA(hdc, "Expand", -1, &g_cmpBtnExpRc, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }

        /* 6 Sleek Interactive Metric Cards (3x2) */
        cw = (rc.right - 20 - 12) / 3;
        ch = (rc.bottom - 34 - 28 - 6) / 2;
        if (cw < 70) cw = 70;
        if (ch < 46) ch = 46;

        for (i = 0; i < 6; i++)
        {
            int col = i % 3, row = i / 3;
            int hov = (g_cmpHoverCard == i);
            COLORREF cardBg = hov ? g_ui.bgCardHover : g_ui.bgCard;
            COLORREF cardBd = hov ? accents[i] : g_ui.border;
            RECT card = {
                10 + col * (cw + 6),
                34 + row * (ch + 6),
                10 + col * (cw + 6) + cw,
                34 + row * (ch + 6) + ch};
            RECT a = {card.left + 8, card.top + 5, card.right - 8, card.top + 19};
            RECT b = {card.left + 8, card.top + 20, card.right - 8, card.bottom - 9};
            RECT sp = {card.left + (cw * 48) / 100, card.top + 6, card.right - 8, card.top + 24};
            RECT barTrk = {card.left + 8, card.bottom - 6, card.right - 8, card.bottom - 3};
            RECT barFil = barTrk;
            double p = pcts[i];
            if (p < 0.04) p = 0.04;
            if (p > 1.0) p = 1.0;

            g_cmpCardRc[i] = card;
            UiDrawRoundedRect(hdc, card, 8, cardBg, cardBd, 1);
            CompactDrawMiniSpark(hdc, sp, series[i], scales[i], accents[i], cardBg);

            UiDrawRoundedRect(hdc, barTrk, 2, UiBlendColor(g_ui.border, cardBg, 130), g_ui.border, 0);
            barFil.right = barTrk.left + (int)((barTrk.right - barTrk.left) * p);
            if (barFil.right < barFil.left + 3) barFil.right = barFil.left + 3;
            UiDrawRoundedRect(hdc, barFil, 2, accents[i], accents[i], 0);

            SelectObject(hdc, fSmall);
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextA(hdc, lab[i], -1, &a, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

            SelectObject(hdc, fSub);
            SetTextColor(hdc, g_ui.textPrimary);
            DrawTextA(hdc, val[i], -1, &b, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }

        /* Live Footer Strip: Top Process + Gateway Ping + Hint */
        {
            char foot[160], pingTxt[24];
            RECT fr = {12, rc.bottom - 24, rc.right - 12, rc.bottom - 5};
            if (pe.ativo && !pe.semGateway && pe.ultimoMs >= 0.0)
                snprintf(pingTxt, sizeof(pingTxt), "%.0f ms", pe.ultimoMs);
            else
                strcpy_s(pingTxt, sizeof(pingTxt), "-");
            snprintf(foot, sizeof(foot), "Top: %s (%.1f%%)   |   Ping: %s   |   Drag header to move",
                     g_topCpuName[0] ? g_topCpuName : "Idle", g_topCpuVal, pingTxt);
            SelectObject(hdc, fSmall);
            SetTextColor(hdc, g_ui.textMuted);
            DrawTextA(hdc, foot, -1, &fr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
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
    hAlertHistory = CreateWindowExA(WS_EX_DLGMODALFRAME, "ExocetAlertHistoryClass",
                                    "EXOCET Alert History",
                                    WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                    CW_USEDEFAULT, CW_USEDEFAULT, 575, 390,
                                    hwndPai, NULL, GetModuleHandle(NULL), NULL);
    if (hAlertHistory)
        UiApplyWindowFrame(hAlertHistory);
}

/* ------------------------------------------------------------------------- */
/* WinMain                                                                   */
/* ------------------------------------------------------------------------- */

/* ------------------------------------------------------------------------- */
/* EXOCET Headless CLI & Automation Engine                         */
/*   Supports: --version, --help, --health, --audit [out.html]               */
/* ------------------------------------------------------------------------- */

/* ------------------------------------------------------------------------- */
/* Credits & Acknowledgements Window                                         */
/* ------------------------------------------------------------------------- */

static HWND g_hCreditsWnd = NULL;

static LRESULT CALLBACK CreditsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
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
        RECT rc;
        HDC hdc = BeginPaint(hwnd, &ps);
        HBRUSH bg;
        int pad = 18;
        int y = 18;
        int w;

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        bg = CreateSolidBrush(g_ui.bgWindow);
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);
        SetBkMode(hdc, TRANSPARENT);

        /* Header */
        {
            RECT tr = {pad, y, w - pad, y + 28};
            RECT sr = {pad, y + 30, w - pad, y + 50};
            SelectObject(hdc, g_fontBrand ? g_fontBrand : g_fontHeading);
            SetTextColor(hdc, g_ui.textPrimary);
            DrawTextA(hdc, "EXOCET: Credits and Acknowledgements", -1, &tr, DT_LEFT | DT_SINGLELINE);

            SelectObject(hdc, g_fontSmall ? g_fontSmall : g_fontBody);
            SetTextColor(hdc, g_ui.textMuted);
            DrawTextA(hdc, "A tribute to everyone who helped shape this project, in code and in life.",
                      -1, &sr, DT_LEFT | DT_SINGLELINE);
        }
        y += 62;

        /* Card 1: Contributors */
        {
            RECT card = {pad, y, w - pad, y + 96};
            RECT h = {card.left + 16, card.top + 12, card.right - 16, card.top + 32};
            RECT b = {card.left + 16, card.top + 38, card.right - 16, card.bottom - 12};
            UiDrawElevatedCard(hdc, card, 10, g_ui.bgCard, g_ui.border, 1);
            SelectObject(hdc, g_fontSubheading ? g_fontSubheading : g_fontBody);
            SetTextColor(hdc, g_ui.accent);
            DrawTextW(hdc, L"Contributors", -1, &h, DT_LEFT | DT_SINGLELINE);
            SelectObject(hdc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextW(hdc,
                      L"V\x00EDtor Cunha (Founder)\r\n"
                      L"Open to future community contributors, testers, and reviewers.",
                      -1, &b, DT_LEFT | DT_WORDBREAK);
            y = card.bottom + 14;
        }

        /* Card 2: Family & Friends */
        {
            RECT card = {pad, y, w - pad, y + 158};
            RECT h = {card.left + 16, card.top + 12, card.right - 16, card.top + 32};
            RECT b = {card.left + 16, card.top + 38, card.right - 16, card.bottom - 12};
            UiDrawElevatedCard(hdc, card, 10, g_ui.bgCard, g_ui.border, 1);
            SelectObject(hdc, g_fontSubheading ? g_fontSubheading : g_fontBody);
            SetTextColor(hdc, g_ui.okText);
            DrawTextW(hdc, L"Family & Friends", -1, &h, DT_LEFT | DT_SINGLELINE);
            SelectObject(hdc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextW(hdc,
                      L"Dedicated to family and close friends for their constant encouragement, patience, "
                      L"and support:\r\n\r\n"
                      L"F\x00E1tima Gomes, Diogo Cunha, "
                      L"Daniela Mendes, Gustavo Guimarães, Henrique Noronha, Lucas Fernandes, Friends and professors from ESTG, "
                      L"Friends and researchers from INESC TEC.",
                      -1, &b, DT_LEFT | DT_WORDBREAK);
            y = card.bottom + 14;
        }

        /* Card 3: Special Thanks */
        {
            RECT card = {pad, y, w - pad, rc.bottom - pad};
            RECT h = {card.left + 16, card.top + 12, card.right - 16, card.top + 32};
            RECT b = {card.left + 16, card.top + 38, card.right - 16, card.bottom - 12};
            UiDrawElevatedCard(hdc, card, 10, g_ui.bgCard, g_ui.border, 1);
            SelectObject(hdc, g_fontSubheading ? g_fontSubheading : g_fontBody);
            SetTextColor(hdc, g_ui.warnText);
            DrawTextA(hdc, "Special Thanks", -1, &h, DT_LEFT | DT_SINGLELINE);
            SelectObject(hdc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextA(hdc,
                      "Thank you to everyone who shared feedback, tested builds, and inspired "
                      "EXOCET to grow into a complete native Windows workstation.",
                      -1, &b, DT_LEFT | DT_WORDBREAK);
        }

        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE)
        {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_CONTEXTMENU:
        Popout_HandleNavContextMenu(hwnd, (HWND)wParam, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;

    case WM_DESTROY:
        g_hCreditsWnd = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void MostrarDialogoCreditos(HWND hwndPai)
{
    WNDCLASSA wc;
    if (g_hCreditsWnd && IsWindow(g_hCreditsWnd))
    {
        ShowWindow(g_hCreditsWnd, SW_RESTORE);
        SetForegroundWindow(g_hCreditsWnd);
        return;
    }
    if (!GetClassInfoA(GetModuleHandleA(NULL), "ExocetCreditsClass", &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = CreditsWndProc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = "ExocetCreditsClass";
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        RegisterClassA(&wc);
    }
    g_hCreditsWnd = CreateWindowExA(WS_EX_DLGMODALFRAME, "ExocetCreditsClass",
                                    "EXOCET: Credits",
                                    WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                    CW_USEDEFAULT, CW_USEDEFAULT, 580, 500,
                                    hwndPai, NULL, GetModuleHandleA(NULL), NULL);
    if (g_hCreditsWnd)
        UiApplyWindowFrame(g_hCreditsWnd);
}

static int ExocetHandleCliIfRequested(const char *cmdLine)
{
    int isHelp, isVer, isHealth, isAudit;
    if (!cmdLine || !cmdLine[0])
        return 0;

    isHelp   = (strstr(cmdLine, "--help") != NULL || strstr(cmdLine, "-h") != NULL);
    isVer    = (strstr(cmdLine, "--version") != NULL || strstr(cmdLine, "-v") != NULL);
    isHealth = (strstr(cmdLine, "--health") != NULL);
    isAudit  = (strstr(cmdLine, "--audit") != NULL);

    if (!isHelp && !isVer && !isHealth && !isAudit)
        return 0;

    if (AttachConsole(ATTACH_PARENT_PROCESS))
    {
        FILE *dummy = NULL;
        freopen_s(&dummy, "CONOUT$", "w", stdout);
        freopen_s(&dummy, "CONOUT$", "w", stderr);
    }

    if (isVer && !isHelp && !isHealth && !isAudit)
    {
        printf("EXOCET: EXtended Operational Control and Evaluation Tool (Native C11/Win32)\n");
        return 1;
    }

    if (isHelp)
    {
        printf("EXOCET CLI\n");
        printf("Usage:\n");
        printf("  EXOCET.exe                     Launch interactive desktop workstation\n");
        printf("  EXOCET.exe --overlay           Launch with HUD Overlay enabled\n");
        printf("  EXOCET.exe --version           Print version information and exit\n");
        printf("  EXOCET.exe --health            Print instant JSON hardware health snapshot\n");
        printf("  EXOCET.exe --audit [file.html] Generate self-contained HTML system audit report\n");
        return 1;
    }

    if (isHealth)
    {
        MEMORYSTATUSEX ms;
        SYSTEM_INFO si;
        ULONGLONG upSec = GetTickCount64() / 1000ULL;
        LPVOID drv[512];
        DWORD drvBytes = 0, drvCnt = 0;

        ZeroMemory(&ms, sizeof(ms));
        ms.dwLength = sizeof(ms);
        GlobalMemoryStatusEx(&ms);
        GetSystemInfo(&si);
        if (EnumDeviceDrivers(drv, sizeof(drv), &drvBytes))
            drvCnt = drvBytes / sizeof(LPVOID);

        printf("{\n"
               "  \"product\": \"EXOCET\",\n"
               "  \"edition\": \"Definitive\",\n"
               "  \"logical_cpus\": %lu,\n"
               "  \"ram_load_pct\": %lu,\n"
               "  \"ram_total_mb\": %llu,\n"
               "  \"ram_avail_mb\": %llu,\n"
               "  \"uptime_seconds\": %llu,\n"
               "  \"kernel_drivers_loaded\": %lu\n"
               "}\n",
               (unsigned long)si.dwNumberOfProcessors,
               (unsigned long)ms.dwMemoryLoad,
               (unsigned long long)(ms.ullTotalPhys / 1048576ULL),
               (unsigned long long)(ms.ullAvailPhys / 1048576ULL),
               (unsigned long long)upSec,
               (unsigned long)drvCnt);
        return 1;
    }

    if (isAudit)
    {
        char outPath[MAX_PATH] = "exocet_audit.html";
        const char *p = strstr(cmdLine, "--audit");
        FILE *fp = NULL;
        MEMORYSTATUSEX ms;
        SYSTEM_INFO si;
        SYSTEMTIME st;
        LPVOID drv[512];
        DWORD drvBytes = 0, drvCnt = 0, v = 0, cb;
        HKEY hk = NULL;
        const char *secBoot = "Unavailable";
        const char *uacSt = "Unknown";

        if (p)
        {
            p += 7;
            while (*p == ' ' || *p == '\t') p++;
            if (*p && *p != '-')
            {
                size_t k = 0;
                int quoted = (*p == '"');
                if (quoted) p++;
                while (*p && k < sizeof(outPath) - 1)
                {
                    if (quoted && *p == '"') break;
                    if (!quoted && (*p == ' ' || *p == '\t')) break;
                    outPath[k++] = *p++;
                }
                outPath[k] = '\0';
            }
        }

        ZeroMemory(&ms, sizeof(ms));
        ms.dwLength = sizeof(ms);
        GlobalMemoryStatusEx(&ms);
        GetSystemInfo(&si);
        GetLocalTime(&st);
        if (EnumDeviceDrivers(drv, sizeof(drv), &drvBytes))
            drvCnt = drvBytes / sizeof(LPVOID);

        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State", 0, KEY_READ, &hk) == ERROR_SUCCESS)
        {
            cb = sizeof(v);
            if (RegQueryValueExA(hk, "UEFISecureBootEnabled", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                secBoot = v ? "ENABLED" : "DISABLED";
            RegCloseKey(hk);
        }
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System", 0, KEY_READ, &hk) == ERROR_SUCCESS)
        {
            cb = sizeof(v);
            if (RegQueryValueExA(hk, "EnableLUA", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                uacSt = v ? "ENABLED" : "DISABLED";
            RegCloseKey(hk);
        }

        if (fopen_s(&fp, outPath, "wb") == 0 && fp)
        {
            DWORD mask = GetLogicalDrives();
            int i;
            fprintf(fp,
                "<!DOCTYPE html><html><head><meta charset='utf-8'>"
                "<title>EXOCET System Audit Report</title>"
                "<style>body{font-family:'Segoe UI',sans-serif;background:#0f141c;color:#e2e8f0;margin:28px;}"
                "h1{color:#38bdf8;} .card{background:#18202c;border:1px solid #2b3648;border-radius:10px;padding:16px;margin-bottom:16px;}"
                "table{width:100%%;border-collapse:collapse;} th,td{padding:8px;border-bottom:1px solid #263040;text-align:left;}"
                "th{color:#93c5fd;}</style></head><body>"
                "<h1>EXOCET: EXtended Operational Control and Evaluation Tool System Audit</h1>"
                "<p>Generated %04d-%02d-%02d %02d:%02d:%02d</p>"
                "<div class='card'><h2>Hardware &amp; Security Posture</h2><table>"
                "<tr><th>Logical CPUs</th><td>%lu</td></tr>"
                "<tr><th>RAM Usage</th><td>%lu%% (%llu MB avail / %llu MB total)</td></tr>"
                "<tr><th>Kernel Drivers Loaded</th><td>%lu</td></tr>"
                "<tr><th>UEFI Secure Boot</th><td>%s</td></tr>"
                "<tr><th>UAC Protection</th><td>%s</td></tr>"
                "</table></div>"
                "<div class='card'><h2>Fixed Drives</h2><table><tr><th>Drive</th><th>Free GB</th><th>Total GB</th><th>Used %%</th></tr>",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                (unsigned long)si.dwNumberOfProcessors,
                (unsigned long)ms.dwMemoryLoad,
                (unsigned long long)(ms.ullAvailPhys / 1048576ULL),
                (unsigned long long)(ms.ullTotalPhys / 1048576ULL),
                (unsigned long)drvCnt, secBoot, uacSt);

            for (i = 0; i < 26; i++)
            {
                if (mask & (1u << i))
                {
                    char root[4] = {(char)('A' + i), ':', '\\', '\0'};
                    if (GetDriveTypeA(root) == DRIVE_FIXED)
                    {
                        ULARGE_INTEGER av, tot, fr;
                        if (GetDiskFreeSpaceExA(root, &av, &tot, &fr) && tot.QuadPart > 0)
                        {
                            double totG = (double)tot.QuadPart / 1073741824.0;
                            double frG  = (double)fr.QuadPart / 1073741824.0;
                            double pct  = ((double)(tot.QuadPart - fr.QuadPart) / (double)tot.QuadPart) * 100.0;
                            fprintf(fp, "<tr><td>%c:\\</td><td>%.1f GB</td><td>%.1f GB</td><td>%.1f%%</td></tr>",
                                    (char)('A' + i), frG, totG, pct);
                        }
                    }
                }
            }
            fprintf(fp, "</table></div></body></html>");
            fclose(fp);
            printf("EXOCET audit report written to: %s\n", outPath);
        }
        return 1;
    }

    return 0;
}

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
        {FVIRTKEY | FCONTROL, 'J', ID_LATENCY_MONITOR},
        {FVIRTKEY | FCONTROL, 'T', ID_TIMETRAVEL_DVR},
        {FVIRTKEY | FCONTROL, 'U', ID_CONTROL_CENTER},
        {FVIRTKEY | FCONTROL, 'B', ID_PROFILES_LAB},
        {FVIRTKEY | FCONTROL, 'H', ID_STORAGE_LAB},
        {FVIRTKEY | FCONTROL, 'Y', ID_GAMING_POWER_LAB},
        {FVIRTKEY | FCONTROL, 'I', ID_FORENSICS_PRO},
        {FVIRTKEY | FCONTROL, 'W', ID_WINDOW_MANAGER},
        {FVIRTKEY | FCONTROL, 'M', ID_POPOUT_CURRENT},
        {FVIRTKEY | FCONTROL, 'X', ID_PC_XRAY},
        {FVIRTKEY | FCONTROL, 'Q', ID_CONSTELLATION},
        {FVIRTKEY | FCONTROL, 'Z', ID_LOCAL_COPILOT}};
    HACCEL hAccel;
    MSG msg;

    HMODULE hUser32 = GetModuleHandleA("user32.dll");
    HANDLE hInstanceMutex = NULL;

    (void)hPrevInstance;

    if (ExocetHandleCliIfRequested(lpCmdLine))
        return 0;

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
        NULL, TRUE, L"Local\\EXOCET-OperationalControl-V6");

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

    ExocetLaunchResult launchRes = ExocetShowLauncher(hInstance, lpCmdLine, flagOverlay, &hInstanceMutex);
    if (!launchRes.shouldStart)
    {
        UiDestroyResources();
        if (hInstanceMutex)
            CloseHandle(hInstanceMutex);
        return 0;
    }

    {
        WNDCLASSA compactClass;
        ZeroMemory(&compactClass, sizeof(compactClass));
        compactClass.lpfnWndProc = CompactProc;
        compactClass.hInstance = hInstance;
        compactClass.lpszClassName = "ExocetCompactClass";
        compactClass.hCursor = LoadCursor(NULL, IDC_ARROW);
        compactClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        RegisterClassA(&compactClass);
    }

    {
        WNDCLASSA alertClass;
        ZeroMemory(&alertClass, sizeof(alertClass));
        alertClass.lpfnWndProc = AlertHistoryProc;
        alertClass.hInstance = hInstance;
        alertClass.lpszClassName = "ExocetAlertHistoryClass";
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
        "EXOCET: EXtended Operational Control and Evaluation Tool",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
            WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        1180, 780,
        NULL, NULL, hInstance, NULL);

    if (!hwnd)
        return 0;

    hAccel = CreateAcceleratorTableA(accels, (int)(sizeof(accels) / sizeof(accels[0])));

    if (launchRes.mode == LAUNCH_MODE_TRAY)
    {
        ShowWindow(hwnd, SW_HIDE);
        if (!trayIconAtivo)
        {
            Shell_NotifyIconA(NIM_ADD, &nid);
            trayIconAtivo = 1;
            AtualizarTooltipTray();
        }
    }
    else
    {
        ShowWindow(hwnd, nCmdShow);
        UpdateWindow(hwnd);
    }

    if (launchRes.mode == LAUNCH_MODE_OVERLAY || launchRes.mode == LAUNCH_MODE_OVERLAY_CSV || flagOverlay)
        CriarOverlay();

    if (launchRes.mode == LAUNCH_MODE_COMPACT)
        ToggleCompactMode();

    if (launchRes.mode == LAUNCH_MODE_CSV_LOG || launchRes.mode == LAUNCH_MODE_OVERLAY_CSV)
        IniciarLogCSV();

    if (launchRes.mode == LAUNCH_MODE_TAB_PROCESSES)
    {
        TabCtrl_SetCurSel(hTab, 7);
        MostrarAba(7);
    }
    else if (launchRes.mode == LAUNCH_MODE_TAB_CONNECTIONS)
    {
        TabCtrl_SetCurSel(hTab, 8);
        MostrarAba(8);
    }

    ZeroMemory(&msg, sizeof(msg));

    while (GetMessageA(&msg, NULL, 0, 0))
    {
        if (RadialWheel_PreTranslateMessage(&msg, hwnd))
            continue;
        if (!TranslateAcceleratorA(hwnd, hAccel, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    RadialWheel_Shutdown();

    if (hAccel)
        DestroyAcceleratorTable(hAccel);

    if (hInstanceMutex)
        CloseHandle(hInstanceMutex);

    return (int)msg.wParam;
}