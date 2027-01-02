#include "../exocet.h"

/* 41 launcher: Startup Launcher window with embedded banner, Elevation Check & Update Checker */

#define LAUNCHER_CLASS_NAME     "ExocetLauncherClass"
#define IDR_LAUNCHER_BANNER     201

#define IDC_LAUNCHER_COMBO      9101
#define IDC_LAUNCHER_START      9102
#define IDC_LAUNCHER_CREDITS    9103
#define IDC_LAUNCHER_UPDATES    9104
#define IDC_LAUNCHER_EXIT       9105
#define IDC_LAUNCHER_DESC       9106

#define WM_LAUNCHER_CHECK_ADMIN (WM_APP + 90)
#define WM_LAUNCHER_UPDATE_DONE (WM_APP + 91)

#define LAUNCHER_GITHUB_HOST    L"api.github.com"
#define LAUNCHER_GITHUB_PATH    L"/repos/vitorguest-dev/EXOCET/releases/latest"
#define LAUNCHER_RELEASES_URL   "https://github.com/vitorguest-dev/EXOCET/releases"

typedef struct
{
    int status; /* 0 = up to date, 1 = update available, 2 = no releases (404), -1 = error */
    char latestTag[64];
    char releaseUrl[512];
    char errorMsg[256];
} UpdateCheckResult;

typedef struct
{
    HINSTANCE hInst;
    const char *lpCmdLine;
    HANDLE *pInstanceMutex;
    int isAdmin;
    int done;
    int checkingUpdates;
    int statusLevel; /* 0 = normal/ready, 1 = ok, 2 = warn */
    char statusText[160];
    ExocetLaunchResult result;

    HWND hCombo;
    HWND hBtnStart;
    HWND hBtnCredits;
    HWND hBtnUpdates;
    HWND hBtnExit;
    HWND hLblDesc;

    HBITMAP hBannerBmp;
    int bannerW;
    int bannerH;

    HFONT hFontCta;
    HFONT hFontBtn;
    HFONT hFontLabel;
    HFONT hFontBadge;
    HBRUSH hBrCard;
} LauncherState;

static const char *kLaunchModeNames[LAUNCH_MODE_COUNT] = {
    "Normal (Full Workstation)",
    "Start with HUD Overlay",
    "Start in Compact Mode",
    "Start Minimized to System Tray",
    "Start with CSV Telemetry Logging",
    "Start with HUD Overlay + CSV Logging",
    "Open Directly on Processes Tab",
    "Open Directly on Connections & Geo-Radar"
};

static const char *kLaunchModeDescs[LAUNCH_MODE_COUNT] = {
    "Launches the complete EXOCET workstation on the Overview dashboard.",
    "Launches EXOCET and automatically enables the always-on-top HUD overlay.",
    "Starts directly in the floating compact mini-monitor widget.",
    "Starts silently in the Windows System Tray for low-footprint monitoring.",
    "Starts EXOCET and immediately begins recording hardware telemetry to CSV.",
    "Enables both the live HUD overlay and automatic CSV session logging.",
    "Opens EXOCET directly on the live Processes & Deep Inspector tab.",
    "Opens EXOCET directly on the Connections & 3D Geo-Radar map tab."
};

int ExocetIsRunningAsAdmin(void)
{
    HANDLE hToken = NULL;
    TOKEN_ELEVATION elev;
    DWORD cbSize = sizeof(elev);
    int isAdmin = 0;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
    {
        if (GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &cbSize))
            isAdmin = (elev.TokenIsElevated != 0);
        CloseHandle(hToken);
    }
    return isAdmin;
}

static int TryRestartAsAdmin(HWND hwnd, const char *lpCmdLine, HANDLE *pInstanceMutex)
{
    char exePath[MAX_PATH];
    HINSTANCE res;

    if (!GetModuleFileNameA(NULL, exePath, MAX_PATH))
        return 0;

    /* Release single-instance mutex so the elevated process can start cleanly */
    if (pInstanceMutex && *pInstanceMutex)
    {
        ReleaseMutex(*pInstanceMutex);
        CloseHandle(*pInstanceMutex);
        *pInstanceMutex = NULL;
    }

    res = ShellExecuteA(hwnd, "runas", exePath,
                        (lpCmdLine && lpCmdLine[0]) ? lpCmdLine : NULL,
                        NULL, SW_SHOWNORMAL);
    if ((INT_PTR)res > 32)
        return 1;

    /* UAC was cancelled or failed: re-acquire the single-instance mutex */
    if (pInstanceMutex && !*pInstanceMutex)
        *pInstanceMutex = CreateMutexW(NULL, TRUE, L"Local\\EXOCET-OperationalControl-V6");
    return 0;
}

/* Decode embedded PNG (RCDATA 201) via WIC, scale smoothly to targetW,
 * and apply a subtle bottom gradient fade into fadeTargetColor. */
static HBITMAP LoadBannerBitmapFromResource(HINSTANCE hInst, int targetW, int *outH, COLORREF fadeTargetColor)
{
    HRSRC hRes;
    HGLOBAL hMem;
    const void *pData;
    DWORD dataSize;
    HRESULT cohr, hr;
    int coNeedUninit = 0;
    IWICImagingFactory *factory = NULL;
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICFormatConverter *conv = NULL;
    UINT srcW = 0, srcH = 0;
    UINT dstW = (UINT)(targetW > 0 ? targetW : 560);
    UINT dstH = 210;
    BITMAPINFO bi;
    void *dibBits = NULL;
    HBITMAP hBmp = NULL;
    HDC screenDC = NULL;

    if (outH)
        *outH = (int)dstH;

    hRes = FindResourceA(hInst, MAKEINTRESOURCEA(IDR_LAUNCHER_BANNER), RT_RCDATA);
    if (!hRes)
        return NULL;
    dataSize = SizeofResource(hInst, hRes);
    hMem = LoadResource(hInst, hRes);
    if (!hMem || dataSize == 0)
        return NULL;
    pData = LockResource(hMem);
    if (!pData)
        return NULL;

    cohr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (cohr == S_OK || cohr == S_FALSE)
        coNeedUninit = 1;
    else if (cohr != RPC_E_CHANGED_MODE)
        return NULL;

    hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IWICImagingFactory, (LPVOID *)&factory);
    if (FAILED(hr) || !factory)
        goto cleanup;

    hr = factory->lpVtbl->CreateStream(factory, &stream);
    if (FAILED(hr) || !stream)
        goto cleanup;

    hr = stream->lpVtbl->InitializeFromMemory(stream, (BYTE *)(uintptr_t)pData, dataSize);
    if (FAILED(hr))
        goto cleanup;

    hr = factory->lpVtbl->CreateDecoderFromStream(factory, (IStream *)stream, NULL,
                                                  WICDecodeMetadataCacheOnLoad, &decoder);
    if (FAILED(hr) || !decoder)
        goto cleanup;

    hr = decoder->lpVtbl->GetFrame(decoder, 0, &frame);
    if (FAILED(hr) || !frame)
        goto cleanup;

    hr = frame->lpVtbl->GetSize(frame, &srcW, &srcH);
    if (FAILED(hr) || srcW == 0 || srcH == 0)
        goto cleanup;

    dstH = (UINT)((double)dstW * (double)srcH / (double)srcW + 0.5);
    if (dstH < 140) dstH = 140;
    if (dstH > 240) dstH = 240;

    hr = factory->lpVtbl->CreateBitmapScaler(factory, &scaler);
    if (FAILED(hr) || !scaler)
        goto cleanup;

    hr = scaler->lpVtbl->Initialize(scaler, (IWICBitmapSource *)frame,
                                    dstW, dstH, WICBitmapInterpolationModeFant);
    if (FAILED(hr))
        goto cleanup;

    hr = factory->lpVtbl->CreateFormatConverter(factory, &conv);
    if (FAILED(hr) || !conv)
        goto cleanup;

    hr = conv->lpVtbl->Initialize(conv, (IWICBitmapSource *)scaler,
                                  &GUID_WICPixelFormat32bppBGRA,
                                  WICBitmapDitherTypeNone, NULL, 0.0,
                                  WICBitmapPaletteTypeCustom);
    if (FAILED(hr))
        goto cleanup;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = (LONG)dstW;
    bi.bmiHeader.biHeight = -(LONG)dstH; /* top-down DIB */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    screenDC = GetDC(NULL);
    hBmp = CreateDIBSection(screenDC, &bi, DIB_RGB_COLORS, &dibBits, NULL, 0);
    if (screenDC)
        ReleaseDC(NULL, screenDC);

    if (!hBmp || !dibBits)
        goto cleanup;

    hr = conv->lpVtbl->CopyPixels(conv, NULL, dstW * 4, dstW * dstH * 4, (BYTE *)dibBits);
    if (FAILED(hr))
    {
        DeleteObject(hBmp);
        hBmp = NULL;
        goto cleanup;
    }

    /* Subtle bottom fade into launcher window background for a seamless transition */
    {
        UINT fadeRows = 34;
        UINT startRow = (dstH > fadeRows) ? (dstH - fadeRows) : 0;
        BYTE tr = GetRValue(fadeTargetColor);
        BYTE tg = GetGValue(fadeTargetColor);
        BYTE tb = GetBValue(fadeTargetColor);
        UINT y, x;
        BYTE *px = (BYTE *)dibBits;

        for (y = startRow; y < dstH; y++)
        {
            double t = (double)(y - startRow + 1) / (double)(dstH - startRow);
            /* Smooth ease-in curve */
            double alpha = t * t;
            double inv = 1.0 - alpha;
            BYTE *row = px + (size_t)y * dstW * 4;
            for (x = 0; x < dstW; x++)
            {
                row[x * 4 + 0] = (BYTE)(row[x * 4 + 0] * inv + tb * alpha);
                row[x * 4 + 1] = (BYTE)(row[x * 4 + 1] * inv + tg * alpha);
                row[x * 4 + 2] = (BYTE)(row[x * 4 + 2] * inv + tr * alpha);
                row[x * 4 + 3] = 255;
            }
        }
    }

    if (outH)
        *outH = (int)dstH;

cleanup:
    if (conv)    conv->lpVtbl->Release(conv);
    if (scaler)  scaler->lpVtbl->Release(scaler);
    if (frame)   frame->lpVtbl->Release(frame);
    if (decoder) decoder->lpVtbl->Release(decoder);
    if (stream)  stream->lpVtbl->Release(stream);
    if (factory) factory->lpVtbl->Release(factory);
    if (coNeedUninit) CoUninitialize();
    return hBmp;
}

static void ParseSemVer(const char *s, int *maj, int *min, int *pat)
{
    int a = 0, b = 0, c = 0;
    if (s)
    {
        while (*s && (*s == 'v' || *s == 'V' || *s == ' '))
            s++;
        sscanf(s, "%d.%d.%d", &a, &b, &c);
    }
    *maj = a;
    *min = b;
    *pat = c;
}

static int CompareSemVer(const char *remoteVer, const char *localVer)
{
    int rm, rn, rp, lm, ln, lp;
    ParseSemVer(remoteVer, &rm, &rn, &rp);
    ParseSemVer(localVer, &lm, &ln, &lp);
    if (rm != lm) return (rm > lm) ? 1 : -1;
    if (rn != ln) return (rn > ln) ? 1 : -1;
    if (rp != lp) return (rp > lp) ? 1 : -1;
    return 0;
}

static int ExtractJsonStringField(const char *json, const char *key, char *out, size_t outSize)
{
    char pattern[64];
    const char *p;
    size_t k = 0;

    if (!json || !key || !out || outSize < 2)
        return 0;
    out[0] = '\0';

    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    p = strstr(json, pattern);
    if (!p)
        return 0;
    p += strlen(pattern);
    while (*p == ' ' || *p == '\t' || *p == ':' || *p == '\r' || *p == '\n')
        p++;
    if (*p != '"')
        return 0;
    p++;
    while (*p && *p != '"' && k < outSize - 1)
    {
        if (*p == '\\' && p[1])
            p++;
        out[k++] = *p++;
    }
    out[k] = '\0';
    return (k > 0);
}

static DWORD WINAPI UpdateCheckThreadProc(LPVOID param)
{
    HWND hwnd = (HWND)param;
    UpdateCheckResult *res = (UpdateCheckResult *)calloc(1, sizeof(UpdateCheckResult));
    HINTERNET hSession = NULL, hConnect = NULL, hRequest = NULL;
    DWORD statusCode = 0, statusSize = sizeof(statusCode);
    char *body = NULL;
    size_t bodyLen = 0, bodyCap = 0;

    if (!res)
        return 0;
    res->status = -1;
    strncpy_s(res->releaseUrl, sizeof(res->releaseUrl), LAUNCHER_RELEASES_URL, _TRUNCATE);

    hSession = WinHttpOpen(L"EXOCET/" L"10.8.0",
                           WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                           WINHTTP_NO_PROXY_NAME,
                           WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession)
    {
        strncpy_s(res->errorMsg, sizeof(res->errorMsg),
                  "Could not initialize WinHTTP session.", _TRUNCATE);
        goto done;
    }

    WinHttpSetTimeouts(hSession, 6000, 6000, 6000, 8000);

    hConnect = WinHttpConnect(hSession, LAUNCHER_GITHUB_HOST,
                              INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect)
    {
        strncpy_s(res->errorMsg, sizeof(res->errorMsg),
                  "Could not connect to GitHub. Check your internet connection.", _TRUNCATE);
        goto done;
    }

    hRequest = WinHttpOpenRequest(hConnect, L"GET", LAUNCHER_GITHUB_PATH,
                                  NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES,
                                  WINHTTP_FLAG_SECURE);
    if (!hRequest)
    {
        strncpy_s(res->errorMsg, sizeof(res->errorMsg),
                  "Could not create update request.", _TRUNCATE);
        goto done;
    }

    WinHttpAddRequestHeaders(hRequest,
                             L"Accept: application/vnd.github+json\r\n",
                             (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);

    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, NULL))
    {
        strncpy_s(res->errorMsg, sizeof(res->errorMsg),
                  "Could not reach GitHub to check for updates.\nPlease check your internet connection.", _TRUNCATE);
        goto done;
    }

    WinHttpQueryHeaders(hRequest,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX,
                        &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

    if (statusCode == 404)
    {
        res->status = 2;
        goto done;
    }
    if (statusCode != 200)
    {
        snprintf(res->errorMsg, sizeof(res->errorMsg),
                 "GitHub returned HTTP %lu while checking for updates.",
                 (unsigned long)statusCode);
        goto done;
    }

    for (;;)
    {
        DWORD avail = 0, readBytes = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0)
            break;
        if (bodyLen + avail + 1 > bodyCap)
        {
            size_t newCap = (bodyCap == 0) ? 8192 : bodyCap * 2;
            while (newCap < bodyLen + avail + 1)
                newCap *= 2;
            if (newCap > 512 * 1024)
                break;
            {
                char *nb = (char *)realloc(body, newCap);
                if (!nb)
                    break;
                body = nb;
                bodyCap = newCap;
            }
        }
        if (!WinHttpReadData(hRequest, body + bodyLen, avail, &readBytes) || readBytes == 0)
            break;
        bodyLen += readBytes;
    }

    if (body)
    {
        body[bodyLen] = '\0';
        if (ExtractJsonStringField(body, "tag_name", res->latestTag, sizeof(res->latestTag)))
        {
            ExtractJsonStringField(body, "html_url", res->releaseUrl, sizeof(res->releaseUrl));
            if (CompareSemVer(res->latestTag, EXOCET_APP_VERSION) > 0)
                res->status = 1;
            else
                res->status = 0;
        }
        else
        {
            strncpy_s(res->errorMsg, sizeof(res->errorMsg),
                      "Could not parse release version from GitHub response.", _TRUNCATE);
        }
    }
    else
    {
        strncpy_s(res->errorMsg, sizeof(res->errorMsg),
                  "Empty response received from GitHub.", _TRUNCATE);
    }

done:
    if (body) free(body);
    if (hRequest) WinHttpCloseHandle(hRequest);
    if (hConnect) WinHttpCloseHandle(hConnect);
    if (hSession) WinHttpCloseHandle(hSession);

    if (IsWindow(hwnd))
        PostMessageA(hwnd, WM_LAUNCHER_UPDATE_DONE, 0, (LPARAM)res);
    else
        free(res);
    return 0;
}

static void LauncherSetStatus(HWND hwnd, LauncherState *st, int level, const char *text)
{
    if (!st)
        return;
    st->statusLevel = level;
    strncpy_s(st->statusText, sizeof(st->statusText), text ? text : "", _TRUNCATE);
    InvalidateRect(hwnd, NULL, FALSE);
}

static void LauncherUpdateDescription(LauncherState *st)
{
    int sel;
    if (!st || !st->hCombo || !st->hLblDesc)
        return;
    sel = (int)SendMessageA(st->hCombo, CB_GETCURSEL, 0, 0);
    if (sel < 0 || sel >= LAUNCH_MODE_COUNT)
        sel = 0;
    SetWindowTextA(st->hLblDesc, kLaunchModeDescs[sel]);
}

static void LauncherStartSelected(HWND hwnd, LauncherState *st)
{
    int sel = 0;
    char buf[16];

    if (!st)
        return;
    if (st->hCombo)
    {
        sel = (int)SendMessageA(st->hCombo, CB_GETCURSEL, 0, 0);
        if (sel < 0 || sel >= LAUNCH_MODE_COUNT)
            sel = 0;
    }

    snprintf(buf, sizeof(buf), "%d", sel);
    WritePrivateProfileStringA("Launcher", "StartupMode", buf, INI_FICHEIRO);

    st->result.shouldStart = 1;
    st->result.mode = (ExocetLaunchMode)sel;
    st->done = 1;
    DestroyWindow(hwnd);
}

static void LauncherDrawButton(const DRAWITEMSTRUCT *dis, LauncherState *st, int kind)
{
    /* kind: 0 = secondary, 1 = primary CTA (Start), 2 = danger (Exit) */
    RECT rc = dis->rcItem;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int pressed = (dis->itemState & ODS_SELECTED) != 0;
    int disabled = (dis->itemState & ODS_DISABLED) != 0;
    int hovered = (!disabled && UiIsButtonHovered(dis->hwndItem));
    char text[96];
    COLORREF fill, border, txtCol;
    HDC hdc;
    HBITMAP bmp, oldBmp;
    HBRUSH bgBr;
    HFONT fUse, oldFont;

    if (w <= 0 || h <= 0)
        return;

    hdc = CreateCompatibleDC(dis->hDC);
    bmp = CreateCompatibleBitmap(dis->hDC, w, h);
    if (!hdc || !bmp)
    {
        if (bmp) DeleteObject(bmp);
        if (hdc) DeleteDC(hdc);
        return;
    }
    oldBmp = (HBITMAP)SelectObject(hdc, bmp);

    bgBr = CreateSolidBrush(g_ui.bgWindow);
    {
        RECT local = {0, 0, w, h};
        FillRect(hdc, &local, bgBr);
    }
    DeleteObject(bgBr);

    if (kind == 1)
    {
        /* Vibrant tactical cyan-blue primary CTA */
        COLORREF baseCol = g_ui.isDark ? RGB(14, 165, 233) : g_ui.accent;
        COLORREF hovCol  = g_ui.isDark ? RGB(56, 189, 248) : g_ui.accentHover;
        COLORREF prsCol  = g_ui.isDark ? RGB(2, 132, 199)  : UiBlendColor(RGB(0, 0, 0), g_ui.accent, 45);
        fill   = pressed ? prsCol : (hovered ? hovCol : baseCol);
        border = hovered ? RGB(125, 211, 252) : UiBlendColor(RGB(255, 255, 255), baseCol, 45);
        txtCol = RGB(7, 15, 25);
        if (!g_ui.isDark) txtCol = RGB(255, 255, 255);
    }
    else if (kind == 2)
    {
        /* Sleek danger/exit button */
        COLORREF baseFill = g_ui.isDark ? RGB(42, 22, 28) : RGB(254, 242, 242);
        COLORREF hovFill  = g_ui.isDark ? RGB(153, 27, 42) : RGB(220, 38, 38);
        COLORREF prsFill  = g_ui.isDark ? RGB(120, 20, 32) : RGB(185, 28, 28);
        fill   = pressed ? prsFill : (hovered ? hovFill : baseFill);
        border = hovered ? RGB(248, 113, 113) : (g_ui.isDark ? RGB(110, 42, 52) : RGB(248, 180, 180));
        txtCol = (hovered || pressed) ? RGB(255, 255, 255) : g_ui.alertText;
    }
    else
    {
        /* Elevated secondary button */
        fill   = disabled ? g_ui.bgCard
                          : (pressed ? g_ui.bgBtnPress : (hovered ? g_ui.bgBtnHover : g_ui.bgCard));
        border = disabled ? g_ui.border
                          : (hovered ? RGB(56, 189, 248) : g_ui.border);
        txtCol = disabled ? g_ui.textMuted : g_ui.textPrimary;
    }

    {
        RECT local = {0, 0, w, h};
        UiDrawRoundedRect(hdc, local, 9, fill, border, 1);

        /* Subtle top inner specular highlight for depth */
        if (!pressed && !disabled)
        {
            COLORREF hi = UiBlendColor(RGB(255, 255, 255), fill, kind == 1 ? 75 : 22);
            HPEN pen = CreatePen(PS_SOLID, 1, hi);
            HPEN oldPen = (HPEN)SelectObject(hdc, pen);
            MoveToEx(hdc, 10, 1, NULL);
            LineTo(hdc, w - 10, 1);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);
        }

        GetWindowTextA(dis->hwndItem, text, sizeof(text));
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, txtCol);
        fUse = (kind == 1 && st && st->hFontCta) ? st->hFontCta
                                                 : ((st && st->hFontBtn) ? st->hFontBtn : g_fontBody);
        oldFont = (HFONT)SelectObject(hdc, fUse);
        if (pressed)
            OffsetRect(&local, 0, 1);
        DrawTextA(hdc, text, -1, &local, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldFont);
    }

    BitBlt(dis->hDC, rc.left, rc.top, w, h, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(hdc);
}

static LRESULT CALLBACK LauncherWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    LauncherState *st = (LauncherState *)GetWindowLongPtrA(hwnd, GWLP_USERDATA);

    switch (msg)
    {
    case WM_CREATE:
    {
        CREATESTRUCTA *cs = (CREATESTRUCTA *)lParam;
        int i, initialMode = 0;
        RECT rc;
        int w, cardTop, btnTop, secTop;

        st = (LauncherState *)cs->lpCreateParams;
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)st);

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;

        st->hFontCta = CreateFontA(-15, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                   ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
        st->hFontBtn = CreateFontA(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
        st->hFontLabel = CreateFontA(-11, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                     ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
        st->hFontBadge = CreateFontA(-11, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                     ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
        st->hBrCard = CreateSolidBrush(g_ui.bgCard);

        st->bannerW = w;
        st->bannerH = 200;
        st->hBannerBmp = LoadBannerBitmapFromResource(st->hInst, w, &st->bannerH, g_ui.bgWindow);

        cardTop = st->bannerH + 8;
        btnTop  = cardTop + 114;
        secTop  = btnTop + 52;

        /* Resize & re-center window to match exact banner aspect height with balanced spacing */
        {
            RECT wr = {0, 0, w, secTop + 34 + 18 + 32};
            RECT wa;
            DWORD style = (DWORD)GetWindowLongPtrA(hwnd, GWL_STYLE);
            int nw, nh, nx, ny;
            AdjustWindowRectEx(&wr, style, FALSE, 0);
            nw = wr.right - wr.left;
            nh = wr.bottom - wr.top;
            SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
            nx = wa.left + ((wa.right - wa.left) - nw) / 2;
            ny = wa.top + ((wa.bottom - wa.top) - nh) / 2;
            SetWindowPos(hwnd, NULL, nx, ny, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
        }

        /* Startup mode dropdown inside middle card */
        st->hCombo = CreateWindowExA(
            0, "COMBOBOX", "",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
            40, cardTop + 34, w - 80, 240,
            hwnd, (HMENU)(UINT_PTR)IDC_LAUNCHER_COMBO, st->hInst, NULL);

        for (i = 0; i < LAUNCH_MODE_COUNT; i++)
            SendMessageA(st->hCombo, CB_ADDSTRING, 0, (LPARAM)kLaunchModeNames[i]);

        initialMode = (int)st->result.mode;
        if (initialMode < 0 || initialMode >= LAUNCH_MODE_COUNT)
            initialMode = 0;
        SendMessageA(st->hCombo, CB_SETCURSEL, (WPARAM)initialMode, 0);
        if (g_fontBody)
            SendMessageA(st->hCombo, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        UiApplyControlTheme(st->hCombo);

        st->hLblDesc = CreateWindowExA(
            0, "STATIC", kLaunchModeDescs[initialMode],
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            40, cardTop + 66, w - 80, 30,
            hwnd, (HMENU)(UINT_PTR)IDC_LAUNCHER_DESC, st->hInst, NULL);
        if (g_fontSmall)
            SendMessageA(st->hLblDesc, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

        /* Primary CTA Start button */
        st->hBtnStart = CreateWindowExA(
            0, "BUTTON", "START EXOCET",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | BS_OWNERDRAW,
            24, btnTop, w - 48, 42,
            hwnd, (HMENU)(UINT_PTR)IDC_LAUNCHER_START, st->hInst, NULL);
        UiEnableHoverButton(st->hBtnStart);

        /* Secondary buttons row: Credits | Check for Updates | Exit */
        {
            int gap = 10;
            int rowW = w - 48;
            int btnW1 = 132;
            int btnW3 = 112;
            int btnW2 = rowW - btnW1 - btnW3 - gap * 2;

            st->hBtnCredits = CreateWindowExA(
                0, "BUTTON", "Credits",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | BS_OWNERDRAW,
                24, secTop, btnW1, 34,
                hwnd, (HMENU)(UINT_PTR)IDC_LAUNCHER_CREDITS, st->hInst, NULL);
            UiEnableHoverButton(st->hBtnCredits);

            st->hBtnUpdates = CreateWindowExA(
                0, "BUTTON", "Check for Updates",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | BS_OWNERDRAW,
                24 + btnW1 + gap, secTop, btnW2, 34,
                hwnd, (HMENU)(UINT_PTR)IDC_LAUNCHER_UPDATES, st->hInst, NULL);
            UiEnableHoverButton(st->hBtnUpdates);

            st->hBtnExit = CreateWindowExA(
                0, "BUTTON", "Exit",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | BS_OWNERDRAW,
                24 + btnW1 + gap + btnW2 + gap, secTop, btnW3, 34,
                hwnd, (HMENU)(UINT_PTR)IDC_LAUNCHER_EXIT, st->hInst, NULL);
            UiEnableHoverButton(st->hBtnExit);
        }

        strncpy_s(st->statusText, sizeof(st->statusText),
                  st->isAdmin ? "Ready to launch with full Administrator privileges."
                              : "Ready to launch (Standard User mode).",
                  _TRUNCATE);
        st->statusLevel = st->isAdmin ? 1 : 2;

        UiApplyWindowFrame(hwnd);

        /* Defer non-admin check until after launcher is visible */
        if (!st->isAdmin)
            PostMessageA(hwnd, WM_LAUNCHER_CHECK_ADMIN, 0, 0);

        return 0;
    }

    case WM_LAUNCHER_CHECK_ADMIN:
        if (st && !st->isAdmin)
        {
            int ans = MessageBoxA(
                hwnd,
                "EXOCET is running without Administrator privileges.\r\n\r\n"
                "Elevation is recommended for full hardware telemetry, deep process "
                "inspection, Windows Firewall control, ETW monitoring, and system "
                "diagnostics.\r\n\r\n"
                "Would you like to restart EXOCET with Administrator privileges now?",
                "EXOCET - Elevation Recommended",
                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON1);
            if (ans == IDYES)
            {
                if (TryRestartAsAdmin(hwnd, st->lpCmdLine, st->pInstanceMutex))
                {
                    st->result.shouldStart = 0;
                    st->result.elevatedRestart = 1;
                    st->done = 1;
                    DestroyWindow(hwnd);
                }
                else
                {
                    LauncherSetStatus(hwnd, st, 2,
                                      "Elevation cancelled. Running as Standard User.");
                }
            }
            else
            {
                LauncherSetStatus(hwnd, st, 2,
                                  "Running as Standard User (some features may be limited).");
            }
        }
        return 0;

    case WM_LAUNCHER_UPDATE_DONE:
    {
        UpdateCheckResult *res = (UpdateCheckResult *)lParam;
        if (st)
        {
            st->checkingUpdates = 0;
            if (st->hBtnUpdates)
            {
                EnableWindow(st->hBtnUpdates, TRUE);
                SetWindowTextA(st->hBtnUpdates, "Check for Updates");
                InvalidateRect(st->hBtnUpdates, NULL, FALSE);
            }
        }
        if (res)
        {
            if (res->status == 1)
            {
                char msgBuf[512];
                char stBuf[128];
                snprintf(stBuf, sizeof(stBuf), "Update available: %s (installed v%s)",
                         res->latestTag, EXOCET_APP_VERSION);
                LauncherSetStatus(hwnd, st, 1, stBuf);
                snprintf(msgBuf, sizeof(msgBuf),
                         "A new version of EXOCET is available!\r\n\r\n"
                         "Current version: v%s\r\n"
                         "Latest version: %s\r\n\r\n"
                         "Would you like to open the download page in your browser?",
                         EXOCET_APP_VERSION, res->latestTag);
                if (MessageBoxA(hwnd, msgBuf, "EXOCET Update Available",
                                MB_YESNO | MB_ICONINFORMATION) == IDYES)
                {
                    ShellExecuteA(hwnd, "open", res->releaseUrl, NULL, NULL, SW_SHOWNORMAL);
                }
            }
            else if (res->status == 0)
            {
                char msgBuf[256];
                LauncherSetStatus(hwnd, st, 1, "EXOCET is up to date (v" EXOCET_APP_VERSION ").");
                snprintf(msgBuf, sizeof(msgBuf),
                         "You are running the latest version of EXOCET (v%s).",
                         EXOCET_APP_VERSION);
                MessageBoxA(hwnd, msgBuf, "EXOCET Updates", MB_OK | MB_ICONINFORMATION);
            }
            else if (res->status == 2)
            {
                LauncherSetStatus(hwnd, st, 0, "No published GitHub releases yet (v" EXOCET_APP_VERSION ").");
                if (MessageBoxA(hwnd,
                                "No published releases were found on GitHub yet.\r\n"
                                "Installed version: v" EXOCET_APP_VERSION "\r\n\r\n"
                                "Would you like to open the EXOCET releases page?",
                                "EXOCET Updates",
                                MB_YESNO | MB_ICONINFORMATION) == IDYES)
                {
                    ShellExecuteA(hwnd, "open", LAUNCHER_RELEASES_URL, NULL, NULL, SW_SHOWNORMAL);
                }
            }
            else
            {
                LauncherSetStatus(hwnd, st, 2, "Update check failed. Check your connection.");
                MessageBoxA(hwnd,
                            res->errorMsg[0] ? res->errorMsg : "Could not check for updates.",
                            "EXOCET Updates", MB_OK | MB_ICONWARNING);
            }
            free(res);
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paintDC = BeginPaint(hwnd, &ps);
        RECT rc;
        int w, h, bannerH, cardTop, footerTop;
        HDC hdc;
        HBITMAP bbBmp, oldBb;

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        bannerH = st ? st->bannerH : 200;
        cardTop = bannerH + 8;
        footerTop = h - 32;

        hdc = CreateCompatibleDC(paintDC);
        bbBmp = CreateCompatibleBitmap(paintDC, w, h);
        if (!hdc || !bbBmp)
        {
            if (bbBmp) DeleteObject(bbBmp);
            if (hdc) DeleteDC(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        oldBb = (HBITMAP)SelectObject(hdc, bbBmp);

        /* Base background */
        {
            HBRUSH bg = CreateSolidBrush(g_ui.bgWindow);
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);
        }
        SetBkMode(hdc, TRANSPARENT);

        /* Hero Banner Image */
        if (st && st->hBannerBmp)
        {
            HDC imgDC = CreateCompatibleDC(hdc);
            if (imgDC)
            {
                HBITMAP oldImg = (HBITMAP)SelectObject(imgDC, st->hBannerBmp);
                BitBlt(hdc, 0, 0, st->bannerW, st->bannerH, imgDC, 0, 0, SRCCOPY);
                SelectObject(imgDC, oldImg);
                DeleteDC(imgDC);
            }
        }
        else
        {
            /* Fallback tactical header if banner resource is unavailable */
            RECT hdr = {0, 0, w, bannerH};
            HBRUSH hbr = CreateSolidBrush(RGB(11, 16, 24));
            FillRect(hdc, &hdr, hbr);
            DeleteObject(hbr);
            SelectObject(hdc, g_fontBrand ? g_fontBrand : g_fontHeading);
            SetTextColor(hdc, RGB(240, 248, 255));
            DrawTextA(hdc, "EXOCET", -1, &hdr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        /* Floating badges overlaid neatly on top corners of the banner */
        if (st)
        {
            HFONT badgeFont = st->hFontBadge ? st->hFontBadge : g_fontSmall;
            SelectObject(hdc, badgeFont);

            /* Top-left version pill */
            {
                RECT verPill = {14, 12, 134, 34};
                UiDrawRoundedRect(hdc, verPill, 10, RGB(12, 19, 30), RGB(42, 74, 104), 1);
                SetTextColor(hdc, RGB(148, 210, 240));
                DrawTextA(hdc, "v" EXOCET_APP_VERSION "  |  Win32", -1, &verPill,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            /* Top-right privilege pill with status dot */
            {
                RECT privPill = {w - 140, 12, w - 14, 34};
                COLORREF pBg = st->isAdmin ? RGB(10, 38, 28) : RGB(48, 30, 12);
                COLORREF pFg = st->isAdmin ? RGB(74, 222, 128) : RGB(251, 191, 36);
                RECT txtRc = {privPill.left + 14, privPill.top, privPill.right - 4, privPill.bottom};
                HBRUSH dotBr = CreateSolidBrush(pFg);
                HPEN dotPen = CreatePen(PS_SOLID, 1, pFg);
                HBRUSH oldBr;
                HPEN oldPen;

                UiDrawRoundedRect(hdc, privPill, 10, pBg, pFg, 1);

                oldBr = (HBRUSH)SelectObject(hdc, dotBr);
                oldPen = (HPEN)SelectObject(hdc, dotPen);
                Ellipse(hdc, privPill.left + 10, privPill.top + 8,
                        privPill.left + 16, privPill.top + 14);
                SelectObject(hdc, oldBr);
                SelectObject(hdc, oldPen);
                DeleteObject(dotBr);
                DeleteObject(dotPen);

                SetTextColor(hdc, pFg);
                DrawTextA(hdc, st->isAdmin ? "Administrator" : "Standard User",
                          -1, &txtRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }

        /* Elevated Launch Configuration card */
        {
            RECT card = {24, cardTop, w - 24, cardTop + 104};
            RECT lblLeft = {card.left + 16, card.top + 11, card.left + 260, card.top + 28};
            RECT lblRight = {card.right - 170, card.top + 11, card.right - 16, card.top + 28};
            HPEN accentPen = CreatePen(PS_SOLID, 2, g_ui.isDark ? RGB(14, 165, 233) : g_ui.accent);
            HPEN oldPen;

            UiDrawElevatedCard(hdc, card, 10, g_ui.bgCard, g_ui.border, 1);

            /* Subtle cyan top accent bar on the card */
            oldPen = (HPEN)SelectObject(hdc, accentPen);
            MoveToEx(hdc, card.left + 14, card.top + 1, NULL);
            LineTo(hdc, card.left + 92, card.top + 1);
            SelectObject(hdc, oldPen);
            DeleteObject(accentPen);

            SelectObject(hdc, (st && st->hFontLabel) ? st->hFontLabel : g_fontSmall);
            SetTextColor(hdc, g_ui.isDark ? RGB(56, 189, 248) : g_ui.accent);
            DrawTextA(hdc, "STARTUP MODE", -1, &lblLeft, DT_LEFT | DT_SINGLELINE);

            SelectObject(hdc, g_fontSmall ? g_fontSmall : g_fontBody);
            SetTextColor(hdc, g_ui.textMuted);
            DrawTextA(hdc, "Remembered on launch", -1, &lblRight, DT_RIGHT | DT_SINGLELINE);
        }

        /* Bottom status bar strip */
        {
            RECT foot = {0, footerTop, w, h};
            HBRUSH fbr = CreateSolidBrush(g_ui.bgHeader);
            HPEN pen = CreatePen(PS_SOLID, 1, g_ui.border);
            HPEN oldPen;
            COLORREF dotCol = (st && st->statusLevel == 1)
                                  ? g_ui.okText
                                  : ((st && st->statusLevel == 2) ? g_ui.warnText : g_ui.accent);
            HBRUSH dbr = CreateSolidBrush(dotCol);
            HPEN dpen = CreatePen(PS_SOLID, 1, dotCol);
            HBRUSH oldBr;
            RECT stRc = {34, footerTop, w - 160, h};
            RECT hintRc = {w - 164, footerTop, w - 16, h};

            FillRect(hdc, &foot, fbr);
            DeleteObject(fbr);

            oldPen = (HPEN)SelectObject(hdc, pen);
            MoveToEx(hdc, 0, footerTop, NULL);
            LineTo(hdc, w, footerTop);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);

            oldBr = (HBRUSH)SelectObject(hdc, dbr);
            oldPen = (HPEN)SelectObject(hdc, dpen);
            Ellipse(hdc, 18, footerTop + 13, 25, footerTop + 20);
            SelectObject(hdc, oldBr);
            SelectObject(hdc, oldPen);
            DeleteObject(dbr);
            DeleteObject(dpen);

            SelectObject(hdc, g_fontSmall ? g_fontSmall : g_fontBody);
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextA(hdc, st ? st->statusText : "Ready.", -1, &stRc,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            SetTextColor(hdc, g_ui.textMuted);
            DrawTextA(hdc, "Enter: Start  |  Esc: Exit", -1, &hintRc,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }

        BitBlt(paintDC, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
        SelectObject(hdc, oldBb);
        DeleteObject(bbBmp);
        DeleteDC(hdc);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    {
        HDC dc = (HDC)wParam;
        HWND ctl = (HWND)lParam;
        if (st && ctl == st->hLblDesc)
        {
            SetBkColor(dc, g_ui.bgCard);
            SetTextColor(dc, g_ui.textSecondary);
            return (LRESULT)(st->hBrCard ? st->hBrCard : GetStockObject(NULL_BRUSH));
        }
        SetBkColor(dc, g_ui.bgWindow);
        SetTextColor(dc, g_ui.textMuted);
        return (LRESULT)(g_brWindow ? g_brWindow : GetStockObject(NULL_BRUSH));
    }

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int kind = 0;
            if (dis->CtlID == IDC_LAUNCHER_START)
                kind = 1;
            else if (dis->CtlID == IDC_LAUNCHER_EXIT)
                kind = 2;
            LauncherDrawButton(dis, st, kind);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        if (!st)
            break;
        if (LOWORD(wParam) == IDC_LAUNCHER_COMBO && HIWORD(wParam) == CBN_SELCHANGE)
        {
            LauncherUpdateDescription(st);
            return 0;
        }
        if (LOWORD(wParam) == IDC_LAUNCHER_START && HIWORD(wParam) == BN_CLICKED)
        {
            LauncherStartSelected(hwnd, st);
            return 0;
        }
        if (LOWORD(wParam) == IDC_LAUNCHER_CREDITS && HIWORD(wParam) == BN_CLICKED)
        {
            MostrarDialogoCreditos(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDC_LAUNCHER_UPDATES && HIWORD(wParam) == BN_CLICKED)
        {
            if (!st->checkingUpdates)
            {
                HANDLE hThread;
                st->checkingUpdates = 1;
                if (st->hBtnUpdates)
                {
                    EnableWindow(st->hBtnUpdates, FALSE);
                    SetWindowTextA(st->hBtnUpdates, "Checking...");
                    InvalidateRect(st->hBtnUpdates, NULL, FALSE);
                }
                LauncherSetStatus(hwnd, st, 0, "Checking GitHub for updates...");
                hThread = CreateThread(NULL, 0, UpdateCheckThreadProc, hwnd, 0, NULL);
                if (hThread)
                    CloseHandle(hThread);
                else
                {
                    st->checkingUpdates = 0;
                    if (st->hBtnUpdates)
                    {
                        EnableWindow(st->hBtnUpdates, TRUE);
                        SetWindowTextA(st->hBtnUpdates, "Check for Updates");
                    }
                    LauncherSetStatus(hwnd, st, 2, "Failed to start update check.");
                }
            }
            return 0;
        }
        if (LOWORD(wParam) == IDC_LAUNCHER_EXIT && HIWORD(wParam) == BN_CLICKED)
        {
            st->result.shouldStart = 0;
            st->done = 1;
            DestroyWindow(hwnd);
            return 0;
        }
        break;

    case WM_KEYDOWN:
        if (wParam == VK_RETURN && st)
        {
            LauncherStartSelected(hwnd, st);
            return 0;
        }
        if (wParam == VK_ESCAPE && st)
        {
            st->result.shouldStart = 0;
            st->done = 1;
            DestroyWindow(hwnd);
            return 0;
        }
        break;

    case WM_CLOSE:
        if (st)
        {
            st->result.shouldStart = 0;
            st->done = 1;
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (st)
        {
            if (st->hBannerBmp) { DeleteObject(st->hBannerBmp); st->hBannerBmp = NULL; }
            if (st->hFontCta)   { DeleteObject(st->hFontCta);   st->hFontCta = NULL; }
            if (st->hFontBtn)   { DeleteObject(st->hFontBtn);   st->hFontBtn = NULL; }
            if (st->hFontLabel) { DeleteObject(st->hFontLabel); st->hFontLabel = NULL; }
            if (st->hFontBadge) { DeleteObject(st->hFontBadge); st->hFontBadge = NULL; }
            if (st->hBrCard)    { DeleteObject(st->hBrCard);    st->hBrCard = NULL; }
            st->done = 1;
        }
        return 0;
    }

    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

ExocetLaunchResult ExocetShowLauncher(HINSTANCE hInstance,
                                      const char *lpCmdLine,
                                      int defaultOverlay,
                                      HANDLE *pInstanceMutex)
{
    WNDCLASSA wc;
    LauncherState st;
    HWND hwnd;
    RECT wa, wr;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    int clientW = 560, clientH = 468;
    int winW, winH, posX, posY;
    MSG msg;

    ZeroMemory(&st, sizeof(st));
    st.hInst = hInstance;
    st.lpCmdLine = lpCmdLine;
    st.pInstanceMutex = pInstanceMutex;
    st.isAdmin = ExocetIsRunningAsAdmin();

    /* Load saved theme & fonts so the launcher matches EXOCET's appearance */
    UiCreateFonts();
    UiSetPaletteFromMode(UI_THEME_DARK, 1);
    CarregarConfigVisual();

    /* Load last chosen launch mode (or default to Overlay if --overlay was passed) */
    if (defaultOverlay)
    {
        st.result.mode = LAUNCH_MODE_OVERLAY;
    }
    else
    {
        int savedMode = GetPrivateProfileIntA("Launcher", "StartupMode", 0, INI_FICHEIRO);
        if (savedMode < 0 || savedMode >= LAUNCH_MODE_COUNT)
            savedMode = 0;
        st.result.mode = (ExocetLaunchMode)savedMode;
    }

    if (!GetClassInfoA(hInstance, LAUNCHER_CLASS_NAME, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = LauncherWndProc;
        wc.hInstance = hInstance;
        wc.lpszClassName = LAUNCHER_CLASS_NAME;
        wc.hIcon = LoadIconA(hInstance, MAKEINTRESOURCEA(101));
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        RegisterClassA(&wc);
    }

    wr.left = 0;
    wr.top = 0;
    wr.right = clientW;
    wr.bottom = clientH;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    winW = wr.right - wr.left;
    winH = wr.bottom - wr.top;

    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    posX = wa.left + ((wa.right - wa.left) - winW) / 2;
    posY = wa.top + ((wa.bottom - wa.top) - winH) / 2;

    hwnd = CreateWindowExA(
        0, LAUNCHER_CLASS_NAME,
        "EXOCET Launcher",
        style,
        posX, posY, winW, winH,
        NULL, NULL, hInstance, &st);

    if (!hwnd)
    {
        st.result.shouldStart = 1;
        return st.result;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);

    while (!st.done && GetMessageA(&msg, NULL, 0, 0) > 0)
    {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd)))
        {
            SendMessageA(hwnd, WM_KEYDOWN, VK_RETURN, msg.lParam);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE &&
            (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd)))
        {
            SendMessageA(hwnd, WM_KEYDOWN, VK_ESCAPE, msg.lParam);
            continue;
        }
        if (!IsDialogMessageA(hwnd, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    return st.result;
}
