#ifndef WINMON_00_UI_THEME_H
#define WINMON_00_UI_THEME_H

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
enum
{
    UI_THEME_DARK = 0,
    UI_THEME_LIGHT = 1,
    UI_THEME_SYSTEM = 2,
    UI_THEME_OLED = 3,
    UI_THEME_CYBERPUNK = 4,
    UI_THEME_NORD = 5,
    UI_THEME_EMERALD = 6,
    UI_THEME_SOLARIZED = 7,
    UI_THEME_COUNT = 8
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
extern UiPalette g_ui;
extern int g_uiThemeMode;
extern HFONT g_fontBrand;
extern HFONT g_fontHeading;
extern HFONT g_fontSubheading;
extern HFONT g_fontBody;
extern HFONT g_fontSmall;
extern HFONT g_fontMetric;
extern HBRUSH g_brWindow;
extern HBRUSH g_brSidebar;
extern HBRUSH g_brHeader;
extern HBRUSH g_brInput;
extern HWND hBtnTheme;
extern HWND hBtnCfgOverlay;
extern HWND hBtnVoice;
typedef struct
{
    HDC dc;
    HBITMAP bmp;
    HBITMAP oldBmp;
    int w;
    int h;
} UiBackBuffer;
HDC UiBackBufferBegin(UiBackBuffer *bb, HDC target, int w, int h);
void UiBackBufferFree(UiBackBuffer *bb);
extern UiBackBuffer g_uiBtnBB;
extern UiBackBuffer g_uiDashBB;
extern UiBackBuffer g_uiGraphBB;
COLORREF UiBlendColor(COLORREF fg, COLORREF bg, int alpha255);
void UiDestroyResources(void);
void UiCreateFonts(void);
void UiSetPaletteFromMode(int mode, int syncVisualDefaults);
void UiApplyWindowFrame(HWND hwnd);
void UiApplyControlTheme(HWND hwnd);
void UiApplyListViewTheme(HWND hLv);
void UiDrawRoundedRect(HDC hdc, RECT rc, int radius,
                              COLORREF fill, COLORREF border, int borderW);
void UiDrawElevatedCard(HDC hdc, RECT rc, int radius,
                               COLORREF fill, COLORREF border, int elevated);
void UiEnableHoverButton(HWND hwnd);
int UiIsButtonHovered(HWND hwnd);
void UiDrawToolbarButton(const DRAWITEMSTRUCT *dis, int isAccent);
void UiDrawSettingsSectionHeader(const DRAWITEMSTRUCT *dis, int isOpen);
void UiDrawStatusBadge(HDC hdc, RECT rc, int alertActive);
void UiUpdateThemeButtonLabel(void);

#endif /* WINMON_00_UI_THEME_H */
