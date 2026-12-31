#include "../winmon.h"

/* ========================================================================= */
/* 36_popout_tabs.c                                                          */
/*   Single-Instance Detachable / Pop-Out Tabs for WinMon                    */
/*   - Reparents live WinMon tab controls (Overview, CPU, RAM, Temp, Disk,   */
/*     Network, GPU, Processes, Connections/Map) into independent top-level  */
/*     windows inside the same single WinMon process (0 duplicate polling).  */
/*   - Each floating window supports resizing, Pin (Always-on-Top), and      */
/*     seamless Re-Dock back into the main window on close or Dock click.    */
/* ========================================================================= */

#define POPOUT_WND_CLASS   "WinMonPopoutTabClass"
#define POPOUT_MAX_TABS    NUM_ABAS
#define POPOUT_TOPBAR_H    30

#define IDC_POP_PIN        9601
#define IDC_POP_DOCK       9602

typedef struct
{
    int detached;
    int pinned;
    HWND hwnd;
    HWND hBtnPin;
    HWND hBtnDock;
} PopoutSlot;

HWND hBtnPopout = NULL;
static PopoutSlot g_pop[POPOUT_MAX_TABS];
static int g_popClassReg = 0;

int Popout_CanDetachTab(int tabIdx)
{
    return (tabIdx >= 0 && tabIdx < 9) || (tabIdx == 15);
}

int Popout_IsTabDetached(int tabIdx)
{
    if (tabIdx < 0 || tabIdx >= POPOUT_MAX_TABS)
        return 0;
    return (g_pop[tabIdx].detached && g_pop[tabIdx].hwnd && IsWindow(g_pop[tabIdx].hwnd)) ? 1 : 0;
}

int Popout_AnyGraphDetached(void)
{
    int i;
    for (i = 1; i <= 6; i++)
        if (Popout_IsTabDetached(i))
            return 1;
    return 0;
}

static void PopoutUpdateNavBadge(int tabIdx)
{
    if (tabIdx < 0 || tabIdx >= NUM_ABAS || !hNav[tabIdx])
        return;
    if (Popout_IsTabDetached(tabIdx))
    {
        char lbl[96];
        snprintf(lbl, sizeof(lbl), "%s [Pop]", UiNomeAbaLocalizado(tabIdx));
        SetWindowTextA(hNav[tabIdx], lbl);
    }
    else
    {
        SetWindowTextA(hNav[tabIdx], UiNomeAbaLocalizado(tabIdx));
    }
    InvalidateRect(hNav[tabIdx], NULL, FALSE);
}

static void PopoutReparentControls(int tabIdx, HWND newParent, int show)
{
    int cmd = show ? SW_SHOW : SW_HIDE;
    switch (tabIdx)
    {
    case 0:
        if (hDashboard) { SetParent(hDashboard, newParent); ShowWindow(hDashboard, cmd); }
        break;
    case 1:
        if (hGraphCPU)  { SetParent(hGraphCPU, newParent);  ShowWindow(hGraphCPU, cmd); }
        break;
    case 2:
        if (hGraphRAM)  { SetParent(hGraphRAM, newParent);  ShowWindow(hGraphRAM, cmd); }
        break;
    case 3:
        if (hGraphTemp) { SetParent(hGraphTemp, newParent); ShowWindow(hGraphTemp, cmd); }
        break;
    case 4:
        if (hGraphDisk) { SetParent(hGraphDisk, newParent); ShowWindow(hGraphDisk, cmd); }
        break;
    case 5:
        if (hGraphNet)  { SetParent(hGraphNet, newParent);  ShowWindow(hGraphNet, cmd); }
        break;
    case 6:
        if (hGraphGPU)  { SetParent(hGraphGPU, newParent);  ShowWindow(hGraphGPU, cmd); }
        break;
    case 7:
        if (hPainelProcessos)  { SetParent(hPainelProcessos, newParent);  ShowWindow(hPainelProcessos, cmd); }
        if (hEditPesquisaProc) { SetParent(hEditPesquisaProc, newParent); ShowWindow(hEditPesquisaProc, cmd); }
        if (hChkAgrupar)       { SetParent(hChkAgrupar, newParent);       ShowWindow(hChkAgrupar, cmd); }
        if (hChkArvore)        { SetParent(hChkArvore, newParent);        ShowWindow(hChkArvore, cmd); }
        if (hLabelProcCount)   { SetParent(hLabelProcCount, newParent);   ShowWindow(hLabelProcCount, cmd); }
        if (hListViewProc)     { SetParent(hListViewProc, newParent);     ShowWindow(hListViewProc, cmd); }
        break;
    case 8:
        if (hPainelLig)     { SetParent(hPainelLig, newParent);     ShowWindow(hPainelLig, cmd); }
        if (hEditLig)       { SetParent(hEditLig, newParent);       ShowWindow(hEditLig, cmd); }
        if (hChkLigAtivas)  { SetParent(hChkLigAtivas, newParent);  ShowWindow(hChkLigAtivas, cmd); }
        if (hBtnGeoToggle)  { SetParent(hBtnGeoToggle, newParent);  ShowWindow(hBtnGeoToggle, cmd); }
        if (hLabelLigCount) { SetParent(hLabelLigCount, newParent); ShowWindow(hLabelLigCount, cmd); }
        if (hListViewLig)   { SetParent(hListViewLig, newParent); }
        if (hGeoRadarPanel) { SetParent(hGeoRadarPanel, newParent); }
        GeoRadar_SetVisible(show ? 1 : (abaAtual == 8));
        break;
    case 15:
    {
        HWND hTopo = Topology_GetPanelHwnd();
        if (hTopo)
        {
            SetParent(hTopo, newParent);
            Topology_Show(show ? 1 : (abaAtual == 15));
        }
        break;
    }
    }
}

static void PopoutLayoutTab(int tabIdx, HWND hwnd)
{
    RECT rc;
    int w, h, topY = POPOUT_TOPBAR_H;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;

    if (g_pop[tabIdx].hBtnDock)
        MoveWindow(g_pop[tabIdx].hBtnDock, w - 70, 4, 62, 22, TRUE);
    if (g_pop[tabIdx].hBtnPin)
        MoveWindow(g_pop[tabIdx].hBtnPin, w - 134, 4, 58, 22, TRUE);

    if (h <= topY + 4 || w <= 20)
        return;

    switch (tabIdx)
    {
    case 0:
        if (hDashboard) MoveWindow(hDashboard, 0, topY, w, h - topY, TRUE);
        break;
    case 1:
        if (hGraphCPU)  MoveWindow(hGraphCPU, 0, topY, w, h - topY, TRUE);
        break;
    case 2:
        if (hGraphRAM)  MoveWindow(hGraphRAM, 0, topY, w, h - topY, TRUE);
        break;
    case 3:
        if (hGraphTemp) MoveWindow(hGraphTemp, 0, topY, w, h - topY, TRUE);
        break;
    case 4:
        if (hGraphDisk) MoveWindow(hGraphDisk, 0, topY, w, h - topY, TRUE);
        break;
    case 5:
        if (hGraphNet)  MoveWindow(hGraphNet, 0, topY, w, h - topY, TRUE);
        break;
    case 6:
        if (hGraphGPU)  MoveWindow(hGraphGPU, 0, topY, w, h - topY, TRUE);
        break;
    case 7:
    {
        int pad = 10;
        int cx = pad, cy = topY + pad;
        int cw = w - pad * 2, ch = (h - topY) - pad * 2;
        int barH = 34, lblW = 104, editW = 200;
        int chkW = 84, arvW = 84, xChk, xArv, xCnt, wCnt;
        if (cw < 100) cw = 100;
        if (ch < 60) ch = 60;
        if (editW > cw - lblW - 8) editW = cw - lblW - 8;
        if (editW < 60) editW = 60;
        xChk = cx + lblW + 6 + editW + 10;
        xArv = xChk + chkW + 6;
        xCnt = xArv + arvW + 8;
        wCnt = cx + cw - xCnt;
        if (wCnt < 0) wCnt = 0;

        if (hPainelProcessos)  MoveWindow(hPainelProcessos, cx, cy + 2, lblW, 24, TRUE);
        if (hEditPesquisaProc) MoveWindow(hEditPesquisaProc, cx + lblW + 6, cy + 2, editW, 24, TRUE);
        if (hChkAgrupar)       MoveWindow(hChkAgrupar, xChk, cy + 2, chkW, 24, TRUE);
        if (hChkArvore)        MoveWindow(hChkArvore, xArv, cy + 2, arvW, 24, TRUE);
        if (hLabelProcCount)   MoveWindow(hLabelProcCount, xCnt, cy + 2, wCnt, 24, TRUE);
        if (hListViewProc && ch > barH)
            MoveWindow(hListViewProc, cx, cy + barH, cw, ch - barH, TRUE);
        break;
    }
    case 8:
    {
        int pad = 10;
        int cx = pad, cy = topY + pad;
        int cw = w - pad * 2, ch = (h - topY) - pad * 2;
        int barH = 34, lblW = 98, editW = 200, chkW = 158;
        int xChk, xCnt, wCnt;
        if (cw < 100) cw = 100;
        if (ch < 60) ch = 60;
        if (editW > cw - lblW - 8) editW = cw - lblW - 8;
        if (editW < 60) editW = 60;
        xChk = cx + lblW + 6 + editW + 10;
        xCnt = xChk + chkW + 8 + 116;
        wCnt = cx + cw - xCnt;
        if (wCnt < 0) wCnt = 0;

        if (hPainelLig)     MoveWindow(hPainelLig, cx, cy + 2, lblW, 24, TRUE);
        if (hEditLig)       MoveWindow(hEditLig, cx + lblW + 6, cy + 2, editW, 24, TRUE);
        if (hChkLigAtivas)  MoveWindow(hChkLigAtivas, xChk, cy + 2, chkW, 24, TRUE);
        GeoRadar_Layout(cx, cy, cw, ch, barH, xChk + chkW + 8);
        if (hLabelLigCount) MoveWindow(hLabelLigCount, xCnt, cy + 2, wCnt, 24, TRUE);
        if (hListViewLig && ch > barH)
            MoveWindow(hListViewLig, cx, cy + barH, cw, ch - barH, TRUE);
        break;
    }
    case 15:
    {
        RECT tr = {0, topY, w, h};
        Topology_Layout(&tr);
        break;
    }
    }
}

static LRESULT CALLBACK PopoutWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    int tabIdx = (int)(INT_PTR)GetWindowLongPtrA(hwnd, GWLP_USERDATA);

    switch (msg)
    {
    case WM_CREATE:
    {
        CREATESTRUCTA *cs = (CREATESTRUCTA *)lParam;
        HINSTANCE hi = GetModuleHandleA(NULL);
        HFONT fSmall = g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        tabIdx = (int)(INT_PTR)cs->lpCreateParams;
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)tabIdx);

        if (tabIdx >= 0 && tabIdx < POPOUT_MAX_TABS)
        {
            g_pop[tabIdx].hBtnPin = CreateWindowExA(0, "BUTTON", "Pin",
                                                    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                                    0, 4, 58, 22, hwnd, (HMENU)(UINT_PTR)IDC_POP_PIN, hi, NULL);
            g_pop[tabIdx].hBtnDock = CreateWindowExA(0, "BUTTON", "Re-Dock",
                                                     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                                     0, 4, 62, 22, hwnd, (HMENU)(UINT_PTR)IDC_POP_DOCK, hi, NULL);
            if (g_pop[tabIdx].hBtnPin)
            {
                SendMessage(g_pop[tabIdx].hBtnPin, WM_SETFONT, (WPARAM)fSmall, TRUE);
                UiEnableHoverButton(g_pop[tabIdx].hBtnPin);
            }
            if (g_pop[tabIdx].hBtnDock)
            {
                SendMessage(g_pop[tabIdx].hBtnDock, WM_SETFONT, (WPARAM)fSmall, TRUE);
                UiEnableHoverButton(g_pop[tabIdx].hBtnDock);
            }
        }
        return 0;
    }

    case WM_SIZE:
        if (tabIdx >= 0 && tabIdx < POPOUT_MAX_TABS && g_pop[tabIdx].detached)
            PopoutLayoutTab(tabIdx, hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc, bar;
        HFONT oldF;
        char hdr[96];
        HPEN bp, op;

        GetClientRect(hwnd, &rc);
        FillRect(dc, &rc, g_brWindow);

        SetRect(&bar, 0, 0, rc.right, POPOUT_TOPBAR_H);
        FillRect(dc, &bar, g_brHeader);

        bp = CreatePen(PS_SOLID, 1, g_ui.border);
        op = (HPEN)SelectObject(dc, bp);
        MoveToEx(dc, 0, POPOUT_TOPBAR_H - 1, NULL);
        LineTo(dc, rc.right, POPOUT_TOPBAR_H - 1);
        SelectObject(dc, op);
        DeleteObject(bp);

        SetBkMode(dc, TRANSPARENT);
        oldF = (HFONT)SelectObject(dc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textPrimary);
        snprintf(hdr, sizeof(hdr), "WinMon  -  %s%s",
                 (tabIdx >= 0 && tabIdx < POPOUT_MAX_TABS) ? UiNomeAbaLocalizado(tabIdx) : "Panel",
                 (tabIdx >= 0 && tabIdx < POPOUT_MAX_TABS && g_pop[tabIdx].pinned) ? "  [PINNED]" : "");
        {
            RECT tr = {10, 0, rc.right - 144, POPOUT_TOPBAR_H};
            DrawTextA(dc, hdr, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
        SelectObject(dc, oldF);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DRAWITEM:
    {
        const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON &&
            (dis->CtlID == IDC_POP_PIN || dis->CtlID == IDC_POP_DOCK))
        {
            int accent = (dis->CtlID == IDC_POP_PIN && tabIdx >= 0 && tabIdx < POPOUT_MAX_TABS && g_pop[tabIdx].pinned);
            UiDrawToolbarButton(dis, accent ? 1 : 0);
            return TRUE;
        }
        if (hMainWindow && IsWindow(hMainWindow))
            return SendMessage(hMainWindow, msg, wParam, lParam);
        break;
    }

    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        if (id == IDC_POP_DOCK)
        {
            Popout_RedockTab(tabIdx);
            return 0;
        }
        if (id == IDC_POP_PIN && tabIdx >= 0 && tabIdx < POPOUT_MAX_TABS)
        {
            g_pop[tabIdx].pinned = !g_pop[tabIdx].pinned;
            SetWindowPos(hwnd, g_pop[tabIdx].pinned ? HWND_TOPMOST : HWND_NOTOPMOST,
                         0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (g_pop[tabIdx].hBtnPin)
                SetWindowTextA(g_pop[tabIdx].hBtnPin, g_pop[tabIdx].pinned ? "Pinned" : "Pin");
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (hMainWindow && IsWindow(hMainWindow))
            return SendMessage(hMainWindow, msg, wParam, lParam);
        return 0;
    }

    case WM_NOTIFY:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN:
    case WM_CONTEXTMENU:
        if (hMainWindow && IsWindow(hMainWindow))
            return SendMessage(hMainWindow, msg, wParam, lParam);
        break;

    case WM_CLOSE:
        Popout_RedockTab(tabIdx);
        return 0;
    }

    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void Popout_DetachTab(int tabIdx)
{
    WNDCLASSA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);
    char title[96];
    int initW, initH;

    if (!Popout_CanDetachTab(tabIdx) || !hMainWindow)
        return;

    if (Popout_IsTabDetached(tabIdx))
    {
        Popout_FocusTab(tabIdx);
        return;
    }

    if (!g_popClassReg)
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = PopoutWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(101));
        wc.hbrBackground = g_brWindow;
        wc.lpszClassName = POPOUT_WND_CLASS;
        if (RegisterClassA(&wc))
            g_popClassReg = 1;
    }

    initW = (tabIdx == 7 || tabIdx == 8 || tabIdx == 15) ? 980 : (tabIdx == 0 ? 900 : 760);
    initH = (tabIdx == 7 || tabIdx == 8 || tabIdx == 15) ? 620 : (tabIdx == 0 ? 540 : 440);
    snprintf(title, sizeof(title), "WinMon - %s", UiNomeAbaLocalizado(tabIdx));

    g_pop[tabIdx].pinned = 0;
    g_pop[tabIdx].hwnd = CreateWindowExA(0, POPOUT_WND_CLASS, title,
                                         WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                         CW_USEDEFAULT, CW_USEDEFAULT, initW, initH,
                                         NULL, NULL, hi, (LPVOID)(INT_PTR)tabIdx);
    if (!g_pop[tabIdx].hwnd)
        return;

    g_pop[tabIdx].detached = 1;
    UiApplyWindowFrame(g_pop[tabIdx].hwnd);

    /* Reparent this tab's live controls into the floating window */
    PopoutReparentControls(tabIdx, g_pop[tabIdx].hwnd, 1);
    PopoutLayoutTab(tabIdx, g_pop[tabIdx].hwnd);
    PopoutUpdateNavBadge(tabIdx);

    if (tabIdx == 7)
        AtualizarListViewProcessos();
    else if (tabIdx == 8)
        AtualizarLigacoes();

    ShowWindow(g_pop[tabIdx].hwnd, SW_SHOW);
    UpdateWindow(g_pop[tabIdx].hwnd);

    /* If the detached tab was the active tab in the main window, switch main to a docked tab */
    if (abaAtual == tabIdx)
    {
        int fallback = 0;
        int k;
        for (k = 0; k < POPOUT_MAX_TABS; k++)
        {
            if (!Popout_IsTabDetached(k))
            {
                fallback = k;
                break;
            }
        }
        if (k == POPOUT_MAX_TABS)
            fallback = 9; /* Settings */
        MostrarAba(fallback);
    }

    {
        char msg[96];
        snprintf(msg, sizeof(msg), "Detached %s into a floating window.", UiNomeAbaLocalizado(tabIdx));
        TtsAnunciarAcao(msg);
    }
}

void Popout_RedockTab(int tabIdx)
{
    HWND popWnd;
    if (tabIdx < 0 || tabIdx >= POPOUT_MAX_TABS || !g_pop[tabIdx].detached)
        return;

    popWnd = g_pop[tabIdx].hwnd;
    g_pop[tabIdx].detached = 0;
    g_pop[tabIdx].pinned = 0;
    g_pop[tabIdx].hwnd = NULL;
    g_pop[tabIdx].hBtnPin = NULL;
    g_pop[tabIdx].hBtnDock = NULL;

    /* Move live controls safely back to hMainWindow BEFORE destroying popWnd */
    if (hMainWindow && IsWindow(hMainWindow))
        PopoutReparentControls(tabIdx, hMainWindow, (abaAtual == tabIdx));

    if (popWnd && IsWindow(popWnd))
        DestroyWindow(popWnd);

    PopoutUpdateNavBadge(tabIdx);
    if (hMainWindow && IsWindow(hMainWindow))
    {
        RedimensionarConteudo(hMainWindow);
        MostrarAba(abaAtual);
    }
}

void Popout_ToggleTab(int tabIdx)
{
    if (!Popout_CanDetachTab(tabIdx))
    {
        TtsAnunciarAcao("This tab cannot be popped out.");
        return;
    }
    if (Popout_IsTabDetached(tabIdx))
        Popout_RedockTab(tabIdx);
    else
        Popout_DetachTab(tabIdx);
}

void Popout_FocusTab(int tabIdx)
{
    if (!Popout_IsTabDetached(tabIdx))
        return;
    if (IsIconic(g_pop[tabIdx].hwnd))
        ShowWindow(g_pop[tabIdx].hwnd, SW_RESTORE);
    SetForegroundWindow(g_pop[tabIdx].hwnd);
    BringWindowToTop(g_pop[tabIdx].hwnd);
}

void Popout_RedockAll(void)
{
    int i;
    for (i = 0; i < POPOUT_MAX_TABS; i++)
        if (g_pop[i].detached)
            Popout_RedockTab(i);
}

void Popout_HandleNavContextMenu(HWND hwndMain, HWND hwndTarget, int xScreen, int yScreen)
{
    int i, tabIdx = -1;
    HMENU hMenu;
    UINT cmd;
    char txt[96];

    for (i = 0; i < NUM_ABAS; i++)
    {
        if (hNav[i] && hNav[i] == hwndTarget)
        {
            tabIdx = i;
            break;
        }
    }
    if (tabIdx < 0 || !Popout_CanDetachTab(tabIdx))
        return;

    hMenu = CreatePopupMenu();
    if (!hMenu)
        return;

    if (Popout_IsTabDetached(tabIdx))
    {
        snprintf(txt, sizeof(txt), "Focus Floating '%s'", UiNomeAbaLocalizado(tabIdx));
        AppendMenuA(hMenu, MF_STRING, 1, txt);
        snprintf(txt, sizeof(txt), "Re-Dock '%s' to Main Window", UiNomeAbaLocalizado(tabIdx));
        AppendMenuA(hMenu, MF_STRING, 2, txt);
    }
    else
    {
        snprintf(txt, sizeof(txt), "Pop Out '%s' to Floating Window", UiNomeAbaLocalizado(tabIdx));
        AppendMenuA(hMenu, MF_STRING, 3, txt);
    }
    AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuA(hMenu, MF_STRING, 4, "Re-Dock All Floating Tabs");

    if (xScreen == -1 && yScreen == -1)
    {
        POINT pt;
        GetCursorPos(&pt);
        xScreen = pt.x;
        yScreen = pt.y;
    }
    cmd = (UINT)TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, xScreen, yScreen, 0, hwndMain, NULL);
    DestroyMenu(hMenu);

    if (cmd == 1)      Popout_FocusTab(tabIdx);
    else if (cmd == 2) Popout_RedockTab(tabIdx);
    else if (cmd == 3) Popout_DetachTab(tabIdx);
    else if (cmd == 4) Popout_RedockAll();
}

void Popout_ApplyThemeAll(void)
{
    int i;
    for (i = 0; i < POPOUT_MAX_TABS; i++)
    {
        if (Popout_IsTabDetached(i))
        {
            UiApplyWindowFrame(g_pop[i].hwnd);
            InvalidateRect(g_pop[i].hwnd, NULL, TRUE);
        }
    }
}

void Popout_Cleanup(void)
{
    Popout_RedockAll();
}
