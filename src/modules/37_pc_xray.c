#include "../winmon.h"

/* ========================================================================= */
/* 37_pc_xray.c                                                              */
/*   WinMon PC X-Ray - Animated Live Hardware Blueprint (Ctrl+X)             */
/*   - Per-core CPU thermal/load heatmap die + GHz & temperature             */
/*   - GPU card with dual animated spinning fans + 3D/Copy/Enc/Dec + VRAM    */
/*   - 4-DIMM RAM array with live GB fill                                    */
/*   - NVMe/Storage card with pulsing R/W LEDs & throughput bars             */
/*   - Network card with TX/RX LEDs, Ping RTT & Wi-Fi/Ethernet status        */
/*   - Animated glowing motherboard bus traces connecting all components     */
/* ========================================================================= */

#define XRAY_WND_CLASS   "WinMonPcXrayClass"
#define XRAY_TIMER_ANIM  9701
#define XRAY_PI          3.14159265358979323846

static HWND g_hXrayWnd = NULL;
static UiBackBuffer g_xrayBB = {0};
static int g_xrayPinned = 0;
static float g_xrayPhase = 0.0f;
static float g_xrayFanAngle = 0.0f;
static RECT g_xrayPinRc = {0, 0, 0, 0};
static POINT g_xrayMouse = {-1, -1};

static COLORREF XrayLoadColor(double pct)
{
    if (pct >= 85.0) return RGB(239, 68, 68);   /* Red */
    if (pct >= 60.0) return RGB(245, 158, 11);  /* Amber */
    if (pct >= 30.0) return RGB(16, 185, 129);  /* Emerald */
    return RGB(56, 189, 248);                   /* Cyan */
}

static void XrayDrawBar(HDC dc, RECT rc, double pct, COLORREF fg, COLORREF bg)
{
    int w = rc.right - rc.left;
    int fillW;
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    fillW = (int)((double)w * pct / 100.0 + 0.5);
    UiDrawRoundedRect(dc, rc, 4, bg, g_ui.border, 1);
    if (fillW > 2)
    {
        RECT fr = {rc.left + 1, rc.top + 1, rc.left + fillW - 1, rc.bottom - 1};
        if (fr.right > rc.right - 1) fr.right = rc.right - 1;
        if (fr.right > fr.left)
            UiDrawRoundedRect(dc, fr, 3, fg, fg, 1);
    }
}

static void XrayDrawTrace(HDC dc, POINT a, POINT b, COLORREF col, COLORREF bg, float phase, int pulses)
{
    HPEN pGlow = CreatePen(PS_SOLID, 5, UiBlendColor(col, bg, 55));
    HPEN pCore = CreatePen(PS_SOLID, 2, UiBlendColor(col, bg, 175));
    HPEN op = (HPEN)SelectObject(dc, pGlow);
    int midX = (a.x + b.x) / 2;
    POINT pts[4] = {a, {midX, a.y}, {midX, b.y}, b};

    Polyline(dc, pts, 4);
    SelectObject(dc, pCore);
    Polyline(dc, pts, 4);
    SelectObject(dc, op);
    DeleteObject(pGlow);
    DeleteObject(pCore);

    if (pulses > 0)
    {
        HBRUSH br = CreateSolidBrush(RGB(255, 255, 255));
        HBRUSH ob = (HBRUSH)SelectObject(dc, br);
        HPEN np = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
        int k;
        double s1 = fabs((double)(pts[1].x - pts[0].x));
        double s2 = fabs((double)(pts[2].y - pts[1].y));
        double s3 = fabs((double)(pts[3].x - pts[2].x));
        double tot = s1 + s2 + s3;
        if (tot < 1.0) tot = 1.0;

        for (k = 0; k < pulses; k++)
        {
            double t = fmod((double)phase + (double)k / (double)pulses, 1.0) * tot;
            int px, py;
            if (t <= s1)
            {
                double f = (s1 > 0.1) ? (t / s1) : 0.0;
                px = pts[0].x + (int)((pts[1].x - pts[0].x) * f);
                py = pts[0].y;
            }
            else if (t <= s1 + s2)
            {
                double f = (s2 > 0.1) ? ((t - s1) / s2) : 0.0;
                px = pts[1].x;
                py = pts[1].y + (int)((pts[2].y - pts[1].y) * f);
            }
            else
            {
                double f = (s3 > 0.1) ? ((t - s1 - s2) / s3) : 0.0;
                px = pts[2].x + (int)((pts[3].x - pts[2].x) * f);
                py = pts[2].y;
            }
            Ellipse(dc, px - 3, py - 3, px + 4, py + 4);
        }
        SelectObject(dc, np);
        SelectObject(dc, ob);
        DeleteObject(br);
    }
}

static void XrayDrawFan(HDC dc, int cx, int cy, int r, float angleRad, COLORREF rimCol, COLORREF bladeCol, COLORREF bgCol)
{
    HPEN pRim = CreatePen(PS_SOLID, 2, rimCol);
    HPEN pBlade = CreatePen(PS_SOLID, 2, bladeCol);
    HBRUSH brHub = CreateSolidBrush(rimCol);
    HBRUSH brBg = CreateSolidBrush(bgCol);
    HPEN op = (HPEN)SelectObject(dc, pRim);
    HBRUSH ob = (HBRUSH)SelectObject(dc, brBg);
    int b;

    Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(dc, pBlade);
    for (b = 0; b < 7; b++)
    {
        double a = (double)angleRad + (2.0 * XRAY_PI * (double)b) / 7.0;
        double a2 = a + 0.34;
        int x1 = cx + (int)(cos(a) * (r * 0.28));
        int y1 = cy + (int)(sin(a) * (r * 0.28));
        int x2 = cx + (int)(cos(a2) * (r - 4));
        int y2 = cy + (int)(sin(a2) * (r - 4));
        MoveToEx(dc, x1, y1, NULL);
        LineTo(dc, x2, y2);
    }
    SelectObject(dc, brHub);
    SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, cx - 5, cy - 5, cx + 6, cy + 6);

    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pRim);
    DeleteObject(pBlade);
    DeleteObject(brHub);
    DeleteObject(brBg);
}

static void XrayPaint(HWND hwnd, HDC target)
{
    RECT rc;
    HDC dc;
    int w, h;
    COLORREF pcbBg = g_ui.isDark ? RGB(8, 13, 22) : RGB(228, 236, 246);
    COLORREF gridCol = g_ui.isDark ? RGB(17, 27, 44) : RGB(208, 220, 236);
    COLORREF cardBg = g_ui.isDark ? RGB(15, 23, 38) : RGB(250, 252, 255);
    COLORREF barBg = g_ui.isDark ? RGB(24, 34, 52) : RGB(224, 232, 242);
    HFONT fHead = g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    HFONT fSub = g_fontSubheading ? g_fontSubheading : fHead;
    HFONT fSmall = g_fontSmall ? g_fontSmall : fHead;
    HFONT oldF;
    RECT rcCpu, rcRam, rcGpu, rcDisk, rcNet;
    MEMORYSTATUSEX ms;
    double ramUsedGB = 0.0, ramTotGB = 0.0;
    double maxTemp = ObterTemperaturaMaxima();
    PingEstado pe;
    WifiEstado we;
    SystemHealthSnapshot hs;
    int gx, gy;

    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 80 || h < 80)
        return;

    dc = UiBackBufferBegin(&g_xrayBB, target, w, h);
    if (!dc)
        return;

    /* 1. PCB Backdrop + Subtle Circuit Grid */
    {
        HBRUSH br = CreateSolidBrush(pcbBg);
        HPEN gp = CreatePen(PS_SOLID, 1, gridCol);
        HPEN op = (HPEN)SelectObject(dc, gp);
        FillRect(dc, &rc, br);
        for (gx = 24; gx < w; gx += 28) { MoveToEx(dc, gx, 44, NULL); LineTo(dc, gx, h); }
        for (gy = 48; gy < h; gy += 28) { MoveToEx(dc, 0, gy, NULL); LineTo(dc, w, gy); }
        SelectObject(dc, op);
        DeleteObject(gp);
        DeleteObject(br);
    }

    ZeroMemory(&ms, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
    {
        ramTotGB = (double)ms.ullTotalPhys / (1024.0 * 1024.0 * 1024.0);
        ramUsedGB = (double)(ms.ullTotalPhys - ms.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
    }
    PingWifiObter(&pe, &we);
    HealthEngine_GetSnapshot(&hs);

    /* 2. Top Mission-Control Bar */
    {
        RECT hdr = {0, 0, w, 44};
        HBRUSH hb = CreateSolidBrush(g_ui.bgHeader);
        HPEN bp = CreatePen(PS_SOLID, 1, g_ui.border);
        HPEN op = (HPEN)SelectObject(dc, bp);
        char titleTxt[160];
        RECT tr = {14, 0, w - 110, 44};

        FillRect(dc, &hdr, hb);
        MoveToEx(dc, 0, 43, NULL);
        LineTo(dc, w, 43);
        SelectObject(dc, op);
        DeleteObject(bp);
        DeleteObject(hb);

        SetBkMode(dc, TRANSPARENT);
        oldF = (HFONT)SelectObject(dc, fHead);
        SetTextColor(dc, g_ui.textPrimary);
        snprintf(titleTxt, sizeof(titleTxt), "PC X-RAY BLUEPRINT   |   Health %d/100   |   CPU %.0f%%   GPU %.0f%%   RAM %.0f%%",
                 hs.overallScore, ultimoCpuPercent, ultimoGpuPercent, ultimoRamPercent);
        DrawTextA(dc, titleTxt, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

        SetRect(&g_xrayPinRc, w - 82, 9, w - 12, 35);
        UiDrawRoundedRect(dc, g_xrayPinRc, 6,
                          g_xrayPinned ? g_ui.accent : (PtInRect(&g_xrayPinRc, g_xrayMouse) ? g_ui.bgBtnHover : g_ui.bgBtn),
                          g_xrayPinned ? g_ui.accent : g_ui.border, 1);
        SelectObject(dc, fSmall);
        SetTextColor(dc, g_xrayPinned ? RGB(255, 255, 255) : g_ui.textPrimary);
        DrawTextA(dc, g_xrayPinned ? "Pinned" : "Pin Top", -1, &g_xrayPinRc, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    }

    /* 3. Compute Component Card Rectangles */
    {
        int pad = 18;
        int gapX = 28;
        int gapY = 24;
        int topY = 58;
        int availW = w - pad * 2;
        int availH = h - topY - pad;
        int topH = (availH * 52) / 100;
        int botH = availH - topH - gapY;
        int cpuW = (availW * 58) / 100;
        int ramW = availW - cpuW - gapX;
        int gpuW = (availW * 44) / 100;
        int remW = availW - gpuW - gapX * 2;
        int dskW = remW / 2;
        int netW = remW - dskW;

        SetRect(&rcCpu,  pad, topY, pad + cpuW, topY + topH);
        SetRect(&rcRam,  rcCpu.right + gapX, topY, rcCpu.right + gapX + ramW, topY + topH);
        SetRect(&rcGpu,  pad, rcCpu.bottom + gapY, pad + gpuW, rcCpu.bottom + gapY + botH);
        SetRect(&rcDisk, rcGpu.right + gapX, rcCpu.bottom + gapY, rcGpu.right + gapX + dskW, rcCpu.bottom + gapY + botH);
        SetRect(&rcNet,  rcDisk.right + gapX, rcCpu.bottom + gapY, rcDisk.right + gapX + netW, rcCpu.bottom + gapY + botH);
    }

    /* 4. Animated Motherboard Bus Traces between Components */
    {
        POINT pCpuR = {rcCpu.right, (rcCpu.top + rcCpu.bottom) / 2};
        POINT pRamL = {rcRam.left,  (rcRam.top + rcRam.bottom) / 2};
        POINT pCpuB1 = {rcCpu.left + (rcCpu.right - rcCpu.left) / 3, rcCpu.bottom};
        POINT pGpuT  = {rcGpu.left + (rcGpu.right - rcGpu.left) / 2, rcGpu.top};
        POINT pCpuB2 = {rcCpu.left + ((rcCpu.right - rcCpu.left) * 2) / 3, rcCpu.bottom};
        POINT pDskT  = {rcDisk.left + (rcDisk.right - rcDisk.left) / 2, rcDisk.top};
        POINT pRamB  = {rcRam.left + (rcRam.right - rcRam.left) / 2, rcRam.bottom};
        POINT pNetT  = {rcNet.left + (rcNet.right - rcNet.left) / 2, rcNet.top};

        XrayDrawTrace(dc, pCpuR, pRamL, RGB(56, 189, 248), pcbBg, g_xrayPhase * 1.4f, 2);
        XrayDrawTrace(dc, pCpuB1, pGpuT, RGB(168, 85, 247), pcbBg, g_xrayPhase * (1.0f + (float)(ultimoGpuPercent * 0.02)), 2);
        XrayDrawTrace(dc, pCpuB2, pDskT, RGB(245, 158, 11), pcbBg, g_xrayPhase * 1.1f, (ultimoDiskRead + ultimoDiskWrite > 200000.0) ? 2 : 1);
        XrayDrawTrace(dc, pRamB, pNetT, RGB(16, 185, 129), pcbBg, g_xrayPhase * 1.2f, (ultimoNetDown + ultimoNetUp > 10000.0) ? 2 : 1);
    }

    /* 5. CPU DIE CARD (Per-Core Heatmap Grid) */
    {
        COLORREF cpuCol = XrayLoadColor(ultimoCpuPercent);
        char hdr[96], sub[96];
        int nCores = numNucleosMonitorizados > 0 ? numNucleosMonitorizados : (numProcessadores > 0 ? numProcessadores : 4);
        int cols, rows, c, cw, ch, gx0, gy0, gw, gh;
        if (nCores > MAX_CORES) nCores = MAX_CORES;

        UiDrawRoundedRect(dc, rcCpu, 10, cardBg, cpuCol, 1);
        SelectObject(dc, fSub);
        SetTextColor(dc, cpuCol);
        snprintf(hdr, sizeof(hdr), "CPU DIE  -  %.1f%%", ultimoCpuPercent);
        {
            RECT r = {rcCpu.left + 12, rcCpu.top + 8, rcCpu.right - 12, rcCpu.top + 28};
            DrawTextA(dc, hdr, -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
        SelectObject(dc, fSmall);
        SetTextColor(dc, g_ui.textSecondary);
        if (maxTemp > 0.0)
            snprintf(sub, sizeof(sub), "%.2f GHz  |  %.0f C  |  %d Cores  |  Top: %s (%.0f%%)",
                     ultimoCpuFreqMHz / 1000.0, maxTemp, nCores, g_topCpuName[0] ? g_topCpuName : "-", g_topCpuVal);
        else
            snprintf(sub, sizeof(sub), "%.2f GHz  |  %d Cores  |  Top: %s (%.0f%%)",
                     ultimoCpuFreqMHz / 1000.0, nCores, g_topCpuName[0] ? g_topCpuName : "-", g_topCpuVal);
        {
            RECT r = {rcCpu.left + 12, rcCpu.top + 28, rcCpu.right - 12, rcCpu.top + 46};
            DrawTextA(dc, sub, -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }

        /* Per-core thermal/load die grid */
        gx0 = rcCpu.left + 12;
        gy0 = rcCpu.top + 52;
        gw = (rcCpu.right - rcCpu.left) - 24;
        gh = (rcCpu.bottom - rcCpu.top) - 64;
        cols = (nCores <= 4) ? 2 : (nCores <= 8 ? 4 : (nCores <= 16 ? 4 : 8));
        rows = (nCores + cols - 1) / cols;
        if (rows < 1) rows = 1;
        cw = (gw - (cols - 1) * 5) / cols;
        ch = (gh - (rows - 1) * 5) / rows;

        if (cw >= 16 && ch >= 14)
        {
            for (c = 0; c < nCores; c++)
            {
                int r = c / cols;
                int col = c % cols;
                double v = coresCpuAtuais[c];
                COLORREF cc = XrayLoadColor(v);
                COLORREF fill = UiBlendColor(cc, barBg, (int)(35 + v * 1.9));
                RECT tr = {gx0 + col * (cw + 5), gy0 + r * (ch + 5),
                           gx0 + col * (cw + 5) + cw, gy0 + r * (ch + 5) + ch};
                char cl[24];
                UiDrawRoundedRect(dc, tr, 4, fill, UiBlendColor(cc, g_ui.border, 140), 1);
                SetTextColor(dc, v >= 55.0 ? RGB(255, 255, 255) : g_ui.textPrimary);
                snprintf(cl, sizeof(cl), "C%d %.0f%%", c, v);
                DrawTextA(dc, cl, -1, &tr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            }
        }
    }

    /* 6. RAM DIMM ARRAY CARD */
    {
        COLORREF ramCol = XrayLoadColor(ultimoRamPercent);
        char hdr[64], sub[96];
        int s, sx0, sy0, sw, sh, dimmW;

        UiDrawRoundedRect(dc, rcRam, 10, cardBg, ramCol, 1);
        SelectObject(dc, fSub);
        SetTextColor(dc, ramCol);
        snprintf(hdr, sizeof(hdr), "MEMORY ARRAY  -  %.1f%%", ultimoRamPercent);
        {
            RECT r = {rcRam.left + 12, rcRam.top + 8, rcRam.right - 12, rcRam.top + 28};
            DrawTextA(dc, hdr, -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
        SelectObject(dc, fSmall);
        SetTextColor(dc, g_ui.textSecondary);
        snprintf(sub, sizeof(sub), "%.1f / %.1f GB  |  Top: %s (%.0f MB)",
                 ramUsedGB, ramTotGB, g_topRamName[0] ? g_topRamName : "-", g_topRamMB);
        {
            RECT r = {rcRam.left + 12, rcRam.top + 28, rcRam.right - 12, rcRam.top + 46};
            DrawTextA(dc, sub, -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }

        /* 4 Vertical DIMM sticks filling from bottom up */
        sx0 = rcRam.left + 16;
        sy0 = rcRam.top + 54;
        sw = (rcRam.right - rcRam.left) - 32;
        sh = (rcRam.bottom - rcRam.top) - 68;
        dimmW = (sw - 3 * 10) / 4;
        if (dimmW >= 18 && sh >= 40)
        {
            for (s = 0; s < 4; s++)
            {
                RECT slot = {sx0 + s * (dimmW + 10), sy0, sx0 + s * (dimmW + 10) + dimmW, sy0 + sh};
                int fillH = (int)((double)(sh - 4) * ultimoRamPercent / 100.0);
                char dl[16];
                UiDrawRoundedRect(dc, slot, 5, barBg, g_ui.border, 1);
                if (fillH > 2)
                {
                    RECT fr = {slot.left + 2, slot.bottom - 2 - fillH, slot.right - 2, slot.bottom - 2};
                    UiDrawRoundedRect(dc, fr, 4, UiBlendColor(ramCol, barBg, 210), ramCol, 1);
                }
                snprintf(dl, sizeof(dl), "DIMM%d", s + 1);
                SetTextColor(dc, g_ui.textPrimary);
                DrawTextA(dc, dl, -1, &slot, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            }
        }
    }

    /* 7. GPU CARD (Dual Animated Fans + Engines + VRAM) */
    {
        COLORREF gpuCol = RGB(168, 85, 247);
        char hdr[64], vramTxt[64];
        double vramPct = (g_vramTotalMB > 1.0) ? (ultimaVramUsadaMB * 100.0 / g_vramTotalMB) : 0.0;
        int fanR = ((rcGpu.bottom - rcGpu.top) - 70) / 2;
        int fanY = rcGpu.bottom - fanR - 14;
        int fan1X, fan2X;
        if (fanR > 38) fanR = 38;
        if (fanR < 18) fanR = 18;
        fan1X = rcGpu.left + 22 + fanR;
        fan2X = fan1X + fanR * 2 + 16;

        UiDrawRoundedRect(dc, rcGpu, 10, cardBg, gpuCol, 1);
        SelectObject(dc, fSub);
        SetTextColor(dc, gpuCol);
        snprintf(hdr, sizeof(hdr), "GPU ENGINE  -  %.1f%%", ultimoGpuPercent);
        {
            RECT r = {rcGpu.left + 12, rcGpu.top + 8, rcGpu.right - 12, rcGpu.top + 28};
            DrawTextA(dc, hdr, -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        /* Dual spinning fans */
        XrayDrawFan(dc, fan1X, fanY, fanR, g_xrayFanAngle, gpuCol, UiBlendColor(gpuCol, g_ui.textPrimary, 140), barBg);
        XrayDrawFan(dc, fan2X, fanY, fanR, -g_xrayFanAngle * 1.05f, gpuCol, UiBlendColor(gpuCol, g_ui.textPrimary, 140), barBg);

        /* Right side: 3D, Copy, Enc/Dec, VRAM bars */
        {
            int bx = fan2X + fanR + 18;
            int bw = rcGpu.right - 14 - bx;
            int by = rcGpu.top + 38;
            if (bw >= 70)
            {
                const char *lbls[4] = {"3D Core", "Copy", "Encode", "VRAM"};
                double vals[4] = {ultimoGpuPercent, ultimoGpuCopy, ultimoGpuEncode, vramPct};
                int k;
                SelectObject(dc, fSmall);
                for (k = 0; k < 4 && (by + 28 <= rcGpu.bottom - 6); k++)
                {
                    RECT lr = {bx, by, bx + bw, by + 14};
                    RECT br = {bx, by + 15, bx + bw, by + 25};
                    if (k == 3 && g_vramTotalMB > 1.0)
                        snprintf(vramTxt, sizeof(vramTxt), "VRAM  %.0f / %.0f MB", ultimaVramUsadaMB, g_vramTotalMB);
                    else
                        snprintf(vramTxt, sizeof(vramTxt), "%s  %.0f%%", lbls[k], vals[k]);
                    SetTextColor(dc, g_ui.textSecondary);
                    DrawTextA(dc, vramTxt, -1, &lr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                    XrayDrawBar(dc, br, vals[k], k == 3 ? RGB(236, 72, 153) : gpuCol, barBg);
                    by += 32;
                }
            }
        }
    }

    /* 8. STORAGE (NVMe / DISK) CARD */
    {
        COLORREF dskCol = RGB(245, 158, 11);
        double rMB = ultimoDiskRead / 1048576.0;
        double wMB = ultimoDiskWrite / 1048576.0;
        int y = rcDisk.top + 36;
        char txt[80];

        UiDrawRoundedRect(dc, rcDisk, 10, cardBg, dskCol, 1);
        SelectObject(dc, fSub);
        SetTextColor(dc, dskCol);
        {
            RECT r = {rcDisk.left + 12, rcDisk.top + 8, rcDisk.right - 36, rcDisk.top + 28};
            DrawTextA(dc, "STORAGE I/O", -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
        /* Pulsing Activity LED */
        {
            int active = (rMB + wMB > 0.25);
            HBRUSH lb = CreateSolidBrush(active ? RGB(250, 204, 21) : barBg);
            HBRUSH ob = (HBRUSH)SelectObject(dc, lb);
            HPEN op = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, rcDisk.right - 22, rcDisk.top + 13, rcDisk.right - 12, rcDisk.top + 23);
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(lb);
        }

        SelectObject(dc, fSmall);
        SetTextColor(dc, g_ui.textSecondary);
        snprintf(txt, sizeof(txt), "Read: %.2f MB/s", rMB);
        { RECT r = {rcDisk.left + 12, y, rcDisk.right - 12, y + 16}; DrawTextA(dc, txt, -1, &r, DT_LEFT | DT_SINGLELINE); }
        { RECT b = {rcDisk.left + 12, y + 18, rcDisk.right - 12, y + 28}; XrayDrawBar(dc, b, rMB * 2.0, RGB(56, 189, 248), barBg); }
        y += 38;

        snprintf(txt, sizeof(txt), "Write: %.2f MB/s", wMB);
        { RECT r = {rcDisk.left + 12, y, rcDisk.right - 12, y + 16}; DrawTextA(dc, txt, -1, &r, DT_LEFT | DT_SINGLELINE); }
        { RECT b = {rcDisk.left + 12, y + 18, rcDisk.right - 12, y + 28}; XrayDrawBar(dc, b, wMB * 2.0, dskCol, barBg); }
        y += 38;

        snprintf(txt, sizeof(txt), "Capacity Used: %.0f%%", ultimoDiscoUsoPercent);
        { RECT r = {rcDisk.left + 12, y, rcDisk.right - 12, y + 16}; DrawTextA(dc, txt, -1, &r, DT_LEFT | DT_SINGLELINE); }
        { RECT b = {rcDisk.left + 12, y + 18, rcDisk.right - 12, y + 28}; XrayDrawBar(dc, b, ultimoDiscoUsoPercent, XrayLoadColor(ultimoDiscoUsoPercent), barBg); }
    }

    /* 9. NETWORK (NIC) CARD */
    {
        COLORREF netCol = RGB(16, 185, 129);
        double dMB = ultimoNetDown / 1048576.0;
        double uMB = ultimoNetUp / 1048576.0;
        int y = rcNet.top + 36;
        char txt[96];

        UiDrawRoundedRect(dc, rcNet, 10, cardBg, netCol, 1);
        SelectObject(dc, fSub);
        SetTextColor(dc, netCol);
        {
            RECT r = {rcNet.left + 12, rcNet.top + 8, rcNet.right - 36, rcNet.top + 28};
            DrawTextA(dc, "NETWORK NIC", -1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }
        /* RX/TX LED */
        {
            int active = (ultimoNetDown + ultimoNetUp > 4096.0);
            HBRUSH lb = CreateSolidBrush(active ? RGB(52, 211, 153) : barBg);
            HBRUSH ob = (HBRUSH)SelectObject(dc, lb);
            HPEN op = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, rcNet.right - 22, rcNet.top + 13, rcNet.right - 12, rcNet.top + 23);
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(lb);
        }

        SelectObject(dc, fSmall);
        SetTextColor(dc, g_ui.textSecondary);
        snprintf(txt, sizeof(txt), "Down: %.2f MB/s", dMB);
        { RECT r = {rcNet.left + 12, y, rcNet.right - 12, y + 16}; DrawTextA(dc, txt, -1, &r, DT_LEFT | DT_SINGLELINE); }
        { RECT b = {rcNet.left + 12, y + 18, rcNet.right - 12, y + 28}; XrayDrawBar(dc, b, dMB * 8.0, netCol, barBg); }
        y += 38;

        snprintf(txt, sizeof(txt), "Up: %.2f MB/s", uMB);
        { RECT r = {rcNet.left + 12, y, rcNet.right - 12, y + 16}; DrawTextA(dc, txt, -1, &r, DT_LEFT | DT_SINGLELINE); }
        { RECT b = {rcNet.left + 12, y + 18, rcNet.right - 12, y + 28}; XrayDrawBar(dc, b, uMB * 8.0, RGB(56, 189, 248), barBg); }
        y += 38;

        if (pe.ativo && !pe.semGateway && pe.ultimoMs >= 0.0)
            snprintf(txt, sizeof(txt), "Ping: %.0f ms  |  %s", pe.ultimoMs, we.ligado ? we.ssid : "Ethernet");
        else
            snprintf(txt, sizeof(txt), "Link: %s  |  %d conns", we.ligado ? we.ssid : "Ethernet", g_conexoesTotal);
        { RECT r = {rcNet.left + 12, y, rcNet.right - 12, y + 20}; DrawTextA(dc, txt, -1, &r, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS); }
    }

    SelectObject(dc, oldF);
    BitBlt(target, 0, 0, w, h, dc, 0, 0, SRCCOPY);
}

static LRESULT CALLBACK XrayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_CREATE:
        SetTimer(hwnd, XRAY_TIMER_ANIM, 40, NULL);
        return 0;
    case WM_TIMER:
        if (wParam == XRAY_TIMER_ANIM)
        {
            g_xrayPhase += 0.018f;
            if (g_xrayPhase >= 100.0f) g_xrayPhase = 0.0f;
            g_xrayFanAngle += (float)(0.05 + ultimoGpuPercent * 0.0045);
            if (g_xrayFanAngle >= 62.8318f) g_xrayFanAngle = 0.0f;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE:
        g_xrayMouse.x = GET_X_LPARAM(lParam);
        g_xrayMouse.y = GET_Y_LPARAM(lParam);
        return 0;
    case WM_LBUTTONDOWN:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (PtInRect(&g_xrayPinRc, pt))
        {
            g_xrayPinned = !g_xrayPinned;
            SetWindowPos(hwnd, g_xrayPinned ? HWND_TOPMOST : HWND_NOTOPMOST,
                         0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        XrayPaint(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, XRAY_TIMER_ANIM);
        UiBackBufferFree(&g_xrayBB);
        g_hXrayWnd = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void PcXray_Open(HWND hwndParent)
{
    WNDCLASSA wc;
    HINSTANCE hi = GetModuleHandleA(NULL);
    if (g_hXrayWnd && IsWindow(g_hXrayWnd))
    {
        if (IsIconic(g_hXrayWnd)) ShowWindow(g_hXrayWnd, SW_RESTORE);
        SetForegroundWindow(g_hXrayWnd);
        return;
    }
    if (!GetClassInfoA(hi, XRAY_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = XrayWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(101));
        wc.lpszClassName = XRAY_WND_CLASS;
        RegisterClassA(&wc);
    }
    g_hXrayWnd = CreateWindowExA(0, XRAY_WND_CLASS, "WinMon - PC X-Ray Blueprint (Ctrl+X)",
                                 WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 980, 620,
                                 hwndParent, NULL, hi, NULL);
    if (g_hXrayWnd)
    {
        UiApplyWindowFrame(g_hXrayWnd);
        ShowWindow(g_hXrayWnd, SW_SHOW);
        UpdateWindow(g_hXrayWnd);
    }
}

void PcXray_Cleanup(void)
{
    if (g_hXrayWnd && IsWindow(g_hXrayWnd))
        DestroyWindow(g_hXrayWnd);
    g_hXrayWnd = NULL;
    UiBackBufferFree(&g_xrayBB);
}
