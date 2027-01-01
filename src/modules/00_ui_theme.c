#include "../exocet.h"


UiPalette g_ui;
int g_uiThemeMode = UI_THEME_DARK;

HFONT g_fontBrand = NULL;
HFONT g_fontHeading = NULL;
HFONT g_fontSubheading = NULL;
HFONT g_fontBody = NULL;
HFONT g_fontSmall = NULL;
HFONT g_fontMetric = NULL;

HBRUSH g_brWindow = NULL;
HBRUSH g_brSidebar = NULL;
HBRUSH g_brHeader = NULL;
static HBRUSH g_brCard = NULL;
HBRUSH g_brInput = NULL;

HWND hBtnTheme = NULL;
HWND hBtnCfgOverlay = NULL;
HWND hBtnVoice = NULL;


HDC UiBackBufferBegin(UiBackBuffer *bb, HDC target, int w, int h)
{
    if (!bb || w <= 0 || h <= 0)
        return NULL;
    if (!bb->dc || !bb->bmp || bb->w != w || bb->h != h)
    {
        if (bb->dc && bb->oldBmp)
            SelectObject(bb->dc, bb->oldBmp);
        if (bb->bmp)
            DeleteObject(bb->bmp);
        if (bb->dc)
            DeleteDC(bb->dc);
        bb->dc = CreateCompatibleDC(target);
        bb->bmp = bb->dc ? CreateCompatibleBitmap(target, w, h) : NULL;
        bb->oldBmp = (bb->dc && bb->bmp) ? (HBITMAP)SelectObject(bb->dc, bb->bmp) : NULL;
        bb->w = (bb->dc && bb->bmp) ? w : 0;
        bb->h = (bb->dc && bb->bmp) ? h : 0;
    }
    return bb->dc;
}

void UiBackBufferFree(UiBackBuffer *bb)
{
    if (!bb)
        return;
    if (bb->dc && bb->oldBmp)
        SelectObject(bb->dc, bb->oldBmp);
    if (bb->bmp)
        DeleteObject(bb->bmp);
    if (bb->dc)
        DeleteDC(bb->dc);
    bb->dc = NULL;
    bb->bmp = NULL;
    bb->oldBmp = NULL;
    bb->w = 0;
    bb->h = 0;
}

UiBackBuffer g_uiBtnBB = {0};
UiBackBuffer g_uiDashBB = {0};
UiBackBuffer g_uiGraphBB = {0};

COLORREF UiBlendColor(COLORREF fg, COLORREF bg, int alpha255)
{
    int inv = 255 - alpha255;
    int r = (GetRValue(fg) * alpha255 + GetRValue(bg) * inv) / 255;
    int g = (GetGValue(fg) * alpha255 + GetGValue(bg) * inv) / 255;
    int b = (GetBValue(fg) * alpha255 + GetBValue(bg) * inv) / 255;
    return RGB(r, g, b);
}

static int UiSystemPrefersLight(void)
{
    HKEY hKey = NULL;
    DWORD val = 0;
    DWORD cb = sizeof(val);
    int isLight = 0;

    if (RegOpenKeyExA(HKEY_CURRENT_USER,
                      "Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExA(hKey, "AppsUseLightTheme", NULL, NULL,
                             (LPBYTE)&val, &cb) == ERROR_SUCCESS)
            isLight = (val != 0);
        RegCloseKey(hKey);
    }
    return isLight;
}

static const char *UiThemeName(int mode)
{
    switch (mode)
    {
    case UI_THEME_LIGHT:     return "Light";
    case UI_THEME_SYSTEM:    return "System";
    case UI_THEME_OLED:      return "OLED";
    case UI_THEME_CYBERPUNK: return "Cyberpunk";
    case UI_THEME_NORD:      return "Nord";
    case UI_THEME_EMERALD:   return "Emerald";
    case UI_THEME_SOLARIZED: return "Solarized";
    default:                 return "Dark";
    }
}

static void UiRebuildBrushes(void)
{
    if (g_brWindow)  DeleteObject(g_brWindow);
    if (g_brSidebar) DeleteObject(g_brSidebar);
    if (g_brHeader)  DeleteObject(g_brHeader);
    if (g_brCard)    DeleteObject(g_brCard);
    if (g_brInput)   DeleteObject(g_brInput);

    g_brWindow  = CreateSolidBrush(g_ui.bgWindow);
    g_brSidebar = CreateSolidBrush(g_ui.bgSidebar);
    g_brHeader  = CreateSolidBrush(g_ui.bgHeader);
    g_brCard    = CreateSolidBrush(g_ui.bgCard);
    g_brInput   = CreateSolidBrush(g_ui.bgInput);
}

void UiDestroyResources(void)
{
    if (g_brWindow)  { DeleteObject(g_brWindow);  g_brWindow = NULL; }
    if (g_brSidebar) { DeleteObject(g_brSidebar); g_brSidebar = NULL; }
    if (g_brHeader)  { DeleteObject(g_brHeader);  g_brHeader = NULL; }
    if (g_brCard)    { DeleteObject(g_brCard);    g_brCard = NULL; }
    if (g_brInput)   { DeleteObject(g_brInput);   g_brInput = NULL; }

    if (g_fontBrand)      { DeleteObject(g_fontBrand);      g_fontBrand = NULL; }
    if (g_fontHeading)    { DeleteObject(g_fontHeading);    g_fontHeading = NULL; }
    if (g_fontSubheading) { DeleteObject(g_fontSubheading); g_fontSubheading = NULL; }
    if (g_fontBody)       { DeleteObject(g_fontBody);       g_fontBody = NULL; }
    if (g_fontSmall)      { DeleteObject(g_fontSmall);      g_fontSmall = NULL; }
    if (g_fontMetric)     { DeleteObject(g_fontMetric);     g_fontMetric = NULL; }

    UiBackBufferFree(&g_uiBtnBB);
    UiBackBufferFree(&g_uiDashBB);
    UiBackBufferFree(&g_uiGraphBB);
}

void UiCreateFonts(void)
{
    if (g_fontBrand)
        return;

    g_fontBrand = CreateFontA(-18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                              ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    g_fontHeading = CreateFontA(-16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    g_fontSubheading = CreateFontA(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    g_fontBody = CreateFontA(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    g_fontSmall = CreateFontA(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
    g_fontMetric = CreateFontA(-24, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                               ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
}

void UiSetPaletteFromMode(int mode, int syncVisualDefaults)
{
    int effective = mode;
    if (effective < 0 || effective >= UI_THEME_COUNT)
        effective = UI_THEME_DARK;
    g_uiThemeMode = effective;

    if (effective == UI_THEME_SYSTEM)
        effective = UiSystemPrefersLight() ? UI_THEME_LIGHT : UI_THEME_DARK;

    if (effective == UI_THEME_LIGHT)
    {
        g_ui.isDark        = 0;
        g_ui.bgWindow      = RGB(243, 245, 249);
        g_ui.bgSidebar     = RGB(250, 251, 253);
        g_ui.bgHeader      = RGB(255, 255, 255);
        g_ui.bgCard        = RGB(255, 255, 255);
        g_ui.bgCardHover   = RGB(248, 250, 253);
        g_ui.bgInput       = RGB(255, 255, 255);
        g_ui.bgNavHover    = RGB(236, 241, 248);
        g_ui.bgNavActive   = RGB(226, 236, 252);
        g_ui.bgBtn         = RGB(243, 245, 249);
        g_ui.bgBtnHover    = RGB(232, 237, 244);
        g_ui.bgBtnPress    = RGB(220, 227, 237);
        g_ui.border        = RGB(222, 228, 236);
        g_ui.borderHover   = RGB(175, 196, 224);
        g_ui.textPrimary   = RGB(17, 24, 39);
        g_ui.textSecondary = RGB(75, 85, 99);
        g_ui.textMuted     = RGB(120, 130, 145);
        g_ui.navText       = RGB(55, 65, 81);
        g_ui.navTextActive = RGB(29, 78, 216);
        g_ui.accent        = RGB(37, 99, 235);
        g_ui.accentHover   = RGB(29, 78, 216);
        g_ui.accentText    = RGB(255, 255, 255);
        g_ui.okBg          = RGB(220, 252, 231);
        g_ui.okText        = RGB(21, 128, 61);
        g_ui.warnText      = RGB(217, 119, 6);
        g_ui.alertBg       = RGB(254, 226, 226);
        g_ui.alertText     = RGB(185, 28, 28);
        g_ui.tooltipBg     = RGB(255, 255, 255);
        g_ui.tooltipBorder = RGB(203, 213, 225);
        g_ui.tooltipText   = RGB(17, 24, 39);

        if (syncVisualDefaults)
        {
            g_mainConfig.corFundoEdit    = RGB(255, 255, 255);
            g_mainConfig.corTextoEdit    = RGB(24, 32, 44);
            g_mainConfig.corFundoGrafico = RGB(255, 255, 255);
            g_mainConfig.corGrelhaGrafico = RGB(232, 236, 242);
            g_mainConfig.corEixoGrafico  = RGB(203, 213, 225);
            g_mainConfig.corTextoGrafico = RGB(30, 41, 59);
            g_mainConfig.corGraficoCpu   = RGB(37, 99, 235);
            g_mainConfig.corGraficoRam   = RGB(139, 92, 246);
            g_mainConfig.corGraficoDiscoRead  = RGB(14, 165, 233);
            g_mainConfig.corGraficoDiscoWrite = RGB(249, 115, 22);
            g_mainConfig.corGraficoNetDown    = RGB(16, 185, 129);
            g_mainConfig.corGraficoNetUp      = RGB(239, 68, 68);
            g_mainConfig.corGraficoGpu        = RGB(168, 85, 247);
            g_mainConfig.corGraficoCore       = RGB(59, 130, 246);
        }
    }
    else if (effective == UI_THEME_OLED)
    {
        g_ui.isDark        = 1;
        g_ui.bgWindow      = RGB(10, 11, 14);
        g_ui.bgSidebar     = RGB(14, 16, 20);
        g_ui.bgHeader      = RGB(14, 16, 20);
        g_ui.bgCard        = RGB(19, 22, 28);
        g_ui.bgCardHover   = RGB(26, 30, 38);
        g_ui.bgInput       = RGB(16, 18, 23);
        g_ui.bgNavHover    = RGB(24, 28, 36);
        g_ui.bgNavActive   = RGB(24, 38, 62);
        g_ui.bgBtn         = RGB(24, 28, 36);
        g_ui.bgBtnHover    = RGB(34, 40, 52);
        g_ui.bgBtnPress    = RGB(42, 49, 64);
        g_ui.border        = RGB(36, 41, 51);
        g_ui.borderHover   = RGB(66, 98, 152);
        g_ui.textPrimary   = RGB(244, 246, 250);
        g_ui.textSecondary = RGB(160, 170, 186);
        g_ui.textMuted     = RGB(108, 118, 134);
        g_ui.navText       = RGB(176, 185, 200);
        g_ui.navTextActive = RGB(255, 255, 255);
        g_ui.accent        = RGB(59, 130, 246);
        g_ui.accentHover   = RGB(96, 165, 250);
        g_ui.accentText    = RGB(255, 255, 255);
        g_ui.okBg          = RGB(16, 46, 32);
        g_ui.okText        = RGB(74, 222, 128);
        g_ui.warnText      = RGB(251, 191, 36);
        g_ui.alertBg       = RGB(58, 20, 24);
        g_ui.alertText     = RGB(248, 113, 113);
        g_ui.tooltipBg     = RGB(22, 26, 34);
        g_ui.tooltipBorder = RGB(56, 66, 84);
        g_ui.tooltipText   = RGB(244, 246, 250);

        if (syncVisualDefaults)
        {
            g_mainConfig.corFundoEdit    = RGB(14, 16, 20);
            g_mainConfig.corTextoEdit    = RGB(226, 232, 240);
            g_mainConfig.corFundoGrafico = RGB(16, 18, 23);
            g_mainConfig.corGrelhaGrafico = RGB(32, 37, 46);
            g_mainConfig.corEixoGrafico  = RGB(52, 60, 74);
            g_mainConfig.corTextoGrafico = RGB(236, 240, 246);
            g_mainConfig.corGraficoCpu   = RGB(59, 130, 246);
            g_mainConfig.corGraficoRam   = RGB(167, 139, 250);
            g_mainConfig.corGraficoDiscoRead  = RGB(56, 189, 248);
            g_mainConfig.corGraficoDiscoWrite = RGB(251, 146, 60);
            g_mainConfig.corGraficoNetDown    = RGB(52, 211, 153);
            g_mainConfig.corGraficoNetUp      = RGB(248, 113, 113);
            g_mainConfig.corGraficoGpu        = RGB(192, 132, 252);
            g_mainConfig.corGraficoCore       = RGB(96, 165, 250);
        }
    }
    else if (effective == UI_THEME_CYBERPUNK)
    {
        g_ui.isDark        = 1;
        g_ui.bgWindow      = RGB(13, 10, 24);
        g_ui.bgSidebar     = RGB(18, 14, 34);
        g_ui.bgHeader      = RGB(18, 14, 34);
        g_ui.bgCard        = RGB(26, 20, 46);
        g_ui.bgCardHover   = RGB(36, 27, 64);
        g_ui.bgInput       = RGB(22, 17, 39);
        g_ui.bgNavHover    = RGB(38, 25, 68);
        g_ui.bgNavActive   = RGB(64, 24, 96);
        g_ui.bgBtn         = RGB(35, 25, 62);
        g_ui.bgBtnHover    = RGB(52, 34, 88);
        g_ui.bgBtnPress    = RGB(72, 42, 114);
        g_ui.border        = RGB(76, 44, 126);
        g_ui.borderHover   = RGB(236, 72, 153);
        g_ui.textPrimary   = RGB(248, 244, 255);
        g_ui.textSecondary = RGB(192, 178, 224);
        g_ui.textMuted     = RGB(136, 120, 176);
        g_ui.navText       = RGB(204, 192, 236);
        g_ui.navTextActive = RGB(255, 255, 255);
        g_ui.accent        = RGB(236, 72, 153);
        g_ui.accentHover   = RGB(244, 114, 182);
        g_ui.accentText    = RGB(255, 255, 255);
        g_ui.okBg          = RGB(14, 48, 46);
        g_ui.okText        = RGB(45, 212, 191);
        g_ui.warnText      = RGB(250, 204, 21);
        g_ui.alertBg       = RGB(78, 18, 44);
        g_ui.alertText     = RGB(251, 113, 133);
        g_ui.tooltipBg     = RGB(28, 20, 52);
        g_ui.tooltipBorder = RGB(236, 72, 153);
        g_ui.tooltipText   = RGB(248, 244, 255);

        if (syncVisualDefaults)
        {
            g_mainConfig.corFundoEdit    = RGB(18, 14, 34);
            g_mainConfig.corTextoEdit    = RGB(240, 235, 255);
            g_mainConfig.corFundoGrafico = RGB(20, 15, 36);
            g_mainConfig.corGrelhaGrafico = RGB(48, 34, 82);
            g_mainConfig.corEixoGrafico  = RGB(96, 56, 148);
            g_mainConfig.corTextoGrafico = RGB(248, 244, 255);
            g_mainConfig.corGraficoCpu   = RGB(236, 72, 153);
            g_mainConfig.corGraficoRam   = RGB(34, 211, 238);
            g_mainConfig.corGraficoDiscoRead  = RGB(168, 85, 247);
            g_mainConfig.corGraficoDiscoWrite = RGB(250, 204, 21);
            g_mainConfig.corGraficoNetDown    = RGB(45, 212, 191);
            g_mainConfig.corGraficoNetUp      = RGB(251, 113, 133);
            g_mainConfig.corGraficoGpu        = RGB(192, 132, 252);
            g_mainConfig.corGraficoCore       = RGB(244, 114, 182);
        }
    }
    else if (effective == UI_THEME_NORD)
    {
        g_ui.isDark        = 1;
        g_ui.bgWindow      = RGB(46, 52, 64);
        g_ui.bgSidebar     = RGB(52, 59, 73);
        g_ui.bgHeader      = RGB(52, 59, 73);
        g_ui.bgCard        = RGB(59, 66, 82);
        g_ui.bgCardHover   = RGB(67, 76, 94);
        g_ui.bgInput       = RGB(46, 52, 64);
        g_ui.bgNavHover    = RGB(67, 76, 94);
        g_ui.bgNavActive   = RGB(76, 86, 106);
        g_ui.bgBtn         = RGB(67, 76, 94);
        g_ui.bgBtnHover    = RGB(76, 86, 106);
        g_ui.bgBtnPress    = RGB(94, 129, 172);
        g_ui.border        = RGB(76, 86, 106);
        g_ui.borderHover   = RGB(136, 192, 208);
        g_ui.textPrimary   = RGB(236, 239, 244);
        g_ui.textSecondary = RGB(216, 222, 233);
        g_ui.textMuted     = RGB(148, 160, 180);
        g_ui.navText       = RGB(216, 222, 233);
        g_ui.navTextActive = RGB(236, 239, 244);
        g_ui.accent        = RGB(136, 192, 208);
        g_ui.accentHover   = RGB(143, 188, 187);
        g_ui.accentText    = RGB(46, 52, 64);
        g_ui.okBg          = RGB(54, 76, 66);
        g_ui.okText        = RGB(163, 190, 140);
        g_ui.warnText      = RGB(235, 203, 139);
        g_ui.alertBg       = RGB(86, 52, 58);
        g_ui.alertText     = RGB(191, 97, 106);
        g_ui.tooltipBg     = RGB(59, 66, 82);
        g_ui.tooltipBorder = RGB(136, 192, 208);
        g_ui.tooltipText   = RGB(236, 239, 244);

        if (syncVisualDefaults)
        {
            g_mainConfig.corFundoEdit    = RGB(46, 52, 64);
            g_mainConfig.corTextoEdit    = RGB(236, 239, 244);
            g_mainConfig.corFundoGrafico = RGB(52, 59, 73);
            g_mainConfig.corGrelhaGrafico = RGB(67, 76, 94);
            g_mainConfig.corEixoGrafico  = RGB(94, 106, 128);
            g_mainConfig.corTextoGrafico = RGB(236, 239, 244);
            g_mainConfig.corGraficoCpu   = RGB(136, 192, 208);
            g_mainConfig.corGraficoRam   = RGB(180, 142, 173);
            g_mainConfig.corGraficoDiscoRead  = RGB(129, 161, 193);
            g_mainConfig.corGraficoDiscoWrite = RGB(208, 135, 112);
            g_mainConfig.corGraficoNetDown    = RGB(163, 190, 140);
            g_mainConfig.corGraficoNetUp      = RGB(191, 97, 106);
            g_mainConfig.corGraficoGpu        = RGB(235, 203, 139);
            g_mainConfig.corGraficoCore       = RGB(143, 188, 187);
        }
    }
    else if (effective == UI_THEME_EMERALD)
    {
        g_ui.isDark        = 1;
        g_ui.bgWindow      = RGB(10, 20, 17);
        g_ui.bgSidebar     = RGB(14, 27, 23);
        g_ui.bgHeader      = RGB(14, 27, 23);
        g_ui.bgCard        = RGB(18, 35, 30);
        g_ui.bgCardHover   = RGB(24, 46, 39);
        g_ui.bgInput       = RGB(12, 24, 20);
        g_ui.bgNavHover    = RGB(22, 44, 37);
        g_ui.bgNavActive   = RGB(18, 66, 52);
        g_ui.bgBtn         = RGB(22, 44, 37);
        g_ui.bgBtnHover    = RGB(28, 58, 48);
        g_ui.bgBtnPress    = RGB(34, 72, 58);
        g_ui.border        = RGB(34, 68, 56);
        g_ui.borderHover   = RGB(16, 185, 129);
        g_ui.textPrimary   = RGB(232, 250, 243);
        g_ui.textSecondary = RGB(154, 198, 182);
        g_ui.textMuted     = RGB(102, 144, 128);
        g_ui.navText       = RGB(174, 214, 198);
        g_ui.navTextActive = RGB(255, 255, 255);
        g_ui.accent        = RGB(16, 185, 129);
        g_ui.accentHover   = RGB(52, 211, 153);
        g_ui.accentText    = RGB(10, 20, 17);
        g_ui.okBg          = RGB(14, 58, 42);
        g_ui.okText        = RGB(52, 211, 153);
        g_ui.warnText      = RGB(251, 191, 36);
        g_ui.alertBg       = RGB(68, 24, 28);
        g_ui.alertText     = RGB(248, 113, 113);
        g_ui.tooltipBg     = RGB(18, 35, 30);
        g_ui.tooltipBorder = RGB(16, 185, 129);
        g_ui.tooltipText   = RGB(232, 250, 243);

        if (syncVisualDefaults)
        {
            g_mainConfig.corFundoEdit    = RGB(12, 24, 20);
            g_mainConfig.corTextoEdit    = RGB(214, 245, 232);
            g_mainConfig.corFundoGrafico = RGB(14, 27, 23);
            g_mainConfig.corGrelhaGrafico = RGB(28, 52, 44);
            g_mainConfig.corEixoGrafico  = RGB(42, 80, 66);
            g_mainConfig.corTextoGrafico = RGB(232, 250, 243);
            g_mainConfig.corGraficoCpu   = RGB(16, 185, 129);
            g_mainConfig.corGraficoRam   = RGB(56, 189, 248);
            g_mainConfig.corGraficoDiscoRead  = RGB(52, 211, 153);
            g_mainConfig.corGraficoDiscoWrite = RGB(251, 191, 36);
            g_mainConfig.corGraficoNetDown    = RGB(45, 212, 191);
            g_mainConfig.corGraficoNetUp      = RGB(248, 113, 113);
            g_mainConfig.corGraficoGpu        = RGB(167, 139, 250);
            g_mainConfig.corGraficoCore       = RGB(52, 211, 153);
        }
    }
    else if (effective == UI_THEME_SOLARIZED)
    {
        g_ui.isDark        = 1;
        g_ui.bgWindow      = RGB(0, 43, 54);
        g_ui.bgSidebar     = RGB(7, 54, 66);
        g_ui.bgHeader      = RGB(7, 54, 66);
        g_ui.bgCard        = RGB(12, 62, 75);
        g_ui.bgCardHover   = RGB(18, 72, 86);
        g_ui.bgInput       = RGB(0, 43, 54);
        g_ui.bgNavHover    = RGB(18, 72, 86);
        g_ui.bgNavActive   = RGB(26, 86, 102);
        g_ui.bgBtn         = RGB(16, 68, 82);
        g_ui.bgBtnHover    = RGB(24, 82, 98);
        g_ui.bgBtnPress    = RGB(34, 96, 114);
        g_ui.border        = RGB(32, 86, 100);
        g_ui.borderHover   = RGB(38, 139, 210);
        g_ui.textPrimary   = RGB(238, 232, 213);
        g_ui.textSecondary = RGB(147, 161, 161);
        g_ui.textMuted     = RGB(101, 123, 131);
        g_ui.navText       = RGB(186, 198, 194);
        g_ui.navTextActive = RGB(253, 246, 227);
        g_ui.accent        = RGB(38, 139, 210);
        g_ui.accentHover   = RGB(42, 161, 152);
        g_ui.accentText    = RGB(253, 246, 227);
        g_ui.okBg          = RGB(18, 66, 56);
        g_ui.okText        = RGB(133, 153, 0);
        g_ui.warnText      = RGB(181, 137, 0);
        g_ui.alertBg       = RGB(76, 30, 34);
        g_ui.alertText     = RGB(220, 50, 47);
        g_ui.tooltipBg     = RGB(7, 54, 66);
        g_ui.tooltipBorder = RGB(42, 161, 152);
        g_ui.tooltipText   = RGB(238, 232, 213);

        if (syncVisualDefaults)
        {
            g_mainConfig.corFundoEdit    = RGB(0, 43, 54);
            g_mainConfig.corTextoEdit    = RGB(238, 232, 213);
            g_mainConfig.corFundoGrafico = RGB(7, 54, 66);
            g_mainConfig.corGrelhaGrafico = RGB(20, 72, 86);
            g_mainConfig.corEixoGrafico  = RGB(42, 96, 110);
            g_mainConfig.corTextoGrafico = RGB(238, 232, 213);
            g_mainConfig.corGraficoCpu   = RGB(38, 139, 210);
            g_mainConfig.corGraficoRam   = RGB(108, 113, 196);
            g_mainConfig.corGraficoDiscoRead  = RGB(42, 161, 152);
            g_mainConfig.corGraficoDiscoWrite = RGB(203, 75, 22);
            g_mainConfig.corGraficoNetDown    = RGB(133, 153, 0);
            g_mainConfig.corGraficoNetUp      = RGB(220, 50, 47);
            g_mainConfig.corGraficoGpu        = RGB(211, 54, 130);
            g_mainConfig.corGraficoCore       = RGB(38, 139, 210);
        }
    }
    else /* UI_THEME_DARK (Fluent Dark Slate) */
    {
        g_ui.isDark        = 1;
        g_ui.bgWindow      = RGB(20, 23, 29);
        g_ui.bgSidebar     = RGB(25, 29, 36);
        g_ui.bgHeader      = RGB(25, 29, 36);
        g_ui.bgCard        = RGB(31, 36, 45);
        g_ui.bgCardHover   = RGB(38, 44, 56);
        g_ui.bgInput       = RGB(27, 31, 39);
        g_ui.bgNavHover    = RGB(36, 42, 53);
        g_ui.bgNavActive   = RGB(35, 53, 82);
        g_ui.bgBtn         = RGB(37, 43, 54);
        g_ui.bgBtnHover    = RGB(47, 55, 69);
        g_ui.bgBtnPress    = RGB(56, 65, 82);
        g_ui.border        = RGB(46, 53, 66);
        g_ui.borderHover   = RGB(78, 114, 174);
        g_ui.textPrimary   = RGB(241, 245, 249);
        g_ui.textSecondary = RGB(156, 168, 186);
        g_ui.textMuted     = RGB(112, 124, 142);
        g_ui.navText       = RGB(182, 192, 208);
        g_ui.navTextActive = RGB(255, 255, 255);
        g_ui.accent        = RGB(59, 130, 246);
        g_ui.accentHover   = RGB(96, 165, 250);
        g_ui.accentText    = RGB(255, 255, 255);
        g_ui.okBg          = RGB(20, 56, 40);
        g_ui.okText        = RGB(74, 222, 128);
        g_ui.warnText      = RGB(251, 191, 36);
        g_ui.alertBg       = RGB(68, 26, 30);
        g_ui.alertText     = RGB(248, 113, 113);
        g_ui.tooltipBg     = RGB(34, 40, 50);
        g_ui.tooltipBorder = RGB(66, 77, 96);
        g_ui.tooltipText   = RGB(241, 245, 249);

        if (syncVisualDefaults)
        {
            g_mainConfig.corFundoEdit    = RGB(25, 29, 36);
            g_mainConfig.corTextoEdit    = RGB(226, 232, 240);
            g_mainConfig.corFundoGrafico = RGB(27, 31, 39);
            g_mainConfig.corGrelhaGrafico = RGB(44, 51, 64);
            g_mainConfig.corEixoGrafico  = RGB(66, 76, 94);
            g_mainConfig.corTextoGrafico = RGB(236, 240, 246);
            g_mainConfig.corGraficoCpu   = RGB(59, 130, 246);
            g_mainConfig.corGraficoRam   = RGB(167, 139, 250);
            g_mainConfig.corGraficoDiscoRead  = RGB(56, 189, 248);
            g_mainConfig.corGraficoDiscoWrite = RGB(251, 146, 60);
            g_mainConfig.corGraficoNetDown    = RGB(52, 211, 153);
            g_mainConfig.corGraficoNetUp      = RGB(248, 113, 113);
            g_mainConfig.corGraficoGpu        = RGB(192, 132, 252);
            g_mainConfig.corGraficoCore       = RGB(96, 165, 250);
        }
    }

    UiRebuildBrushes();
}

/* Dynamic Windows 10/11 DWM & UxTheme integration (zero extra link deps) */
void UiApplyWindowFrame(HWND hwnd)
{
    static HMODULE hDwm = NULL;
    static HRESULT (WINAPI *pDwmSetAttr)(HWND, DWORD, LPCVOID, DWORD) = NULL;
    static int tried = 0;

    if (!hwnd || !IsWindow(hwnd))
        return;

    if (!tried)
    {
        tried = 1;
        hDwm = LoadLibraryExA("dwmapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (hDwm)
            pDwmSetAttr = (HRESULT (WINAPI *)(HWND, DWORD, LPCVOID, DWORD))(void *)
                GetProcAddress(hDwm, "DwmSetWindowAttribute");
    }

    if (pDwmSetAttr)
    {
        BOOL dark = g_ui.isDark ? TRUE : FALSE;
        DWORD corner = 2; /* DWMWCP_ROUND */
        COLORREF caption = g_ui.bgHeader;
        COLORREF captionText = g_ui.textPrimary;

        if (FAILED(pDwmSetAttr(hwnd, 20, &dark, sizeof(dark))))
            pDwmSetAttr(hwnd, 19, &dark, sizeof(dark));
        pDwmSetAttr(hwnd, 33, &corner, sizeof(corner));
        pDwmSetAttr(hwnd, 35, &caption, sizeof(caption));
        pDwmSetAttr(hwnd, 36, &captionText, sizeof(captionText));
    }
}

void UiApplyControlTheme(HWND hwnd)
{
    static HMODULE hUx = NULL;
    static HRESULT (WINAPI *pSetTheme)(HWND, LPCWSTR, LPCWSTR) = NULL;
    static int tried = 0;

    if (!hwnd || !IsWindow(hwnd))
        return;

    if (!tried)
    {
        tried = 1;
        hUx = LoadLibraryExA("uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (hUx)
            pSetTheme = (HRESULT (WINAPI *)(HWND, LPCWSTR, LPCWSTR))(void *)
                GetProcAddress(hUx, "SetWindowTheme");
    }

    if (pSetTheme)
        pSetTheme(hwnd, g_ui.isDark ? L"DarkMode_Explorer" : L"Explorer", NULL);
}

void UiApplyListViewTheme(HWND hLv)
{
    if (!hLv || !IsWindow(hLv))
        return;
    UiApplyControlTheme(hLv);
    ListView_SetBkColor(hLv, g_ui.bgInput);
    ListView_SetTextBkColor(hLv, g_ui.bgInput);
    ListView_SetTextColor(hLv, g_ui.textPrimary);
    {
        HWND hHdr = ListView_GetHeader(hLv);
        if (hHdr)
            UiApplyControlTheme(hHdr);
    }
    InvalidateRect(hLv, NULL, TRUE);
}

void UiDrawRoundedRect(HDC hdc, RECT rc, int radius,
                              COLORREF fill, COLORREF border, int borderW)
{
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = (borderW > 0) ? CreatePen(PS_SOLID, borderW, border)
                             : (HPEN)GetStockObject(NULL_PEN);
    HBRUSH oldBr = (HBRUSH)SelectObject(hdc, br);
    HPEN oldPen = (HPEN)SelectObject(hdc, pen);

    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);

    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    if (borderW > 0)
        DeleteObject(pen);
}

/* Fluent-style elevated surface with soft multi-layer drop shadow + subtle top specular edge */
void UiDrawElevatedCard(HDC hdc, RECT rc, int radius,
                               COLORREF fill, COLORREF border, int elevated)
{
    COLORREF shadowBase = g_ui.isDark ? RGB(4, 6, 10) : RGB(148, 163, 184);
    int layers = elevated ? 3 : 2;
    int k;

    for (k = layers; k >= 1; k--)
    {
        RECT sr = {rc.left - k + 1, rc.top + k, rc.right + k - 1, rc.bottom + k + 1};
        int alpha = g_ui.isDark ? (elevated ? 54 / k : 38 / k) : (elevated ? 44 / k : 28 / k);
        COLORREF sc = UiBlendColor(shadowBase, g_ui.bgWindow, alpha);
        UiDrawRoundedRect(hdc, sr, radius + k, sc, sc, 0);
    }

    UiDrawRoundedRect(hdc, rc, radius, fill, border, 1);

    /* Subtle top inner specular highlight for Fluent depth */
    {
        COLORREF hiCol = g_ui.isDark
                             ? UiBlendColor(RGB(255, 255, 255), fill, elevated ? 26 : 16)
                             : UiBlendColor(RGB(255, 255, 255), fill, 90);
        HPEN hiPen = CreatePen(PS_SOLID, 1, hiCol);
        HPEN oldPen = (HPEN)SelectObject(hdc, hiPen);
        MoveToEx(hdc, rc.left + radius / 2 + 1, rc.top + 1, NULL);
        LineTo(hdc, rc.right - radius / 2 - 1, rc.top + 1);
        SelectObject(hdc, oldPen);
        DeleteObject(hiPen);
    }
}

/* Hover tracking subclass for owner-drawn buttons */
static LRESULT CALLBACK UiHoverBtnSubclass(HWND hwnd, UINT msg, WPARAM wParam,
                                           LPARAM lParam, UINT_PTR uIdSubclass,
                                           DWORD_PTR dwRefData)
{
    (void)dwRefData;
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE:
        if (!GetPropA(hwnd, "WmHover"))
        {
            TRACKMOUSEEVENT tme;
            SetPropA(hwnd, "WmHover", (HANDLE)1);
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        RemovePropA(hwnd, "WmHover");
        InvalidateRect(hwnd, NULL, FALSE);
        break;
    case WM_SETCURSOR:
        SetCursor(LoadCursor(NULL, IDC_HAND));
        return TRUE;
    case WM_RBUTTONUP:
        if (hwnd == hBtnVoice)
        {
            TtsMostrarMenuVozes(GetParent(hwnd));
            return 0;
        }
        break;
    case WM_NCDESTROY:
        RemovePropA(hwnd, "WmHover");
        RemoveWindowSubclass(hwnd, UiHoverBtnSubclass, uIdSubclass);
        break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void UiEnableHoverButton(HWND hwnd)
{
    if (hwnd && IsWindow(hwnd))
        SetWindowSubclass(hwnd, UiHoverBtnSubclass, 101, 0);
}

int UiIsButtonHovered(HWND hwnd)
{
    return (hwnd && GetPropA(hwnd, "WmHover") != NULL) ? 1 : 0;
}

void UiDrawToolbarButton(const DRAWITEMSTRUCT *dis, int isAccent)
{
    RECT rc;
    int w, h;
    int hovered, pressed, disabled;
    COLORREF bg, border, fg;
    char texto[96];
    HFONT font, oldFont;
    HDC mem;
    RECT local;

    if (!dis || !dis->hwndItem)
        return;

    rc = dis->rcItem;
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0)
        return;

    mem = UiBackBufferBegin(&g_uiBtnBB, dis->hDC, w, h);
    if (!mem)
        mem = dis->hDC;
    local = (mem == dis->hDC) ? rc : (RECT){0, 0, w, h};

    hovered = UiIsButtonHovered(dis->hwndItem);
    pressed = (dis->itemState & ODS_SELECTED) != 0;
    disabled = (dis->itemState & ODS_DISABLED) != 0;

    {
        UINT id = GetDlgCtrlID(dis->hwndItem);
        HBRUSH outer = (id >= IDC_SETTINGS_HDR_ALERT && id <= IDC_SETTINGS_VOZ_NEXT)
                           ? g_brWindow
                           : g_brHeader;
        if (outer)
            FillRect(mem, &local, outer);
    }

    if (disabled)
    {
        bg = g_ui.bgCard;
        border = g_ui.border;
        fg = g_ui.textMuted;
    }
    else if (isAccent == 2)
    {
        bg = pressed ? g_ui.alertText : (hovered ? g_ui.alertText : g_ui.alertBg);
        border = g_ui.alertText;
        fg = (hovered || pressed) ? RGB(255, 255, 255) : g_ui.alertText;
    }
    else if (isAccent)
    {
        bg = pressed ? g_ui.accentHover : (hovered ? g_ui.accentHover : g_ui.accent);
        border = bg;
        fg = g_ui.accentText;
    }
    else
    {
        bg = pressed ? g_ui.bgBtnPress : (hovered ? g_ui.bgBtnHover : g_ui.bgBtn);
        border = hovered ? g_ui.borderHover : g_ui.border;
        fg = g_ui.textPrimary;
    }

    UiDrawRoundedRect(mem, local, 8, bg, border, 1);

    GetWindowTextA(dis->hwndItem, texto, sizeof(texto));
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, fg);
    font = g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    oldFont = (HFONT)SelectObject(mem, font);
    DrawTextA(mem, texto, -1, &local, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(mem, oldFont);

    if (mem != dis->hDC)
        BitBlt(dis->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
}

void UiDrawSettingsSectionHeader(const DRAWITEMSTRUCT *dis, int isOpen)
{
    RECT rc;
    int w, h;
    int hovered, pressed;
    COLORREF bg, border;
    char texto[96];
    HFONT font, oldFont;
    RECT local, tr, chev;
    HDC mem;

    if (!dis || !dis->hwndItem)
        return;

    rc = dis->rcItem;
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0)
        return;

    mem = UiBackBufferBegin(&g_uiBtnBB, dis->hDC, w, h);
    if (!mem)
        mem = dis->hDC;
    local = (mem == dis->hDC) ? rc : (RECT){0, 0, w, h};

    hovered = UiIsButtonHovered(dis->hwndItem);
    pressed = (dis->itemState & ODS_SELECTED) != 0;

    if (g_brWindow)
        FillRect(mem, &local, g_brWindow);

    bg = pressed ? g_ui.bgBtnPress : (hovered ? g_ui.bgCardHover : g_ui.bgCard);
    border = hovered ? g_ui.borderHover : g_ui.border;
    UiDrawRoundedRect(mem, local, 8, bg, border, 1);

    GetWindowTextA(dis->hwndItem, texto, sizeof(texto));
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, g_ui.textPrimary);
    font = g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    oldFont = (HFONT)SelectObject(mem, font);

    tr = local;
    tr.left += 14;
    tr.right -= 30;
    DrawTextA(mem, texto, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    chev = local;
    chev.left = local.right - 28;
    chev.right = local.right - 10;
    SetTextColor(mem, g_ui.textSecondary);
    DrawTextA(mem, isOpen ? "v" : ">", -1, &chev, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(mem, oldFont);

    if (mem != dis->hDC)
        BitBlt(dis->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
}

void UiDrawStatusBadge(HDC hdc, RECT rc, int alertActive)
{
    COLORREF bg = alertActive ? g_ui.alertBg : g_ui.okBg;
    COLORREF fg = alertActive ? g_ui.alertText : g_ui.okText;
    RECT dot;
    RECT tr;
    HFONT oldFont;

    UiDrawRoundedRect(hdc, rc, 12, bg, UiBlendColor(fg, bg, 70), 1);

    /* Status dot */
    {
        int cy = (rc.top + rc.bottom) / 2;
        HBRUSH br = CreateSolidBrush(fg);
        HPEN pen = CreatePen(PS_SOLID, 1, fg);
        HBRUSH ob = (HBRUSH)SelectObject(hdc, br);
        HPEN op = (HPEN)SelectObject(hdc, pen);
        dot.left = rc.left + 10;
        dot.top = cy - 4;
        dot.right = dot.left + 8;
        dot.bottom = cy + 4;
        Ellipse(hdc, dot.left, dot.top, dot.right, dot.bottom);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(br);
        DeleteObject(pen);
    }

    tr = rc;
    tr.left += 24;
    tr.right -= 10;
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    oldFont = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    DrawTextA(hdc,
              alertActive ? "ALERT ACTIVE" : "System normal",
              -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldFont);
}

void UiUpdateThemeButtonLabel(void)
{
    if (hBtnTheme)
    {
        char txt[48];
        snprintf(txt, sizeof(txt), "Theme: %s", UiThemeName(g_uiThemeMode));
        SetWindowTextA(hBtnTheme, txt);
        InvalidateRect(hBtnTheme, NULL, FALSE);
    }
}
