/* 03 graphics */
/* ------------------------------------------------------------------------- */
/* Graficos GDI                                                              */
/* ------------------------------------------------------------------------- */

typedef enum GraphType
{
    GRAPH_CPU,
    GRAPH_RAM,
    GRAPH_TEMP,
    GRAPH_DISK,
    GRAPH_NET,
    GRAPH_GPU,
    GRAPH_PROCESS
} GraphType;

static void DrawGraphGrid(HDC hdc, RECT rc, double maxY)
{
    HPEN penGrid = CreatePen(PS_SOLID, 1, g_mainConfig.corGrelhaGrafico);
    HPEN penAxis = CreatePen(PS_SOLID, 1, g_mainConfig.corEixoGrafico);
    HPEN oldPen;
    HFONT oldFont;
    RECT labelRect;
    int i;

    oldPen = (HPEN)SelectObject(hdc, penGrid);

    if (g_mainConfig.mostrarGrelha)
        for (i = 0; i <= 4; i++)
        {
            int y = rc.top + ((rc.bottom - rc.top) * i) / 4;
            MoveToEx(hdc, rc.left, y, NULL);
            LineTo(hdc, rc.right, y);

            labelRect.left = 2;
            labelRect.right = rc.left - 6;
            labelRect.top = y - 8;
            labelRect.bottom = y + 8;

            {
                char label[32];
                double value = maxY * (1.0 - (double)i / 4.0);

                if (maxY <= 100.0)
                    snprintf(label, sizeof(label), "%.0f", value);
                else if (maxY >= 1048576.0)
                    snprintf(label, sizeof(label), "%.0f MB", value / 1048576.0);
                else
                    snprintf(label, sizeof(label), "%.0f", value);

                oldFont = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(hdc, g_ui.textMuted);
                SetBkMode(hdc, TRANSPARENT);
                DrawTextA(hdc, label, -1, &labelRect,
                          DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                SelectObject(hdc, oldFont);
            }
        }

    if (g_mainConfig.mostrarEixos)
    {
        SelectObject(hdc, penAxis);
        MoveToEx(hdc, rc.left, rc.top, NULL);
        LineTo(hdc, rc.left, rc.bottom);
        LineTo(hdc, rc.right, rc.bottom);
    }

    SelectObject(hdc, oldPen);
    DeleteObject(penGrid);
    DeleteObject(penAxis);
}

static void ObterFaixaGrafico(GraphType type, int *start, int *count)
{
    GraphViewState *view;
    int visible;
    int maxEnd;
    int endOffset;

    if (type < GRAPH_CPU || type > GRAPH_PROCESS)
        type = GRAPH_CPU;

    view = &g_graphViews[type];
    visible = view->visible;
    if (visible < GRAPH_MIN_VISIBLE)
        visible = GRAPH_MIN_VISIBLE;
    if (visible > HISTORICO_PONTOS)
        visible = HISTORICO_PONTOS;
    if (visible > historico.count)
        visible = historico.count > 0 ? historico.count : 1;

    if (historico.count <= 0)
    {
        *start = 0;
        *count = 0;
        return;
    }

    maxEnd = historico.count - visible;
    endOffset = view->endOffset;
    if (endOffset < 0)
        endOffset = 0;
    if (endOffset > maxEnd)
        endOffset = maxEnd;

    view->visible = visible;
    view->endOffset = endOffset;

    *start = historico.count - visible - endOffset;
    *count = visible;
}

static void ResetGraphView(GraphType type)
{
    if (type < GRAPH_CPU || type > GRAPH_PROCESS)
        return;
    g_graphViews[type].visible = GRAPH_DEFAULT_VISIBLE;
    g_graphViews[type].endOffset = 0;
    g_graphViews[type].dragging = 0;
}

static void ZoomGraph(GraphType type, int delta, int anchorX, int graphWidth)
{
    GraphViewState *view;
    int oldVisible;
    int newVisible;
    int oldStart;
    int oldCount;
    int oldEndSample;
    double rel;
    int anchorOffset;
    int newStart;
    int newEndOffset;

    if (type < GRAPH_CPU || type > GRAPH_PROCESS || historico.count <= 0)
        return;

    view = &g_graphViews[type];
    ObterFaixaGrafico(type, &oldStart, &oldCount);
    if (oldCount <= 0 || graphWidth <= 0)
        return;

    oldVisible = oldCount;
    oldEndSample = oldStart + oldCount - 1;
    rel = (double)(anchorX - 58) / (double)(graphWidth - 78);
    if (rel < 0.0)
        rel = 0.0;
    if (rel > 1.0)
        rel = 1.0;
    anchorOffset = (int)floor(rel * (double)(oldVisible - 1) + 0.5);

    if (delta > 0)
        newVisible = (oldVisible * 3) / 4;
    else
        newVisible = (oldVisible * 4) / 3;

    if (newVisible < GRAPH_MIN_VISIBLE)
        newVisible = GRAPH_MIN_VISIBLE;
    if (newVisible > HISTORICO_PONTOS)
        newVisible = HISTORICO_PONTOS;
    if (newVisible > historico.count)
        newVisible = historico.count;
    if (newVisible == oldVisible)
        return;

    if (oldVisible > 1)
        anchorOffset = (int)(((long long)anchorOffset * (newVisible - 1)) /
                             (oldVisible - 1));
    newStart = oldEndSample - (newVisible - 1 - anchorOffset);
    if (newStart < 0)
        newStart = 0;
    if (newStart > historico.count - newVisible)
        newStart = historico.count - newVisible;

    newEndOffset = historico.count - newVisible - newStart;
    view->visible = newVisible;
    view->endOffset = newEndOffset;
}

static void DrawSeriesAreaView(HDC hdc, RECT rc, const double *data,
                               int start, int count, double maxY,
                               COLORREF color)
{
    static POINT pts[HISTORICO_PONTOS + 2];
    int n = 0;
    int i;
    COLORREF fillCol;
    HBRUSH br, oldBr;
    HPEN oldPen;

    if (count < 2 || maxY <= 0.0 || count > HISTORICO_PONTOS)
        return;

    fillCol = UiBlendColor(color, g_mainConfig.corFundoGrafico, g_ui.isDark ? 42 : 28);
    br = CreateSolidBrush(fillCol);
    if (!br)
        return;

    oldBr = (HBRUSH)SelectObject(hdc, br);
    oldPen = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));

    for (i = 0; i < count; i++)
    {
        int idx = HistoricoIndex(start + i);
        double value = data[idx];
        int x, y;

        if (isnan(value))
        {
            if (n >= 2)
            {
                pts[n].x = pts[n - 1].x;
                pts[n].y = rc.bottom;
                pts[n + 1].x = pts[0].x;
                pts[n + 1].y = rc.bottom;
                Polygon(hdc, pts, n + 2);
            }
            n = 0;
            continue;
        }
        if (value < 0.0) value = 0.0;
        if (value > maxY) value = maxY;
        x = rc.left + (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left));
        y = rc.bottom - (int)((value / maxY) * (rc.bottom - rc.top));
        pts[n].x = x;
        pts[n].y = y;
        n++;
    }

    if (n >= 2)
    {
        pts[n].x = pts[n - 1].x;
        pts[n].y = rc.bottom;
        pts[n + 1].x = pts[0].x;
        pts[n + 1].y = rc.bottom;
        Polygon(hdc, pts, n + 2);
    }

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBr);
    DeleteObject(br);
}

static void DrawSeriesView(HDC hdc, RECT rc, const double *data,
                           int start, int count, double maxY,
                           COLORREF color, int thickness)
{
    HPEN pen;
    HPEN oldPen;
    int i;
    BOOL havePoint = FALSE;

    if (count <= 0 || maxY <= 0.0)
        return;

    pen = CreatePen(PS_SOLID, thickness, color);
    if (!pen)
        return;

    oldPen = (HPEN)SelectObject(hdc, pen);
    for (i = 0; i < count; i++)
    {
        int idx = HistoricoIndex(start + i);
        double value = data[idx];
        int x;
        int y;

        if (isnan(value))
        {
            havePoint = FALSE;
            continue;
        }
        if (value < 0.0)
            value = 0.0;
        if (value > maxY)
            value = maxY;

        x = rc.left + (count == 1 ? 0 : (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));
        y = rc.bottom - (int)((value / maxY) * (rc.bottom - rc.top));

        if (!havePoint)
            MoveToEx(hdc, x, y, NULL);
        else
            LineTo(hdc, x, y);
        havePoint = TRUE;
    }

    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

static void DrawTimeLabelsView(HDC hdc, RECT rc, int start, int count)
{
    int i;

    if (count <= 0)
        return;

    for (i = 0; i < 5; i++)
    {
        int sample = (count == 1) ? 0 : (int)(((long long)(count - 1) * i) / 4);
        int idx = HistoricoIndex(start + sample);
        char text[64];
        SYSTEMTIME *st = &historico.timestamp[idx];

        if (sample == count - 1 && start + sample == historico.count - 1)
        {
            strcpy_s(text, sizeof(text), "agora");
        }
        else if (st->wYear != 0)
        {
            snprintf(text, sizeof(text), "%02u:%02u:%02u",
                     (unsigned)st->wHour, (unsigned)st->wMinute,
                     (unsigned)st->wSecond);
        }
        else
        {
            snprintf(text, sizeof(text), "ponto %d", sample + 1);
        }

        {
            int x = rc.left + ((rc.right - rc.left) * i) / 4;
            RECT tr = {x - 44, rc.bottom + 6, x + 44, rc.bottom + 24};
            HFONT oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(hdc, g_ui.textMuted);
            DrawTextA(hdc, text, -1, &tr, DT_CENTER | DT_SINGLELINE);
            SelectObject(hdc, oldF);
        }
    }
}

static void DrawAlertRegionsView(HDC hdc, RECT rc, const double *data,
                                 int start, int count, double maxY,
                                 double threshold)
{
    HBRUSH brush;
    int i;
    int yLimite;

    if (count <= 0 || maxY <= 0.0 || threshold <= 0.0 || threshold >= maxY)
        return;

    brush = CreateSolidBrush(g_ui.alertBg);
    if (!brush)
        return;

    yLimite = rc.bottom - (int)((threshold / maxY) * (rc.bottom - rc.top));
    if (yLimite < rc.top)
        yLimite = rc.top;
    if (yLimite > rc.bottom)
        yLimite = rc.bottom;

    for (i = 0; i < count; i++)
    {
        int idx = HistoricoIndex(start + i);
        double value = data[idx];
        int x1, x2;
        RECT zone;

        if (isnan(value) || value <= threshold)
            continue;

        x1 = rc.left + (count == 1 ? 0 : (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));
        x2 = (i == count - 1) ? rc.right : rc.left + (int)(((double)(i + 1) / (double)(count - 1)) * (rc.right - rc.left));
        if (x2 <= x1)
            x2 = x1 + 1;

        zone.left = x1;
        zone.right = x2;
        zone.top = rc.top;
        zone.bottom = yLimite;
        FillRect(hdc, &zone, brush);
    }

    DeleteObject(brush);
}

static void DrawGraphViewportInfo(HDC hdc, RECT client, RECT graph, GraphType type,
                                  int start, int count)
{
    char text[160];
    int secondsSpan = 0;

    if (count > 1)
    {
        int first = HistoricoIndex(start);
        int last = HistoricoIndex(start + count - 1);
        if (historico.tickMs[last] >= historico.tickMs[first])
            secondsSpan = (int)((historico.tickMs[last] - historico.tickMs[first]) / 1000ULL);
        else
            secondsSpan = (int)(((long long)(count - 1) * intervaloAtualizacaoMs) / 1000);
    }

    if (secondsSpan >= 60)
        snprintf(text, sizeof(text),
                 UiTr("Janela: %dm %02ds  |  arrastar = navegar  |  roda = zoom  |  duplo-clique = agora",
                      "Window: %dm %02ds  |  drag = pan  |  wheel = zoom  |  double-click = live",
                      "Ventana: %dm %02ds  |  arrastrar = mover  |  rueda = zoom  |  doble clic = ahora"),
                 secondsSpan / 60, secondsSpan % 60);
    else
        snprintf(text, sizeof(text),
                 UiTr("Janela: %ds  |  arrastar = navegar  |  roda = zoom  |  duplo-clique = agora",
                      "Window: %ds  |  drag = pan  |  wheel = zoom  |  double-click = live",
                      "Ventana: %ds  |  arrastrar = mover  |  rueda = zoom  |  doble clic = ahora"),
                 secondsSpan);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, g_ui.textMuted);
    {
        RECT tr = {24, graph.bottom + 24, client.right - 24, graph.bottom + 42};
        HFONT oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        DrawTextA(hdc, text, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        SelectObject(hdc, oldF);
    }
    (void)type;
}

static void DrawGraphLegend(HDC hdc, RECT *rc, const char *title,
                            const char **names, COLORREF *colors, int n,
                            const char *currentText)
{
    HFONT oldFont;
    RECT titleRect;
    int x;
    int i;

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, g_mainConfig.corTextoGrafico);

    oldFont = (HFONT)SelectObject(hdc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));

    titleRect = *rc;
    titleRect.left += 24;
    titleRect.top += 14;
    titleRect.bottom = titleRect.top + 24;
    DrawTextA(hdc, title, -1, &titleRect,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    x = rc->left + 24;

    for (i = 0; i < n; i++)
    {
        RECT box = {x, rc->top + 43, x + 12, rc->top + 51};
        RECT text = {x + 18, rc->top + 38, x + 140, rc->top + 56};

        UiDrawRoundedRect(hdc, box, 4, colors[i], colors[i], 0);
        SetTextColor(hdc, g_ui.textSecondary);
        DrawTextA(hdc, names[i], -1, &text,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        x += 130;
    }

    if (currentText)
    {
        RECT current = *rc;
        current.left = rc->right - 310;
        current.right = rc->right - 24;
        current.top += 16;
        current.bottom = current.top + 22;
        SelectObject(hdc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(hdc, g_mainConfig.corTextoGrafico);
        DrawTextA(hdc, currentText, -1, &current,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(hdc, oldFont);
}

static HFONT g_hValueFont = NULL;
static char g_cardSubTxt[64]; /* sub-valor opcional (canto superior direito do cartao) */
static int g_dashHoverCard = -1;
static int g_dashTracking = 0;

static void DrawCardSparkline(HDC hdc, RECT sr, const double *data, double maxScale, COLORREF color, COLORREF cardBg)
{
    int total = historico.count;
    int show = total < 40 ? total : 40;
    int start, i;
    POINT pts[42];
    int n = 0;
    double scale = maxScale;

    if (show < 2 || !data || sr.right - sr.left < 20 || sr.bottom - sr.top < 10)
        return;

    start = total - show;
    if (scale <= 0.0)
    {
        scale = 1.0;
        for (i = 0; i < show; i++)
        {
            double v = data[HistoricoIndex(start + i)];
            if (!isnan(v) && v > scale)
                scale = v;
        }
        scale *= 1.15;
    }

    for (i = 0; i < show; i++)
    {
        double v = data[HistoricoIndex(start + i)];
        int x, y;
        if (isnan(v) || v < 0.0) v = 0.0;
        if (v > scale) v = scale;
        x = sr.left + (int)(((double)i / (double)(show - 1)) * (sr.right - sr.left));
        y = sr.bottom - (int)((v / scale) * (sr.bottom - sr.top));
        pts[n].x = x;
        pts[n].y = y;
        n++;
    }

    if (n >= 2)
    {
        COLORREF fillCol = UiBlendColor(color, cardBg, g_ui.isDark ? 48 : 32);
        HBRUSH br = CreateSolidBrush(fillCol);
        HPEN pen = CreatePen(PS_SOLID, 2, color);
        HBRUSH ob = (HBRUSH)SelectObject(hdc, br);
        HPEN op = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));

        pts[n].x = pts[n - 1].x;
        pts[n].y = sr.bottom;
        pts[n + 1].x = pts[0].x;
        pts[n + 1].y = sr.bottom;
        Polygon(hdc, pts, n + 2);

        SelectObject(hdc, ob);
        SelectObject(hdc, pen);
        Polyline(hdc, pts, n);
        SelectObject(hdc, op);
        DeleteObject(pen);
        DeleteObject(br);
    }
}

static void DrawDashboardCardLively(HDC hdc, RECT rc, const char *label, const char *value,
                                    COLORREF accentBase, const double *historyData,
                                    double maxLim, double sparkScale, int hovered)
{
    double v = 0.0;
    double pct = 0.0;
    COLORREF markerColor = accentBase;
    COLORREF cardBg = hovered ? g_ui.bgCardHover : g_ui.bgCard;
    COLORREF borderCol = hovered ? g_ui.borderHover : g_ui.border;
    RECT labelRect, valueRect, sparkRect, barTrack, barFill;
    HFONT oldFont;

    if (historico.count > 0 && historyData)
        v = historyData[HistoricoIndex(historico.count - 1)];
    if (isnan(v) || v < 0.0)
        v = 0.0;
    if (maxLim > 0.0)
    {
        if (v >= maxLim)
            markerColor = g_ui.alertText;
        else if (v >= maxLim * 0.85)
            markerColor = g_ui.warnText;
    }

    UiDrawElevatedCard(hdc, rc, 12, cardBg, borderCol, hovered);

    /* Proportional live progress bar at the bottom of the card */
    if (sparkScale > 0.0)
        pct = v / sparkScale;
    else if (maxLim > 0.0)
        pct = v / maxLim;
    if (pct < 0.04 && v > 0.0) pct = 0.04;
    if (pct > 1.0) pct = 1.0;

    barTrack.left = rc.left + 12;
    barTrack.right = rc.right - 12;
    barTrack.top = rc.bottom - 6;
    barTrack.bottom = rc.bottom - 2;
    {
        COLORREF trackCol = UiBlendColor(g_ui.border, cardBg, 140);
        UiDrawRoundedRect(hdc, barTrack, 3, trackCol, trackCol, 0);
        if (pct > 0.0)
        {
            barFill = barTrack;
            barFill.right = barTrack.left + (int)((barTrack.right - barTrack.left) * pct);
            if (barFill.right < barFill.left + 4)
                barFill.right = barFill.left + 4;
            if (barFill.right > barTrack.right)
                barFill.right = barTrack.right;
            UiDrawRoundedRect(hdc, barFill, 3, markerColor, markerColor, 0);
        }
    }

    /* Mini sparkline on the right side of the card */
    sparkRect.left = rc.left + ((rc.right - rc.left) * 52) / 100;
    sparkRect.right = rc.right - 14;
    sparkRect.top = rc.top + 30;
    sparkRect.bottom = rc.bottom - 12;
    DrawCardSparkline(hdc, sparkRect, historyData, sparkScale, markerColor, cardBg);

    labelRect = (RECT){rc.left + 14, rc.top + 9, rc.right - 14, rc.top + 26};
    valueRect = (RECT){rc.left + 14, rc.top + 29, sparkRect.left - 4, rc.bottom - 12};

    SetBkMode(hdc, TRANSPARENT);
    oldFont = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetTextColor(hdc, g_ui.textSecondary);
    DrawTextA(hdc, label, -1, &labelRect, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    if (g_cardSubTxt[0])
    {
        RECT sr = labelRect;
        SetTextColor(hdc, g_ui.textMuted);
        DrawTextA(hdc, g_cardSubTxt, -1, &sr, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    }

    SelectObject(hdc, g_fontMetric ? g_fontMetric : g_hValueFont);
    SetTextColor(hdc, g_ui.textPrimary);
    DrawTextA(hdc, value, -1, &valueRect, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    SelectObject(hdc, oldFont);
}

static int DashboardHitTestCard(HWND hwnd, POINT pt)
{
    RECT rc;
    int gap = 12;
    int cw;
    int col, row;
    GetClientRect(hwnd, &rc);
    cw = (rc.right - 32 - gap * 2) / 3;
    if (cw < 100 || pt.x < 16 || pt.y < 46 || pt.y >= 220)
        return -1;
    col = (pt.x - 16) / (cw + gap);
    row = (pt.y - 46) / 88;
    if (col < 0 || col >= 3 || row < 0 || row >= 2)
        return -1;
    if (pt.x > 16 + col * (cw + gap) + cw)
        return -1;
    if (pt.y > 46 + row * 88 + 78)
        return -1;
    return row * 3 + col;
}

static LRESULT CALLBACK DashboardProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)wParam;
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int hit = DashboardHitTestCard(hwnd, pt);
        if (hit != g_dashHoverCard)
        {
            g_dashHoverCard = hit;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        if (!g_dashTracking)
        {
            TRACKMOUSEEVENT tme;
            g_dashTracking = 1;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_dashTracking = 0;
        if (g_dashHoverCard != -1)
        {
            g_dashHoverCard = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (g_dashHoverCard >= 0)
        {
            SetCursor(LoadCursor(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONUP:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int hit = DashboardHitTestCard(hwnd, pt);
        static const int targets[6] = {
            TAB_CPU, TAB_MEMORIA, TAB_DISCO, TAB_REDE, TAB_GPU, TAB_TEMPERATURA};
        if (hit >= 0 && hit < 6)
            SendMessageA(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(targets[hit], BN_CLICKED), 0);
        return 0;
    }
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT client;
        HDC mem;
        HBRUSH bg;
        HFONT oldFont;
        int gap = 12, cw, i;
        char value[64];

        GetClientRect(hwnd, &client);
        mem = UiBackBufferBegin(&g_uiDashBB, dc, client.right, client.bottom);
        if (!mem)
        {
            EndPaint(hwnd, &ps);
            return 0;
        }

        bg = CreateSolidBrush(g_ui.bgWindow);
        FillRect(mem, &client, bg);
        DeleteObject(bg);

        SetBkMode(mem, TRANSPARENT);
        oldFont = (HFONT)SelectObject(mem, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(mem, g_ui.textPrimary);
        {
            RECT t = {16, 12, client.right - 16, 38};
            DrawTextA(mem,
                      UiTr("Visao geral do sistema", "System Overview", "Resumen del sistema"),
                      -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        cw = (client.right - 32 - gap * 2) / 3;
        if (cw < 100) cw = 100;

        for (i = 0; i < 6; i++)
        {
            RECT card = {
                16 + (i % 3) * (cw + gap),
                46 + (i / 3) * 88,
                16 + (i % 3) * (cw + gap) + cw,
                124 + (i / 3) * 88};
            int hov = (g_dashHoverCard == i);
            g_cardSubTxt[0] = 0;

            switch (i)
            {
            case 0:
                snprintf(value, sizeof(value), "%.1f%%", ultimoCpuPercent);
                if (ultimoCpuFreqMHz > 0.0)
                    snprintf(g_cardSubTxt, sizeof(g_cardSubTxt), "%.2f GHz", ultimoCpuFreqMHz / 1000.0);
                DrawDashboardCardLively(mem, card, "CPU", value,
                                        g_mainConfig.corGraficoCpu, historico.cpu,
                                        limiteCpuPercent, 100.0, hov);
                break;
            case 1:
                snprintf(value, sizeof(value), "%.0f%%", ultimoRamPercent);
                DrawDashboardCardLively(mem, card, UiTr("Memoria RAM", "Memory RAM", "Memoria RAM"), value,
                                        g_mainConfig.corGraficoRam, historico.ram,
                                        limiteRamPercent, 100.0, hov);
                break;
            case 2:
                snprintf(value, sizeof(value), "%.1f MB/s", (ultimoDiskRead + ultimoDiskWrite) / 1048576.0);
                snprintf(g_cardSubTxt, sizeof(g_cardSubTxt), "R %.1f  W %.1f",
                         ultimoDiskRead / 1048576.0, ultimoDiskWrite / 1048576.0);
                DrawDashboardCardLively(mem, card, UiTr("Disco I/O", "Disk I/O", "Disco E/S"), value,
                                        g_mainConfig.corGraficoDiscoRead, historico.diskRead,
                                        500.0 * 1048576.0, 0.0, hov);
                break;
            case 3:
                snprintf(value, sizeof(value), "%.1f MB/s", (ultimoNetDown + ultimoNetUp) / 1048576.0);
                snprintf(g_cardSubTxt, sizeof(g_cardSubTxt), "D %.1f  U %.1f",
                         ultimoNetDown / 1048576.0, ultimoNetUp / 1048576.0);
                DrawDashboardCardLively(mem, card, UiTr("Rede", "Network", "Red"), value,
                                        g_mainConfig.corGraficoNetDown, historico.netDown,
                                        100.0 * 1048576.0, 0.0, hov);
                break;
            case 4:
                snprintf(value, sizeof(value), "%.1f%%", ultimoGpuPercent);
                if (ultimaVramUsadaMB >= 0.0)
                {
                    char vt[40];
                    TextoVramCurto(vt, sizeof(vt));
                    snprintf(g_cardSubTxt, sizeof(g_cardSubTxt), "%s%s", g_vramIntegrada ? "Mem " : "VRAM ", vt);
                }
                DrawDashboardCardLively(mem, card, "GPU", value,
                                        g_mainConfig.corGraficoGpu, historico.gpu,
                                        100.0, 100.0, hov);
                break;
            default:
                snprintf(value, sizeof(value), "%.1f C", ObterTemperaturaMaxima());
                DrawDashboardCardLively(mem, card, UiTr("Temperatura", "Temperature", "Temperatura"), value,
                                        RGB(245, 158, 11), historico.temp,
                                        85.0, 100.0, hov);
                break;
            }
        }

        {
            RECT st = {16, 224, client.right - 16, 256};
            char txt[256];
            snprintf(txt, sizeof(txt),
                     UiTr("Processo lider: %.1f%% CPU   |   Amostras: %d   |   Clique num cartao para abrir o grafico detalhado",
                          "Top process: %.1f%% CPU   |   Samples: %d   |   Click a card to open the detailed chart",
                          "Proceso lider: %.1f%% CPU   |   Muestras: %d   |   Haz clic en una tarjeta para abrir el grafico"),
                     processoCpuAtual, historico.count);
            SelectObject(mem, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetTextColor(mem, alertaGlobalAtivo ? g_ui.alertText : g_ui.textMuted);
            DrawTextA(mem, txt, -1, &st, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }

        SelectObject(mem, oldFont);
        BitBlt(dc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

static void DrawAlertRegions(HDC hdc, RECT rc, const double *data,
                             int count, double maxY, double threshold)
{
    HBRUSH brush;
    int i;
    int yLimite;

    if (count <= 0 || maxY <= 0.0 || threshold <= 0.0 || threshold >= maxY)
        return;

    brush = CreateSolidBrush(g_ui.alertBg);
    if (!brush)
        return;

    yLimite = rc.bottom - (int)((threshold / maxY) * (rc.bottom - rc.top));
    if (yLimite < rc.top)
        yLimite = rc.top;
    if (yLimite > rc.bottom)
        yLimite = rc.bottom;

    for (i = 0; i < count; i++)
    {
        int idx = HistoricoIndex(i);
        double value = data[idx];
        int x1, x2;
        RECT zone;

        if (isnan(value) || value <= threshold)
            continue;

        x1 = rc.left + (count == 1 ? 0 : (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));
        x2 = (i == count - 1)
                 ? rc.right
                 : rc.left + (int)(((double)(i + 1) / (double)(count - 1)) *
                                   (rc.right - rc.left));

        if (x2 <= x1)
            x2 = x1 + 1;

        zone.left = x1;
        zone.right = x2;
        zone.top = rc.top;
        zone.bottom = yLimite;
        FillRect(hdc, &zone, brush);
    }

    DeleteObject(brush);
}

static void DrawLatencySeries(HDC hdc, RECT rc, int start, int count,
                              double maxY, COLORREF cor, int thickness)
{
    HPEN pen = CreatePen(PS_SOLID, thickness, cor);
    HPEN penLoss = CreatePen(PS_SOLID, 1, RGB(210, 60, 50));
    HPEN oldPen;
    BOOL havePoint = FALSE;
    int i;

    if (!pen || !penLoss || count <= 0 || maxY <= 0.0)
    {
        if (pen)
            DeleteObject(pen);
        if (penLoss)
            DeleteObject(penLoss);
        return;
    }

    oldPen = (HPEN)SelectObject(hdc, pen);
    for (i = 0; i < count; i++)
    {
        double v = historico.ping[HistoricoIndex(start + i)];
        int x = rc.left + (count == 1 ? 0 : (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));

        if (isnan(v))
        {
            havePoint = FALSE;
            continue;
        }
        if (v < 0.0) /* pacote perdido: marca vermelha vertical */
        {
            SelectObject(hdc, penLoss);
            MoveToEx(hdc, x, rc.bottom, NULL);
            LineTo(hdc, x, rc.top);
            SelectObject(hdc, pen);
            havePoint = FALSE;
            continue;
        }
        if (v > maxY)
            v = maxY;
        {
            int y = rc.bottom - (int)((v / maxY) * (rc.bottom - rc.top));
            if (!havePoint)
                MoveToEx(hdc, x, y, NULL);
            else
                LineTo(hdc, x, y);
            havePoint = TRUE;
        }
    }
    SelectObject(hdc, oldPen);
    DeleteObject(pen);
    DeleteObject(penLoss);
}

/* Painel por baixo do grafico de rede: latencia (esquerda) + Wi-Fi (direita). */
static void DesenharPainelLatenciaWifi(HDC hdc, RECT client, RECT upper,
                                       int viewStart, int viewCount)
{
    PingEstado p;
    WifiEstado w;
    RECT pr;
    HFONT oldFont;
    int top, usable, i;
    double maxY = 40.0;
    char txt[160];
    GraphViewState *vw = &g_graphViews[GRAPH_NET];

    SetRectEmpty(&g_pingTitleRect);
    if (client.bottom < PING_PAINEL_ALTURA_MIN || viewCount <= 0)
        return;

    PingWifiObter(&p, &w);

    top = upper.bottom + 52; /* deixa livre: rotulos de tempo + linha 'Janela: ...' do grafico de cima */
    usable = client.right - 20 - 58;
    pr.left = 58;
    pr.top = top + 46;
    pr.right = 58 + (usable * 58) / 100;
    pr.bottom = client.bottom - 40;
    if (pr.bottom - pr.top < 50 || pr.right - pr.left < 120)
        return;

    oldFont = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);

    /* escala do eixo Y (valores "redondos" divisiveis por 4 para a grelha) */
    for (i = 0; i < viewCount; i++)
    {
        double v = historico.ping[HistoricoIndex(viewStart + i)];
        if (!isnan(v) && v > maxY * 0.9)
            maxY = v / 0.9;
    }
    {
        static const double passos[] = {40, 100, 200, 400, 800, 1600};
        int k;
        double sel = passos[5];
        for (k = 0; k < 6; k++)
            if (maxY <= passos[k])
            {
                sel = passos[k];
                break;
            }
        maxY = sel;
    }

    /* titulo (clicavel: muda o alvo) */
    snprintf(txt, sizeof(txt), "Latencia (ping) -> %s   [clique para mudar de alvo]",
             p.ativo ? p.alvoNome : g_pingAlvoNome[g_pingAlvoIdx % PING_ALVOS]);
    SetTextColor(hdc, g_mainConfig.corTextoGrafico);
    TextOutA(hdc, pr.left, top, txt, (int)strlen(txt));
    SetRect(&g_pingTitleRect, pr.left, top - 2, pr.right, top + 18);

    if (p.ativo && !p.semGateway && !isnan(p.ultimoMs))
    {
        char ult[32];
        RECT st = {pr.left, top + 19, pr.right, top + 36};

        if (p.ultimoMs < 0.0)
            snprintf(ult, sizeof(ult), "perdido");
        else if (p.ultimoMs < 1.0)
            snprintf(ult, sizeof(ult), "<1 ms");
        else
            snprintf(ult, sizeof(ult), "%.0f ms", p.ultimoMs);
        snprintf(txt, sizeof(txt), "Atual %s | Min %.0f | Med %.1f | Max %.0f ms | Jitter %.1f | Perda %.1f%% (%lu/%lu)",
                 ult, p.minMs, p.mediaMs, p.maxMs, p.jitterMs, p.perdaJanela,
                 p.enviados - p.recebidos, p.enviados);
        SetTextColor(hdc, RGB(105, 110, 116));
        DrawTextA(hdc, txt, -1, &st, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    else if (p.ativo && p.semGateway)
    {
        SetTextColor(hdc, RGB(190, 55, 45));
        TextOutA(hdc, pr.left, top + 20, "Gateway nao encontrado - clique para escolher outro alvo", 56);
    }

    DrawGraphGrid(hdc, pr, maxY);
    DrawLatencySeries(hdc, pr, viewStart, viewCount, maxY, RGB(46, 160, 110),
                      g_mainConfig.espessuraLinhas);
    DrawTimeLabelsView(hdc, pr, viewStart, viewCount);

    /* cursor sincronizado com o grafico de cima */
    if (vw->isHovering && vw->hoverX >= upper.left && vw->hoverX <= upper.right)
    {
        double ratio = (double)(vw->hoverX - upper.left) / (double)(upper.right - upper.left);
        int x = pr.left + (int)(ratio * (pr.right - pr.left));
        int off = (int)(ratio * (viewCount - 1));
        double v = historico.ping[HistoricoIndex(viewStart + off)];
        HPEN cp = CreatePen(PS_DOT, 1, RGB(100, 100, 100));
        HPEN op = (HPEN)SelectObject(hdc, cp);

        MoveToEx(hdc, x, pr.top, NULL);
        LineTo(hdc, x, pr.bottom);
        SelectObject(hdc, op);
        DeleteObject(cp);

        if (isnan(v))
            snprintf(txt, sizeof(txt), "sem dados");
        else if (v < 0.0)
            snprintf(txt, sizeof(txt), "perdido");
        else
            snprintf(txt, sizeof(txt), "%.0f ms", v);
        SetTextColor(hdc, g_mainConfig.corTextoGrafico);
        TextOutA(hdc, x + 4 + 90 > pr.right ? x - 70 : x + 4, pr.top + 2, txt, (int)strlen(txt));
    }

    /* ---- Wi-Fi ---- */
    {
        int wl = pr.right + 28, wr = client.right - 20, y = top;

        if (wr - wl >= 150)
        {
            SetTextColor(hdc, g_mainConfig.corTextoGrafico);
            TextOutA(hdc, wl, y, "Wi-Fi", 5);
            y = top + 22;
            SetTextColor(hdc, RGB(105, 110, 116));

            if (!w.adaptador)
            {
                snprintf(txt, sizeof(txt), "Sem adaptador Wi-Fi (ou servico WLAN parado)");
                TextOutA(hdc, wl, y, txt, (int)strlen(txt));
            }
            else if (!w.ligado)
            {
                snprintf(txt, sizeof(txt), "Desligado");
                TextOutA(hdc, wl, y, txt, (int)strlen(txt));
                SetTextColor(hdc, RGB(130, 135, 140));
                TextOutA(hdc, wl, y + 18, w.adaptadorNome, (int)strlen(w.adaptadorNome));
            }
            else
            {
                RECT bar, bf, spark;
                COLORREF cb = w.qualidade >= 60 ? RGB(46, 160, 110)
                              : w.qualidade >= 35 ? RGB(215, 160, 40)
                                                  : RGB(210, 60, 50);

                SetTextColor(hdc, g_mainConfig.corTextoGrafico);
                snprintf(txt, sizeof(txt), "Rede: %s", w.ssid);
                TextOutA(hdc, wl, y, txt, (int)strlen(txt));
                SetTextColor(hdc, RGB(105, 110, 116));
                snprintf(txt, sizeof(txt), "Sinal: %d%% (~%.0f dBm)", w.qualidade, w.dbm);
                TextOutA(hdc, wl, y + 18, txt, (int)strlen(txt));

                bar.left = wl;
                bar.right = wr;
                bar.top = y + 38;
                bar.bottom = y + 46;
                bf = bar;
                bf.right = bar.left + ((bar.right - bar.left) * w.qualidade) / 100;
                UiDrawRoundedRect(hdc, bar, 4, g_mainConfig.corGrelhaGrafico, g_mainConfig.corGrelhaGrafico, 0);
                if (bf.right > bf.left + 2)
                    UiDrawRoundedRect(hdc, bf, 4, cb, cb, 0);

                snprintf(txt, sizeof(txt), "Velocidade: RX %lu / TX %lu Mbps",
                         (unsigned long)(w.rxKbps / 1000), (unsigned long)(w.txKbps / 1000));
                TextOutA(hdc, wl, y + 54, txt, (int)strlen(txt));
                snprintf(txt, sizeof(txt), "%s | %s", WifiPhyNome(w.phy), WifiAuthNome(w.auth));
                TextOutA(hdc, wl, y + 72, txt, (int)strlen(txt));

                spark.left = wl;
                spark.right = wr;
                spark.top = y + 112;
                spark.bottom = pr.bottom;
                if (spark.bottom - spark.top >= 24)
                {
                    HBRUSH fb = CreateSolidBrush(g_mainConfig.corEixoGrafico);

                    TextOutA(hdc, wl, y + 92, "Historico do sinal (%)", 22);
                    FrameRect(hdc, &spark, fb);
                    DeleteObject(fb);
                    DrawSeriesView(hdc, spark, historico.wifiSinal, viewStart, viewCount,
                                   100.0, cb, 1);
                }
            }
        }
    }

    SelectObject(hdc, oldFont);
}


/* Frequencia do CPU: escala independente no eixo direito (GHz). */
static double CpuFreqMaxView(int start, int count)
{
    double maxMHz = 1000.0;
    int i;
    for (i = 0; i < count; i++)
    {
        double v = historico.cpuFreqMHz[HistoricoIndex(start + i)];
        if (!isnan(v) && v > maxMHz)
            maxMHz = v;
    }
    return ceil((maxMHz * 1.10) / 500.0) * 500.0;
}

static void DrawCpuFreqSeries(HDC hdc, RECT rc, int start, int count,
                              double maxMHz, COLORREF color)
{
    HPEN pen, oldPen;
    int i;
    BOOL havePoint = FALSE;

    if (count <= 0 || maxMHz <= 0.0)
        return;

    pen = CreatePen(PS_SOLID, 2, color);
    if (!pen)
        return;
    oldPen = (HPEN)SelectObject(hdc, pen);

    for (i = 0; i < count; i++)
    {
        double value = historico.cpuFreqMHz[HistoricoIndex(start + i)];
        int x, y;
        if (isnan(value) || value <= 0.0)
        {
            havePoint = FALSE;
            continue;
        }
        if (value > maxMHz)
            value = maxMHz;
        x = rc.left + (count == 1 ? 0 :
            (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));
        y = rc.bottom - (int)((value / maxMHz) * (rc.bottom - rc.top));
        if (!havePoint)
            MoveToEx(hdc, x, y, NULL);
        else
            LineTo(hdc, x, y);
        havePoint = TRUE;
    }

    SelectObject(hdc, oldPen);
    DeleteObject(pen);

    /* Marcas do eixo secundario, em GHz. */
    for (i = 0; i <= 4; i++)
    {
        char label[24];
        double ghz = (maxMHz / 1000.0) * (1.0 - (double)i / 4.0);
        RECT lr = {rc.right + 4, rc.top + ((rc.bottom - rc.top) * i) / 4 - 8,
                   rc.right + 48, rc.top + ((rc.bottom - rc.top) * i) / 4 + 8};
        snprintf(label, sizeof(label), "%.1f", ghz);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, color);
        DrawTextA(hdc, label, -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
}

static void PaintGraph(HWND hwnd, HDC hdc, GraphType type)
{
    RECT client;
    RECT card;
    RECT graph;
    HBRUSH bg = CreateSolidBrush(g_ui.bgWindow);
    char currentText[128];
    const char *names[4];
    COLORREF colors[4];
    int n = 0;
    int i;
    int viewStart = 0;
    int viewCount = 0;

    ObterFaixaGrafico(type, &viewStart, &viewCount);

    GetClientRect(hwnd, &client);
    FillRect(hdc, &client, bg);
    DeleteObject(bg);

    /* Modern elevated rounded chart card container with Fluent shadow */
    card.left = 12;
    card.top = 10;
    card.right = client.right - 12;
    card.bottom = client.bottom - 12;
    if (card.right > card.left + 40 && card.bottom > card.top + 40)
        UiDrawElevatedCard(hdc, card, 12, g_mainConfig.corFundoGrafico, g_ui.border, 0);

    graph.left = 68;
    graph.top = 66;
    graph.right = client.right - 28;
    graph.bottom = client.bottom - 52;

    if (graph.right <= graph.left + 20 || graph.bottom <= graph.top + 20)
        return;

    currentText[0] = '\0';

    switch (type)
    {
    case GRAPH_CPU:
    {
        double freqMaxMHz = CpuFreqMaxView(viewStart, viewCount);
        names[0] = "Utilizacao (%)";
        names[1] = "Clock (GHz)";
        colors[0] = g_mainConfig.corGraficoCpu;
        colors[1] = RGB(245, 158, 11);
        n = 2;
        graph.right -= 46;

        if (ultimoCpuFreqMHz > 0.0)
            snprintf(currentText, sizeof(currentText),
                     "Uso: %.1f%%  |  Clock: %.2f GHz",
                     ultimoCpuPercent, ultimoCpuFreqMHz / 1000.0);
        else
            snprintf(currentText, sizeof(currentText),
                     "Uso: %.1f%%  |  Clock: N/D", ultimoCpuPercent);

        DrawGraphLegend(hdc, &client, "CPU — utilizacao e frequencia",
                        names, colors, n, currentText);
        DrawAlertRegionsView(hdc, graph, historico.cpu, viewStart, viewCount,
                             100.0, limiteCpuPercent);
        DrawSeriesAreaView(hdc, graph, historico.cpu, viewStart, viewCount,
                           100.0, colors[0]);
        DrawGraphGrid(hdc, graph, 100.0);
        DrawSeriesView(hdc, graph, historico.cpu, viewStart, viewCount,
                       100.0, colors[0], g_mainConfig.espessuraLinhas);
        DrawCpuFreqSeries(hdc, graph, viewStart, viewCount,
                          freqMaxMHz, colors[1]);

        if (numNucleosMonitorizados > 0 && client.bottom > 430)
        {
            int smallTop = graph.bottom + 46;
            int smallBottom = client.bottom - 20;
            int smallHeight = smallBottom - smallTop;

            if (smallHeight > 45)
            {
                int cols = 4;
                int rows = (numNucleosMonitorizados + cols - 1) / cols;
                int cw = (client.right - 92) / cols;
                int rh = smallHeight / rows;

                for (i = 0; i < numNucleosMonitorizados; i++)
                {
                    int col = i % cols;
                    int row = i / cols;
                    RECT sr;

                    sr.left = 68 + col * cw;
                    sr.top = smallTop + row * rh;
                    sr.right = sr.left + cw - 10;
                    sr.bottom = sr.top + rh - 10;

                    UiDrawRoundedRect(hdc, sr, 6, g_ui.bgCard, g_ui.border, 1);
                    DrawSeriesAreaView(hdc, sr, historico.core[i],
                                       viewStart, viewCount, 100.0,
                                       g_mainConfig.corGraficoCore);
                    DrawSeriesView(hdc, sr, historico.core[i],
                                   viewStart, viewCount, 100.0,
                                   g_mainConfig.corGraficoCore, 1);

                    {
                        char label[32];
                        HFONT oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                        snprintf(label, sizeof(label), "C%d", i);
                        SetTextColor(hdc, g_ui.textSecondary);
                        SetBkMode(hdc, TRANSPARENT);
                        TextOutA(hdc, sr.left + 6, sr.top + 3,
                                 label, (int)strlen(label));
                        SelectObject(hdc, oldF);
                    }
                }
            }
        }

        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        break;
    }

    case GRAPH_RAM:
    {
        names[0] = "RAM usada";
        colors[0] = g_mainConfig.corGraficoRam;
        n = 1;

        snprintf(currentText, sizeof(currentText),
                 "Atual: %.0f%%", ultimoRamPercent);

        DrawGraphLegend(hdc, &client, "Memoria RAM — historico temporal",
                        names, colors, n, currentText);
        DrawAlertRegionsView(hdc, graph, historico.ram, viewStart, viewCount,
                             100.0, limiteRamPercent);
        DrawSeriesAreaView(hdc, graph, historico.ram, viewStart, viewCount,
                           100.0, colors[0]);
        DrawGraphGrid(hdc, graph, 100.0);
        DrawSeriesView(hdc, graph, historico.ram, viewStart, viewCount,
                       100.0, colors[0], g_mainConfig.espessuraLinhas);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        break;
    }

    case GRAPH_TEMP:
    {
        names[0] = "Temperatura";
        colors[0] = RGB(245, 158, 11);
        n = 1;
        snprintf(currentText, sizeof(currentText),
                 "Atual: %.1f C", numZonasTemp > 0 ? historico.temp[historico.pos] : 0.0);
        DrawGraphLegend(hdc, &client, "Temperatura — historico temporal",
                        names, colors, n, currentText);
        DrawSeriesAreaView(hdc, graph, historico.temp, viewStart, viewCount,
                           100.0, colors[0]);
        DrawGraphGrid(hdc, graph, 100.0);
        DrawSeriesView(hdc, graph, historico.temp, viewStart, viewCount,
                       100.0, colors[0], g_mainConfig.espessuraLinhas);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        break;
    }

    case GRAPH_DISK:
    {
        double maxVal = 1024.0 * 1024.0;

        for (i = 0; i < HISTORICO_PONTOS; i++)
        {
            if (historico.diskRead[i] > maxVal)
                maxVal = historico.diskRead[i];
            if (historico.diskWrite[i] > maxVal)
                maxVal = historico.diskWrite[i];
        }

        names[0] = "Leitura";
        names[1] = "Escrita";
        colors[0] = g_mainConfig.corGraficoDiscoRead;
        colors[1] = g_mainConfig.corGraficoDiscoWrite;
        n = 2;

        snprintf(currentText, sizeof(currentText),
                 "R %.2f MB/s   W %.2f MB/s",
                 ultimoDiskRead / 1048576.0,
                 ultimoDiskWrite / 1048576.0);

        DrawGraphLegend(hdc, &client, "Disco — I/O",
                        names, colors, n, currentText);
        DrawSeriesAreaView(hdc, graph, historico.diskRead, viewStart, viewCount,
                           maxVal, colors[0]);
        DrawGraphGrid(hdc, graph, maxVal);
        DrawSeriesView(hdc, graph, historico.diskRead, viewStart, viewCount,
                       maxVal, colors[0], g_mainConfig.espessuraLinhas);
        DrawSeriesView(hdc, graph, historico.diskWrite, viewStart, viewCount,
                       maxVal, colors[1], g_mainConfig.espessuraLinhas);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        break;
    }

    case GRAPH_NET:
    {
        double maxVal = 1024.0 * 1024.0;

        /* espaco para o painel de latencia + Wi-Fi por baixo */
        if (client.bottom >= PING_PAINEL_ALTURA_MIN)
            graph.bottom = graph.top + ((graph.bottom - graph.top) * 42) / 100;

        for (i = 0; i < HISTORICO_PONTOS; i++)
        {
            if (historico.netDown[i] > maxVal)
                maxVal = historico.netDown[i];
            if (historico.netUp[i] > maxVal)
                maxVal = historico.netUp[i];
        }

        names[0] = "Download";
        names[1] = "Upload";
        colors[0] = g_mainConfig.corGraficoNetDown;
        colors[1] = g_mainConfig.corGraficoNetUp;
        n = 2;

        snprintf(currentText, sizeof(currentText),
                 "D %.2f MB/s   U %.2f MB/s",
                 ultimoNetDown / 1048576.0,
                 ultimoNetUp / 1048576.0);

        DrawGraphLegend(hdc, &client, "Trafego de rede",
                        names, colors, n, currentText);
        DrawSeriesAreaView(hdc, graph, historico.netDown, viewStart, viewCount,
                           maxVal, colors[0]);
        DrawGraphGrid(hdc, graph, maxVal);
        DrawSeriesView(hdc, graph, historico.netDown, viewStart, viewCount,
                       maxVal, colors[0], g_mainConfig.espessuraLinhas);
        DrawSeriesView(hdc, graph, historico.netUp, viewStart, viewCount,
                       maxVal, colors[1], g_mainConfig.espessuraLinhas);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        DesenharPainelLatenciaWifi(hdc, client, graph, viewStart, viewCount);
        break;
    }

    case GRAPH_GPU:
    {
        /* 4 series: 3D, Copy, Encode, Decode — igual ao Gestor de Tarefas */
        names[0] = "3D";
        names[1] = "Copy";
        names[2] = "Encode";
        names[3] = "Decode";
        colors[0] = g_mainConfig.corGraficoGpu;
        colors[1] = RGB(56, 189, 248);
        colors[2] = RGB(52, 211, 153);
        colors[3] = RGB(251, 191, 36);
        n = 4;
        snprintf(currentText, sizeof(currentText),
                 "3D:%.1f%%  Cp:%.1f%%  En:%.1f%%  De:%.1f%%",
                 ultimoGpuPercent, ultimoGpuCopy,
                 ultimoGpuEncode, ultimoGpuDecode);
        DrawGraphLegend(hdc, &client, "GPU — utilizacao por engine", names, colors, n, currentText);
        DrawSeriesAreaView(hdc, graph, historico.gpu, viewStart, viewCount,
                           100.0, colors[0]);
        DrawGraphGrid(hdc, graph, 100.0);
        DrawSeriesView(hdc, graph, historico.gpu, viewStart, viewCount,
                       100.0, colors[0], g_mainConfig.espessuraLinhas);
        DrawSeriesView(hdc, graph, historico.gpuCopy, viewStart, viewCount,
                       100.0, colors[1], g_mainConfig.espessuraLinhas);
        DrawSeriesView(hdc, graph, historico.gpuEncode, viewStart, viewCount,
                       100.0, colors[2], g_mainConfig.espessuraLinhas);
        DrawSeriesView(hdc, graph, historico.gpuDecode, viewStart, viewCount,
                       100.0, colors[3], g_mainConfig.espessuraLinhas);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        break;
    }

    case GRAPH_PROCESS:
    {
        double maxCpu = 100.0;

        for (i = 0; i < HISTORICO_PONTOS; i++)
        {
            if (processoCpuTop[i] > maxCpu)
                maxCpu = processoCpuTop[i];
        }

        names[0] = "Processo #1 CPU";
        colors[0] = g_mainConfig.corGraficoProcesso;
        n = 1;

        snprintf(currentText, sizeof(currentText),
                 "Pico atual: %.1f%% CPU",
                 processoCpuTop[historico.pos]);

        DrawGraphLegend(hdc, &client, "Processo com maior uso de CPU",
                        names, colors, n, currentText);
        DrawSeriesAreaView(hdc, graph, processoCpuTop, viewStart, viewCount,
                           maxCpu, colors[0]);
        DrawGraphGrid(hdc, graph, maxCpu);
        DrawSeriesView(hdc, graph, processoCpuTop, viewStart, viewCount,
                       maxCpu, colors[0], g_mainConfig.espessuraLinhas);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);

        if (client.bottom > 360)
        {
            RECT info = {
                70, graph.bottom + 34,
                client.right - 30, client.bottom - 14};
            char line[256];
            HFONT oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));

            snprintf(line, sizeof(line),
                     "RAM do processo lider neste instante: %.0f MB",
                     processoRamTop[historico.pos]);

            SetTextColor(hdc, g_ui.textSecondary);
            SetBkMode(hdc, TRANSPARENT);
            DrawTextA(hdc, line, -1, &info,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, oldF);
        }
        break;
    }
    }

    if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
    {
        DrawGraphViewportInfo(hdc, client, graph, type, viewStart, viewCount);

        GraphViewState *view = &g_graphViews[type];
        if (view->isHovering && view->hoverX >= graph.left && view->hoverX <= graph.right && viewCount > 0)
        {
            HPEN crossPen = CreatePen(PS_DOT, 1, g_ui.borderHover);
            HPEN oldPen = (HPEN)SelectObject(hdc, crossPen);

            MoveToEx(hdc, view->hoverX, graph.top, NULL);
            LineTo(hdc, view->hoverX, graph.bottom);
            SelectObject(hdc, oldPen);
            DeleteObject(crossPen);

            double ratio = (double)(view->hoverX - graph.left) / (graph.right - graph.left);
            if (ratio < 0)
                ratio = 0;
            if (ratio > 1)
                ratio = 1;

            int sampleOffset = (int)(ratio * (viewCount - 1));
            int idx = HistoricoIndex(viewStart + sampleOffset);

            char tip[128];
            SYSTEMTIME st = historico.timestamp[idx];
            double val = 0.0;
            double maxScale = 100.0;
            COLORREF dotColor = g_ui.accent;

            switch (type)
            {
            case GRAPH_CPU:
                val = historico.cpu[idx];
                dotColor = g_mainConfig.corGraficoCpu;
                if (!isnan(historico.cpuFreqMHz[idx]) && historico.cpuFreqMHz[idx] > 0.0)
                    snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  %.1f%%  |  %.2f GHz",
                             st.wHour, st.wMinute, st.wSecond, val, historico.cpuFreqMHz[idx] / 1000.0);
                else
                    snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  CPU %.1f%%",
                             st.wHour, st.wMinute, st.wSecond, val);
                break;
            case GRAPH_RAM:
                val = historico.ram[idx];
                dotColor = g_mainConfig.corGraficoRam;
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  RAM %.1f%%",
                         st.wHour, st.wMinute, st.wSecond, val);
                break;
            case GRAPH_TEMP:
                val = historico.temp[idx];
                dotColor = RGB(245, 158, 11);
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  %.1f C",
                         st.wHour, st.wMinute, st.wSecond, val);
                break;
            case GRAPH_DISK:
                val = historico.diskRead[idx];
                dotColor = g_mainConfig.corGraficoDiscoRead;
                maxScale = 0.0;
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  R %.1f  W %.1f MB/s",
                         st.wHour, st.wMinute, st.wSecond,
                         historico.diskRead[idx] / 1048576.0,
                         historico.diskWrite[idx] / 1048576.0);
                break;
            case GRAPH_NET:
                val = historico.netDown[idx];
                dotColor = g_mainConfig.corGraficoNetDown;
                maxScale = 0.0;
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  D %.1f  U %.1f MB/s",
                         st.wHour, st.wMinute, st.wSecond,
                         historico.netDown[idx] / 1048576.0,
                         historico.netUp[idx] / 1048576.0);
                break;
            case GRAPH_GPU:
                val = historico.gpu[idx];
                dotColor = g_mainConfig.corGraficoGpu;
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  3D %.0f%%  Cp %.0f%%  En %.0f%%",
                         st.wHour, st.wMinute, st.wSecond,
                         historico.gpu[idx], historico.gpuCopy[idx], historico.gpuEncode[idx]);
                break;
            case GRAPH_PROCESS:
                val = processoCpuTop[idx];
                dotColor = g_mainConfig.corGraficoProcesso;
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  Top %.1f%%",
                         st.wHour, st.wMinute, st.wSecond, val);
                break;
            }

            /* Glowing point marker on the curve for % / temp charts */
            if (maxScale > 0.0 && !isnan(val))
            {
                double clamped = val < 0.0 ? 0.0 : (val > maxScale ? maxScale : val);
                int py = graph.bottom - (int)((clamped / maxScale) * (graph.bottom - graph.top));
                HBRUSH ringBr = CreateSolidBrush(UiBlendColor(dotColor, g_mainConfig.corFundoGrafico, 90));
                HBRUSH dotBr = CreateSolidBrush(dotColor);
                HPEN ringPen = CreatePen(PS_SOLID, 1, dotColor);
                HBRUSH ob = (HBRUSH)SelectObject(hdc, ringBr);
                HPEN op = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
                Ellipse(hdc, view->hoverX - 7, py - 7, view->hoverX + 7, py + 7);
                SelectObject(hdc, dotBr);
                SelectObject(hdc, ringPen);
                Ellipse(hdc, view->hoverX - 4, py - 4, view->hoverX + 4, py + 4);
                SelectObject(hdc, ob);
                SelectObject(hdc, op);
                DeleteObject(ringBr);
                DeleteObject(dotBr);
                DeleteObject(ringPen);
            }

            RECT tipRect = {view->hoverX + 12, graph.top + 10, view->hoverX + 260, graph.top + 38};
            if (tipRect.right > client.right - 16)
            {
                tipRect.left = view->hoverX - 260;
                tipRect.right = view->hoverX - 12;
            }
            UiDrawElevatedCard(hdc, tipRect, 8, g_ui.tooltipBg, g_ui.tooltipBorder, 1);
            {
                HFONT oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, g_ui.tooltipText);
                DrawTextA(hdc, tip, -1, &tipRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(hdc, oldF);
            }
        }
    }
}

LRESULT CALLBACK GraphProc(HWND hwnd, UINT msg,
                           WPARAM wParam, LPARAM lParam)
{
    GraphType type = (GraphType)(GetWindowLongPtr(hwnd, GWLP_USERDATA) - 1);

    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC mem;
        GetClientRect(hwnd, &rc);
        mem = UiBackBufferBegin(&g_uiGraphBB, hdc, rc.right, rc.bottom);
        if (mem)
        {
            PaintGraph(hwnd, mem, type);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        }
        else
        {
            PaintGraph(hwnd, hdc, type);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
        if (type == GRAPH_NET && !IsRectEmpty(&g_pingTitleRect))
        {
            POINT cp = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_pingTitleRect, cp))
            {
                PingCiclarAlvo();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        {
            GraphViewState *view = &g_graphViews[type];
            view->dragging = 1;
            view->dragX = GET_X_LPARAM(lParam);
            view->dragStartEnd = view->endOffset;
            SetCapture(hwnd);
        }
        return 0;

    case WM_MOUSEMOVE:
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        {
            GraphViewState *view = &g_graphViews[type];
            if (view->dragging && historico.count > 0)
            {
                RECT client;
                int x = GET_X_LPARAM(lParam);
                int visible = view->visible;
                int width;
                int deltaSamples;
                int maxEnd;
                GetClientRect(hwnd, &client);
                width = client.right - 78;
                if (visible < 2)
                    visible = 2;
                if (width < 1)
                    width = 1;
                deltaSamples = (int)(((long long)(view->dragX - x) * (visible - 1)) / width);
                view->endOffset = view->dragStartEnd + deltaSamples;
                maxEnd = historico.count - visible;
                if (maxEnd < 0)
                    maxEnd = 0;
                if (view->endOffset < 0)
                    view->endOffset = 0;
                if (view->endOffset > maxEnd)
                    view->endOffset = maxEnd;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            else if (historico.count > 0)
            {
                static ULONGLONG lastHoverTick = 0;
                int newX = GET_X_LPARAM(lParam);
                int wasHovering = view->isHovering;
                ULONGLONG now = GetTickCount64();

                if (!wasHovering)
                {
                    TRACKMOUSEEVENT tme;
                    view->isHovering = 1;
                    tme.cbSize = sizeof(TRACKMOUSEEVENT);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = hwnd;
                    tme.dwHoverTime = 0;
                    TrackMouseEvent(&tme);
                }

                if (!wasHovering ||
                    (abs(newX - view->hoverX) >= 2 && (now - lastHoverTick) >= 16))
                {
                    view->hoverX = newX;
                    lastHoverTick = now;
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
        }
        return 0;

    case WM_MOUSELEAVE:
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        {
            g_graphViews[type].isHovering = 0;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

        /* Mantenha o resto que lá estava para WM_LBUTTONUP, WM_LBUTTONDBLCLK, etc. */

    case WM_LBUTTONUP:
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS &&
            g_graphViews[type].dragging)
        {
            g_graphViews[type].dragging = 0;
            ReleaseCapture();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_LBUTTONDBLCLK:
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        {
            ResetGraphView(type);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        {
            RECT client;
            POINT pt;
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            GetClientRect(hwnd, &client);
            pt.x = GET_X_LPARAM(lParam);
            pt.y = GET_Y_LPARAM(lParam);
            ScreenToClient(hwnd, &pt);
            ZoomGraph(type, delta > 0 ? 1 : -1,
                      pt.x, client.right);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_RBUTTONUP:
    {
        HMENU menu = CreatePopupMenu();
        POINT pt;
        if (!menu)
            return 0;
        AppendMenuA(menu, MF_STRING, 1, "Guardar grafico como PNG");
        AppendMenuA(menu, MF_STRING, 2, "Voltar a agora");
        GetCursorPos(&pt);
        {
            UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                      pt.x, pt.y, 0, hwnd, NULL);
            if (cmd == 1)
                ExportarGraficoPNG(hwnd);
            else if (cmd == 2)
            {
                ResetGraphView(type);
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        DestroyMenu(menu);
        return 0;
    }
    }

    return DefWindowProc(hwnd, msg, wParam, lParam);
}

static HWND CriarGrafico(HWND parent, GraphType type)
{
    HWND hwnd = CreateWindowExA(
        0,
        "HardwareMonitorGraph",
        "",
        WS_CHILD | WS_VISIBLE,
        0, 0, 100, 100,
        parent,
        NULL,
        GetModuleHandle(NULL),
        NULL);

    if (hwnd)
        SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)type + 1);

    return hwnd;
}

static ProcessoSerieHistorico *EncontrarSerieProcesso(DWORD pid, int criar)
{
    int i;
    ProcessoSerieHistorico *slot = NULL;

    for (i = 0; i < g_processSeriesCount; i++)
    {
        if (g_processSeries[i].emUso && g_processSeries[i].pid == pid)
            return &g_processSeries[i];
    }

    if (!criar)
        return NULL;

    if (g_processSeriesCount < MAX_PROCESS_SERIES)
    {
        slot = &g_processSeries[g_processSeriesCount++];
        ZeroMemory(slot, sizeof(*slot));
        slot->pid = pid;
        slot->emUso = 1;
    }
    else
    {
        int oldest = 0;
        ULONGLONG tickOldest = ~0ULL;
        for (i = 0; i < MAX_PROCESS_SERIES; i++)
        {
            if (g_processSeries[i].ultimoVisto < tickOldest)
            {
                tickOldest = g_processSeries[i].ultimoVisto;
                oldest = i;
            }
        }
        slot = &g_processSeries[oldest];
        ZeroMemory(slot, sizeof(*slot));
        slot->pid = pid;
        slot->emUso = 1;
    }

    slot->pos = 0;
    slot->count = 0;
    for (i = 0; i < PROCESS_HISTORICO_PONTOS; i++)
    {
        slot->cpu[i] = NAN;
        slot->ram[i] = NAN;
    }
    return slot;
}

static void AtualizarHistoricoProcessos(void)
{
    int i;
    ULONGLONG agora = GetTickCount64();

    g_processHistoryPos = (g_processHistoryPos + 1) % PROCESS_HISTORICO_PONTOS;
    if (g_processHistoryCount < PROCESS_HISTORICO_PONTOS)
        g_processHistoryCount++;

    for (i = 0; i < g_processSeriesCount; i++)
    {
        if (g_processSeries[i].emUso)
        {
            g_processSeries[i].cpu[g_processHistoryPos] = NAN;
            g_processSeries[i].ram[g_processHistoryPos] = NAN;
        }
    }

    for (i = 0; i < totalListaProcessos; i++)
    {
        ProcessoSerieHistorico *serie = EncontrarSerieProcesso(listaProcessos[i].pid, 1);
        if (serie)
        {
            serie->cpu[g_processHistoryPos] = listaProcessos[i].cpuPercent;
            serie->ram[g_processHistoryPos] = (double)listaProcessos[i].memUsageMB;
            strncpy_s(serie->exeFile, sizeof(serie->exeFile),
                      listaProcessos[i].exeFile, _TRUNCATE);
            serie->ultimoVisto = agora;
            serie->pos = g_processHistoryPos;
            serie->count = g_processHistoryCount;
        }
    }
}

static void DrawSeriesProcessView(HDC hdc, RECT rc, const double *data,
                                  int count, int pos, double maxY,
                                  COLORREF color)
{
    HPEN pen;
    HPEN oldPen;
    int i;
    BOOL havePoint = FALSE;

    if (count <= 0 || maxY <= 0.0)
        return;

    pen = CreatePen(PS_SOLID, 2, color);
    if (!pen)
        return;
    oldPen = (HPEN)SelectObject(hdc, pen);

    for (i = 0; i < count; i++)
    {
        int idx = pos - (count - 1) + i;
        double value;
        int x, y;
        while (idx < 0)
            idx += PROCESS_HISTORICO_PONTOS;
        while (idx >= PROCESS_HISTORICO_PONTOS)
            idx -= PROCESS_HISTORICO_PONTOS;

        value = data[idx];
        if (isnan(value))
        {
            havePoint = FALSE;
            continue;
        }
        if (value < 0.0)
            value = 0.0;
        if (value > maxY)
            value = maxY;
        x = rc.left + (count == 1 ? 0 : (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));
        y = rc.bottom - (int)((value / maxY) * (rc.bottom - rc.top));
        if (!havePoint)
            MoveToEx(hdc, x, y, NULL);
        else
            LineTo(hdc, x, y);
        havePoint = TRUE;
    }

    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

static void DrawProcessTimeLabels(HDC hdc, RECT rc, int count)
{
    int i;
    if (count <= 0)
        return;
    for (i = 0; i < 5; i++)
    {
        int x = rc.left + ((rc.right - rc.left) * i) / 4;
        char text[32];
        int secondsAgo = (int)(((long long)(count - 1) * (4 - i) * intervaloAtualizacaoMs) / 4000);
        if (i == 4)
            strcpy_s(text, sizeof(text), "agora");
        else
            snprintf(text, sizeof(text), "-%ds", secondsAgo);
        {
            RECT tr = {x - 35, rc.bottom + 6, x + 35, rc.bottom + 24};
            SetTextColor(hdc, RGB(115, 120, 126));
            DrawTextA(hdc, text, -1, &tr, DT_CENTER | DT_SINGLELINE);
        }
    }
}

static void DesenharGraficoProcessoDetalhe(HDC hdc, RECT rc,
                                           const char *titulo,
                                           const double *data, int count,
                                           int pos, double maxY, COLORREF cor)
{
    const char *names[1] = {"Processo"};
    COLORREF colors[1] = {cor};
    DrawGraphLegend(hdc, &rc, titulo, names, colors, 1, NULL);
    DrawGraphGrid(hdc, rc, maxY);
    DrawSeriesProcessView(hdc, rc, data, count, pos, maxY, cor);
    DrawProcessTimeLabels(hdc, rc, count);
}

static LRESULT CALLBACK ProcessDetailProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    (void)wParam;
    (void)lParam;

    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT client;
        HDC dc;
        HBITMAP bmp, oldBmp;
        HBRUSH bg;
        ProcessoSerieHistorico *serie;
        char titulo[256];
        int mid;
        double maxCpu = 100.0;
        double maxRam = 256.0;
        int i;

        GetClientRect(hwnd, &client);
        dc = CreateCompatibleDC(paint);
        bmp = CreateCompatibleBitmap(paint, client.right, client.bottom);
        if (!dc || !bmp)
        {
            if (dc)
                DeleteDC(dc);
            if (bmp)
                DeleteObject(bmp);
            EndPaint(hwnd, &ps);
            return 0;
        }

        oldBmp = (HBITMAP)SelectObject(dc, bmp);
        bg = CreateSolidBrush(g_mainConfig.corFundoGrafico);
        FillRect(dc, &client, bg);
        DeleteObject(bg);

        serie = EncontrarSerieProcesso(g_processDetailPid, 0);
        if (serie)
        {
            for (i = 0; i < PROCESS_HISTORICO_PONTOS; i++)
            {
                if (!isnan(serie->cpu[i]) && serie->cpu[i] > maxCpu)
                    maxCpu = serie->cpu[i];
                if (!isnan(serie->ram[i]) && serie->ram[i] > maxRam)
                    maxRam = serie->ram[i];
            }
        }

        snprintf(titulo, sizeof(titulo), "Detalhe do processo  %s  (PID %u)",
                 g_processDetailName[0] ? g_processDetailName : "desconhecido",
                 g_processDetailPid);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, g_mainConfig.corTextoGrafico);
        {
            RECT tr = {16, 8, client.right - 16, 34};
            HFONT oldFont = (HFONT)SelectObject(dc,
                                                GetStockObject(DEFAULT_GUI_FONT));
            DrawTextA(dc, titulo, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, oldFont);
        }

        mid = (client.bottom - 70) / 2 + 42;
        if (mid < 180)
            mid = 180;
        {
            RECT rCpu = {58, 45, client.right - 20, mid - 12};
            RECT rRam = {58, mid + 12, client.right - 20, client.bottom - 42};
            char cpuCur[64], ramCur[64];

            if (serie)
            {
                double c = serie->cpu[serie->pos];
                double r = serie->ram[serie->pos];
                snprintf(cpuCur, sizeof(cpuCur), "Atual: %s",
                         isnan(c) ? "N/A" : "-");
                if (!isnan(c))
                    snprintf(cpuCur, sizeof(cpuCur), "Atual: %.1f%%", c);
                snprintf(ramCur, sizeof(ramCur), "Atual: %s",
                         isnan(r) ? "N/A" : "-");
                if (!isnan(r))
                    snprintf(ramCur, sizeof(ramCur), "Atual: %.0f MB", r);
            }
            else
            {
                strcpy_s(cpuCur, sizeof(cpuCur), "Sem historico");
                strcpy_s(ramCur, sizeof(ramCur), "Sem historico");
            }

            if (serie)
            {
                DesenharGraficoProcessoDetalhe(dc, rCpu, "CPU do processo",
                                               serie->cpu, serie->count, serie->pos,
                                               maxCpu, g_mainConfig.corGraficoProcesso);
                DesenharGraficoProcessoDetalhe(dc, rRam, "RAM do processo",
                                               serie->ram, serie->count, serie->pos,
                                               maxRam, g_mainConfig.corGraficoRam);
            }
            else
            {
                SetTextColor(dc, RGB(100, 105, 110));
                DrawTextA(dc, "Ainda nao existe historico para este PID.", -1,
                          &rCpu, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }

            {
                RECT inf = {16, client.bottom - 28, client.right - 16, client.bottom - 8};
                char info[160];
                snprintf(info, sizeof(info), "%s    |    %s    |    Historico: %d pontos",
                         cpuCur, ramCur, serie ? serie->count : 0);
                SetTextColor(dc, g_mainConfig.corTextoGrafico);
                DrawTextA(dc, info, -1, &inf, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }
        }

        BitBlt(paint, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_GETMINMAXINFO:
    {
        MINMAXINFO *mmi = (MINMAXINFO *)lParam;
        mmi->ptMinTrackSize.x = 820;
        mmi->ptMinTrackSize.y = 540;
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        hProcessDetail = NULL;
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

static void AbrirDetalheProcesso(DWORD pid, const char *nome)
{
    WNDCLASSA wc;

    g_processDetailPid = pid;
    strncpy_s(g_processDetailName, sizeof(g_processDetailName),
              nome ? nome : "", _TRUNCATE);

    if (hProcessDetail && IsWindow(hProcessDetail))
    {
        char titulo[256];
        snprintf(titulo, sizeof(titulo), "WinMon — %s (PID %u)",
                 g_processDetailName[0] ? g_processDetailName : "Processo", pid);
        SetWindowTextA(hProcessDetail, titulo);
        ShowWindow(hProcessDetail, SW_SHOWNOACTIVATE);
        SetForegroundWindow(hProcessDetail);
        InvalidateRect(hProcessDetail, NULL, FALSE);
        return;
    }

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = ProcessDetailProc;
    wc.hInstance = GetModuleHandle(NULL);
    wc.lpszClassName = "WinMonProcessDetailClass";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA(&wc);

    {
        char titulo[256];
        snprintf(titulo, sizeof(titulo), "WinMon — %s (PID %u)",
                 g_processDetailName[0] ? g_processDetailName : "Processo", pid);
        hProcessDetail = CreateWindowExA(
            WS_EX_TOOLWINDOW,
            wc.lpszClassName, titulo,
            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
            CW_USEDEFAULT, CW_USEDEFAULT, 760, 540,
            hMainWindow, NULL, GetModuleHandle(NULL), NULL);
    }

    if (hProcessDetail)
    {
        UiApplyWindowFrame(hProcessDetail);
        ShowWindow(hProcessDetail, SW_SHOW);
        UpdateWindow(hProcessDetail);
    }
}

