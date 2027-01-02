#include "../exocet.h"

/* 42 radial wheel: Ctrl Quick-Select Wheel (mouse + keyboard shortcut) */

#define RADIAL_CLASS_NAME     "ExocetRadialWheelClass"
#define RADIAL_SIZE           520
#define RADIAL_CENTER         (RADIAL_SIZE / 2)
#define RADIAL_OUTER_R        236.0f
#define RADIAL_INNER_R        84.0f
#define RADIAL_HOVER_EXPAND   7.0f
#define RADIAL_SLICE_COUNT    12
#define RADIAL_HOLD_DELAY_MS  140
#define RADIAL_POLL_TIMER_ID  9201
#define RADIAL_HOLD_TIMER_ID  9202

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct
{
    char key;
    UINT cmdId;
    const char *shortName;
    const char *fullName;
    const char *desc;
    COLORREF accent;
} RadialSlice;

static const RadialSlice kRadialSlices[RADIAL_SLICE_COUNT] = {
    {'P', ID_COMMAND_PALETTE,  "Palette",   "Command Palette",    "Fuzzy launcher & health anomalies",     RGB(56, 189, 248)},
    {'N', ID_NETPRO_SUITE,     "NetPro",    "NetPro Suite",       "MTR, Sniffer, Wi-Fi, DNS & Recon",      RGB(52, 211, 153)},
    {'G', ID_AUTOPILOT_SUITE,  "AutoPilot", "EXOCET AutoPilot",   "Rules, ProBalance & RAM optimizer",     RGB(96, 165, 250)},
    {'F', ID_SYSLAB_SUITE,     "SysLab",    "SysLab Forensics",   "Treemap, Autoruns, Crashes & Bench",    RGB(167, 139, 250)},
    {'T', ID_TIMETRAVEL_DVR,   "DVR",       "Time-Travel DVR",    "1-hour telemetry flight recorder",      RGB(251, 191, 36)},
    {'X', ID_PC_XRAY,          "PC X-Ray",  "PC X-Ray Blueprint", "Animated live hardware PCB cockpit",    RGB(34, 211, 238)},
    {'Q', ID_CONSTELLATION,    "Graph",     "Process Constellation","2D resource-to-process live graph",   RGB(244, 114, 182)},
    {'Z', ID_LOCAL_COPILOT,    "Copilot",   "Local Copilot",      "Private Ollama + offline telemetry AI", RGB(192, 132, 252)},
    {'W', ID_WINDOW_MANAGER,   "WinMgr",    "Window Manager",     "Snap, Auto-Tile, Pin & Focus Solo",     RGB(125, 211, 252)},
    {'U', ID_CONTROL_CENTER,   "Internals", "Control Center",     "Drivers, Tasks, USB & Security audit",  RGB(251, 146, 60)},
    {'Y', ID_GAMING_POWER_LAB, "Gaming",    "Gaming & Power Lab", "ETW FPS, Wattmeter, Audio VU & Hz",     RGB(74, 222, 128)},
    {'O', ID_TOGGLE_OVERLAY,   "Overlay",   "HUD Overlay",        "Toggle always-on-top live HUD",         RGB(251, 113, 133)}
};

static HWND g_hRadialWnd = NULL;
static HWND g_hRadialOwner = NULL;
static int g_radialOpen = 0;
static int g_radialSelected = -1;
static float g_radialCursorAngle = -999.0f;
static int g_radialWinX = 0;
static int g_radialWinY = 0;
static int g_radialPendingHold = 0;
static ULONGLONG g_radialCtrlDownTick = 0;

static HFONT g_radFontKey = NULL;
static HFONT g_radFontSlice = NULL;
static HFONT g_radFontHubTitle = NULL;
static HFONT g_radFontHubSub = NULL;
static HFONT g_radFontHubHint = NULL;

static void RadialEnsureFonts(void)
{
    if (g_radFontKey)
        return;
    g_radFontKey = CreateFontA(-12, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    g_radFontSlice = CreateFontA(-12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                 ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    g_radFontHubTitle = CreateFontA(-15, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                    ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    g_radFontHubSub = CreateFontA(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    g_radFontHubHint = CreateFontA(-11, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
}

/* Blend a straight-alpha RGBA pixel onto a premultiplied BGRA destination pixel */
static inline void BlendPixel(BYTE *dst, BYTE r, BYTE g, BYTE b, float a)
{
    if (a <= 0.0f) return;
    if (a > 1.0f) a = 1.0f;
    {
        float dstA = dst[3] / 255.0f;
        float invA = 1.0f - a;
        float outA = a + dstA * invA;
        if (outA <= 0.0001f)
            return;
        {
            float outB = b * a + dst[0] * invA;
            float outG = g * a + dst[1] * invA;
            float outR = r * a + dst[2] * invA;
            dst[0] = (BYTE)(outB > 255.0f ? 255.0f : outB);
            dst[1] = (BYTE)(outG > 255.0f ? 255.0f : outG);
            dst[2] = (BYTE)(outR > 255.0f ? 255.0f : outR);
            dst[3] = (BYTE)(outA * 255.0f + 0.5f);
        }
    }
}

static inline float Clamp01(float v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

/* Draw anti-aliased text onto the premultiplied BGRA canvas using an offscreen mask DIB */
static void RadialDrawMaskedText(BYTE *canvas, int canvasW, int canvasH,
                                 const char *text, HFONT font, RECT rc,
                                 COLORREF color, UINT flags)
{
    int rw = rc.right - rc.left;
    int rh = rc.bottom - rc.top;
    BITMAPINFO bi;
    void *bits = NULL;
    HDC screenDC, memDC;
    HBITMAP bmp, oldBmp;
    HFONT oldFont;
    RECT local;
    BYTE cr = GetRValue(color), cg = GetGValue(color), cb = GetBValue(color);
    int y, x;

    if (!text || !text[0] || rw <= 0 || rh <= 0)
        return;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = rw;
    bi.bmiHeader.biHeight = -rh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    screenDC = GetDC(NULL);
    memDC = CreateCompatibleDC(screenDC);
    bmp = CreateDIBSection(screenDC, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (screenDC) ReleaseDC(NULL, screenDC);
    if (!memDC || !bmp || !bits)
    {
        if (bmp) DeleteObject(bmp);
        if (memDC) DeleteDC(memDC);
        return;
    }

    oldBmp = (HBITMAP)SelectObject(memDC, bmp);
    ZeroMemory(bits, (size_t)rw * (size_t)rh * 4);
    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, RGB(255, 255, 255));
    oldFont = (HFONT)SelectObject(memDC, font ? font : (HFONT)GetStockObject(DEFAULT_GUI_FONT));

    local.left = 0; local.top = 0; local.right = rw; local.bottom = rh;
    DrawTextA(memDC, text, -1, &local, flags);
    GdiFlush();

    {
        const BYTE *src = (const BYTE *)bits;
        for (y = 0; y < rh; y++)
        {
            int dy = rc.top + y;
            if (dy < 0 || dy >= canvasH) continue;
            for (x = 0; x < rw; x++)
            {
                int dx = rc.left + x;
                const BYTE *sp;
                BYTE lum;
                if (dx < 0 || dx >= canvasW) continue;
                sp = src + ((size_t)y * (size_t)rw + (size_t)x) * 4;
                lum = sp[1]; /* green channel = clean grayscale coverage */
                if (lum > 4)
                {
                    BYTE *dp = canvas + ((size_t)dy * (size_t)canvasW + (size_t)dx) * 4;
                    BlendPixel(dp, cr, cg, cb, (float)lum / 255.0f);
                }
            }
        }
    }

    SelectObject(memDC, oldFont);
    SelectObject(memDC, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDC);
}

/* Draw a smooth anti-aliased filled rounded pill onto the premultiplied BGRA canvas */
static void RadialDrawPill(BYTE *canvas, int canvasW, int canvasH,
                           int x0, int y0, int x1, int y1, float radius,
                           COLORREF fillCol, float fillA,
                           COLORREF borderCol, float borderA)
{
    int x, y;
    float cx = 0.5f * (x0 + x1);
    float cy = 0.5f * (y0 + y1);
    float hw = 0.5f * (x1 - x0) - radius;
    float hh = 0.5f * (y1 - y0) - radius;
    BYTE fr = GetRValue(fillCol), fg = GetGValue(fillCol), fb = GetBValue(fillCol);
    BYTE br = GetRValue(borderCol), bg = GetGValue(borderCol), bb = GetBValue(borderCol);

    if (hw < 0.0f) hw = 0.0f;
    if (hh < 0.0f) hh = 0.0f;

    for (y = y0 - 2; y <= y1 + 2; y++)
    {
        if (y < 0 || y >= canvasH) continue;
        for (x = x0 - 2; x <= x1 + 2; x++)
        {
            float qx, qy, dist;
            if (x < 0 || x >= canvasW) continue;
            qx = fabsf((float)x + 0.5f - cx) - hw;
            qy = fabsf((float)y + 0.5f - cy) - hh;
            {
                float mx = qx > 0.0f ? qx : 0.0f;
                float my = qy > 0.0f ? qy : 0.0f;
                float inside = (qx > qy ? qx : qy);
                if (inside > 0.0f) inside = 0.0f;
                dist = sqrtf(mx * mx + my * my) + inside - radius;
            }
            if (dist < 1.2f)
            {
                BYTE *dp = canvas + ((size_t)y * (size_t)canvasW + (size_t)x) * 4;
                float cov = Clamp01(0.6f - dist);
                if (cov > 0.0f)
                    BlendPixel(dp, fr, fg, fb, fillA * cov);
                if (borderA > 0.0f && dist > -1.8f && dist < 1.0f)
                {
                    float bcov = Clamp01(1.0f - fabsf(dist + 0.4f));
                    BlendPixel(dp, br, bg, bb, borderA * bcov);
                }
            }
        }
    }
}

static void RadialRenderWindow(void)
{
    BITMAPINFO bi;
    void *bits = NULL;
    HDC screenDC, memDC;
    HBITMAP bmp, oldBmp;
    BYTE *px;
    int x, y, i;
    const float sliceAngle = (float)(2.0 * M_PI / RADIAL_SLICE_COUNT);
    const float halfSlice = sliceAngle * 0.5f;
    COLORREF baseBg = g_ui.isDark ? RGB(11, 16, 25) : RGB(242, 246, 252);
    COLORREF hubBg  = g_ui.isDark ? RGB(16, 23, 36) : RGB(255, 255, 255);
    COLORREF ringCol = g_ui.isDark ? RGB(56, 189, 248) : g_ui.accent;
    COLORREF textPri = g_ui.isDark ? RGB(241, 245, 249) : RGB(15, 23, 42);
    COLORREF textSec = g_ui.isDark ? RGB(158, 174, 198) : RGB(71, 85, 105);
    BYTE bgr = GetRValue(baseBg), bgg = GetGValue(baseBg), bgb = GetBValue(baseBg);
    BYTE hbr = GetRValue(hubBg),  hbg = GetGValue(hubBg),  hbb = GetBValue(hubBg);
    BYTE rgr = GetRValue(ringCol), rgg = GetGValue(ringCol), rgb = GetBValue(ringCol);

    if (!g_hRadialWnd || !IsWindow(g_hRadialWnd))
        return;

    RadialEnsureFonts();

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = RADIAL_SIZE;
    bi.bmiHeader.biHeight = -RADIAL_SIZE;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    screenDC = GetDC(NULL);
    memDC = CreateCompatibleDC(screenDC);
    bmp = CreateDIBSection(screenDC, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!memDC || !bmp || !bits)
    {
        if (bmp) DeleteObject(bmp);
        if (memDC) DeleteDC(memDC);
        if (screenDC) ReleaseDC(NULL, screenDC);
        return;
    }

    oldBmp = (HBITMAP)SelectObject(memDC, bmp);
    px = (BYTE *)bits;
    ZeroMemory(px, (size_t)RADIAL_SIZE * (size_t)RADIAL_SIZE * 4);

    /* Pixel-accurate GTA V radial wheel geometry */
    for (y = 0; y < RADIAL_SIZE; y++)
    {
        float dy = (float)y + 0.5f - (float)RADIAL_CENTER;
        for (x = 0; x < RADIAL_SIZE; x++)
        {
            float dx = (float)x + 0.5f - (float)RADIAL_CENTER;
            float r = sqrtf(dx * dx + dy * dy);
            BYTE *dp;

            if (r > RADIAL_OUTER_R + RADIAL_HOVER_EXPAND + 14.0f)
                continue;

            dp = px + ((size_t)y * (size_t)RADIAL_SIZE + (size_t)x) * 4;

            /* Angle starting from 12 o'clock (-PI/2), clockwise in [0, 2*PI) */
            {
                float ang = atan2f(dy, dx) + (float)(M_PI * 0.5);
                int sliceIdx;
                float sliceStart, distInSlice, outerR;
                int isSel;

                if (ang < 0.0f) ang += (float)(2.0 * M_PI);
                /* Offset by halfSlice so slice 0 is centered at 12 o'clock */
                {
                    float shifted = ang + halfSlice;
                    if (shifted >= (float)(2.0 * M_PI)) shifted -= (float)(2.0 * M_PI);
                    sliceIdx = (int)(shifted / sliceAngle);
                    if (sliceIdx < 0) sliceIdx = 0;
                    if (sliceIdx >= RADIAL_SLICE_COUNT) sliceIdx = RADIAL_SLICE_COUNT - 1;
                    sliceStart = (float)sliceIdx * sliceAngle;
                    distInSlice = fabsf(shifted - (sliceStart + halfSlice));
                }

                isSel = (sliceIdx == g_radialSelected);
                outerR = RADIAL_OUTER_R + (isSel ? RADIAL_HOVER_EXPAND : 0.0f);

                /* Soft outer drop shadow */
                if (r > outerR && r < outerR + 12.0f)
                {
                    float t = 1.0f - (r - outerR) / 12.0f;
                    BlendPixel(dp, 0, 0, 0, 0.32f * t * t);
                }

                /* Main radial ring band */
                if (r >= RADIAL_INNER_R - 1.5f && r <= outerR + 1.2f)
                {
                    float outerCov = Clamp01(outerR + 0.6f - r);
                    float innerCov = Clamp01(r - (RADIAL_INNER_R - 0.6f));
                    float ringCov = outerCov * innerCov;
                    float arcDistPx = (halfSlice - distInSlice) * r;

                    /* Crisp gap/divider between slices */
                    if (arcDistPx < 1.6f)
                    {
                        float divCov = Clamp01((1.6f - arcDistPx) * 0.8f);
                        BlendPixel(dp, bgr, bgg, bgb, 0.88f * ringCov);
                        BlendPixel(dp, rgr, rgg, rgb, 0.16f * divCov * ringCov);
                    }
                    else
                    {
                        if (isSel)
                        {
                            COLORREF ac = kRadialSlices[sliceIdx].accent;
                            BYTE ar = GetRValue(ac), ag = GetGValue(ac), ab = GetBValue(ac);
                            float radialT = Clamp01((r - RADIAL_INNER_R) / (outerR - RADIAL_INNER_R));
                            BlendPixel(dp, bgr, bgg, bgb, 0.94f * ringCov);
                            BlendPixel(dp, ar, ag, ab, (0.20f + 0.22f * radialT) * ringCov);

                            /* Bright glowing outer accent arc on selected wedge */
                            if (r > outerR - 4.5f)
                            {
                                float glow = Clamp01((r - (outerR - 4.5f)) / 2.2f) * outerCov;
                                BlendPixel(dp, ar, ag, ab, 0.95f * glow);
                            }
                        }
                        else
                        {
                            float radialT = Clamp01((r - RADIAL_INNER_R) / (outerR - RADIAL_INNER_R));
                            BlendPixel(dp, bgr, bgg, bgb, (0.86f + 0.06f * radialT) * ringCov);
                            if (r > outerR - 1.6f)
                                BlendPixel(dp, rgr, rgg, rgb, 0.28f * outerCov);
                        }
                    }
                }

                /* Center hub glass circle */
                if (r <= RADIAL_INNER_R + 2.0f)
                {
                    float hubCov = Clamp01(RADIAL_INNER_R - 1.0f - r);
                    if (hubCov > 0.0f)
                        BlendPixel(dp, hbr, hbg, hbb, 0.95f * hubCov);

                    /* Glowing rim around center hub */
                    if (fabsf(r - (RADIAL_INNER_R - 1.0f)) < 2.2f)
                    {
                        COLORREF hc = (g_radialSelected >= 0) ? kRadialSlices[g_radialSelected].accent : ringCol;
                        float rim = Clamp01(1.0f - fabsf(r - (RADIAL_INNER_R - 1.0f)) / 1.8f);
                        BlendPixel(dp, GetRValue(hc), GetGValue(hc), GetBValue(hc),
                                   (g_radialSelected >= 0 ? 0.92f : 0.45f) * rim);
                    }
                }

                /* Direction indicator dot on center hub rim when pointing */
                if (g_radialSelected >= 0 && g_radialCursorAngle > -100.0f)
                {
                    float indX = (float)RADIAL_CENTER + cosf(g_radialCursorAngle) * (RADIAL_INNER_R + 5.0f);
                    float indY = (float)RADIAL_CENTER + sinf(g_radialCursorAngle) * (RADIAL_INNER_R + 5.0f);
                    float dInd = sqrtf(((float)x + 0.5f - indX) * ((float)x + 0.5f - indX) +
                                       ((float)y + 0.5f - indY) * ((float)y + 0.5f - indY));
                    if (dInd < 5.0f)
                    {
                        COLORREF ac = kRadialSlices[g_radialSelected].accent;
                        float icov = Clamp01(4.2f - dInd);
                        BlendPixel(dp, GetRValue(ac), GetGValue(ac), GetBValue(ac), icov);
                    }
                }
            }
        }
    }

    /* Draw each slice's keycap badge + short label */
    for (i = 0; i < RADIAL_SLICE_COUNT; i++)
    {
        float ang = (float)i * sliceAngle - (float)(M_PI * 0.5);
        int isSel = (i == g_radialSelected);
        float midR = 0.5f * (RADIAL_INNER_R + RADIAL_OUTER_R) + (isSel ? 5.0f : 0.0f);
        int cx = (int)((float)RADIAL_CENTER + cosf(ang) * midR + 0.5f);
        int cy = (int)((float)RADIAL_CENTER + sinf(ang) * midR + 0.5f);
        char keyStr[4] = {kRadialSlices[i].key, '\0', '\0', '\0'};
        COLORREF ac = kRadialSlices[i].accent;
        RECT keyRc = {cx - 14, cy - 20, cx + 14, cy - 1};
        RECT lblRc = {cx - 40, cy + 1,  cx + 40, cy + 19};

        RadialDrawPill(px, RADIAL_SIZE, RADIAL_SIZE,
                       keyRc.left, keyRc.top, keyRc.right, keyRc.bottom, 5.0f,
                       isSel ? ac : (g_ui.isDark ? RGB(24, 34, 52) : RGB(226, 232, 240)),
                       isSel ? 0.96f : 0.90f,
                       ac, isSel ? 1.0f : 0.55f);

        RadialDrawMaskedText(px, RADIAL_SIZE, RADIAL_SIZE,
                             keyStr, g_radFontKey, keyRc,
                             isSel ? RGB(8, 14, 22) : ac,
                             DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        RadialDrawMaskedText(px, RADIAL_SIZE, RADIAL_SIZE,
                             kRadialSlices[i].shortName, g_radFontSlice, lblRc,
                             isSel ? RGB(255, 255, 255) : textPri,
                             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    /* Draw center hub content */
    if (g_radialSelected >= 0 && g_radialSelected < RADIAL_SLICE_COUNT)
    {
        const RadialSlice *sl = &kRadialSlices[g_radialSelected];
        char hint[32];
        RECT rTitle = {RADIAL_CENTER - 72, RADIAL_CENTER - 36, RADIAL_CENTER + 72, RADIAL_CENTER - 12};
        RECT rDesc  = {RADIAL_CENTER - 68, RADIAL_CENTER - 10, RADIAL_CENTER + 68, RADIAL_CENTER + 22};
        RECT rHint  = {RADIAL_CENTER - 64, RADIAL_CENTER + 26, RADIAL_CENTER + 64, RADIAL_CENTER + 46};

        RadialDrawMaskedText(px, RADIAL_SIZE, RADIAL_SIZE,
                             sl->fullName, g_radFontHubTitle, rTitle, sl->accent,
                             DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RadialDrawMaskedText(px, RADIAL_SIZE, RADIAL_SIZE,
                             sl->desc, g_radFontHubSub, rDesc, textSec,
                             DT_CENTER | DT_WORDBREAK);
        snprintf(hint, sizeof(hint), "Ctrl+%c  |  Release", sl->key);
        RadialDrawMaskedText(px, RADIAL_SIZE, RADIAL_SIZE,
                             hint, g_radFontHubHint, rHint, textPri,
                             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    else
    {
        RECT rTitle = {RADIAL_CENTER - 68, RADIAL_CENTER - 28, RADIAL_CENTER + 68, RADIAL_CENTER - 4};
        RECT rSub   = {RADIAL_CENTER - 66, RADIAL_CENTER - 2,  RADIAL_CENTER + 66, RADIAL_CENTER + 26};
        RECT rHint  = {RADIAL_CENTER - 66, RADIAL_CENTER + 28, RADIAL_CENTER + 66, RADIAL_CENTER + 46};

        RadialDrawMaskedText(px, RADIAL_SIZE, RADIAL_SIZE,
                             "EXOCET", g_radFontHubTitle, rTitle, ringCol,
                             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RadialDrawMaskedText(px, RADIAL_SIZE, RADIAL_SIZE,
                             "Move mouse or press\na shortcut key", g_radFontHubSub, rSub, textSec,
                             DT_CENTER | DT_WORDBREAK);
        RadialDrawMaskedText(px, RADIAL_SIZE, RADIAL_SIZE,
                             "Esc to cancel", g_radFontHubHint, rHint, textSec,
                             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    /* Push per-pixel alpha layered frame to screen */
    {
        POINT ptSrc = {0, 0};
        POINT ptDst = {g_radialWinX, g_radialWinY};
        SIZE sz = {RADIAL_SIZE, RADIAL_SIZE};
        BLENDFUNCTION bf;
        bf.BlendOp = AC_SRC_OVER;
        bf.BlendFlags = 0;
        bf.SourceConstantAlpha = 255;
        bf.AlphaFormat = AC_SRC_ALPHA;
        UpdateLayeredWindow(g_hRadialWnd, screenDC, &ptDst, &sz, memDC, &ptSrc, 0, &bf, ULW_ALPHA);
    }

    SelectObject(memDC, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDC);
    if (screenDC) ReleaseDC(NULL, screenDC);
}

static void RadialUpdateHoverFromCursor(void)
{
    POINT pt;
    float dx, dy, dist;
    int newSel = -1;
    float newAng = -999.0f;

    if (!g_radialOpen)
        return;

    GetCursorPos(&pt);
    dx = (float)(pt.x - (g_radialWinX + RADIAL_CENTER));
    dy = (float)(pt.y - (g_radialWinY + RADIAL_CENTER));
    dist = sqrtf(dx * dx + dy * dy);

    if (dist >= RADIAL_INNER_R * 0.72f)
    {
        const float sliceAngle = (float)(2.0 * M_PI / RADIAL_SLICE_COUNT);
        const float halfSlice = sliceAngle * 0.5f;
        float ang = atan2f(dy, dx);
        float clockAng = ang + (float)(M_PI * 0.5);
        if (clockAng < 0.0f) clockAng += (float)(2.0 * M_PI);
        clockAng += halfSlice;
        if (clockAng >= (float)(2.0 * M_PI)) clockAng -= (float)(2.0 * M_PI);
        newSel = (int)(clockAng / sliceAngle);
        if (newSel < 0) newSel = 0;
        if (newSel >= RADIAL_SLICE_COUNT) newSel = RADIAL_SLICE_COUNT - 1;
        newAng = ang;
    }

    if (newSel != g_radialSelected || fabsf(newAng - g_radialCursorAngle) > 0.03f)
    {
        g_radialSelected = newSel;
        g_radialCursorAngle = newAng;
        RadialRenderWindow();
    }
}

static void RadialTriggerSlice(int idx)
{
    HWND owner = g_hRadialOwner;
    if (idx >= 0 && idx < RADIAL_SLICE_COUNT && owner && IsWindow(owner))
    {
        UINT cmd = kRadialSlices[idx].cmdId;
        PostMessageA(owner, WM_COMMAND, MAKEWPARAM(cmd, 0), 0);
    }
}

void RadialWheel_Close(int executeSelected)
{
    int sel = g_radialSelected;

    g_radialPendingHold = 0;
    if (!g_radialOpen)
        return;

    g_radialOpen = 0;
    g_radialSelected = -1;
    g_radialCursorAngle = -999.0f;

    if (g_hRadialWnd && IsWindow(g_hRadialWnd))
    {
        KillTimer(g_hRadialWnd, RADIAL_POLL_TIMER_ID);
        ShowWindow(g_hRadialWnd, SW_HIDE);
    }

    if (executeSelected && sel >= 0 && sel < RADIAL_SLICE_COUNT)
        RadialTriggerSlice(sel);
}

static LRESULT CALLBACK RadialWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_TIMER:
        if (wParam == RADIAL_POLL_TIMER_ID)
        {
            if (!g_radialOpen)
            {
                KillTimer(hwnd, RADIAL_POLL_TIMER_ID);
                return 0;
            }
            if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) == 0)
            {
                RadialWheel_Close(1);
                return 0;
            }
            RadialUpdateHoverFromCursor();
            return 0;
        }
        break;

    case WM_LBUTTONDOWN:
        if (g_radialOpen)
        {
            RadialUpdateHoverFromCursor();
            RadialWheel_Close(g_radialSelected >= 0);
            return 0;
        }
        break;

    case WM_RBUTTONDOWN:
        if (g_radialOpen)
        {
            RadialWheel_Close(0);
            return 0;
        }
        break;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }

    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static void RadialEnsureWindow(HWND hwndOwner)
{
    WNDCLASSA wc;
    HINSTANCE hInst = GetModuleHandleA(NULL);

    g_hRadialOwner = hwndOwner;
    if (g_hRadialWnd && IsWindow(g_hRadialWnd))
        return;

    if (!GetClassInfoA(hInst, RADIAL_CLASS_NAME, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = RadialWndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = RADIAL_CLASS_NAME;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassA(&wc);
    }

    g_hRadialWnd = CreateWindowExA(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        RADIAL_CLASS_NAME, "",
        WS_POPUP,
        0, 0, RADIAL_SIZE, RADIAL_SIZE,
        hwndOwner, NULL, hInst, NULL);
}

static void RadialOpen(HWND hwndOwner)
{
    RECT rc, wa;
    int cx, cy;

    if (g_radialOpen || !hwndOwner || !IsWindow(hwndOwner))
        return;

    RadialEnsureWindow(hwndOwner);
    if (!g_hRadialWnd)
        return;

    GetWindowRect(hwndOwner, &rc);
    cx = (rc.left + rc.right) / 2;
    cy = (rc.top + rc.bottom) / 2;

    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    g_radialWinX = cx - RADIAL_CENTER;
    g_radialWinY = cy - RADIAL_CENTER;
    if (g_radialWinX < wa.left) g_radialWinX = wa.left;
    if (g_radialWinY < wa.top)  g_radialWinY = wa.top;
    if (g_radialWinX + RADIAL_SIZE > wa.right)  g_radialWinX = wa.right - RADIAL_SIZE;
    if (g_radialWinY + RADIAL_SIZE > wa.bottom) g_radialWinY = wa.bottom - RADIAL_SIZE;

    g_radialOpen = 1;
    g_radialSelected = -1;
    g_radialCursorAngle = -999.0f;

    RadialRenderWindow();
    ShowWindow(g_hRadialWnd, SW_SHOWNOACTIVATE);
    RadialUpdateHoverFromCursor();
    SetTimer(g_hRadialWnd, RADIAL_POLL_TIMER_ID, 20, NULL);
}

static int IsEditControlFocused(void)
{
    HWND hFocus = GetFocus();
    char cls[32];
    if (!hFocus)
        return 0;
    if (GetClassNameA(hFocus, cls, sizeof(cls)) > 0)
    {
        if (_stricmp(cls, "Edit") == 0 || _strnicmp(cls, "RichEdit", 8) == 0)
            return 1;
    }
    return 0;
}

int RadialWheel_IsOpen(void)
{
    return g_radialOpen;
}

void RadialWheel_Shutdown(void)
{
    RadialWheel_Close(0);
    if (g_hRadialWnd && IsWindow(g_hRadialWnd))
    {
        DestroyWindow(g_hRadialWnd);
        g_hRadialWnd = NULL;
    }
    if (g_radFontKey)      { DeleteObject(g_radFontKey);      g_radFontKey = NULL; }
    if (g_radFontSlice)    { DeleteObject(g_radFontSlice);    g_radFontSlice = NULL; }
    if (g_radFontHubTitle) { DeleteObject(g_radFontHubTitle); g_radFontHubTitle = NULL; }
    if (g_radFontHubSub)   { DeleteObject(g_radFontHubSub);   g_radFontHubSub = NULL; }
    if (g_radFontHubHint)  { DeleteObject(g_radFontHubHint);  g_radFontHubHint = NULL; }
}

int RadialWheel_PreTranslateMessage(const MSG *msg, HWND hwndMain)
{
    if (!msg || !hwndMain || !IsWindow(hwndMain))
        return 0;

    /* Check if pending Ctrl hold reached threshold */
    if (g_radialPendingHold && !g_radialOpen)
    {
        if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) == 0 ||
            (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0 ||
            (GetAsyncKeyState(VK_MENU) & 0x8000) != 0)
        {
            g_radialPendingHold = 0;
        }
        else if (GetTickCount64() - g_radialCtrlDownTick >= RADIAL_HOLD_DELAY_MS)
        {
            g_radialPendingHold = 0;
            if (GetForegroundWindow() == hwndMain && IsWindowVisible(hwndMain))
                RadialOpen(hwndMain);
        }
    }

    if (msg->message == WM_KEYDOWN)
    {
        if (msg->wParam == VK_CONTROL)
        {
            int isRepeat = ((msg->lParam & 0x40000000) != 0);
            if (!isRepeat && !g_radialOpen &&
                GetForegroundWindow() == hwndMain &&
                IsWindowVisible(hwndMain) &&
                !IsEditControlFocused() &&
                (GetAsyncKeyState(VK_SHIFT) & 0x8000) == 0 &&
                (GetAsyncKeyState(VK_MENU) & 0x8000) == 0)
            {
                g_radialPendingHold = 1;
                g_radialCtrlDownTick = GetTickCount64();
                /* Schedule a lightweight wakeup timer on main window in case no other msgs arrive */
                SetTimer(hwndMain, RADIAL_HOLD_TIMER_ID, RADIAL_HOLD_DELAY_MS, NULL);
            }
            return 0;
        }

        /* Any other key pressed before hold threshold -> cancel pending wheel so normal Ctrl+key works */
        if (g_radialPendingHold && !g_radialOpen)
        {
            g_radialPendingHold = 0;
            KillTimer(hwndMain, RADIAL_HOLD_TIMER_ID);
            return 0;
        }

        /* While radial wheel is open: Esc cancels, slice shortcut key selects immediately */
        if (g_radialOpen)
        {
            if (msg->wParam == VK_ESCAPE)
            {
                RadialWheel_Close(0);
                return 1;
            }
            if (msg->wParam >= 'A' && msg->wParam <= 'Z')
            {
                int i;
                char k = (char)msg->wParam;
                for (i = 0; i < RADIAL_SLICE_COUNT; i++)
                {
                    if (kRadialSlices[i].key == k)
                    {
                        g_radialSelected = i;
                        RadialWheel_Close(1);
                        return 1;
                    }
                }
            }
        }
    }
    else if (msg->message == WM_KEYUP)
    {
        if (msg->wParam == VK_CONTROL)
        {
            g_radialPendingHold = 0;
            KillTimer(hwndMain, RADIAL_HOLD_TIMER_ID);
            if (g_radialOpen)
            {
                RadialWheel_Close(1);
                return 1;
            }
        }
    }
    else if (msg->message == WM_TIMER && msg->hwnd == hwndMain && msg->wParam == RADIAL_HOLD_TIMER_ID)
    {
        KillTimer(hwndMain, RADIAL_HOLD_TIMER_ID);
        if (g_radialPendingHold && !g_radialOpen &&
            (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 &&
            (GetAsyncKeyState(VK_SHIFT) & 0x8000) == 0 &&
            (GetAsyncKeyState(VK_MENU) & 0x8000) == 0 &&
            GetForegroundWindow() == hwndMain &&
            IsWindowVisible(hwndMain))
        {
            g_radialPendingHold = 0;
            RadialOpen(hwndMain);
        }
        else
        {
            g_radialPendingHold = 0;
        }
        return 1;
    }

    return 0;
}
