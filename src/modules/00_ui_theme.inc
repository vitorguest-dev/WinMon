/* 00 ui theme: modern Fluent-inspired theme engine, typography, DWM & owner-draw controls */

#define HEADER_ALTURA 48
#define ID_CYCLE_THEME 1017
#define ID_TOGGLE_VOICE 1018
#define ID_CONFIG_VOICE 1019
#define ID_VOICE_READ_NOW 1020
#define ID_VOICE_NEXT     1021
#define IDC_SETTINGS_THEME_DARK   8040
#define IDC_SETTINGS_THEME_LIGHT  8041
#define IDC_SETTINGS_THEME_OLED   8042
#define IDC_SETTINGS_THEME_SYS    8043
#define IDC_SETTINGS_HDR_VOZ      8006
#define IDC_SETTINGS_VOZ_TOGGLE   8050
#define IDC_SETTINGS_VOZ_READ     8051
#define IDC_SETTINGS_VOZ_CFG      8052
#define IDC_SETTINGS_VOZ_NEXT     8053
#define IDC_SETTINGS_LANG_PT      8055
#define IDC_SETTINGS_LANG_EN      8056
#define IDC_SETTINGS_LANG_ES      8057

enum
{
    UI_LANG_PT = 0,
    UI_LANG_EN = 1,
    UI_LANG_ES = 2,
    UI_LANG_COUNT = 3
};

static int g_uiLang = UI_LANG_PT;

static const char *UiTr(const char *pt, const char *en, const char *es)
{
    if (g_uiLang == UI_LANG_EN) return en ? en : pt;
    if (g_uiLang == UI_LANG_ES) return es ? es : pt;
    return pt;
}

enum
{
    UI_THEME_DARK = 0,
    UI_THEME_LIGHT = 1,
    UI_THEME_SYSTEM = 2,
    UI_THEME_OLED = 3,
    UI_THEME_COUNT = 4
};

typedef struct
{
    int isDark;
    COLORREF bgWindow;
    COLORREF bgSidebar;
    COLORREF bgHeader;
    COLORREF bgCard;
    COLORREF bgCardHover;
    COLORREF bgInput;
    COLORREF bgNavHover;
    COLORREF bgNavActive;
    COLORREF bgBtn;
    COLORREF bgBtnHover;
    COLORREF bgBtnPress;
    COLORREF border;
    COLORREF borderHover;
    COLORREF textPrimary;
    COLORREF textSecondary;
    COLORREF textMuted;
    COLORREF navText;
    COLORREF navTextActive;
    COLORREF accent;
    COLORREF accentHover;
    COLORREF accentText;
    COLORREF okBg;
    COLORREF okText;
    COLORREF warnText;
    COLORREF alertBg;
    COLORREF alertText;
    COLORREF tooltipBg;
    COLORREF tooltipBorder;
    COLORREF tooltipText;
} UiPalette;

static UiPalette g_ui;
static int g_uiThemeMode = UI_THEME_DARK;

static HFONT g_fontBrand = NULL;
static HFONT g_fontHeading = NULL;
static HFONT g_fontSubheading = NULL;
static HFONT g_fontBody = NULL;
static HFONT g_fontSmall = NULL;
static HFONT g_fontMetric = NULL;

static HBRUSH g_brWindow = NULL;
static HBRUSH g_brSidebar = NULL;
static HBRUSH g_brHeader = NULL;
static HBRUSH g_brCard = NULL;
static HBRUSH g_brInput = NULL;

static HWND hBtnTheme = NULL;
static HWND hBtnCfgOverlay = NULL;
static HWND hBtnVoice = NULL;

typedef struct
{
    HDC dc;
    HBITMAP bmp;
    HBITMAP oldBmp;
    int w;
    int h;
} UiBackBuffer;

static HDC UiBackBufferBegin(UiBackBuffer *bb, HDC target, int w, int h)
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

static void UiBackBufferFree(UiBackBuffer *bb)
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

static UiBackBuffer g_uiBtnBB = {0};
static UiBackBuffer g_uiDashBB = {0};
static UiBackBuffer g_uiGraphBB = {0};

static COLORREF UiBlendColor(COLORREF fg, COLORREF bg, int alpha255)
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
    case UI_THEME_LIGHT:  return UiTr("Claro", "Light", "Claro");
    case UI_THEME_SYSTEM: return UiTr("Sistema", "System", "Sistema");
    case UI_THEME_OLED:   return "OLED";
    default:              return UiTr("Escuro", "Dark", "Oscuro");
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

static void UiDestroyResources(void)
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

static void UiCreateFonts(void)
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

static void UiSetPaletteFromMode(int mode, int syncVisualDefaults)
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
static void UiApplyWindowFrame(HWND hwnd)
{
    static HMODULE hDwm = NULL;
    static HRESULT (WINAPI *pDwmSetAttr)(HWND, DWORD, LPCVOID, DWORD) = NULL;
    static int tried = 0;

    if (!hwnd || !IsWindow(hwnd))
        return;

    if (!tried)
    {
        tried = 1;
        hDwm = LoadLibraryA("dwmapi.dll");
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

static void UiApplyControlTheme(HWND hwnd)
{
    static HMODULE hUx = NULL;
    static HRESULT (WINAPI *pSetTheme)(HWND, LPCWSTR, LPCWSTR) = NULL;
    static int tried = 0;

    if (!hwnd || !IsWindow(hwnd))
        return;

    if (!tried)
    {
        tried = 1;
        hUx = LoadLibraryA("uxtheme.dll");
        if (hUx)
            pSetTheme = (HRESULT (WINAPI *)(HWND, LPCWSTR, LPCWSTR))(void *)
                GetProcAddress(hUx, "SetWindowTheme");
    }

    if (pSetTheme)
        pSetTheme(hwnd, g_ui.isDark ? L"DarkMode_Explorer" : L"Explorer", NULL);
}

static void UiApplyListViewTheme(HWND hLv)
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

static void UiDrawRoundedRect(HDC hdc, RECT rc, int radius,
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
static void UiDrawElevatedCard(HDC hdc, RECT rc, int radius,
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

static void UiEnableHoverButton(HWND hwnd)
{
    if (hwnd && IsWindow(hwnd))
        SetWindowSubclass(hwnd, UiHoverBtnSubclass, 101, 0);
}

static int UiIsButtonHovered(HWND hwnd)
{
    return (hwnd && GetPropA(hwnd, "WmHover") != NULL) ? 1 : 0;
}

static void UiDrawToolbarButton(const DRAWITEMSTRUCT *dis, int isAccent)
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
        HBRUSH outer = (id >= IDC_SETTINGS_HDR_ALERT && id <= IDC_SETTINGS_LANG_ES)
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

static void UiDrawSettingsSectionHeader(const DRAWITEMSTRUCT *dis, int isOpen)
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

static void UiDrawStatusBadge(HDC hdc, RECT rc, int alertActive)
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
              alertActive ? UiTr("ALERTA ATIVO", "ALERT ACTIVE", "ALERTA ACTIVA")
                          : UiTr("Sistema normal", "System normal", "Sistema normal"),
              -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldFont);
}

static void UiUpdateThemeButtonLabel(void)
{
    if (hBtnTheme)
    {
        char txt[48];
        snprintf(txt, sizeof(txt), "%s: %s",
                 UiTr("Tema", "Theme", "Tema"),
                 UiThemeName(g_uiThemeMode));
        SetWindowTextA(hBtnTheme, txt);
        InvalidateRect(hBtnTheme, NULL, FALSE);
    }
}
