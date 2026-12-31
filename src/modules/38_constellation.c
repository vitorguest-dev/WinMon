#include "../winmon.h"

/* ========================================================================= */
/* 38_constellation.c                                                        */
/*   WinMon Live Process Constellation - Interactive System Graph (Ctrl+Q)   */
/*   - 4 glowing resource hubs (CPU, RAM, DISK, NET) with live pulse         */
/*   - Top 24 active processes gliding smoothly around dominant resource     */
/*   - Animated data edges + parent-child links + node sizing by RAM         */
/*   - Hover tooltips + 1-click Inspect, Lower Priority, Firewall & Kill     */
/* ========================================================================= */

#define CONST_WND_CLASS   "WinMonConstellationClass"
#define CONST_TIMER_ANIM  9801
#define CONST_MAX_NODES   24
#define CONST_PI          3.14159265358979323846

enum
{
    CONST_HUB_CPU  = 0,
    CONST_HUB_RAM  = 1,
    CONST_HUB_DISK = 2,
    CONST_HUB_NET  = 3
};

typedef struct
{
    DWORD pid;
    DWORD ppid;
    char exe[64];
    double cpu;
    double ramMB;
    double diskKBs;
    double netKBs;
    int hub;
    double x, y;
    double tx, ty;
    int radius;
} ConstNode;

static HWND g_hConstWnd = NULL;
static UiBackBuffer g_constBB = {0};
static ConstNode g_cNodes[CONST_MAX_NODES];
static int g_cNodeCount = 0;
static int g_cHoverIdx = -1;
static DWORD g_cSelPid = 0;
static int g_cFilterHub = -1; /* -1 = All, 0..3 = specific hub */
static int g_cPaused = 0;
static int g_cPinned = 0;
static float g_cPhase = 0.0f;
static POINT g_cMouse = {-1, -1};
static ULONGLONG g_cLastSyncTick = 0;

static RECT g_cChipAll, g_cChipCpu, g_cChipRam, g_cChipDisk, g_cChipNet, g_cChipPause, g_cChipPin;
static RECT g_cBtnInspect, g_cBtnLower, g_cBtnFw, g_cBtnKill, g_cBtnClose;

static COLORREF ConstHubColor(int hub)
{
    switch (hub)
    {
    case CONST_HUB_CPU:  return RGB(56, 189, 248);  /* Cyan */
    case CONST_HUB_RAM:  return RGB(168, 85, 247);  /* Violet */
    case CONST_HUB_DISK: return RGB(245, 158, 11);  /* Amber */
    case CONST_HUB_NET:  return RGB(16, 185, 129);  /* Emerald */
    default:             return RGB(56, 189, 248);
    }
}

static void ConstSyncNodes(int w, int h)
{
    int idxList[MAX_PROCESSES];
    double scores[MAX_PROCESSES];
    int nCand = 0, i, j;
    ConstNode next[CONST_MAX_NODES];
    int nextN = 0;
    int hubCounts[4] = {0, 0, 0, 0};
    int hubSlots[4] = {0, 0, 0, 0};
    double cx = (double)w * 0.5;
    double cy = (double)(h + 44) * 0.5;
    double hubDistX = (double)w * 0.21;
    double hubDistY = (double)(h - 110) * 0.21;
    double hx[4], hy[4];

    if (hubDistX < 90.0) hubDistX = 90.0;
    if (hubDistY < 70.0) hubDistY = 70.0;
    hx[CONST_HUB_CPU]  = cx;            hy[CONST_HUB_CPU]  = cy - hubDistY;
    hx[CONST_HUB_RAM]  = cx + hubDistX; hy[CONST_HUB_RAM]  = cy;
    hx[CONST_HUB_DISK] = cx;            hy[CONST_HUB_DISK] = cy + hubDistY;
    hx[CONST_HUB_NET]  = cx - hubDistX; hy[CONST_HUB_NET]  = cy;

    for (i = 0; i < totalListaProcessos && nCand < MAX_PROCESSES; i++)
    {
        const ProcessoInfo *p = &listaProcessos[i];
        double dKBs, nKBs, sc;
        int dom = CONST_HUB_RAM;
        if (p->pid <= 4)
            continue;
        dKBs = (p->diskReadBps + p->diskWriteBps) / 1024.0;
        nKBs = (p->netDownBps + p->netUpBps) / 1024.0;

        if (nKBs >= 4.0 && nKBs >= dKBs * 0.5)       dom = CONST_HUB_NET;
        else if (dKBs >= 32.0 && p->cpuPercent < 8.0) dom = CONST_HUB_DISK;
        else if (p->cpuPercent >= 1.5)                dom = CONST_HUB_CPU;
        else                                          dom = CONST_HUB_RAM;

        if (g_cFilterHub >= 0 && dom != g_cFilterHub)
            continue;

        sc = p->cpuPercent * 6.0 + (double)p->memUsageMB * 0.04 + dKBs * 0.08 + nKBs * 0.25;
        if (sc < 0.5)
            continue;
        idxList[nCand] = i;
        scores[nCand] = sc;
        nCand++;
    }

    /* Partial selection sort for top CONST_MAX_NODES */
    for (i = 0; i < nCand && i < CONST_MAX_NODES; i++)
    {
        int best = i;
        for (j = i + 1; j < nCand; j++)
            if (scores[j] > scores[best]) best = j;
        if (best != i)
        {
            int ti = idxList[i]; idxList[i] = idxList[best]; idxList[best] = ti;
            double ts = scores[i]; scores[i] = scores[best]; scores[best] = ts;
        }
    }

    nextN = (nCand < CONST_MAX_NODES) ? nCand : CONST_MAX_NODES;
    for (i = 0; i < nextN; i++)
    {
        const ProcessoInfo *p = &listaProcessos[idxList[i]];
        ConstNode *cn = &next[i];
        int k;
        ZeroMemory(cn, sizeof(*cn));
        cn->pid = p->pid;
        cn->ppid = p->ppid;
        strncpy_s(cn->exe, sizeof(cn->exe), p->exeFile, _TRUNCATE);
        cn->cpu = p->cpuPercent;
        cn->ramMB = (double)p->memUsageMB;
        cn->diskKBs = (p->diskReadBps + p->diskWriteBps) / 1024.0;
        cn->netKBs = (p->netDownBps + p->netUpBps) / 1024.0;

        if (cn->netKBs >= 4.0 && cn->netKBs >= cn->diskKBs * 0.5) cn->hub = CONST_HUB_NET;
        else if (cn->diskKBs >= 32.0 && cn->cpu < 8.0)            cn->hub = CONST_HUB_DISK;
        else if (cn->cpu >= 1.5)                                  cn->hub = CONST_HUB_CPU;
        else                                                      cn->hub = CONST_HUB_RAM;

        hubCounts[cn->hub]++;
        cn->radius = 8 + (int)(sqrt(cn->ramMB) * 0.42);
        if (cn->radius > 22) cn->radius = 22;

        /* Preserve previous screen coordinates for smooth interpolation */
        cn->x = hx[cn->hub];
        cn->y = hy[cn->hub];
        for (k = 0; k < g_cNodeCount; k++)
        {
            if (g_cNodes[k].pid == cn->pid)
            {
                cn->x = g_cNodes[k].x;
                cn->y = g_cNodes[k].y;
                break;
            }
        }
    }

    /* Assign orbital target coordinates around each hub */
    for (i = 0; i < nextN; i++)
    {
        ConstNode *cn = &next[i];
        int hIdx = cn->hub;
        int slot = hubSlots[hIdx]++;
        int total = hubCounts[hIdx] > 0 ? hubCounts[hIdx] : 1;
        double baseAng = (hIdx == CONST_HUB_CPU)  ? -CONST_PI * 0.5
                       : (hIdx == CONST_HUB_RAM)  ?  0.0
                       : (hIdx == CONST_HUB_DISK) ?  CONST_PI * 0.5
                                                  :  CONST_PI;
        double spread = CONST_PI * 1.15;
        double ang = baseAng - spread * 0.5 + (total > 1 ? (spread * (double)slot / (double)(total - 1)) : spread * 0.5);
        double orbitR = 92.0 + (slot % 2) * 44.0;
        double tx = hx[hIdx] + cos(ang) * orbitR;
        double ty = hy[hIdx] + sin(ang) * orbitR;
        if (tx < 42.0) tx = 42.0;
        if (tx > (double)w - 42.0) tx = (double)w - 42.0;
        if (ty < 72.0) ty = 72.0;
        if (ty > (double)h - 76.0) ty = (double)h - 76.0;
        cn->tx = tx;
        cn->ty = ty;
    }

    memcpy(g_cNodes, next, (size_t)nextN * sizeof(ConstNode));
    g_cNodeCount = nextN;
}

static void ConstDrawChip(HDC dc, RECT rc, const char *txt, int active, COLORREF col)
{
    int hov = PtInRect(&rc, g_cMouse);
    UiDrawRoundedRect(dc, rc, 6,
                      active ? col : (hov ? g_ui.bgBtnHover : g_ui.bgBtn),
                      active ? col : (hov ? g_ui.accent : g_ui.border), 1);
    SetTextColor(dc, active ? RGB(255, 255, 255) : g_ui.textPrimary);
    DrawTextA(dc, txt, -1, &rc, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
}

static void ConstPaint(HWND hwnd, HDC target)
{
    RECT rc;
    HDC dc;
    int w, h, i, selIdx = -1;
    COLORREF bg = g_ui.isDark ? RGB(7, 11, 20) : RGB(230, 238, 248);
    HFONT fSub = g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    HFONT fSmall = g_fontSmall ? g_fontSmall : fSub;
    HFONT oldF;
    double cx, cy, hubDistX, hubDistY;
    POINT hubPt[4];
    const char *hubLbl[4] = {"CPU", "RAM", "DISK", "NET"};
    char hubVal[4][32];

    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 100 || h < 100)
        return;

    dc = UiBackBufferBegin(&g_constBB, target, w, h);
    if (!dc)
        return;

    /* 1. Space Backdrop + Subtle Starfield */
    {
        HBRUSH br = CreateSolidBrush(bg);
        FillRect(dc, &rc, br);
        DeleteObject(br);
        for (i = 0; i < 70; i++)
        {
            unsigned int h1 = (unsigned int)(i * 2654435761u + 17u);
            unsigned int h2 = (unsigned int)((i + 29) * 2246822519u + 71u);
            int sx = (int)(h1 % (unsigned int)w);
            int sy = 46 + (int)(h2 % (unsigned int)(h > 50 ? h - 50 : 1));
            COLORREF sc = g_ui.isDark ? RGB(56, 76, 108) : RGB(170, 188, 212);
            SetPixelV(dc, sx, sy, sc);
        }
    }

    cx = (double)w * 0.5;
    cy = (double)(h + 44) * 0.5;
    hubDistX = (double)w * 0.21;
    hubDistY = (double)(h - 110) * 0.21;
    if (hubDistX < 90.0) hubDistX = 90.0;
    if (hubDistY < 70.0) hubDistY = 70.0;

    hubPt[CONST_HUB_CPU]  = (POINT){(LONG)cx, (LONG)(cy - hubDistY)};
    hubPt[CONST_HUB_RAM]  = (POINT){(LONG)(cx + hubDistX), (LONG)cy};
    hubPt[CONST_HUB_DISK] = (POINT){(LONG)cx, (LONG)(cy + hubDistY)};
    hubPt[CONST_HUB_NET]  = (POINT){(LONG)(cx - hubDistX), (LONG)cy};

    snprintf(hubVal[CONST_HUB_CPU],  sizeof(hubVal[0]), "%.0f%%", ultimoCpuPercent);
    snprintf(hubVal[CONST_HUB_RAM],  sizeof(hubVal[0]), "%.0f%%", ultimoRamPercent);
    snprintf(hubVal[CONST_HUB_DISK], sizeof(hubVal[0]), "%.1fM", (ultimoDiskRead + ultimoDiskWrite) / 1048576.0);
    snprintf(hubVal[CONST_HUB_NET],  sizeof(hubVal[0]), "%.1fM", (ultimoNetDown + ultimoNetUp) / 1048576.0);

    /* Subtle backbone ring connecting the 4 resource hubs */
    {
        HPEN rp = CreatePen(PS_DOT, 1, UiBlendColor(g_ui.accent, bg, 85));
        HPEN op = (HPEN)SelectObject(dc, rp);
        HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
        Polygon(dc, hubPt, 4);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(rp);
    }

    /* 2. Parent-Child Process Links */
    {
        HPEN pp = CreatePen(PS_DOT, 1, UiBlendColor(RGB(148, 163, 184), bg, 90));
        HPEN op = (HPEN)SelectObject(dc, pp);
        int j;
        for (i = 0; i < g_cNodeCount; i++)
        {
            if (g_cNodes[i].ppid <= 4) continue;
            for (j = 0; j < g_cNodeCount; j++)
            {
                if (i != j && g_cNodes[j].pid == g_cNodes[i].ppid)
                {
                    MoveToEx(dc, (int)g_cNodes[i].x, (int)g_cNodes[i].y, NULL);
                    LineTo(dc, (int)g_cNodes[j].x, (int)g_cNodes[j].y);
                    break;
                }
            }
        }
        SelectObject(dc, op);
        DeleteObject(pp);
    }

    /* 3. Animated Edges from Resource Hubs to Process Nodes */
    for (i = 0; i < g_cNodeCount; i++)
    {
        const ConstNode *cn = &g_cNodes[i];
        int hl = (i == g_cHoverIdx || cn->pid == g_cSelPid);
        COLORREF col = ConstHubColor(cn->hub);
        POINT hp = hubPt[cn->hub];
        HPEN ep = CreatePen(PS_SOLID, hl ? 2 : 1, UiBlendColor(col, bg, hl ? 235 : 115));
        HPEN op = (HPEN)SelectObject(dc, ep);
        MoveToEx(dc, hp.x, hp.y, NULL);
        LineTo(dc, (int)cn->x, (int)cn->y);
        SelectObject(dc, op);
        DeleteObject(ep);

        /* Traveling pulse dot along active edge */
        if (hl || cn->cpu >= 1.5 || cn->diskKBs >= 16.0 || cn->netKBs >= 2.0)
        {
            float t = fmodf(g_cPhase + (float)i * 0.13f, 1.0f);
            int px = hp.x + (int)((cn->x - (double)hp.x) * (double)t);
            int py = hp.y + (int)((cn->y - (double)hp.y) * (double)t);
            HBRUSH pb = CreateSolidBrush(hl ? RGB(255, 255, 255) : col);
            HBRUSH ob = (HBRUSH)SelectObject(dc, pb);
            HPEN np = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, px - 3, py - 3, px + 4, py + 4);
            SelectObject(dc, np);
            SelectObject(dc, ob);
            DeleteObject(pb);
        }
    }

    /* 4. Draw 4 Glowing Resource Hubs */
    SetBkMode(dc, TRANSPARENT);
    oldF = (HFONT)SelectObject(dc, fSmall);
    for (i = 0; i < 4; i++)
    {
        COLORREF col = ConstHubColor(i);
        int pulse = 26 + (int)(sin((double)g_cPhase * 6.283 + (double)i) * 4.0);
        HPEN gp = CreatePen(PS_SOLID, 2, UiBlendColor(col, bg, 110));
        HBRUSH hb = CreateSolidBrush(UiBlendColor(col, bg, 200));
        HPEN cp = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
        HPEN op = (HPEN)SelectObject(dc, gp);
        HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
        RECT r1 = {hubPt[i].x - 24, hubPt[i].y - 14, hubPt[i].x + 24, hubPt[i].y};
        RECT r2 = {hubPt[i].x - 24, hubPt[i].y,      hubPt[i].x + 24, hubPt[i].y + 14};

        Ellipse(dc, hubPt[i].x - pulse, hubPt[i].y - pulse, hubPt[i].x + pulse, hubPt[i].y + pulse);
        SelectObject(dc, hb);
        SelectObject(dc, cp);
        Ellipse(dc, hubPt[i].x - 22, hubPt[i].y - 22, hubPt[i].x + 23, hubPt[i].y + 23);

        SetTextColor(dc, RGB(255, 255, 255));
        DrawTextA(dc, hubLbl[i], -1, &r1, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        DrawTextA(dc, hubVal[i], -1, &r2, DT_CENTER | DT_SINGLELINE | DT_VCENTER);

        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(gp);
        DeleteObject(hb);
        DeleteObject(cp);
    }

    /* 5. Draw Process Nodes + Labels */
    for (i = 0; i < g_cNodeCount; i++)
    {
        const ConstNode *cn = &g_cNodes[i];
        int hl = (i == g_cHoverIdx || cn->pid == g_cSelPid);
        COLORREF col = (cn->cpu >= 25.0) ? RGB(239, 68, 68)
                     : (cn->cpu >= 8.0)  ? RGB(245, 158, 11)
                                         : ConstHubColor(cn->hub);
        int r = cn->radius + (hl ? 3 : 0);
        int nx = (int)cn->x, ny = (int)cn->y;
        HBRUSH nb = CreateSolidBrush(UiBlendColor(col, bg, hl ? 245 : 190));
        HPEN np = CreatePen(PS_SOLID, hl ? 2 : 1, hl ? RGB(255, 255, 255) : col);
        HBRUSH ob = (HBRUSH)SelectObject(dc, nb);
        HPEN op = (HPEN)SelectObject(dc, np);
        RECT lr = {nx - 56, ny + r + 2, nx + 56, ny + r + 16};

        if (cn->pid == g_cSelPid)
            selIdx = i;

        if (hl)
        {
            HPEN hp = CreatePen(PS_SOLID, 1, UiBlendColor(col, bg, 140));
            SelectObject(dc, GetStockObject(NULL_BRUSH));
            SelectObject(dc, hp);
            Ellipse(dc, nx - r - 5, ny - r - 5, nx + r + 6, ny + r + 6);
            SelectObject(dc, nb);
            SelectObject(dc, np);
            DeleteObject(hp);
        }

        Ellipse(dc, nx - r, ny - r, nx + r + 1, ny + r + 1);
        SetTextColor(dc, hl ? RGB(255, 255, 255) : g_ui.textPrimary);
        DrawTextA(dc, cn->exe, -1, &lr, DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(nb);
        DeleteObject(np);
    }

    /* 6. Top Control Bar */
    {
        RECT hdr = {0, 0, w, 44};
        HBRUSH hb = CreateSolidBrush(g_ui.bgHeader);
        HPEN bp = CreatePen(PS_SOLID, 1, g_ui.border);
        HPEN op = (HPEN)SelectObject(dc, bp);
        int x = 12, y = 10;
        FillRect(dc, &hdr, hb);
        MoveToEx(dc, 0, 43, NULL);
        LineTo(dc, w, 43);
        SelectObject(dc, op);
        DeleteObject(bp);
        DeleteObject(hb);

        SetRect(&g_cChipAll,  x, y, x + 42, y + 24); x += 48;
        SetRect(&g_cChipCpu,  x, y, x + 44, y + 24); x += 50;
        SetRect(&g_cChipRam,  x, y, x + 44, y + 24); x += 50;
        SetRect(&g_cChipDisk, x, y, x + 46, y + 24); x += 52;
        SetRect(&g_cChipNet,  x, y, x + 44, y + 24);

        SetRect(&g_cChipPin,   w - 78, y, w - 12, y + 24);
        SetRect(&g_cChipPause, w - 146, y, w - 84, y + 24);

        ConstDrawChip(dc, g_cChipAll,  "All",  g_cFilterHub == -1, g_ui.accent);
        ConstDrawChip(dc, g_cChipCpu,  "CPU",  g_cFilterHub == CONST_HUB_CPU,  ConstHubColor(CONST_HUB_CPU));
        ConstDrawChip(dc, g_cChipRam,  "RAM",  g_cFilterHub == CONST_HUB_RAM,  ConstHubColor(CONST_HUB_RAM));
        ConstDrawChip(dc, g_cChipDisk, "Disk", g_cFilterHub == CONST_HUB_DISK, ConstHubColor(CONST_HUB_DISK));
        ConstDrawChip(dc, g_cChipNet,  "Net",  g_cFilterHub == CONST_HUB_NET,  ConstHubColor(CONST_HUB_NET));
        ConstDrawChip(dc, g_cChipPause, g_cPaused ? "Resume" : "Pause", g_cPaused, RGB(217, 119, 6));
        ConstDrawChip(dc, g_cChipPin,   g_cPinned ? "Pinned" : "Pin Top", g_cPinned, g_ui.accent);
    }

    /* 7. Hover Tooltip Card */
    if (g_cHoverIdx >= 0 && g_cHoverIdx < g_cNodeCount)
    {
        const ConstNode *cn = &g_cNodes[g_cHoverIdx];
        int tw = 240, th = 68;
        int tx = (int)cn->x + cn->radius + 12;
        int ty = (int)cn->y - th - 8;
        RECT box;
        char l1[96], l2[96], l3[96];
        if (tx + tw > w - 10) tx = (int)cn->x - tw - cn->radius - 12;
        if (tx < 10) tx = 10;
        if (ty < 50) ty = (int)cn->y + cn->radius + 12;
        if (ty + th > h - 60) ty = h - th - 60;
        SetRect(&box, tx, ty, tx + tw, ty + th);
        UiDrawRoundedRect(dc, box, 8, g_ui.tooltipBg, ConstHubColor(cn->hub), 1);
        snprintf(l1, sizeof(l1), "%s (PID %lu)", cn->exe, (unsigned long)cn->pid);
        snprintf(l2, sizeof(l2), "CPU: %.1f%%   |   RAM: %.0f MB", cn->cpu, cn->ramMB);
        snprintf(l3, sizeof(l3), "Disk: %.1f KB/s   |   Net: %.1f KB/s", cn->diskKBs, cn->netKBs);
        {
            RECT r1 = {box.left + 10, box.top + 6,  box.right - 10, box.top + 24};
            RECT r2 = {box.left + 10, box.top + 25, box.right - 10, box.top + 43};
            RECT r3 = {box.left + 10, box.top + 44, box.right - 10, box.top + 62};
            SetTextColor(dc, g_ui.tooltipText);
            DrawTextA(dc, l1, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            SetTextColor(dc, g_ui.textSecondary);
            DrawTextA(dc, l2, -1, &r2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, l3, -1, &r3, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }

    /* 8. Bottom Action Bar when a Process Node is Selected */
    SetRectEmpty(&g_cBtnInspect);
    SetRectEmpty(&g_cBtnLower);
    SetRectEmpty(&g_cBtnFw);
    SetRectEmpty(&g_cBtnKill);
    SetRectEmpty(&g_cBtnClose);
    if (selIdx >= 0 && selIdx < g_cNodeCount)
    {
        const ConstNode *cn = &g_cNodes[selIdx];
        RECT bar = {12, h - 50, w - 12, h - 10};
        int bx = bar.right - 8;
        char info[180];
        UiDrawRoundedRect(dc, bar, 8, g_ui.bgCard, g_ui.border, 1);

        SetRect(&g_cBtnClose,   bx - 52, bar.top + 7, bx, bar.bottom - 7); bx -= 58;
        SetRect(&g_cBtnKill,    bx - 52, bar.top + 7, bx, bar.bottom - 7); bx -= 58;
        SetRect(&g_cBtnFw,      bx - 76, bar.top + 7, bx, bar.bottom - 7); bx -= 82;
        SetRect(&g_cBtnLower,   bx - 92, bar.top + 7, bx, bar.bottom - 7); bx -= 98;
        SetRect(&g_cBtnInspect, bx - 68, bar.top + 7, bx, bar.bottom - 7);

        snprintf(info, sizeof(info), "%s (PID %lu)  |  CPU %.1f%%  |  RAM %.0f MB  |  Disk %.1f KB/s  |  Net %.1f KB/s",
                 cn->exe, (unsigned long)cn->pid, cn->cpu, cn->ramMB, cn->diskKBs, cn->netKBs);
        {
            RECT tr = {bar.left + 12, bar.top, g_cBtnInspect.left - 10, bar.bottom};
            SetTextColor(dc, g_ui.textPrimary);
            DrawTextA(dc, info, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }

        ConstDrawChip(dc, g_cBtnInspect, "Inspect", 0, g_ui.accent);
        ConstDrawChip(dc, g_cBtnLower, "Lower Prio", 0, RGB(217, 119, 6));
        ConstDrawChip(dc, g_cBtnFw, FwIsProcessBlocked(cn->exe) ? "Unblock FW" : "Block FW",
                      FwIsProcessBlocked(cn->exe), RGB(220, 38, 38));
        ConstDrawChip(dc, g_cBtnKill, "Kill", 0, RGB(220, 38, 38));
        ConstDrawChip(dc, g_cBtnClose, "Close", 0, g_ui.accent);
    }

    SelectObject(dc, oldF);
    BitBlt(target, 0, 0, w, h, dc, 0, 0, SRCCOPY);
}

static int ConstHitNode(int mx, int my)
{
    int i;
    for (i = g_cNodeCount - 1; i >= 0; i--)
    {
        double dx = (double)mx - g_cNodes[i].x;
        double dy = (double)my - g_cNodes[i].y;
        double r = (double)g_cNodes[i].radius + 5.0;
        if (dx * dx + dy * dy <= r * r)
            return i;
    }
    return -1;
}

static LRESULT CALLBACK ConstWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_CREATE:
        g_cLastSyncTick = 0;
        SetTimer(hwnd, CONST_TIMER_ANIM, 40, NULL);
        return 0;
    case WM_TIMER:
        if (wParam == CONST_TIMER_ANIM)
        {
            RECT rc;
            ULONGLONG now = GetTickCount64();
            int i;
            GetClientRect(hwnd, &rc);
            if (!g_cPaused)
            {
                g_cPhase += 0.015f;
                if (g_cPhase >= 100.0f) g_cPhase = 0.0f;
                if (g_cLastSyncTick == 0 || (now - g_cLastSyncTick) >= 1000ULL)
                {
                    g_cLastSyncTick = now;
                    ConstSyncNodes(rc.right - rc.left, rc.bottom - rc.top);
                }
                for (i = 0; i < g_cNodeCount; i++)
                {
                    g_cNodes[i].x += (g_cNodes[i].tx - g_cNodes[i].x) * 0.14;
                    g_cNodes[i].y += (g_cNodes[i].ty - g_cNodes[i].y) * 0.14;
                }
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE:
        g_cMouse.x = GET_X_LPARAM(lParam);
        g_cMouse.y = GET_Y_LPARAM(lParam);
        g_cHoverIdx = ConstHitNode(g_cMouse.x, g_cMouse.y);
        return 0;
    case WM_LBUTTONDBLCLK:
    {
        int hit = ConstHitNode(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (hit >= 0 && g_cNodes[hit].pid > 4)
            AbrirDetalheProcesso(g_cNodes[hit].pid, g_cNodes[hit].exe);
        return 0;
    }
    case WM_LBUTTONDOWN:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int i, selIdx = -1;

        if (PtInRect(&g_cChipAll, pt))   { g_cFilterHub = -1; g_cLastSyncTick = 0; return 0; }
        if (PtInRect(&g_cChipCpu, pt))   { g_cFilterHub = CONST_HUB_CPU;  g_cLastSyncTick = 0; return 0; }
        if (PtInRect(&g_cChipRam, pt))   { g_cFilterHub = CONST_HUB_RAM;  g_cLastSyncTick = 0; return 0; }
        if (PtInRect(&g_cChipDisk, pt))  { g_cFilterHub = CONST_HUB_DISK; g_cLastSyncTick = 0; return 0; }
        if (PtInRect(&g_cChipNet, pt))   { g_cFilterHub = CONST_HUB_NET;  g_cLastSyncTick = 0; return 0; }
        if (PtInRect(&g_cChipPause, pt)) { g_cPaused = !g_cPaused; return 0; }
        if (PtInRect(&g_cChipPin, pt))
        {
            g_cPinned = !g_cPinned;
            SetWindowPos(hwnd, g_cPinned ? HWND_TOPMOST : HWND_NOTOPMOST,
                         0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            return 0;
        }

        for (i = 0; i < g_cNodeCount; i++)
            if (g_cNodes[i].pid == g_cSelPid) { selIdx = i; break; }

        if (selIdx >= 0)
        {
            ConstNode snap = g_cNodes[selIdx];
            if (PtInRect(&g_cBtnInspect, pt)) { AbrirDetalheProcesso(snap.pid, snap.exe); return 0; }
            if (PtInRect(&g_cBtnLower, pt))
            {
                HANDLE hp = OpenProcess(PROCESS_SET_INFORMATION, FALSE, snap.pid);
                if (hp)
                {
                    SetPriorityClass(hp, BELOW_NORMAL_PRIORITY_CLASS);
                    CloseHandle(hp);
                    TtsAnunciarAcao("Lowered process priority to Below Normal.");
                }
                return 0;
            }
            if (PtInRect(&g_cBtnFw, pt))
            {
                FwToggleProcessBlock(hwnd, snap.pid, snap.exe);
                return 0;
            }
            if (PtInRect(&g_cBtnKill, pt))
            {
                char msg[128];
                snprintf(msg, sizeof(msg), "Terminate %s (PID %lu)?", snap.exe, (unsigned long)snap.pid);
                if (MessageBoxA(hwnd, msg, "WinMon Constellation", MB_YESNO | MB_ICONWARNING) == IDYES)
                {
                    HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, snap.pid);
                    if (hp) { TerminateProcess(hp, 0); CloseHandle(hp); }
                    g_cSelPid = 0;
                }
                return 0;
            }
            if (PtInRect(&g_cBtnClose, pt)) { g_cSelPid = 0; return 0; }
        }

        {
            int hit = ConstHitNode(pt.x, pt.y);
            g_cSelPid = (hit >= 0) ? g_cNodes[hit].pid : 0;
        }
        return 0;
    }
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        ConstPaint(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, CONST_TIMER_ANIM);
        UiBackBufferFree(&g_constBB);
        g_hConstWnd = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void Constellation_Open(HWND hwndParent)
{
    WNDCLASSA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);
    if (g_hConstWnd && IsWindow(g_hConstWnd))
    {
        if (IsIconic(g_hConstWnd)) ShowWindow(g_hConstWnd, SW_RESTORE);
        SetForegroundWindow(g_hConstWnd);
        return;
    }
    if (!GetClassInfoA(hi, CONST_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc = ConstWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(101));
        wc.lpszClassName = CONST_WND_CLASS;
        RegisterClassA(&wc);
    }
    g_hConstWnd = CreateWindowExA(0, CONST_WND_CLASS, "WinMon - Live Process Constellation (Ctrl+Q)",
                                  WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1000, 660,
                                  hwndParent, NULL, hi, NULL);
    if (g_hConstWnd)
    {
        UiApplyWindowFrame(g_hConstWnd);
        ShowWindow(g_hConstWnd, SW_SHOW);
        UpdateWindow(g_hConstWnd);
    }
}

void Constellation_Cleanup(void)
{
    if (g_hConstWnd && IsWindow(g_hConstWnd))
        DestroyWindow(g_hConstWnd);
    g_hConstWnd = NULL;
    UiBackBufferFree(&g_constBB);
}
