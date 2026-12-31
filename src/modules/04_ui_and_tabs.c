#include "../winmon.h"

/* 04 ui and tabs */
/* ------------------------------------------------------------------------- */
/* RichEdit e Interface                                                      */
/* ------------------------------------------------------------------------- */

void AplicarCoresDeAlerta()
{
    CHARFORMAT2A cf;
    int i;

    ZeroMemory(&cf, sizeof(cf));
    cf.cbSize = sizeof(CHARFORMAT2A);
    cf.dwMask = CFM_COLOR;

    SendMessage(hEdit, EM_SETSEL, 0, -1);
    cf.crTextColor = g_mainConfig.corTextoEdit;
    cf.dwEffects = 0;
    SendMessage(hEdit, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);

    cf.crTextColor = RGB(200, 0, 0);

    for (i = 0; i < totalIntervalosAlerta; i++)
    {
        SendMessage(hEdit, EM_SETSEL,
                    intervalosAlerta[i].inicio,
                    intervalosAlerta[i].fim);
        SendMessage(hEdit, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    }

    SendMessage(hEdit, EM_SETSEL, 0, 0);
}

void AplicarEstiloJanelaPrincipal(void)
{
    int i;

    if (hMainWindow)
        UiApplyWindowFrame(hMainWindow);
    if (hProcessDetail && IsWindow(hProcessDetail))
        UiApplyWindowFrame(hProcessDetail);
    if (hAlertHistory && IsWindow(hAlertHistory))
        UiApplyWindowFrame(hAlertHistory);
    if (hRemoteDlg && IsWindow(hRemoteDlg))
    {
        UiApplyWindowFrame(hRemoteDlg);
        InvalidateRect(hRemoteDlg, NULL, FALSE);
    }
    if (hSecDlg && IsWindow(hSecDlg))
    {
        UiApplyWindowFrame(hSecDlg);
        InvalidateRect(hSecDlg, NULL, FALSE);
    }

    UiUpdateThemeButtonLabel();

    if (hEdit)
    {
        HFONT hNovaFonte = CreateFontIndirectA(&g_mainConfig.fonteEdit);
        if (hNovaFonte)
        {
            if (hFontMonitor)
                DeleteObject(hFontMonitor);
            hFontMonitor = hNovaFonte;
            SendMessage(hEdit, WM_SETFONT, (WPARAM)hFontMonitor, TRUE);
        }

        UiApplyControlTheme(hEdit);
        SendMessage(hEdit, EM_SETBKGNDCOLOR, 0, (LPARAM)g_mainConfig.corFundoEdit);

        {
            CHARFORMAT2A cf;
            ZeroMemory(&cf, sizeof(cf));
            cf.cbSize = sizeof(CHARFORMAT2A);
            cf.dwMask = CFM_COLOR;
            cf.crTextColor = g_mainConfig.corTextoEdit;

            SendMessage(hEdit, EM_SETSEL, 0, -1);
            SendMessage(hEdit, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
            SendMessage(hEdit, EM_SETSEL, 0, 0);
        }

        AplicarCoresDeAlerta();
    }

    UiApplyListViewTheme(hListViewProc);
    UiApplyListViewTheme(hListViewLig);
    UiApplyListViewTheme(hLanList);
    UiApplyListViewTheme(hTraceList);
    UiApplyListViewTheme(hDnsList);
    UiApplyListViewTheme(hListViewServicos);

    if (hEditEnergia)    UiApplyControlTheme(hEditEnergia);
    if (hEditVentoinhas) UiApplyControlTheme(hEditVentoinhas);
    if (hEditSistema)    UiApplyControlTheme(hEditSistema);

    for (i = 0; i < NUM_ABAS; i++)
        if (hNav[i])
            InvalidateRect(hNav[i], NULL, FALSE);

    if (hBtnOverlay)    InvalidateRect(hBtnOverlay, NULL, FALSE);
    if (hBtnCfgOverlay) InvalidateRect(hBtnCfgOverlay, NULL, FALSE);
    if (hBtnInterval)   InvalidateRect(hBtnInterval, NULL, FALSE);
    if (hBtnTheme)      InvalidateRect(hBtnTheme, NULL, FALSE);
    if (hBtnVoice)      InvalidateRect(hBtnVoice, NULL, FALSE);
    if (hBtnRemote)     InvalidateRect(hBtnRemote, NULL, FALSE);
    if (hBtnSecurity)   InvalidateRect(hBtnSecurity, NULL, FALSE);
    if (hBtnNetPro)     InvalidateRect(hBtnNetPro, NULL, FALSE);
    if (hBtnSysLab)     InvalidateRect(hBtnSysLab, NULL, FALSE);
    if (hBtnAutoPilot)  InvalidateRect(hBtnAutoPilot, NULL, FALSE);
    if (hBtnCmdPalette) InvalidateRect(hBtnCmdPalette, NULL, FALSE);
    if (hBtnPopout)     InvalidateRect(hBtnPopout, NULL, FALSE);
    if (hBtnGeoToggle)  InvalidateRect(hBtnGeoToggle, NULL, FALSE);
    Popout_ApplyThemeAll();
    Topology_ApplyTheme();
    if (hGeoRadarPanel) InvalidateRect(hGeoRadarPanel, NULL, FALSE);
    if (hBtnGraphPNG)   InvalidateRect(hBtnGraphPNG, NULL, FALSE);
    if (hBtnSettingsCredits) InvalidateRect(hBtnSettingsCredits, NULL, FALSE);

    if (hGraphCPU)       InvalidateRect(hGraphCPU, NULL, FALSE);
    if (hGraphRAM)       InvalidateRect(hGraphRAM, NULL, FALSE);
    if (hGraphTemp)      InvalidateRect(hGraphTemp, NULL, FALSE);
    if (hGraphDisk)      InvalidateRect(hGraphDisk, NULL, FALSE);
    if (hGraphNet)       InvalidateRect(hGraphNet, NULL, FALSE);
    if (hGraphGPU)       InvalidateRect(hGraphGPU, NULL, FALSE);
    if (hGraphProcesses) InvalidateRect(hGraphProcesses, NULL, FALSE);
    if (hDashboard)      InvalidateRect(hDashboard, NULL, FALSE);
    if (hCompact)        InvalidateRect(hCompact, NULL, FALSE);
    if (hMainWindow)     RedrawWindow(hMainWindow, NULL, NULL,
                                      RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void AplicarIdiomaInterface(void)
{
    int i;

    for (i = 0; i < NUM_ABAS; i++)
    {
        if (hNav[i])
        {
            SetWindowTextA(hNav[i], UiNomeAbaLocalizado(i));
            InvalidateRect(hNav[i], NULL, FALSE);
        }
    }

    if (hAppSubtitle)
        SetWindowTextA(hAppSubtitle, "Hardware Monitor");
    if (hBtnOverlay)
        SetWindowTextA(hBtnOverlay, "Overlay [Ctrl+Shift+O]");
    if (hBtnCfgOverlay)
        SetWindowTextA(hBtnCfgOverlay, "Setup");
    if (hBtnGraphPNG)
        SetWindowTextA(hBtnGraphPNG, "Export PNG");
    if (hSettingsTitle)
        SetWindowTextA(hSettingsTitle, "WinMon Settings");

    UiUpdateThemeButtonLabel();
    TtsAtualizarBotaoUI();
    AtualizarTextoIntervalo();
    AtualizarDefinicoesVisibilidade();
    AtualizarTituloJanela();

    if (hDashboard) InvalidateRect(hDashboard, NULL, FALSE);
    if (hGraphCPU)  InvalidateRect(hGraphCPU, NULL, FALSE);
    if (hGraphRAM)  InvalidateRect(hGraphRAM, NULL, FALSE);
    if (hGraphTemp) InvalidateRect(hGraphTemp, NULL, FALSE);
    if (hGraphDisk) InvalidateRect(hGraphDisk, NULL, FALSE);
    if (hGraphNet)  InvalidateRect(hGraphNet, NULL, FALSE);
    if (hGraphGPU)  InvalidateRect(hGraphGPU, NULL, FALSE);
    if (hCompact)   InvalidateRect(hCompact, NULL, FALSE);
    if (hMainWindow)
        RedrawWindow(hMainWindow, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void AtualizarTituloJanela()
{
    char titulo[160];
    const char *base = g_compactMode ? "WinMon_Compact" : "WinMon_Hardware";
    snprintf(titulo, sizeof(titulo), "%s | CPU %.1f%% | RAM %.0f%%%s",
             base, ultimoCpuPercent, ultimoRamPercent,
             alertaGlobalAtivo ? " | [!] ALERT" : "");
    SetWindowTextA(hMainWindow, titulo);
}

void AtualizarTooltipTray()
{
    /* Atualizar sempre o szTip (mesmo sem tray visível) para que fique
       pronto no momento em que o ícone for adicionado. */

    char linha[128];
    linha[0] = '\0';
    if (g_trayConfig.mostrarCpu)
        snprintf(linha + strlen(linha), sizeof(linha) - strlen(linha), "CPU: %.1f%%", ultimoCpuPercent);
    if (g_trayConfig.mostrarRam)
    {
        if (linha[0])
            strncat_s(linha, sizeof(linha), " | ", _TRUNCATE);
        snprintf(linha + strlen(linha), sizeof(linha) - strlen(linha), "RAM: %.0f%%", ultimoRamPercent);
    }
    if (g_trayConfig.mostrarTemperatura && numZonasTemp > 0)
    {
        double t = 0;
        int i;
        for (i = 0; i < numZonasTemp; i++)
            t += tempAtual[i];
        if (linha[0])
            strncat_s(linha, sizeof(linha), " | ", _TRUNCATE);
        snprintf(linha + strlen(linha), sizeof(linha) - strlen(linha), "TEMP: %.0fC", t / numZonasTemp);
    }
    if (g_trayConfig.mostrarRede)
    {
        if (linha[0])
            strncat_s(linha, sizeof(linha), " | ", _TRUNCATE);
        snprintf(linha + strlen(linha), sizeof(linha) - strlen(linha), "NET: D %.1f/U %.1f MB/s", ultimoNetDown / 1048576.0, ultimoNetUp / 1048576.0);
    }
    if (g_trayConfig.mostrarDisco)
    {
        if (linha[0])
            strncat_s(linha, sizeof(linha), " | ", _TRUNCATE);
        snprintf(linha + strlen(linha), sizeof(linha) - strlen(linha), "DISK: R %.1f/W %.1f MB/s", ultimoDiskRead / 1048576.0, ultimoDiskWrite / 1048576.0);
    }
    if (g_trayConfig.mostrarUptime)
    {
        ULONGLONG u = GetTickCount64() / 1000ULL;
        if (linha[0])
            strncat_s(linha, sizeof(linha), " | ", _TRUNCATE);
        snprintf(linha + strlen(linha), sizeof(linha) - strlen(linha), "UP: %lluh", (unsigned long long)(u / 3600ULL));
    }
    if (!linha[0])
        strcpy_s(linha, sizeof(linha), "No metrics selected");
    snprintf(nid.szTip, sizeof(nid.szTip), "WinMon\r\n%s", linha);

    /* Só notifica o Shell se o ícone estiver visível */
    if (trayIconAtivo)
        Shell_NotifyIconA(NIM_MODIFY, &nid);
}

void ExportarSnapshot()
{
    SYSTEMTIME st;
    char nomeFicheiro[MAX_PATH];
    FILE *f = NULL;
    errno_t err;
    char msg[MAX_PATH + 64];

    GetLocalTime(&st);

    {
        char nomeBase[64];
        snprintf(nomeBase, sizeof(nomeBase),
                 "snapshot_%04d%02d%02d_%02d%02d%02d.txt",
                 st.wYear, st.wMonth, st.wDay,
                 st.wHour, st.wMinute, st.wSecond);
        CaminhoDados(nomeBase, nomeFicheiro, sizeof(nomeFicheiro));
    }

    err = fopen_s(&f, nomeFicheiro, "wb");

    if (err == 0 && f != NULL)
    {
        fwrite(ultimoSnapshot, 1, strlen(ultimoSnapshot), f);
        fclose(f);

        snprintf(msg, sizeof(msg),
                 "Snapshot saved as:\r\n%s", nomeFicheiro);

        MessageBoxA(hMainWindow, msg,
                    "Export complete", MB_OK | MB_ICONINFORMATION);
    }
    else
    {
        MessageBoxA(hMainWindow,
                    "Could not save the snapshot file.",
                    "Error", MB_OK | MB_ICONERROR);
    }
}

void ExportarGraficoPNG(HWND hwndGraph)
{
    OPENFILENAMEA ofn;
    char nome[MAX_PATH] = "winmon_chart.png";
    HDC screen = NULL;
    HDC mem = NULL;
    HBITMAP bmp = NULL;
    HBITMAP oldBmp = NULL;
    RECT rc;
    BITMAPINFO bi;
    BYTE *pixels = NULL;
    WCHAR wpath[MAX_PATH];
    size_t wlen;
    HRESULT hr;
    HRESULT cohr;
    int coNeedUninit = 0;
    IWICImagingFactory *factory = NULL;
    IWICBitmapEncoder *encoder = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    IWICStream *stream = NULL;
    GUID format;
    DWORD stride;
    DWORD sizeBytes;
    int success = 0;
    UINT width;
    UINT height;

    if (!hwndGraph)
        return;

    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hMainWindow;
    ofn.lpstrFile = nome;
    ofn.nMaxFile = sizeof(nome);
    ofn.lpstrFilter = "PNG (*.png)\0*.png\0All files (*.*)\0*.*\0";
    ofn.lpstrDefExt = "png";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameA(&ofn))
        return;

    GetClientRect(hwndGraph, &rc);
    width = (UINT)(rc.right - rc.left);
    height = (UINT)(rc.bottom - rc.top);
    if (width < 1 || height < 1)
        return;

    screen = GetDC(hwndGraph);
    mem = CreateCompatibleDC(screen);
    bmp = CreateCompatibleBitmap(screen, (int)width, (int)height);
    if (!mem || !bmp)
        goto cleanup;

    oldBmp = (HBITMAP)SelectObject(mem, bmp);
    PaintGraph(hwndGraph, mem,
               (GraphType)(GetWindowLongPtr(hwndGraph, GWLP_USERDATA) - 1));
    SelectObject(mem, oldBmp);
    oldBmp = NULL;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = (LONG)width;
    bi.bmiHeader.biHeight = -(LONG)height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    stride = width * 4;
    sizeBytes = stride * height;
    pixels = (BYTE *)malloc(sizeBytes);
    if (!pixels)
        goto cleanup;
    if (GetDIBits(mem, bmp, 0, height, pixels, &bi, DIB_RGB_COLORS) == 0)
        goto cleanup;

    {
        DWORD px;
        for (px = 3; px < sizeBytes; px += 4)
            pixels[px] = 255;
    }

    wlen = MultiByteToWideChar(CP_ACP, 0, nome, -1, wpath, MAX_PATH);
    if (wlen == 0)
        goto cleanup;

    cohr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (cohr == S_OK || cohr == S_FALSE)
        coNeedUninit = 1;
    else if (cohr != RPC_E_CHANGED_MODE)
        goto cleanup;

    hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IWICImagingFactory, (LPVOID *)&factory);
    if (FAILED(hr))
        goto cleanup;

    hr = factory->lpVtbl->CreateStream(factory, &stream);
    if (FAILED(hr))
        goto cleanup;
    hr = stream->lpVtbl->InitializeFromFilename(stream, wpath, GENERIC_WRITE);
    if (FAILED(hr))
        goto cleanup;

    hr = factory->lpVtbl->CreateEncoder(factory, &GUID_ContainerFormatPng,
                                        NULL, &encoder);
    if (FAILED(hr))
        goto cleanup;
    hr = encoder->lpVtbl->Initialize(encoder, (IStream *)stream,
                                     WICBitmapEncoderNoCache);
    if (FAILED(hr))
        goto cleanup;

    hr = encoder->lpVtbl->CreateNewFrame(encoder, &frame, NULL);
    if (FAILED(hr))
        goto cleanup;
    hr = frame->lpVtbl->Initialize(frame, NULL);
    if (FAILED(hr))
        goto cleanup;
    hr = frame->lpVtbl->SetSize(frame, width, height);
    if (FAILED(hr))
        goto cleanup;

    format = GUID_WICPixelFormat32bppBGRA;
    hr = frame->lpVtbl->SetPixelFormat(frame, &format);
    if (FAILED(hr))
        goto cleanup;
    hr = frame->lpVtbl->WritePixels(frame, height, stride, sizeBytes, pixels);
    if (FAILED(hr))
        goto cleanup;
    hr = frame->lpVtbl->Commit(frame);
    if (FAILED(hr))
        goto cleanup;
    hr = encoder->lpVtbl->Commit(encoder);
    if (FAILED(hr))
        goto cleanup;
    success = 1;

cleanup:
    if (success)
        MessageBoxA(hMainWindow, "Chart exported to PNG.",
                    "Export chart", MB_OK | MB_ICONINFORMATION);
    else if (ofn.lpstrFile[0] && nome[0])
        MessageBoxA(hMainWindow, "Could not export the chart to PNG.",
                    "Error exporting chart", MB_OK | MB_ICONERROR);
    if (frame)
        frame->lpVtbl->Release(frame);
    if (encoder)
        encoder->lpVtbl->Release(encoder);
    if (stream)
        stream->lpVtbl->Release(stream);
    if (factory)
        factory->lpVtbl->Release(factory);
    if (coNeedUninit)
        CoUninitialize();
    if (pixels)
        free(pixels);
    if (oldBmp)
        SelectObject(mem, oldBmp);
    if (bmp)
        DeleteObject(bmp);
    if (mem)
        DeleteDC(mem);
    if (screen)
        ReleaseDC(hwndGraph, screen);
}

/* ------------------------------------------------------------------------- */
/* Abas                                                                      */
/* ------------------------------------------------------------------------- */

void MostrarAba(int indice)
{
    int i;

    if (g_compactMode)
        return;
    if (Popout_IsTabDetached(indice))
    {
        Popout_FocusTab(indice);
        return;
    }
    /* índices 1-6 mapeiam para os gráficos; índice 7 é o painel de processos */
    HWND graficos[] = {
        hGraphCPU, hGraphRAM, hGraphTemp, hGraphDisk, hGraphNet, hGraphGPU};

    int mudou = (abaAtual != indice);
    abaAtual = indice;

    for (i = 0; i < NUM_ABAS; i++)
    {
        if (hNav[i])
            SendMessage(hNav[i], BM_SETSTATE, i == indice, 0);
    }

    if (hEdit)
        ShowWindow(hEdit, (indice == 0 && g_dashShowRawLog && !Popout_IsTabDetached(0)) ? SW_SHOW : SW_HIDE);

    if (hDashboard && !Popout_IsTabDetached(0))
        ShowWindow(hDashboard, indice == 0 ? SW_SHOW : SW_HIDE);
    if (indice != 0 && !Popout_IsTabDetached(0))
        UiBackBufferFree(&g_uiDashBB);

    for (i = 0; i < 6; i++)
    {
        if (graficos[i] && !Popout_IsTabDetached(i + 1))
            ShowWindow(graficos[i], indice == i + 1 ? SW_SHOW : SW_HIDE);
    }
    if ((indice < 1 || indice > 6) && !Popout_AnyGraphDetached())
        UiBackBufferFree(&g_uiGraphBB);

    /* hGraphProcesses não tem aba própria - mantém-se sempre oculto */
    if (hGraphProcesses)
        ShowWindow(hGraphProcesses, SW_HIDE);

    if (hBtnGraphPNG)
        ShowWindow(hBtnGraphPNG, (indice >= 1 && indice <= 6) ? SW_SHOW : SW_HIDE);
    if (hBtnPopout)
        ShowWindow(hBtnPopout, Popout_CanDetachTab(indice) ? SW_SHOW : SW_HIDE);

    /* painel de lista de processos: mostrar/esconder cada controlo */
    if (!Popout_IsTabDetached(7))
    {
        int visProc = (indice == 7) ? SW_SHOW : SW_HIDE;
        if (hPainelProcessos)
            ShowWindow(hPainelProcessos, visProc);
        if (hEditPesquisaProc)
            ShowWindow(hEditPesquisaProc, visProc);
        if (hLabelProcCount)
            ShowWindow(hLabelProcCount, visProc);
        if (hChkAgrupar)
            ShowWindow(hChkAgrupar, visProc);
        if (hChkArvore)
            ShowWindow(hChkArvore, visProc);
        if (hListViewProc)
            ShowWindow(hListViewProc, visProc);
    }

    /* painel de ligacoes (aba 8) */
    if (!Popout_IsTabDetached(8))
    {
        int visLig = (indice == 8) ? SW_SHOW : SW_HIDE;
        if (hPainelLig)
            ShowWindow(hPainelLig, visLig);
        if (hEditLig)
            ShowWindow(hEditLig, visLig);
        if (hChkLigAtivas)
            ShowWindow(hChkLigAtivas, visLig);
        if (hLabelLigCount)
            ShowWindow(hLabelLigCount, visLig);
        GeoRadar_SetVisible(indice == 8);
    }

    /* painel Rede Local (aba 10) */
    {
        RedeLocalMostrar(indice == 10);
    }
    WM_ServicesShow(indice == 11);
    HardwareExtrasMostrar(indice);
    SistemaInfoMostrar(indice);
    if (!Popout_IsTabDetached(15))
        Topology_Show(indice == 15);

    AtualizarDefinicoesVisibilidade();
    InvalidateRect(hMainWindow, NULL, TRUE);

    if (indice == 8)
        AtualizarLigacoes(); /* dados frescos ao abrir a aba */
    if (mudou)
        TtsAnunciarAba(indice);
}


void RedimensionarConteudo(HWND hwnd)
{
    RECT rc;
    RECT content;
    int btnY = (HEADER_ALTURA - 28) / 2;
    int rx;
    GetClientRect(hwnd, &rc);

    if (g_compactMode)
    {
        if (hCompact)
            MoveWindow(hCompact, 0, 0, rc.right, rc.bottom, TRUE);
        return;
    }

    /* Top header bar controls (right-aligned with compact responsive spacing) */
    rx = rc.right - 12;
    {
        int minLeft = NAV_LARGURA + 166;
        struct { HWND h; int w; int always; } hdrBtns[] = {
            {hBtnCfgOverlay, 56, 1},
            {hBtnOverlay,    88, 1},
            {hBtnInterval,   88, 1},
            {hBtnTheme,      82, 1},
            {hBtnVoice,      72, 1},
            {hBtnRemote,     64, 1},
            {hBtnSecurity,   66, 1},
            {hBtnNetPro,     60, 1},
            {hBtnSysLab,     58, 1},
            {hBtnAutoPilot,  72, 1},
            {hBtnCmdPalette, 90, 1},
            {hBtnPopout,     66, 2},
            {hBtnGraphPNG,   76, 0}
        };
        int bi;
        for (bi = 0; bi < (int)(sizeof(hdrBtns) / sizeof(hdrBtns[0])); bi++)
        {
            if (!hdrBtns[bi].h) continue;
            if (hdrBtns[bi].always == 0 && !(abaAtual >= 1 && abaAtual <= 6)) continue;
            if (hdrBtns[bi].always == 2 && !Popout_CanDetachTab(abaAtual)) { ShowWindow(hdrBtns[bi].h, SW_HIDE); continue; }
            if (rx - hdrBtns[bi].w >= minLeft)
            {
                rx -= hdrBtns[bi].w;
                MoveWindow(hdrBtns[bi].h, rx, btnY, hdrBtns[bi].w, 28, TRUE);
                if (!IsWindowVisible(hdrBtns[bi].h)) ShowWindow(hdrBtns[bi].h, SW_SHOW);
                rx -= 5;
            }
            else
            {
                ShowWindow(hdrBtns[bi].h, SW_HIDE);
            }
        }
    }

    /* Sidebar navigation items with clean vertical rhythm */
    {
        int i;
        int ny = 70;
        int compactRail = (rc.bottom < 610);
        int btnH = compactRail ? 27 : 29;
        int step = compactRail ? 29 : 31;
        for (i = 0; i < NUM_ABAS; i++)
        {
            if (i == 7 || i == 10 || i == 9)
                ny += (compactRail ? 4 : 6); /* subtle grouping breath */
            if (hNav[i])
                MoveWindow(hNav[i], 10, ny, NAV_LARGURA - 20, btnH, TRUE);
            ny += step;
        }
    }

    /* Content area: clean rectangle to the right of sidebar & below header */
    content.left = NAV_LARGURA + 1;
    content.top = HEADER_ALTURA + 1;
    content.right = rc.right;
    content.bottom = rc.bottom;

    if (hTab)
        MoveWindow(hTab, content.left, content.top,
                   content.right - content.left, content.bottom - content.top, FALSE);

    rc = content;

    if (!Popout_IsTabDetached(0))
    {
        int dashH = g_dashShowRawLog ? 266 : (rc.bottom - rc.top);
        if (dashH < 266) dashH = 266;
        if (hDashboard)
            MoveWindow(hDashboard, rc.left, rc.top,
                       rc.right - rc.left, dashH, TRUE);

        if (hEdit)
            MoveWindow(hEdit, rc.left + 16, rc.top + 266 + 6,
                       (rc.right - rc.left) - 32 > 40 ? (rc.right - rc.left) - 32 : 40,
                       (rc.bottom - rc.top) - 266 - 20 > 40 ? (rc.bottom - rc.top) - 266 - 20 : 40,
                       TRUE);
    }

    if (hGraphCPU && !Popout_IsTabDetached(1))
        MoveWindow(hGraphCPU, rc.left, rc.top,
                   rc.right - rc.left, rc.bottom - rc.top, TRUE);

    if (hGraphRAM && !Popout_IsTabDetached(2))
        MoveWindow(hGraphRAM, rc.left, rc.top,
                   rc.right - rc.left, rc.bottom - rc.top, TRUE);

    if (hGraphTemp && !Popout_IsTabDetached(3))
        MoveWindow(hGraphTemp, rc.left, rc.top,
                   rc.right - rc.left, rc.bottom - rc.top, TRUE);

    if (hGraphDisk && !Popout_IsTabDetached(4))
        MoveWindow(hGraphDisk, rc.left, rc.top,
                   rc.right - rc.left, rc.bottom - rc.top, TRUE);

    if (hGraphNet && !Popout_IsTabDetached(5))
        MoveWindow(hGraphNet, rc.left, rc.top,
                   rc.right - rc.left, rc.bottom - rc.top, TRUE);

    if (hGraphGPU && !Popout_IsTabDetached(6))
        MoveWindow(hGraphGPU, rc.left, rc.top,
                   rc.right - rc.left, rc.bottom - rc.top, TRUE);

    if (hGraphProcesses)
        MoveWindow(hGraphProcesses, rc.left, rc.top,
                   rc.right - rc.left, rc.bottom - rc.top, TRUE);

    /* Barra de pesquisa + ListView de processos */
    RedimensionarDefinicoes(&rc);

    if (!Popout_IsTabDetached(7))
    {
        int pad = 14;
        int cx = rc.left + pad;
        int cy = rc.top + pad;
        int cw = (rc.right - rc.left) - pad * 2;
        int ch = (rc.bottom - rc.top) - pad * 2;
        int barH = 34;
        int lblW = 112;
        int editW = 240;
        if (cw < 100) cw = 100;
        if (ch < 60) ch = 60;
        if (editW > cw - lblW - 8)
            editW = cw - lblW - 8;
        if (editW < 60)
            editW = 60;

        if (hPainelProcessos)
            MoveWindow(hPainelProcessos, cx, cy + 2, lblW, 24, TRUE);

        if (hEditPesquisaProc)
            MoveWindow(hEditPesquisaProc, cx + lblW + 6, cy + 2, editW, 24, TRUE);

        {
            int chkW = 86;
            int arvW = 86;
            int xChk = cx + lblW + 6 + editW + 12;
            int xArv = xChk + chkW + 8;
            int xCnt = xArv + arvW + 8;
            int wCnt = cx + cw - xCnt;
            if (wCnt < 0)
                wCnt = 0;

            if (hChkAgrupar)
                MoveWindow(hChkAgrupar, xChk, cy + 2, chkW, 24, TRUE);
            if (hChkArvore)
                MoveWindow(hChkArvore, xArv, cy + 2, arvW, 24, TRUE);
            if (hLabelProcCount)
                MoveWindow(hLabelProcCount, xCnt, cy + 2, wCnt, 24, TRUE);
        }

        if (hListViewProc && ch > barH)
            MoveWindow(hListViewProc, cx, cy + barH, cw, ch - barH, TRUE);
    }

    /* Barra de filtro + ListView de ligacoes */
    if (!Popout_IsTabDetached(8))
    {
        int pad = 14;
        int cx = rc.left + pad;
        int cy = rc.top + pad;
        int cw = (rc.right - rc.left) - pad * 2;
        int ch = (rc.bottom - rc.top) - pad * 2;
        int barH = 34;
        int lblW = 104;
        int editW = 240;
        int chkW = 165;
        int xChk, xCnt, wCnt;

        if (cw < 100) cw = 100;
        if (ch < 60) ch = 60;
        if (editW > cw - lblW - 8)
            editW = cw - lblW - 8;
        if (editW < 60)
            editW = 60;

        xChk = cx + lblW + 6 + editW + 12;
        xCnt = xChk + chkW + 8 + 116;
        wCnt = cx + cw - xCnt;
        if (wCnt < 0)
            wCnt = 0;

        if (hPainelLig)
            MoveWindow(hPainelLig, cx, cy + 2, lblW, 24, TRUE);
        if (hEditLig)
            MoveWindow(hEditLig, cx + lblW + 6, cy + 2, editW, 24, TRUE);
        if (hChkLigAtivas)
            MoveWindow(hChkLigAtivas, xChk, cy + 2, chkW, 24, TRUE);
        GeoRadar_Layout(cx, cy, cw, ch, barH, xChk + chkW + 8);
        if (hLabelLigCount)
            MoveWindow(hLabelLigCount, xCnt, cy + 2, wCnt, 24, TRUE);
        if (hListViewLig && ch > barH)
            MoveWindow(hListViewLig, cx, cy + barH, cw, ch - barH, TRUE);
    }

    /* Painel de descoberta da LAN */
    {
        int pad = 14;
        int cx = rc.left + pad, cy = rc.top + pad;
        int cw = (rc.right - rc.left) - pad * 2;
        int ch = (rc.bottom - rc.top) - pad * 2;
        if (cw < 100) cw = 100;
        if (ch < 60) ch = 60;
        RedeLocalRedimensionar(cx, cy, cw, ch);
    }
    HardwareExtrasLayout(&rc);
    SistemaInfoLayout(&rc);
    WM_ServicesLayout(&rc);
    if (!Popout_IsTabDetached(15))
        Topology_Layout(&rc);
}

