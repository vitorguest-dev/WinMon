#include "../winmon.h"


typedef enum GraphUnitKind
{
    UNIT_PERCENT = 0,
    UNIT_TEMP_C,
    UNIT_BYTES_SEC,
    UNIT_MS,
    UNIT_MB,
    UNIT_PLAIN
} GraphUnitKind;

static UiBackBuffer g_uiProcDetailBB = {0};
static int g_pingTargetHover = 0;
static RECT g_diskRefreshRect = {0};
static int g_diskRefreshHover = 0;

/* Interactive chart state: legend series toggle, time-window presets & Pro analytics */
static unsigned int g_graphHiddenMask[7] = {0};
static RECT g_legendChipRects[7][4];
static int g_legendChipCount[7] = {0};
static int g_legendHoverType = -1;
static int g_legendHoverIdx = -1;

#define GRAPH_PRESET_COUNT 4
static const int g_presetSeconds[GRAPH_PRESET_COUNT] = {30, 60, 300, 0}; /* 0 = Max */
static const char *g_presetLabels[GRAPH_PRESET_COUNT] = {"30s", "1m", "5m", "Max"};
static RECT g_presetRects[7][GRAPH_PRESET_COUNT];
static int g_presetHoverType = -1;
static int g_presetHoverIdx = -1;

/* Pro Analytics toggles per chart: MA (Moving Avg), P95 (+Peak), Smooth curves, Freeze */
#define GRAPH_TOOL_COUNT 4
#define GRAPH_TOOL_MA     0
#define GRAPH_TOOL_P95    1
#define GRAPH_TOOL_SMOOTH 2
#define GRAPH_TOOL_FREEZE 3
static const char *g_toolLabels[GRAPH_TOOL_COUNT] = {"MA", "P95", "Smooth", "Freeze"};
static unsigned int g_graphToolMask[7] = {
    (1u << GRAPH_TOOL_P95) | (1u << GRAPH_TOOL_SMOOTH),
    (1u << GRAPH_TOOL_P95) | (1u << GRAPH_TOOL_SMOOTH),
    (1u << GRAPH_TOOL_P95) | (1u << GRAPH_TOOL_SMOOTH),
    (1u << GRAPH_TOOL_P95) | (1u << GRAPH_TOOL_SMOOTH),
    (1u << GRAPH_TOOL_P95) | (1u << GRAPH_TOOL_SMOOTH),
    (1u << GRAPH_TOOL_P95) | (1u << GRAPH_TOOL_SMOOTH),
    (1u << GRAPH_TOOL_P95) | (1u << GRAPH_TOOL_SMOOTH)
};
static RECT g_toolRects[7][GRAPH_TOOL_COUNT];
static int g_toolHoverType = -1;
static int g_toolHoverIdx = -1;
static int g_frozenStart[7] = {0};
static int g_frozenCount[7] = {0};

/* Shift+Drag range measurement state */
typedef struct
{
    int active;
    int dragging;
    int x1;
    int x2;
} GraphMeasureState;
static GraphMeasureState g_graphMeasure[7] = {{0}};

/* Clickable Health badge rect on Overview Dashboard */
static RECT g_dashHealthRect = {0};
static int g_dashHealthHover = 0;

static int GraphToolEnabled(GraphType type, int toolIdx)
{
    if (type < GRAPH_CPU || type > GRAPH_PROCESS || toolIdx < 0 || toolIdx >= GRAPH_TOOL_COUNT)
        return 0;
    return (g_graphToolMask[type] & (1u << toolIdx)) != 0;
}

static void GraphToggleTool(GraphType type, int toolIdx)
{
    if (type < GRAPH_CPU || type > GRAPH_PROCESS || toolIdx < 0 || toolIdx >= GRAPH_TOOL_COUNT)
        return;
    if (toolIdx == GRAPH_TOOL_FREEZE && !GraphToolEnabled(type, GRAPH_TOOL_FREEZE))
    {
        ObterFaixaGrafico(type, &g_frozenStart[type], &g_frozenCount[type]);
    }
    g_graphToolMask[type] ^= (1u << toolIdx);
}

static int GraphCmpDouble(const void *a, const void *b)
{
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

static void GraphComputeStatsEx(const double *data, int start, int count,
                                double *outMin, double *outAvg, double *outP95,
                                double *outMax, int *outPeakOffset, int *outValid)
{
    static double sorted[HISTORICO_PONTOS];
    double mn = 0.0, mx = 0.0, sum = 0.0;
    int valid = 0, peakOff = -1, i;

    for (i = 0; i < count && i < HISTORICO_PONTOS; i++)
    {
        double v = data[HistoricoIndex(start + i)];
        if (isnan(v) || v < 0.0)
            continue;
        if (valid == 0)
        {
            mn = mx = v;
            peakOff = i;
        }
        else
        {
            if (v < mn) mn = v;
            if (v > mx) { mx = v; peakOff = i; }
        }
        sorted[valid++] = v;
        sum += v;
    }

    if (outMin) *outMin = mn;
    if (outAvg) *outAvg = valid > 0 ? (sum / (double)valid) : 0.0;
    if (outMax) *outMax = mx;
    if (outPeakOffset) *outPeakOffset = peakOff;
    if (outValid) *outValid = valid;
    if (outP95)
    {
        if (valid > 0)
        {
            int pIdx;
            qsort(sorted, (size_t)valid, sizeof(double), GraphCmpDouble);
            pIdx = (int)ceil(0.95 * (double)valid) - 1;
            if (pIdx < 0) pIdx = 0;
            if (pIdx >= valid) pIdx = valid - 1;
            *outP95 = sorted[pIdx];
        }
        else
            *outP95 = 0.0;
    }
}

static void GraphExportVisibleCSV(HWND hwnd, GraphType type)
{
    int start = 0, count = 0, i;
    SYSTEMTIME st;
    char fname[96], path[MAX_PATH], msg[MAX_PATH + 80];
    FILE *f = NULL;
    static const char *kNames[7] = {"cpu", "ram", "temp", "disk", "net", "gpu", "proc"};
    const char *tag = (type >= GRAPH_CPU && type <= GRAPH_PROCESS) ? kNames[type] : "chart";

    ObterFaixaGrafico(type, &start, &count);
    if (count <= 0) return;

    GetLocalTime(&st);
    snprintf(fname, sizeof(fname), "winmon_%s_%04u%02u%02u_%02u%02u%02u.csv",
             tag, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CaminhoDados(fname, path, sizeof(path));
    if (fopen_s(&f, path, "w") != 0 || !f)
    {
        MessageBoxA(hwnd, "Could not export chart CSV.", "WinMon", MB_OK | MB_ICONERROR);
        return;
    }

    switch (type)
    {
    case GRAPH_CPU:
        fprintf(f, "time,cpu_pct,freq_mhz,top_process\n");
        for (i = 0; i < count; i++) {
            int idx = HistoricoIndex(start + i);
            SYSTEMTIME *t = &historico.timestamp[idx];
            fprintf(f, "%02u:%02u:%02u,%.2f,%.0f,\"%s\"\n", t->wHour, t->wMinute, t->wSecond,
                    historico.cpu[idx], isnan(historico.cpuFreqMHz[idx]) ? 0.0 : historico.cpuFreqMHz[idx],
                    historico.topCpuName[idx]);
        }
        break;
    case GRAPH_RAM:
        fprintf(f, "time,ram_pct,top_ram_process,top_ram_mb\n");
        for (i = 0; i < count; i++) {
            int idx = HistoricoIndex(start + i);
            SYSTEMTIME *t = &historico.timestamp[idx];
            fprintf(f, "%02u:%02u:%02u,%.2f,\"%s\",%.1f\n", t->wHour, t->wMinute, t->wSecond,
                    historico.ram[idx], historico.topRamName[idx], historico.topRamMB[idx]);
        }
        break;
    case GRAPH_TEMP:
        fprintf(f, "time,temp_c\n");
        for (i = 0; i < count; i++) {
            int idx = HistoricoIndex(start + i);
            SYSTEMTIME *t = &historico.timestamp[idx];
            fprintf(f, "%02u:%02u:%02u,%.2f\n", t->wHour, t->wMinute, t->wSecond, historico.temp[idx]);
        }
        break;
    case GRAPH_DISK:
        fprintf(f, "time,disk_read_bps,disk_write_bps\n");
        for (i = 0; i < count; i++) {
            int idx = HistoricoIndex(start + i);
            SYSTEMTIME *t = &historico.timestamp[idx];
            fprintf(f, "%02u:%02u:%02u,%.1f,%.1f\n", t->wHour, t->wMinute, t->wSecond,
                    historico.diskRead[idx], historico.diskWrite[idx]);
        }
        break;
    case GRAPH_NET:
        fprintf(f, "time,net_down_bps,net_up_bps,ping_ms\n");
        for (i = 0; i < count; i++) {
            int idx = HistoricoIndex(start + i);
            SYSTEMTIME *t = &historico.timestamp[idx];
            fprintf(f, "%02u:%02u:%02u,%.1f,%.1f,%.1f\n", t->wHour, t->wMinute, t->wSecond,
                    historico.netDown[idx], historico.netUp[idx],
                    isnan(historico.ping[idx]) ? -1.0 : historico.ping[idx]);
        }
        break;
    case GRAPH_GPU:
        fprintf(f, "time,gpu_3d_pct,gpu_copy_pct,gpu_encode_pct,gpu_decode_pct\n");
        for (i = 0; i < count; i++) {
            int idx = HistoricoIndex(start + i);
            SYSTEMTIME *t = &historico.timestamp[idx];
            fprintf(f, "%02u:%02u:%02u,%.2f,%.2f,%.2f,%.2f\n", t->wHour, t->wMinute, t->wSecond,
                    historico.gpu[idx], historico.gpuCopy[idx], historico.gpuEncode[idx], historico.gpuDecode[idx]);
        }
        break;
    default:
        fprintf(f, "time,top_proc_cpu_pct\n");
        for (i = 0; i < count; i++) {
            int idx = HistoricoIndex(start + i);
            SYSTEMTIME *t = &historico.timestamp[idx];
            fprintf(f, "%02u:%02u:%02u,%.2f\n", t->wHour, t->wMinute, t->wSecond, processoCpuTop[idx]);
        }
        break;
    }
    fclose(f);
    snprintf(msg, sizeof(msg), "Visible chart window (%d samples) exported to:\n%s", count, path);
    MessageBoxA(hwnd, msg, "WinMon - Export CSV", MB_OK | MB_ICONINFORMATION);
}

static void GraphCopyStatsClipboard(HWND hwnd, GraphType type)
{
    int start = 0, count = 0, valid = 0;
    double mn = 0, avg = 0, p95 = 0, mx = 0;
    const double *src = historico.cpu;
    const char *label = "CPU (%)";
    double scale = 1.0;
    char buf[256];

    ObterFaixaGrafico(type, &start, &count);
    switch (type)
    {
    case GRAPH_CPU:     src = historico.cpu;      label = "CPU (%)";       break;
    case GRAPH_RAM:     src = historico.ram;      label = "RAM (%)";       break;
    case GRAPH_TEMP:    src = historico.temp;     label = "Temp (C)";      break;
    case GRAPH_DISK:    src = historico.diskRead; label = "Disk Read (MB/s)"; scale = 1.0 / 1048576.0; break;
    case GRAPH_NET:     src = historico.netDown;  label = "Net Down (MB/s)";  scale = 1.0 / 1048576.0; break;
    case GRAPH_GPU:     src = historico.gpu;      label = "GPU 3D (%)";    break;
    default:            src = processoCpuTop;     label = "Top Proc (%)";  break;
    }
    GraphComputeStatsEx(src, start, count, &mn, &avg, &p95, &mx, NULL, &valid);
    snprintf(buf, sizeof(buf),
             "WinMon %s (%d samples): Min %.2f | Avg %.2f | P95 %.2f | Peak %.2f",
             label, valid, mn * scale, avg * scale, p95 * scale, mx * scale);
    CopiarTextoClipboard(hwnd, buf);
    EnviarBalloon("WinMon Charts", "Chart statistics copied to clipboard.");
}

static int GraphSeriesVisible(GraphType type, int seriesIdx)
{
    if (type < GRAPH_CPU || type > GRAPH_PROCESS || seriesIdx < 0 || seriesIdx >= 4)
        return 1;
    return ((g_graphHiddenMask[type] & (1u << seriesIdx)) == 0);
}

static void GraphApplyTimePreset(GraphType type, int presetIdx)
{
    GraphViewState *view;
    int sec, targetVis;

    if (type < GRAPH_CPU || type > GRAPH_PROCESS || presetIdx < 0 || presetIdx >= GRAPH_PRESET_COUNT)
        return;
    if (historico.count <= 0)
        return;

    view = &g_graphViews[type];
    sec = g_presetSeconds[presetIdx];
    if (sec <= 0)
    {
        targetVis = historico.count;
    }
    else
    {
        UINT ms = intervaloAtualizacaoMs > 0 ? intervaloAtualizacaoMs : 1000;
        targetVis = (int)(((long long)sec * 1000LL) / (long long)ms) + 1;
        if (targetVis < GRAPH_MIN_VISIBLE)
            targetVis = GRAPH_MIN_VISIBLE;
        if (targetVis > HISTORICO_PONTOS)
            targetVis = HISTORICO_PONTOS;
        if (targetVis > historico.count)
            targetVis = historico.count;
    }

    view->visible = targetVis;
    view->endOffset = 0;
    view->dragging = 0;
}

static int GraphActivePreset(GraphType type, int viewCount)
{
    int i;
    UINT ms = intervaloAtualizacaoMs > 0 ? intervaloAtualizacaoMs : 1000;
    if (type < GRAPH_CPU || type > GRAPH_PROCESS || g_graphViews[type].endOffset != 0)
        return -1;
    if (historico.count > 0 && viewCount >= historico.count)
        return 3; /* Max */
    for (i = 0; i < 3; i++)
    {
        int expected = (int)(((long long)g_presetSeconds[i] * 1000LL) / (long long)ms) + 1;
        if (abs(viewCount - expected) <= 2)
            return i;
    }
    return -1;
}

static void GraphComputeStats(const double *data, int start, int count,
                              double *outMin, double *outAvg, double *outMax, int *outValid)
{
    double mn = 0.0, mx = 0.0, sum = 0.0;
    int valid = 0, i;

    for (i = 0; i < count; i++)
    {
        double v = data[HistoricoIndex(start + i)];
        if (isnan(v) || v < 0.0)
            continue;
        if (valid == 0)
        {
            mn = mx = v;
        }
        else
        {
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
        sum += v;
        valid++;
    }

    if (outMin) *outMin = mn;
    if (outAvg) *outAvg = valid > 0 ? (sum / (double)valid) : 0.0;
    if (outMax) *outMax = mx;
    if (outValid) *outValid = valid;
}

static void DrawSessionMarkers(HDC hdc, RECT plot, int start, int count)
{
    ULONGLONG tFirst, tLast;
    size_t i;
    int plotW = plot.right - plot.left;
    HPEN pen;
    HPEN oldPen;
    HFONT oldF;
    int lastTagRight = plot.left - 10;

    if (count < 2 || plotW <= 10 || !g_sessionLockReady || g_sessionMarkerCount == 0)
        return;

    tFirst = historico.tickMs[HistoricoIndex(start)];
    tLast = historico.tickMs[HistoricoIndex(start + count - 1)];
    if (tLast <= tFirst)
        return;

    pen = CreatePen(PS_DOT, 1, UiBlendColor(g_ui.warnText, g_mainConfig.corFundoGrafico, 190));
    if (!pen)
        return;

    oldPen = (HPEN)SelectObject(hdc, pen);
    oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);

    EnterCriticalSection(&g_sessionLock);
    for (i = 0; i < g_sessionMarkerCount; i++)
    {
        ULONGLONG mt = g_sessionMarkers[i].tickMs;
        double rel;
        int x;
        char tag[24];
        SIZE tsz = {0, 0};

        if (mt < tFirst || mt > tLast)
            continue;

        rel = (double)(mt - tFirst) / (double)(tLast - tFirst);
        x = plot.left + (int)(rel * (double)plotW);

        MoveToEx(hdc, x, plot.top, NULL);
        LineTo(hdc, x, plot.bottom);

        snprintf(tag, sizeof(tag), "M%u", (unsigned)(i + 1));
        GetTextExtentPoint32A(hdc, tag, (int)strlen(tag), &tsz);
        {
            RECT tr = {x - (tsz.cx + 10) / 2, plot.top + 2, x + (tsz.cx + 10) / 2 + 1, plot.top + 18};
            if (tr.left < plot.left + 2)
            {
                int shift = (plot.left + 2) - tr.left;
                tr.left += shift;
                tr.right += shift;
            }
            if (tr.right > plot.right - 2)
            {
                int shift = tr.right - (plot.right - 2);
                tr.left -= shift;
                tr.right -= shift;
            }
            if (tr.left > lastTagRight + 3)
            {
                COLORREF bgCol = UiBlendColor(g_ui.warnText, g_mainConfig.corFundoGrafico, g_ui.isDark ? 45 : 32);
                UiDrawRoundedRect(hdc, tr, 6, bgCol, g_ui.warnText, 1);
                SetTextColor(hdc, g_ui.warnText);
                DrawTextA(hdc, tag, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                lastTagRight = tr.right;
            }
        }
    }
    LeaveCriticalSection(&g_sessionLock);

    SelectObject(hdc, oldF);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

/* ------------------------------------------------------------------------- */
/* Shared layout & formatting helpers                                        */
/* ------------------------------------------------------------------------- */

static void GraphFormatAxisValue(double value, double maxY, GraphUnitKind unit,
                                 char *buf, size_t bufSize)
{
    switch (unit)
    {
    case UNIT_PERCENT:
        snprintf(buf, bufSize, "%.0f%%", value);
        break;
    case UNIT_TEMP_C:
        snprintf(buf, bufSize, "%.0f C", value);
        break;
    case UNIT_BYTES_SEC:
        if (maxY >= 1048576.0)
        {
            double mb = value / 1048576.0;
            if (maxY < 10.0 * 1048576.0 && value > 0.0)
                snprintf(buf, bufSize, "%.1f MB", mb);
            else
                snprintf(buf, bufSize, "%.0f MB", mb);
        }
        else
        {
            snprintf(buf, bufSize, "%.0f KB", value / 1024.0);
        }
        break;
    case UNIT_MS:
        snprintf(buf, bufSize, "%.0f ms", value);
        break;
    case UNIT_MB:
        snprintf(buf, bufSize, "%.0f MB", value);
        break;
    default:
        snprintf(buf, bufSize, "%.0f", value);
        break;
    }
}

/* Computes main card rect and plot rect consistently for paint, zoom, pan, hover */
static void GraphComputeLayout(RECT client, GraphType type,
                               RECT *outCard, RECT *outPlot,
                               RECT *outExtraArea)
{
    RECT card;
    RECT plot;
    RECT extra = {0, 0, 0, 0};
    int padX = 14;
    int padTop = 12;
    int padBot = 12;
    int headerH = 68;
    int footerH = 44;

    card.left = padX;
    card.top = padTop;
    card.right = client.right - padX;
    card.bottom = client.bottom - padBot;

    if (type == GRAPH_NET && client.bottom >= PING_PAINEL_ALTURA_MIN)
    {
        int totalH = (client.bottom - padTop - padBot);
        int topCardH = (totalH * 47) / 100;
        if (topCardH < 185)
            topCardH = 185;
        if (topCardH > totalH - 175)
            topCardH = totalH - 175;
        card.bottom = card.top + topCardH;

        extra.left = padX;
        extra.top = card.bottom + 12;
        extra.right = client.right - padX;
        extra.bottom = client.bottom - padBot;
    }
    else if (type == GRAPH_CPU && numNucleosMonitorizados > 0 && client.bottom >= 440)
    {
        int cols = (numNucleosMonitorizados <= 4) ? numNucleosMonitorizados : 4;
        int rows = (numNucleosMonitorizados + cols - 1) / cols;
        int desiredH = rows * 58 + 26;
        int maxExtraH = (client.bottom * 38) / 100;
        if (desiredH > maxExtraH)
            desiredH = maxExtraH;
        if (desiredH < 76)
            desiredH = 76;

        card.bottom = client.bottom - padBot - desiredH - 12;
        if (card.bottom - card.top < 200)
        {
            card.bottom = client.bottom - padBot;
        }
        else
        {
            extra.left = padX;
            extra.top = card.bottom + 12;
            extra.right = client.right - padX;
            extra.bottom = client.bottom - padBot;
        }
    }
    else if (type == GRAPH_DISK && g_diskHealthCount > 0 && client.bottom >= 420)
    {
        int cols = (g_diskHealthCount <= 3) ? g_diskHealthCount : 3;
        int rows = (g_diskHealthCount + cols - 1) / cols;
        int desiredH = rows * 108 + 46;
        int maxExtraH = (client.bottom * 42) / 100;
        if (desiredH > maxExtraH)
            desiredH = maxExtraH;
        if (desiredH < 134)
            desiredH = 134;

        card.bottom = client.bottom - padBot - desiredH - 12;
        if (card.bottom - card.top < 190)
        {
            card.bottom = client.bottom - padBot;
        }
        else
        {
            extra.left = padX;
            extra.top = card.bottom + 12;
            extra.right = client.right - padX;
            extra.bottom = client.bottom - padBot;
        }
    }

    plot.left = card.left + 64;
    plot.top = card.top + headerH + 10;
    plot.right = card.right - 22;
    plot.bottom = card.bottom - footerH;

    if (type == GRAPH_CPU)
        plot.right -= 42; /* right axis for GHz */

    if (outCard)
        *outCard = card;
    if (outPlot)
        *outPlot = plot;
    if (outExtraArea)
        *outExtraArea = extra;
}

static void GraphDrawPill(HDC hdc, RECT rc, COLORREF bg, COLORREF border,
                          COLORREF fg, const char *text, HFONT font, int hasDot,
                          COLORREF dotCol)
{
    HFONT oldFont;
    RECT tr = rc;

    UiDrawRoundedRect(hdc, rc, 10, bg, border, 1);

    if (hasDot)
    {
        int cy = (rc.top + rc.bottom) / 2;
        HBRUSH br = CreateSolidBrush(dotCol);
        HPEN pen = CreatePen(PS_SOLID, 1, dotCol);
        HBRUSH ob = (HBRUSH)SelectObject(hdc, br);
        HPEN op = (HPEN)SelectObject(hdc, pen);
        Ellipse(hdc, rc.left + 8, cy - 3, rc.left + 14, cy + 3);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(br);
        DeleteObject(pen);
        tr.left += 18;
        tr.right -= 8;
    }
    else
    {
        tr.left += 8;
        tr.right -= 8;
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    oldFont = (HFONT)SelectObject(hdc, font ? font : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    DrawTextA(hdc, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
}

static void DrawGraphGridEx(HDC hdc, RECT rc, double maxY, GraphUnitKind unit)
{
    COLORREF gridCol = UiBlendColor(g_mainConfig.corGrelhaGrafico,
                                    g_mainConfig.corFundoGrafico,
                                    g_ui.isDark ? 190 : 210);
    HPEN penGrid = CreatePen(PS_DOT, 1, gridCol);
    HPEN penAxis = CreatePen(PS_SOLID, 1, g_mainConfig.corEixoGrafico);
    HPEN oldPen;
    HFONT oldFont;
    int i;

    oldPen = (HPEN)SelectObject(hdc, penGrid);
    SetBkMode(hdc, TRANSPARENT);

    if (g_mainConfig.mostrarGrelha)
    {
        oldFont = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(hdc, g_ui.textMuted);

        for (i = 0; i <= 4; i++)
        {
            int y = rc.top + ((rc.bottom - rc.top) * i) / 4;
            char label[32];
            double value = maxY * (1.0 - (double)i / 4.0);
            RECT labelRect = {rc.left - 58, y - 8, rc.left - 8, y + 8};

            if (i < 4)
            {
                MoveToEx(hdc, rc.left, y, NULL);
                LineTo(hdc, rc.right, y);
            }

            GraphFormatAxisValue(value, maxY, unit, label, sizeof(label));
            DrawTextA(hdc, label, -1, &labelRect,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(hdc, oldFont);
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

void ObterFaixaGrafico(GraphType type, int *start, int *count)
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

    if (GraphToolEnabled(type, GRAPH_TOOL_FREEZE) && g_frozenCount[type] > 0)
    {
        int fs = g_frozenStart[type];
        int fc = g_frozenCount[type];
        if (fc > historico.count) fc = historico.count;
        if (fs < 0) fs = 0;
        if (fs + fc > historico.count) fs = historico.count - fc;
        *start = fs;
        *count = fc;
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

void ResetGraphView(GraphType type)
{
    if (type < GRAPH_CPU || type > GRAPH_PROCESS)
        return;
    g_graphToolMask[type] &= ~(1u << GRAPH_TOOL_FREEZE);
    g_graphMeasure[type].active = 0;
    g_graphMeasure[type].dragging = 0;
    g_graphViews[type].visible = GRAPH_DEFAULT_VISIBLE;
    g_graphViews[type].endOffset = 0;
    g_graphViews[type].dragging = 0;
}

void ZoomGraph(GraphType type, int delta, int anchorX, int graphWidth)
{
    GraphViewState *view;
    RECT fakeClient = {0, 0, graphWidth, 600};
    RECT plot;
    int oldVisible;
    int newVisible;
    int oldStart;
    int oldCount;
    int oldEndSample;
    double rel;
    int anchorOffset;
    int newStart;
    int newEndOffset;
    int plotW;

    if (type < GRAPH_CPU || type > GRAPH_PROCESS || historico.count <= 0)
        return;

    GraphComputeLayout(fakeClient, type, NULL, &plot, NULL);
    plotW = plot.right - plot.left;

    view = &g_graphViews[type];
    ObterFaixaGrafico(type, &oldStart, &oldCount);
    if (oldCount <= 0 || plotW <= 0)
        return;

    oldVisible = oldCount;
    oldEndSample = oldStart + oldCount - 1;
    rel = (double)(anchorX - plot.left) / (double)plotW;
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

/* Multi-band vertical gradient polygon fill using pure GDI clip regions */
static void FillGradientAreaPolygon(HDC hdc, const POINT *pts, int n,
                                    RECT rc, COLORREF color, COLORREF baseBg)
{
    HRGN rgn;
    int saved, b;
    int plotH = rc.bottom - rc.top;
    const int kBands = 6;
    const int darkAlphas[6]  = {72, 56, 42, 28, 16, 6};
    const int lightAlphas[6] = {46, 36, 26, 18, 10, 4};

    if (n < 3 || plotH <= 0) return;
    rgn = CreatePolygonRgn(pts, n, WINDING);
    if (!rgn) return;

    saved = SaveDC(hdc);
    ExtSelectClipRgn(hdc, rgn, RGN_AND);

    for (b = 0; b < kBands; b++)
    {
        RECT band;
        int alpha = g_ui.isDark ? darkAlphas[b] : lightAlphas[b];
        HBRUSH br = CreateSolidBrush(UiBlendColor(color, baseBg, alpha));
        if (!br) continue;
        band.left = rc.left;
        band.right = rc.right + 1;
        band.top = rc.top + (plotH * b) / kBands;
        band.bottom = rc.top + (plotH * (b + 1)) / kBands + 1;
        FillRect(hdc, &band, br);
        DeleteObject(br);
    }

    RestoreDC(hdc, saved);
    DeleteObject(rgn);
}

static void DrawSeriesAreaView(HDC hdc, RECT rc, const double *data,
                               int start, int count, double maxY,
                               COLORREF color, COLORREF baseBg)
{
    static POINT pts[HISTORICO_PONTOS + 2];
    int n = 0;
    int i;

    if (count < 2 || maxY <= 0.0 || count > HISTORICO_PONTOS)
        return;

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
                FillGradientAreaPolygon(hdc, pts, n + 2, rc, color, baseBg);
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
        FillGradientAreaPolygon(hdc, pts, n + 2, rc, color, baseBg);
    }
}

/* Draws smooth quadratic-interpolated polyline (Chaikin corner-cutting 1 pass) */
static void DrawSmoothPolyline(HDC hdc, const POINT *pts, int n, int smooth)
{
    static POINT sp[HISTORICO_PONTOS * 2 + 4];
    int i, out = 0;
    if (n < 2) return;
    if (!smooth || n < 3 || n > HISTORICO_PONTOS)
    {
        Polyline(hdc, pts, n);
        return;
    }
    sp[out++] = pts[0];
    for (i = 0; i < n - 1; i++)
    {
        POINT p0 = pts[i];
        POINT p1 = pts[i + 1];
        sp[out].x = (p0.x * 3 + p1.x) / 4;
        sp[out].y = (p0.y * 3 + p1.y) / 4;
        out++;
        sp[out].x = (p0.x + p1.x * 3) / 4;
        sp[out].y = (p0.y + p1.y * 3) / 4;
        out++;
    }
    sp[out++] = pts[n - 1];
    Polyline(hdc, sp, out);
}

static void DrawSeriesViewEx(HDC hdc, RECT rc, const double *data,
                             int start, int count, double maxY,
                             COLORREF color, int thickness, int smooth)
{
    static POINT pts[HISTORICO_PONTOS];
    HPEN pen;
    HPEN oldPen;
    int i, n = 0;

    if (count <= 0 || maxY <= 0.0 || count > HISTORICO_PONTOS)
        return;

    pen = CreatePen(PS_SOLID, thickness, color);
    if (!pen)
        return;

    oldPen = (HPEN)SelectObject(hdc, pen);
    for (i = 0; i < count; i++)
    {
        int idx = HistoricoIndex(start + i);
        double value = data[idx];
        int x, y;

        if (isnan(value))
        {
            if (n >= 2)
                DrawSmoothPolyline(hdc, pts, n, smooth);
            n = 0;
            continue;
        }
        if (value < 0.0)
            value = 0.0;
        if (value > maxY)
            value = maxY;

        x = rc.left + (count == 1 ? 0 : (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));
        y = rc.bottom - (int)((value / maxY) * (rc.bottom - rc.top));
        pts[n].x = x;
        pts[n].y = y;
        n++;
    }

    if (n >= 2)
        DrawSmoothPolyline(hdc, pts, n, smooth);
    else if (n == 1)
    {
        MoveToEx(hdc, pts[0].x, pts[0].y, NULL);
        LineTo(hdc, pts[0].x + 1, pts[0].y);
    }

    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

static void DrawSeriesView(HDC hdc, RECT rc, const double *data,
                           int start, int count, double maxY,
                           COLORREF color, int thickness)
{
    DrawSeriesViewEx(hdc, rc, data, start, count, maxY, color, thickness, 0);
}

/* 10-sample Simple Moving Average (MA) dashed trendline overlay */
static void DrawMovingAverageOverlay(HDC hdc, RECT rc, const double *data,
                                     int start, int count, double maxY, COLORREF baseCol)
{
    static POINT pts[HISTORICO_PONTOS];
    COLORREF maCol = UiBlendColor(RGB(255, 255, 255), baseCol, g_ui.isDark ? 120 : 60);
    HPEN pen;
    HPEN oldPen;
    int i, n = 0;
    const int kWin = 10;

    if (count < 4 || maxY <= 0.0 || count > HISTORICO_PONTOS)
        return;

    pen = CreatePen(PS_DASH, 1, maCol);
    if (!pen) return;
    oldPen = (HPEN)SelectObject(hdc, pen);
    SetBkMode(hdc, TRANSPARENT);

    for (i = 0; i < count; i++)
    {
        double sum = 0.0;
        int c = 0, k;
        for (k = 0; k < kWin && (i - k) >= 0; k++)
        {
            double v = data[HistoricoIndex(start + i - k)];
            if (!isnan(v) && v >= 0.0) { sum += v; c++; }
        }
        if (c == 0) continue;
        {
            double avg = sum / (double)c;
            if (avg > maxY) avg = maxY;
            pts[n].x = rc.left + (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left));
            pts[n].y = rc.bottom - (int)((avg / maxY) * (rc.bottom - rc.top));
            n++;
        }
    }
    if (n >= 2) Polyline(hdc, pts, n);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

/* P95 horizontal reference line + automatic Peak callout pin */
static void DrawP95AndPeakOverlay(HDC hdc, RECT rc, double p95Val, double peakVal,
                                  int peakOffset, int count, double maxY,
                                  GraphUnitKind unit, COLORREF seriesCol)
{
    HFONT oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);

    /* P95 horizontal guide line */
    if (p95Val > 0.0 && maxY > 0.0 && p95Val <= maxY)
    {
        int py = rc.bottom - (int)((p95Val / maxY) * (rc.bottom - rc.top));
        COLORREF p95Col = UiBlendColor(g_ui.accent, g_mainConfig.corFundoGrafico, 185);
        HPEN pen = CreatePen(PS_DOT, 1, p95Col);
        char lbl[40], valStr[24];
        SIZE sz = {0, 0};

        if (pen)
        {
            HPEN op = (HPEN)SelectObject(hdc, pen);
            MoveToEx(hdc, rc.left, py, NULL);
            LineTo(hdc, rc.right, py);
            SelectObject(hdc, op);
            DeleteObject(pen);
        }

        GraphFormatAxisValue(p95Val, maxY, unit, valStr, sizeof(valStr));
        snprintf(lbl, sizeof(lbl), "P95 %s", valStr);
        GetTextExtentPoint32A(hdc, lbl, (int)strlen(lbl), &sz);
        {
            RECT tag = {rc.right - sz.cx - 14, py - 9, rc.right - 2, py + 9};
            if (tag.top < rc.top + 2) { tag.top = rc.top + 2; tag.bottom = tag.top + 18; }
            if (tag.bottom > rc.bottom - 2) { tag.bottom = rc.bottom - 2; tag.top = tag.bottom - 18; }
            UiDrawRoundedRect(hdc, tag, 5, UiBlendColor(g_ui.accent, g_mainConfig.corFundoGrafico, 42), p95Col, 1);
            SetTextColor(hdc, g_ui.accentHover);
            DrawTextA(hdc, lbl, -1, &tag, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    /* Peak callout pin */
    if (peakOffset >= 0 && count > 1 && peakVal > 0.0 && maxY > 0.0)
    {
        double clamped = (peakVal > maxY) ? maxY : peakVal;
        int px = rc.left + (int)(((double)peakOffset / (double)(count - 1)) * (rc.right - rc.left));
        int py = rc.bottom - (int)((clamped / maxY) * (rc.bottom - rc.top));
        char valStr[24], lbl[40];
        SIZE sz = {0, 0};
        HBRUSH br = CreateSolidBrush(seriesCol);
        HBRUSH ob = (HBRUSH)SelectObject(hdc, br);
        HPEN op = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
        Ellipse(hdc, px - 4, py - 4, px + 4, py + 4);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(br);

        GraphFormatAxisValue(peakVal, maxY, unit, valStr, sizeof(valStr));
        snprintf(lbl, sizeof(lbl), "Peak %s", valStr);
        GetTextExtentPoint32A(hdc, lbl, (int)strlen(lbl), &sz);
        {
            RECT tag = {px - (sz.cx + 12) / 2, py - 24, px + (sz.cx + 12) / 2, py - 6};
            if (tag.top < rc.top + 2) { tag.top = py + 8; tag.bottom = tag.top + 18; }
            if (tag.left < rc.left + 2) { int d = rc.left + 2 - tag.left; tag.left += d; tag.right += d; }
            if (tag.right > rc.right - 2) { int d = tag.right - (rc.right - 2); tag.left -= d; tag.right -= d; }
            UiDrawRoundedRect(hdc, tag, 5, g_ui.tooltipBg, seriesCol, 1);
            SetTextColor(hdc, g_ui.tooltipText);
            DrawTextA(hdc, lbl, -1, &tag, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    SelectObject(hdc, oldF);
}

/* Shift+Drag Range Measurement shaded band & floating summary card */
static void DrawRangeMeasureOverlay(HDC hdc, RECT rc, GraphType type, const double *data,
                                    int start, int count, double maxY, GraphUnitKind unit)
{
    GraphMeasureState *m;
    int lx, rx, i1, i2, spanCount, valid = 0;
    double mn = 0, avg = 0, p95 = 0, mx = 0, vStart = 0, vEnd = 0;
    double dtSec = 0.0;
    char s1[24], s2[24], s3[24], cardTxt[160];
    HBRUSH br;
    HPEN pen, op;
    RECT band;

    if (type < GRAPH_CPU || type > GRAPH_PROCESS || count < 2) return;
    m = &g_graphMeasure[type];
    if (!m->active) return;

    lx = (m->x1 < m->x2) ? m->x1 : m->x2;
    rx = (m->x1 > m->x2) ? m->x1 : m->x2;
    if (lx < rc.left) lx = rc.left;
    if (rx > rc.right) rx = rc.right;
    if (rx - lx < 6) return;

    band = (RECT){lx, rc.top, rx, rc.bottom};
    br = CreateSolidBrush(UiBlendColor(g_ui.accent, g_mainConfig.corFundoGrafico, g_ui.isDark ? 48 : 34));
    if (br) { FillRect(hdc, &band, br); DeleteObject(br); }

    pen = CreatePen(PS_SOLID, 1, g_ui.accent);
    if (pen)
    {
        op = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, lx, rc.top, NULL); LineTo(hdc, lx, rc.bottom);
        MoveToEx(hdc, rx, rc.top, NULL); LineTo(hdc, rx, rc.bottom);
        SelectObject(hdc, op);
        DeleteObject(pen);
    }

    i1 = (int)(((double)(lx - rc.left) / (double)(rc.right - rc.left)) * (count - 1));
    i2 = (int)(((double)(rx - rc.left) / (double)(rc.right - rc.left)) * (count - 1));
    if (i1 < 0) i1 = 0;
    if (i2 >= count) i2 = count - 1;
    spanCount = i2 - i1 + 1;
    if (spanCount < 2) return;

    GraphComputeStatsEx(data, start + i1, spanCount, &mn, &avg, &p95, &mx, NULL, &valid);
    vStart = data[HistoricoIndex(start + i1)];
    vEnd   = data[HistoricoIndex(start + i2)];
    {
        ULONGLONG t1 = historico.tickMs[HistoricoIndex(start + i1)];
        ULONGLONG t2 = historico.tickMs[HistoricoIndex(start + i2)];
        dtSec = (t2 >= t1) ? ((double)(t2 - t1) / 1000.0) : ((double)(spanCount - 1) * intervaloAtualizacaoMs / 1000.0);
    }

    GraphFormatAxisValue(avg, maxY, unit, s1, sizeof(s1));
    GraphFormatAxisValue(p95, maxY, unit, s2, sizeof(s2));
    GraphFormatAxisValue(mx,  maxY, unit, s3, sizeof(s3));
    snprintf(cardTxt, sizeof(cardTxt),
             "Range %.0fs (%d pts)  |  Avg %s  |  P95 %s  |  Peak %s  |  d=%.1f",
             dtSec, valid, s1, s2, s3,
             (!isnan(vStart) && !isnan(vEnd)) ? (vEnd - vStart) : 0.0);

    {
        HFONT oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SIZE sz = {0, 0};
        RECT box;
        GetTextExtentPoint32A(hdc, cardTxt, (int)strlen(cardTxt), &sz);
        box.left = (lx + rx) / 2 - (sz.cx + 22) / 2;
        box.right = box.left + sz.cx + 22;
        box.top = rc.top + 6;
        box.bottom = box.top + 24;
        if (box.left < rc.left + 4) { int d = rc.left + 4 - box.left; box.left += d; box.right += d; }
        if (box.right > rc.right - 4) { int d = box.right - (rc.right - 4); box.left -= d; box.right -= d; }
        UiDrawElevatedCard(hdc, box, 7, g_ui.tooltipBg, g_ui.accent, 1);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, g_ui.tooltipText);
        DrawTextA(hdc, cardTxt, -1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldF);
    }
}

static void DrawTimeLabelsView(HDC hdc, RECT rc, int start, int count)
{
    int i;
    HFONT oldF;

    if (count <= 0)
        return;

    oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, g_ui.textMuted);

    for (i = 0; i < 5; i++)
    {
        int sample = (count == 1) ? 0 : (int)(((long long)(count - 1) * i) / 4);
        int idx = HistoricoIndex(start + sample);
        char text[64];
        SYSTEMTIME *st = &historico.timestamp[idx];
        int x = rc.left + ((rc.right - rc.left) * i) / 4;
        RECT tr;
        UINT align;

        if (sample == count - 1 && start + sample == historico.count - 1)
        {
            strcpy_s(text, sizeof(text), "now");
        }
        else if (st->wYear != 0)
        {
            snprintf(text, sizeof(text), "%02u:%02u:%02u",
                     (unsigned)st->wHour, (unsigned)st->wMinute,
                     (unsigned)st->wSecond);
        }
        else
        {
            snprintf(text, sizeof(text), "pt %d", sample + 1);
        }

        if (i == 0)
        {
            tr = (RECT){rc.left, rc.bottom + 5, rc.left + 84, rc.bottom + 21};
            align = DT_LEFT | DT_SINGLELINE;
        }
        else if (i == 4)
        {
            tr = (RECT){rc.right - 84, rc.bottom + 5, rc.right, rc.bottom + 21};
            align = DT_RIGHT | DT_SINGLELINE;
        }
        else
        {
            tr = (RECT){x - 42, rc.bottom + 5, x + 42, rc.bottom + 21};
            align = DT_CENTER | DT_SINGLELINE;
        }

        DrawTextA(hdc, text, -1, &tr, align);
    }

    SelectObject(hdc, oldF);
}

static void DrawAlertRegionsView(HDC hdc, RECT rc, const double *data,
                                 int start, int count, double maxY,
                                 double threshold)
{
    HBRUSH brush;
    HPEN penThr, oldPen;
    int i;
    int yLimite;

    if (count <= 0 || maxY <= 0.0 || threshold <= 0.0 || threshold >= maxY)
        return;

    yLimite = rc.bottom - (int)((threshold / maxY) * (rc.bottom - rc.top));
    if (yLimite < rc.top)
        yLimite = rc.top;
    if (yLimite > rc.bottom)
        yLimite = rc.bottom;

    brush = CreateSolidBrush(UiBlendColor(g_ui.alertText, g_mainConfig.corFundoGrafico,
                                          g_ui.isDark ? 34 : 24));
    if (brush)
    {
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

    /* Subtle dashed alert threshold guide line */
    penThr = CreatePen(PS_DOT, 1, UiBlendColor(g_ui.alertText, g_mainConfig.corFundoGrafico, 145));
    if (penThr)
    {
        oldPen = (HPEN)SelectObject(hdc, penThr);
        SetBkMode(hdc, TRANSPARENT);
        MoveToEx(hdc, rc.left, yLimite, NULL);
        LineTo(hdc, rc.right, yLimite);
        SelectObject(hdc, oldPen);
        DeleteObject(penThr);
    }
}

static void DrawGraphFooter(HDC hdc, RECT card, GraphType type,
                            int start, int count)
{
    char spanText[64];
    int secondsSpan = 0;
    int isLive = 1;
    int activePreset = -1;
    int p, px;
    RECT pillRc, hintRc;
    HFONT oldF;
    SIZE sz = {0, 0};

    if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
    {
        isLive = (g_graphViews[type].endOffset == 0);
        activePreset = GraphActivePreset(type, count);
    }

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
        snprintf(spanText, sizeof(spanText), "Window %dm %02ds",
                 secondsSpan / 60, secondsSpan % 60);
    else
        snprintf(spanText, sizeof(spanText), "Window %ds", secondsSpan);

    oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    GetTextExtentPoint32A(hdc, spanText, (int)strlen(spanText), &sz);

    pillRc.left = card.left + 16;
    pillRc.top = card.bottom - 23;
    pillRc.right = pillRc.left + sz.cx + 18;
    pillRc.bottom = card.bottom - 5;

    GraphDrawPill(hdc, pillRc,
                  g_ui.bgInput, g_ui.border,
                  g_ui.textSecondary, spanText, g_fontSmall, 0, 0);

    /* Quick time-window preset pills: 30s, 1m, 5m, Max */
    px = pillRc.right + 8;
    for (p = 0; p < GRAPH_PRESET_COUNT; p++)
    {
        SIZE psz = {0, 0};
        RECT pr;
        int isAct = (p == activePreset);
        int isHov = (g_presetHoverType == (int)type && g_presetHoverIdx == p);
        COLORREF pBg, pBd, pFg;

        GetTextExtentPoint32A(hdc, g_presetLabels[p], (int)strlen(g_presetLabels[p]), &psz);
        pr = (RECT){px, pillRc.top, px + psz.cx + 16, pillRc.bottom};
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
            g_presetRects[type][p] = pr;

        if (isAct)
        {
            pBg = g_ui.bgNavActive;
            pBd = g_ui.accent;
            pFg = g_ui.navTextActive;
        }
        else if (isHov)
        {
            pBg = g_ui.bgBtnHover;
            pBd = g_ui.borderHover;
            pFg = g_ui.textPrimary;
        }
        else
        {
            pBg = g_ui.bgBtn;
            pBd = g_ui.border;
            pFg = g_ui.textSecondary;
        }

        GraphDrawPill(hdc, pr, pBg, pBd, pFg, g_presetLabels[p], g_fontSmall, 0, 0);
        px = pr.right + 5;
    }

    /* Pro Analytics toggle pills: MA, P95, Smooth, Freeze */
    px += 6;
    for (p = 0; p < GRAPH_TOOL_COUNT; p++)
    {
        SIZE tsz = {0, 0};
        RECT tr;
        int isOn = GraphToolEnabled(type, p);
        int isHov = (g_toolHoverType == (int)type && g_toolHoverIdx == p);
        COLORREF tBg, tBd, tFg;

        GetTextExtentPoint32A(hdc, g_toolLabels[p], (int)strlen(g_toolLabels[p]), &tsz);
        tr = (RECT){px, pillRc.top, px + tsz.cx + 16, pillRc.bottom};
        if (tr.right > card.right - 16) break;
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
            g_toolRects[type][p] = tr;

        if (isOn)
        {
            COLORREF accent = (p == GRAPH_TOOL_FREEZE) ? g_ui.warnText : g_ui.accent;
            tBg = UiBlendColor(accent, g_mainConfig.corFundoGrafico, g_ui.isDark ? 48 : 32);
            tBd = accent;
            tFg = (p == GRAPH_TOOL_FREEZE) ? g_ui.warnText : g_ui.navTextActive;
        }
        else if (isHov)
        {
            tBg = g_ui.bgBtnHover;
            tBd = g_ui.borderHover;
            tFg = g_ui.textPrimary;
        }
        else
        {
            tBg = g_ui.bgBtn;
            tBd = g_ui.border;
            tFg = g_ui.textMuted;
        }
        GraphDrawPill(hdc, tr, tBg, tBd, tFg, g_toolLabels[p], g_fontSmall, 0, 0);
        px = tr.right + 5;
    }

    hintRc.left = px + 8;
    hintRc.top = pillRc.top;
    hintRc.right = card.right - 16;
    hintRc.bottom = pillRc.bottom;

    if (hintRc.right > hintRc.left + 80)
    {
        const char *hint = GraphToolEnabled(type, GRAPH_TOOL_FREEZE)
                               ? "PAUSED  |  Shift+Drag: measure  |  Dbl-click: live"
                               : isLive
                                     ? "Drag: pan  |  Shift+Drag: measure  |  Wheel: zoom"
                                     : "Viewing history  |  Double-click: live";
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, GraphToolEnabled(type, GRAPH_TOOL_FREEZE) ? g_ui.warnText : (isLive ? g_ui.textMuted : g_ui.accent));
        DrawTextA(hdc, hint, -1, &hintRc,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    SelectObject(hdc, oldF);
}

static void DrawGraphHeader(HDC hdc, RECT card, GraphType type, const char *title,
                            const char **names, COLORREF *colors, int n,
                            const char *currentText, const char *statsText, int isLive)
{
    HFONT oldFont;
    SIZE titleSz = {0, 0};
    SIZE valSz = {0, 0};
    RECT titleRect, badgeRect, valRect;
    int x, i;
    int divY = card.top + 66;
    int toggleable = (n > 1);

    if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        g_legendChipCount[type] = 0;

    SetBkMode(hdc, TRANSPARENT);
    oldFont = (HFONT)SelectObject(hdc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));

    /* Title */
    GetTextExtentPoint32A(hdc, title, (int)strlen(title), &titleSz);
    titleRect = (RECT){card.left + 18, card.top + 11, card.left + 18 + titleSz.cx + 4, card.top + 35};
    SetTextColor(hdc, g_mainConfig.corTextoGrafico);
    DrawTextA(hdc, title, -1, &titleRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    /* Live / Paused / History pill badge next to title */
    {
        int isFrozen = GraphToolEnabled(type, GRAPH_TOOL_FREEZE);
        const char *bTxt = isFrozen ? "PAUSED" : (isLive ? "LIVE" : "HISTORY");
        COLORREF bBg = isFrozen ? UiBlendColor(g_ui.warnText, g_mainConfig.corFundoGrafico, 42)
                       : isLive ? g_ui.okBg
                                : UiBlendColor(g_ui.accent, g_mainConfig.corFundoGrafico, 42);
        COLORREF bFg = isFrozen ? g_ui.warnText : (isLive ? g_ui.okText : g_ui.accentHover);
        COLORREF bBd = UiBlendColor(bFg, bBg, 85);
        int bw = isFrozen ? 72 : (isLive ? 58 : 74);
        badgeRect = (RECT){titleRect.right + 10, card.top + 14, titleRect.right + 10 + bw, card.top + 32};
        if (badgeRect.right < card.right - 220)
            GraphDrawPill(hdc, badgeRect, bBg, bBd, bFg, bTxt, g_fontSmall, 1, bFg);
    }

    /* Current KPI readout chip on top-right */
    if (currentText && currentText[0])
    {
        SelectObject(hdc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        GetTextExtentPoint32A(hdc, currentText, (int)strlen(currentText), &valSz);
        valRect.right = card.right - 16;
        valRect.left = valRect.right - valSz.cx - 22;
        if (valRect.left < titleRect.right + 12)
            valRect.left = titleRect.right + 12;
        valRect.top = card.top + 11;
        valRect.bottom = card.top + 35;

        UiDrawRoundedRect(hdc, valRect, 8, g_ui.bgInput, g_ui.border, 1);
        SetTextColor(hdc, g_mainConfig.corTextoGrafico);
        {
            RECT vt = {valRect.left + 10, valRect.top, valRect.right - 10, valRect.bottom};
            DrawTextA(hdc, currentText, -1, &vt,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    }

    /* Auto-measured interactive series legend pills */
    SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    x = card.left + 18;
    for (i = 0; i < n && i < 4; i++)
    {
        SIZE lsz = {0, 0};
        RECT chip, dot, txt;
        int visible = GraphSeriesVisible(type, i);
        int hovered = (toggleable && g_legendHoverType == (int)type && g_legendHoverIdx == i);
        COLORREF chipBg, chipBd, dotCol, txtCol;

        GetTextExtentPoint32A(hdc, names[i], (int)strlen(names[i]), &lsz);
        chip = (RECT){x, card.top + 41, x + lsz.cx + 26, card.top + 59};
        if (chip.right > card.right - 16)
            break;

        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS && toggleable)
        {
            g_legendChipRects[type][i] = chip;
            g_legendChipCount[type] = i + 1;
        }

        if (visible)
        {
            chipBg = UiBlendColor(colors[i], g_mainConfig.corFundoGrafico,
                                  hovered ? (g_ui.isDark ? 42 : 30) : (g_ui.isDark ? 24 : 18));
            chipBd = hovered ? colors[i] : UiBlendColor(colors[i], g_ui.border, 90);
            dotCol = colors[i];
            txtCol = hovered ? g_ui.textPrimary : g_ui.textSecondary;
        }
        else
        {
            chipBg = g_ui.bgInput;
            chipBd = hovered ? g_ui.borderHover : g_ui.border;
            dotCol = g_ui.textMuted;
            txtCol = g_ui.textMuted;
        }

        UiDrawRoundedRect(hdc, chip, 9, chipBg, chipBd, 1);

        dot = (RECT){chip.left + 7, chip.top + 5, chip.left + 15, chip.bottom - 5};
        if (visible)
            UiDrawRoundedRect(hdc, dot, 4, dotCol, dotCol, 0);
        else
            UiDrawRoundedRect(hdc, dot, 4, chipBg, dotCol, 1);

        txt = (RECT){dot.right + 5, chip.top, chip.right - 6, chip.bottom};
        SetTextColor(hdc, txtCol);
        DrawTextA(hdc, names[i], -1, &txt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        x = chip.right + 8;
    }

    /* Visible window Min / Avg / Peak summary on the right of row 2 */
    if (statsText && statsText[0] && x + 120 < card.right - 16)
    {
        RECT sr = {x + 8, card.top + 41, card.right - 16, card.top + 59};
        SetTextColor(hdc, g_ui.textMuted);
        DrawTextA(hdc, statsText, -1, &sr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    /* Subtle header divider */
    {
        HPEN pen = CreatePen(PS_SOLID, 1, UiBlendColor(g_ui.border, g_mainConfig.corFundoGrafico, 150));
        HPEN oldPen = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, card.left + 1, divY, NULL);
        LineTo(hdc, card.right - 1, divY);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
    }

    SelectObject(hdc, oldFont);
}

/* ------------------------------------------------------------------------- */
/* Dashboard Overview Cards                                                  */
/* ------------------------------------------------------------------------- */

HFONT g_hValueFont = NULL;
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
        DrawSmoothPolyline(hdc, pts, n, 1);

        /* Glowing live endpoint dot on sparkline */
        {
            HBRUSH glowBr = CreateSolidBrush(UiBlendColor(color, cardBg, 110));
            HBRUSH dotBr  = CreateSolidBrush(color);
            HPEN   np     = (HPEN)GetStockObject(NULL_PEN);
            POINT  ep     = pts[n - 1];
            SelectObject(hdc, np);
            if (glowBr) { SelectObject(hdc, glowBr); Ellipse(hdc, ep.x - 5, ep.y - 5, ep.x + 5, ep.y + 5); }
            if (dotBr)  { SelectObject(hdc, dotBr);  Ellipse(hdc, ep.x - 3, ep.y - 3, ep.x + 3, ep.y + 3); }
            SelectObject(hdc, ob);
            if (glowBr) DeleteObject(glowBr);
            if (dotBr)  DeleteObject(dotBr);
        }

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

int g_dashShowRawLog = 0;
static int g_dashProcSort = 0; /* 0 = CPU, 1 = RAM, 2 = NET */
static RECT g_dashRawLogRect = {0, 0, 0, 0};
static RECT g_dashProcSortRc[3] = {{0}};
static RECT g_dashAllProcsRc = {0, 0, 0, 0};
static RECT g_dashQuickActRc[8] = {{0}};
static RECT g_dashProcRowRc[12] = {{0}};
static DWORD g_dashProcRowPid[12] = {0};
static char g_dashProcRowName[12][MAX_PATH];
static int g_dashProcRowCount = 0;
static int g_dashHoverProcRow = -1;
static int g_dashHoverRawLog = 0;
static int g_dashHoverQuick = -1;
static int g_dashHoverSort = -1;
static int g_dashHoverAllProcs = 0;

typedef struct
{
    char letter;
    double pctUsed;
    double freeGB;
    double totalGB;
} DashDriveInfo;

static DashDriveInfo g_dashDrives[4];
static int g_dashDriveCount = 0;
static ULONGLONG g_dashDriveLastTick = 0;

static void DashRefreshDrives(void)
{
    ULONGLONG now = GetTickCount64();
    DWORD mask;
    int i;
    if (g_dashDriveLastTick != 0 && (now - g_dashDriveLastTick) < 5000ULL)
        return;
    g_dashDriveLastTick = now;
    g_dashDriveCount = 0;
    mask = GetLogicalDrives();
    for (i = 0; i < 26 && g_dashDriveCount < 3; i++)
    {
        if (mask & (1u << i))
        {
            char root[4] = {(char)('A' + i), ':', '\\', '\0'};
            if (GetDriveTypeA(root) == DRIVE_FIXED)
            {
                ULARGE_INTEGER avail, total, freeB;
                if (GetDiskFreeSpaceExA(root, &avail, &total, &freeB) && total.QuadPart > 0)
                {
                    DashDriveInfo *d = &g_dashDrives[g_dashDriveCount++];
                    d->letter = (char)('A' + i);
                    d->totalGB = (double)total.QuadPart / 1073741824.0;
                    d->freeGB  = (double)freeB.QuadPart / 1073741824.0;
                    d->pctUsed = ((double)(total.QuadPart - freeB.QuadPart) / (double)total.QuadPart) * 100.0;
                }
            }
        }
    }
}

static int DashCmpProcCpu(const void *a, const void *b)
{
    const ProcessoInfo *pa = *(const ProcessoInfo *const *)a;
    const ProcessoInfo *pb = *(const ProcessoInfo *const *)b;
    return (pb->cpuPercent > pa->cpuPercent) - (pb->cpuPercent < pa->cpuPercent);
}
static int DashCmpProcRam(const void *a, const void *b)
{
    const ProcessoInfo *pa = *(const ProcessoInfo *const *)a;
    const ProcessoInfo *pb = *(const ProcessoInfo *const *)b;
    return (pb->memUsageMB > pa->memUsageMB) - (pb->memUsageMB < pa->memUsageMB);
}
static int DashCmpProcNet(const void *a, const void *b)
{
    const ProcessoInfo *pa = *(const ProcessoInfo *const *)a;
    const ProcessoInfo *pb = *(const ProcessoInfo *const *)b;
    double na = pa->netDownBps + pa->netUpBps;
    double nb = pb->netDownBps + pb->netUpBps;
    return (nb > na) - (nb < na);
}

LRESULT CALLBACK DashboardProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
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
        int overHealth = (!IsRectEmpty(&g_dashHealthRect) && PtInRect(&g_dashHealthRect, pt)) ? 1 : 0;
        int overRaw    = (!IsRectEmpty(&g_dashRawLogRect) && PtInRect(&g_dashRawLogRect, pt)) ? 1 : 0;
        int overAllP   = (!IsRectEmpty(&g_dashAllProcsRc) && PtInRect(&g_dashAllProcsRc, pt)) ? 1 : 0;
        int hovRow = -1, hovQuick = -1, hovSort = -1, i;

        for (i = 0; i < g_dashProcRowCount; i++)
            if (PtInRect(&g_dashProcRowRc[i], pt)) { hovRow = i; break; }
        for (i = 0; i < 8; i++)
            if (PtInRect(&g_dashQuickActRc[i], pt)) { hovQuick = i; break; }
        for (i = 0; i < 3; i++)
            if (PtInRect(&g_dashProcSortRc[i], pt)) { hovSort = i; break; }

        if (hit != g_dashHoverCard || overHealth != g_dashHealthHover ||
            overRaw != g_dashHoverRawLog || hovRow != g_dashHoverProcRow ||
            hovQuick != g_dashHoverQuick || hovSort != g_dashHoverSort ||
            overAllP != g_dashHoverAllProcs)
        {
            g_dashHoverCard = hit;
            g_dashHealthHover = overHealth;
            g_dashHoverRawLog = overRaw;
            g_dashHoverProcRow = hovRow;
            g_dashHoverQuick = hovQuick;
            g_dashHoverSort = hovSort;
            g_dashHoverAllProcs = overAllP;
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
        if (g_dashHoverCard != -1 || g_dashHealthHover != 0 || g_dashHoverRawLog != 0 ||
            g_dashHoverProcRow != -1 || g_dashHoverQuick != -1 || g_dashHoverSort != -1 ||
            g_dashHoverAllProcs != 0)
        {
            g_dashHoverCard = -1;
            g_dashHealthHover = 0;
            g_dashHoverRawLog = 0;
            g_dashHoverProcRow = -1;
            g_dashHoverQuick = -1;
            g_dashHoverSort = -1;
            g_dashHoverAllProcs = 0;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (g_dashHoverCard >= 0 || g_dashHealthHover || g_dashHoverRawLog ||
            g_dashHoverProcRow >= 0 || g_dashHoverQuick >= 0 || g_dashHoverSort >= 0 ||
            g_dashHoverAllProcs)
        {
            SetCursor(LoadCursor(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONUP:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int hit = DashboardHitTestCard(hwnd, pt);
        int i;
        static const int targets[6] = {
            TAB_CPU, TAB_MEMORIA, TAB_DISCO, TAB_REDE, TAB_GPU, TAB_TEMPERATURA};

        if (!IsRectEmpty(&g_dashRawLogRect) && PtInRect(&g_dashRawLogRect, pt))
        {
            g_dashShowRawLog = !g_dashShowRawLog;
            MostrarAba(0);
            RedimensionarConteudo(hMainWindow);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (!IsRectEmpty(&g_dashHealthRect) && PtInRect(&g_dashHealthRect, pt))
        {
            SysLab_Open(GetParent(hwnd), 0);
            return 0;
        }
        if (!IsRectEmpty(&g_dashAllProcsRc) && PtInRect(&g_dashAllProcsRc, pt))
        {
            SendMessageA(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(TAB_PROCESSOS, BN_CLICKED), 0);
            return 0;
        }
        for (i = 0; i < 3; i++)
        {
            if (PtInRect(&g_dashProcSortRc[i], pt))
            {
                g_dashProcSort = i;
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        for (i = 0; i < g_dashProcRowCount; i++)
        {
            if (PtInRect(&g_dashProcRowRc[i], pt) && g_dashProcRowPid[i] > 4)
            {
                AbrirDetalheProcesso(g_dashProcRowPid[i], g_dashProcRowName[i]);
                return 0;
            }
        }
        for (i = 0; i < 8; i++)
        {
            if (PtInRect(&g_dashQuickActRc[i], pt))
            {
                if (i == 0) Dvr_Open(GetParent(hwnd));
                else if (i == 1) ControlCenter_Open(GetParent(hwnd), 0);
                else if (i == 2) ProfilesLab_Open(GetParent(hwnd));
                else if (i == 3) StorageLab_Open(GetParent(hwnd), 0);
                else if (i == 4) GeoRadar_PaletteAction(0);
                else if (i == 5) SendMessageA(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(ID_AUTOPILOT_SUITE, BN_CLICKED), 0);
                else if (i == 6) NetPro_Open(GetParent(hwnd), 0);
                else if (i == 7) CommandPalette_Open(GetParent(hwnd));
                return 0;
            }
        }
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
        HFONT fSmall = g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HFONT fSub   = g_fontSubheading ? g_fontSubheading : fSmall;
        HFONT fHead  = g_fontHeading ? g_fontHeading : fSub;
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
        oldFont = (HFONT)SelectObject(mem, fHead);
        SetTextColor(mem, g_ui.textPrimary);
        {
            RECT t = {16, 12, 200, 38};
            DrawTextA(mem, "System Overview", -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        }

        /* Live Status + Uptime badge next to title */
        {
            ULONGLONG upSec = GetTickCount64() / 1000ULL;
            unsigned upD = (unsigned)(upSec / 86400ULL);
            unsigned upH = (unsigned)((upSec % 86400ULL) / 3600ULL);
            unsigned upM = (unsigned)((upSec % 3600ULL) / 60ULL);
            char stTxt[96];
            COLORREF sCol = alertaGlobalAtivo ? g_ui.alertText : g_ui.okText;
            COLORREF sBg  = UiBlendColor(sCol, g_ui.bgWindow, 30);
            COLORREF sBd  = UiBlendColor(sCol, g_ui.border, 95);
            SIZE ssz = {0, 0};
            if (upD > 0)
                snprintf(stTxt, sizeof(stTxt), "%s  |  Up %ud %uh %um  |  %d procs",
                         alertaGlobalAtivo ? "ALERT" : "NOMINAL", upD, upH, upM, totalListaProcessos);
            else
                snprintf(stTxt, sizeof(stTxt), "%s  |  Up %uh %um  |  %d procs",
                         alertaGlobalAtivo ? "ALERT" : "NOMINAL", upH, upM, totalListaProcessos);
            SelectObject(mem, fSmall);
            GetTextExtentPoint32A(mem, stTxt, (int)strlen(stTxt), &ssz);
            if (196 + ssz.cx + 28 < client.right - 290)
            {
                RECT sr = {196, 14, 196 + ssz.cx + 26, 36};
                GraphDrawPill(mem, sr, sBg, sBd, sCol, stTxt, fSmall, 1, sCol);
            }
        }

        /* Right-aligned Header Pills: Raw Log toggle + Health Score | SysLab */
        {
            SystemHealthSnapshot hs;
            char hTxt[64];
            COLORREF hCol, hBg, hBd;
            SIZE hsz = {0, 0}, rsz = {0, 0};
            const char *rawTxt = g_dashShowRawLog ? "Visual View" : "Raw Log";
            int rx = client.right - 16;

            SelectObject(mem, fSmall);
            GetTextExtentPoint32A(mem, rawTxt, (int)strlen(rawTxt), &rsz);
            g_dashRawLogRect = (RECT){rx - rsz.cx - 20, 13, rx, 37};
            if (g_dashRawLogRect.left > 220)
            {
                COLORREF rBg = g_dashShowRawLog ? g_ui.bgNavActive : (g_dashHoverRawLog ? g_ui.bgBtnHover : g_ui.bgCard);
                COLORREF rBd = (g_dashShowRawLog || g_dashHoverRawLog) ? g_ui.accent : g_ui.border;
                COLORREF rFg = g_dashShowRawLog ? g_ui.accentHover : g_ui.textSecondary;
                GraphDrawPill(mem, g_dashRawLogRect, rBg, rBd, rFg, rawTxt, fSmall, 0, 0);
                rx = g_dashRawLogRect.left - 8;
            }
            else
                SetRectEmpty(&g_dashRawLogRect);

            HealthEngine_GetSnapshot(&hs);
            hCol = (hs.overallScore >= 85) ? g_ui.okText : (hs.overallScore >= 65 ? g_ui.warnText : g_ui.alertText);
            hBg  = UiBlendColor(hCol, g_ui.bgWindow, g_dashHealthHover ? 54 : 32);
            hBd  = g_dashHealthHover ? hCol : UiBlendColor(hCol, g_ui.border, 110);
            snprintf(hTxt, sizeof(hTxt), "Health %d/100 (%s)  |  SysLab", hs.overallScore, hs.grade);
            GetTextExtentPoint32A(mem, hTxt, (int)strlen(hTxt), &hsz);
            g_dashHealthRect = (RECT){rx - hsz.cx - 28, 13, rx, 37};
            if (g_dashHealthRect.left > 190)
                GraphDrawPill(mem, g_dashHealthRect, hBg, hBd, hCol, hTxt, fSmall, 1, hCol);
            else
                SetRectEmpty(&g_dashHealthRect);
        }

        cw = (client.right - 32 - gap * 2) / 3;
        if (cw < 100) cw = 100;

        /* Row 1 & 2: 6 Live Sparkline KPI Cards */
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
            {
                MEMORYSTATUSEX msx;
                msx.dwLength = sizeof(msx);
                if (GlobalMemoryStatusEx(&msx) && msx.ullTotalPhys > 0)
                {
                    double totG = (double)msx.ullTotalPhys / 1073741824.0;
                    double usdG = (double)(msx.ullTotalPhys - msx.ullAvailPhys) / 1073741824.0;
                    snprintf(g_cardSubTxt, sizeof(g_cardSubTxt), "%.1f / %.0f GB", usdG, totG);
                }
                snprintf(value, sizeof(value), "%.0f%%", ultimoRamPercent);
                DrawDashboardCardLively(mem, card, "Memory RAM", value,
                                        g_mainConfig.corGraficoRam, historico.ram,
                                        limiteRamPercent, 100.0, hov);
                break;
            }
            case 2:
                snprintf(value, sizeof(value), "%.1f MB/s", (ultimoDiskRead + ultimoDiskWrite) / 1048576.0);
                snprintf(g_cardSubTxt, sizeof(g_cardSubTxt), "R %.1f  W %.1f",
                         ultimoDiskRead / 1048576.0, ultimoDiskWrite / 1048576.0);
                DrawDashboardCardLively(mem, card, "Disk I/O", value,
                                        g_mainConfig.corGraficoDiscoRead, historico.diskRead,
                                        500.0 * 1048576.0, 0.0, hov);
                break;
            case 3:
                snprintf(value, sizeof(value), "%.1f MB/s", (ultimoNetDown + ultimoNetUp) / 1048576.0);
                snprintf(g_cardSubTxt, sizeof(g_cardSubTxt), "D %.1f  U %.1f",
                         ultimoNetDown / 1048576.0, ultimoNetUp / 1048576.0);
                DrawDashboardCardLively(mem, card, "Network", value,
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
                if (numZonasTemp > 0)
                    snprintf(g_cardSubTxt, sizeof(g_cardSubTxt), "%d sensor%s", numZonasTemp, numZonasTemp == 1 ? "" : "s");
                DrawDashboardCardLively(mem, card, "Temperature", value,
                                        RGB(245, 158, 11), historico.temp,
                                        85.0, 100.0, hov);
                break;
            }
        }

        /* Reset bottom-panel hit rects */
        g_dashProcRowCount = 0;
        SetRectEmpty(&g_dashAllProcsRc);
        for (i = 0; i < 3; i++) SetRectEmpty(&g_dashProcSortRc[i]);
        for (i = 0; i < 4; i++) SetRectEmpty(&g_dashQuickActRc[i]);

        /* Bottom Half: Polished Visual Bento Grid (replaces plain-text RichEdit) */
        if (!g_dashShowRawLog && client.bottom >= 340)
        {
            int topY = 230;
            int botY = client.bottom - 14;
            int availW = client.right - 32;
            int availH = botY - topY;
            int leftW = (availW * 53) / 100;
            int rightX = 16 + leftW + gap;
            int rightW = (client.right - 16) - rightX;
            RECT leftCard = {16, topY, 16 + leftW, botY};
            int healthH = (availH * 52) / 100;
            RECT healthCard = {rightX, topY, rightX + rightW, topY + healthH};
            RECT infraCard  = {rightX, topY + healthH + gap, rightX + rightW, botY};

            /* ----------------------------------------------------------- */
            /* LEFT CARD: Live Interactive Top Consumers Leaderboard       */
            /* ----------------------------------------------------------- */
            UiDrawElevatedCard(mem, leftCard, 12, g_ui.bgCard, g_ui.border, 0);
            {
                RECT hdr = {leftCard.left + 16, leftCard.top + 10, leftCard.left + 170, leftCard.top + 32};
                static const char *kSortLbl[3] = {"CPU", "RAM", "NET"};
                int sx = leftCard.right - 16;

                SelectObject(mem, fSub);
                SetTextColor(mem, g_ui.textPrimary);
                DrawTextA(mem, "Top Consumers", -1, &hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

                /* "All ->" link */
                SelectObject(mem, fSmall);
                SetRect(&g_dashAllProcsRc, sx - 52, leftCard.top + 11, sx, leftCard.top + 31);
                SetTextColor(mem, g_dashHoverAllProcs ? g_ui.accentHover : g_ui.accent);
                DrawTextA(mem, "All ->", -1, &g_dashAllProcsRc, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
                sx -= 62;

                /* Sort toggle pills (NET, RAM, CPU right-to-left) */
                for (i = 2; i >= 0; i--)
                {
                    int act = (g_dashProcSort == i);
                    int hov = (g_dashHoverSort == i);
                    RECT pr = {sx - 42, leftCard.top + 11, sx, leftCard.top + 31};
                    g_dashProcSortRc[i] = pr;
                    UiDrawRoundedRect(mem, pr, 6,
                                      act ? g_ui.accent : (hov ? g_ui.bgBtnHover : g_ui.bgWindow),
                                      act ? g_ui.accent : (hov ? g_ui.accent : g_ui.border), 1);
                    SetTextColor(mem, act ? RGB(255, 255, 255) : g_ui.textSecondary);
                    DrawTextA(mem, kSortLbl[i], -1, &pr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                    sx -= 46;
                }

                /* Subtle divider */
                {
                    HPEN dp = CreatePen(PS_SOLID, 1, UiBlendColor(g_ui.border, g_ui.bgCard, 140));
                    HPEN op = (HPEN)SelectObject(mem, dp);
                    MoveToEx(mem, leftCard.left + 12, leftCard.top + 39, NULL);
                    LineTo(mem, leftCard.right - 12, leftCard.top + 39);
                    SelectObject(mem, op);
                    DeleteObject(dp);
                }

                /* Sort top processes snapshot */
                {
                    const ProcessoInfo *ptrs[MAX_PROCESSES];
                    int nP = 0, rowH = 30, y = leftCard.top + 46;
                    int maxRows = (leftCard.bottom - 10 - y) / rowH;
                    double maxVal = 1.0;

                    if (maxRows > 12) maxRows = 12;
                    for (i = 0; i < totalListaProcessos && nP < MAX_PROCESSES; i++)
                        if (listaProcessos[i].pid > 4)
                            ptrs[nP++] = &listaProcessos[i];

                    if (nP > 1)
                        qsort(ptrs, (size_t)nP, sizeof(ptrs[0]),
                              g_dashProcSort == 0 ? DashCmpProcCpu : (g_dashProcSort == 1 ? DashCmpProcRam : DashCmpProcNet));

                    if (nP > 0)
                    {
                        maxVal = (g_dashProcSort == 0) ? ptrs[0]->cpuPercent
                               : (g_dashProcSort == 1) ? (double)ptrs[0]->memUsageMB
                                                       : (ptrs[0]->netDownBps + ptrs[0]->netUpBps);
                        if (maxVal < 1.0) maxVal = 1.0;
                    }

                    for (i = 0; i < nP && i < maxRows; i++)
                    {
                        const ProcessoInfo *p = ptrs[i];
                        RECT rRow = {leftCard.left + 10, y, leftCard.right - 10, y + rowH - 3};
                        int isHov = (g_dashHoverProcRow == i);
                        double v = (g_dashProcSort == 0) ? p->cpuPercent
                                 : (g_dashProcSort == 1) ? (double)p->memUsageMB
                                                         : (p->netDownBps + p->netUpBps);
                        double frac = (maxVal > 0.0) ? (v / maxVal) : 0.0;
                        COLORREF barCol = (g_dashProcSort == 0) ? g_mainConfig.corGraficoCpu
                                        : (g_dashProcSort == 1) ? g_mainConfig.corGraficoRam
                                                                : g_mainConfig.corGraficoNetDown;
                        char valTxt[40], rankTxt[8];

                        g_dashProcRowRc[g_dashProcRowCount] = rRow;
                        g_dashProcRowPid[g_dashProcRowCount] = p->pid;
                        strncpy_s(g_dashProcRowName[g_dashProcRowCount], MAX_PATH, p->exeFile, _TRUNCATE);
                        g_dashProcRowCount++;

                        if (isHov)
                            UiDrawRoundedRect(mem, rRow, 6, g_ui.bgNavHover, g_ui.accent, 1);

                        /* Rank pill */
                        {
                            RECT rk = {rRow.left + 6, rRow.top + 5, rRow.left + 24, rRow.bottom - 5};
                            UiDrawRoundedRect(mem, rk, 4,
                                              i == 0 ? UiBlendColor(barCol, g_ui.bgCard, 65) : g_ui.bgWindow,
                                              i == 0 ? barCol : g_ui.border, 1);
                            snprintf(rankTxt, sizeof(rankTxt), "%d", i + 1);
                            SetTextColor(mem, i == 0 ? barCol : g_ui.textMuted);
                            DrawTextA(mem, rankTxt, -1, &rk, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                        }

                        /* Process name + PID */
                        {
                            char nm[288];
                            int nameEnd = rRow.left + ((rRow.right - rRow.left) * 52) / 100;
                            RECT nr = {rRow.left + 32, rRow.top, nameEnd, rRow.bottom};
                            snprintf(nm, sizeof(nm), "%s  (%lu)", p->exeFile, (unsigned long)p->pid);
                            SetTextColor(mem, g_ui.textPrimary);
                            DrawTextA(mem, nm, -1, &nr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

                            /* Proportional bar */
                            {
                                int barL = nameEnd + 8;
                                int barR = rRow.right - 84;
                                if (barR > barL + 24)
                                {
                                    RECT bTrk = {barL, rRow.top + 10, barR, rRow.bottom - 10};
                                    RECT bFil = bTrk;
                                    COLORREF trkCol = UiBlendColor(g_ui.border, g_ui.bgCard, 130);
                                    if (frac < 0.04 && v > 0.0) frac = 0.04;
                                    if (frac > 1.0) frac = 1.0;
                                    bFil.right = bTrk.left + (int)((bTrk.right - bTrk.left) * frac);
                                    UiDrawRoundedRect(mem, bTrk, 3, trkCol, trkCol, 0);
                                    if (v > 0.0)
                                        UiDrawRoundedRect(mem, bFil, 3, barCol, barCol, 0);
                                }
                            }
                        }

                        /* Right-aligned metric value */
                        if (g_dashProcSort == 0)
                            snprintf(valTxt, sizeof(valTxt), "%.1f%%", p->cpuPercent);
                        else if (g_dashProcSort == 1)
                            snprintf(valTxt, sizeof(valTxt), "%lu MB", (unsigned long)p->memUsageMB);
                        else if (v >= 1048576.0)
                            snprintf(valTxt, sizeof(valTxt), "%.1f MB/s", v / 1048576.0);
                        else
                            snprintf(valTxt, sizeof(valTxt), "%.0f KB/s", v / 1024.0);
                        {
                            RECT vr = {rRow.right - 80, rRow.top, rRow.right - 8, rRow.bottom};
                            SetTextColor(mem, g_ui.textPrimary);
                            DrawTextA(mem, valTxt, -1, &vr, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
                        }

                        y += rowH;
                    }
                }
            }

            /* ----------------------------------------------------------- */
            /* TOP-RIGHT CARD: System Health Subsystems & Live CPU Cores   */
            /* ----------------------------------------------------------- */
            UiDrawElevatedCard(mem, healthCard, 12, g_ui.bgCard, g_ui.border, 0);
            {
                SystemHealthSnapshot hs;
                COLORREF hCol;
                int subVals[6];
                static const char *subNames[6] = {"CPU", "RAM", "Thermal", "Disk", "Net", "Security"};
                int hasCores = (numNucleosMonitorizados > 0 && (healthCard.bottom - healthCard.top) >= 135);
                int subAreaBot = hasCores ? (healthCard.bottom - 48) : (healthCard.bottom - 10);

                HealthEngine_GetSnapshot(&hs);
                hCol = (hs.overallScore >= 85) ? g_ui.okText : (hs.overallScore >= 65 ? g_ui.warnText : g_ui.alertText);
                subVals[0] = hs.cpuScore;
                subVals[1] = hs.ramScore;
                subVals[2] = hs.thermalScore;
                subVals[3] = hs.diskScore;
                subVals[4] = hs.netScore;
                subVals[5] = hs.securityScore;

                {
                    RECT hdr = {healthCard.left + 16, healthCard.top + 10, healthCard.right - 16, healthCard.top + 30};
                    SelectObject(mem, fSub);
                    SetTextColor(mem, g_ui.textPrimary);
                    DrawTextA(mem, "System Health & Subsystems", -1, &hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
                }

                /* Left Grade Badge */
                {
                    RECT gb = {healthCard.left + 16, healthCard.top + 38, healthCard.left + 96, subAreaBot - 6};
                    if (gb.bottom - gb.top > 74) gb.bottom = gb.top + 74;
                    UiDrawRoundedRect(mem, gb, 10, UiBlendColor(hCol, g_ui.bgCard, 34), hCol, 1);
                    SelectObject(mem, g_fontMetric ? g_fontMetric : fHead);
                    SetTextColor(mem, hCol);
                    {
                        RECT gr = {gb.left, gb.top + 6, gb.right, gb.bottom - 20};
                        DrawTextA(mem, hs.grade, -1, &gr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                    }
                    SelectObject(mem, fSmall);
                    SetTextColor(mem, g_ui.textSecondary);
                    {
                        char scTxt[24];
                        RECT sr = {gb.left, gb.bottom - 22, gb.right, gb.bottom - 4};
                        snprintf(scTxt, sizeof(scTxt), "%d / 100", hs.overallScore);
                        DrawTextA(mem, scTxt, -1, &sr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                    }
                }

                /* 6 Subsystem Mini Bars (2 columns x 3 rows) */
                SelectObject(mem, fSmall);
                {
                    int bx0 = healthCard.left + 110;
                    int bwTotal = healthCard.right - 16 - bx0;
                    int colW = (bwTotal - 12) / 2;
                    for (i = 0; i < 6 && colW > 60; i++)
                    {
                        int c = i % 2, r = i / 2;
                        int x0 = bx0 + c * (colW + 12);
                        int y0 = healthCard.top + 38 + r * 25;
                        int sc = subVals[i];
                        COLORREF sCol = (sc >= 85) ? g_ui.okText : (sc >= 65 ? g_ui.warnText : g_ui.alertText);
                        char sTxt[12];
                        RECT lr = {x0, y0, x0 + colW - 28, y0 + 14};
                        RECT vr = {x0 + colW - 28, y0, x0 + colW, y0 + 14};
                        RECT trk = {x0, y0 + 16, x0 + colW, y0 + 21};
                        RECT fil = trk;
                        if (y0 + 22 > subAreaBot) break;

                        SetTextColor(mem, g_ui.textSecondary);
                        DrawTextA(mem, subNames[i], -1, &lr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
                        snprintf(sTxt, sizeof(sTxt), "%d", sc);
                        SetTextColor(mem, sCol);
                        DrawTextA(mem, sTxt, -1, &vr, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);

                        UiDrawRoundedRect(mem, trk, 2, UiBlendColor(g_ui.border, g_ui.bgCard, 130), g_ui.border, 0);
                        fil.right = trk.left + ((trk.right - trk.left) * sc) / 100;
                        if (fil.right > fil.left + 2)
                            UiDrawRoundedRect(mem, fil, 2, sCol, sCol, 0);
                    }
                }

                /* Live Per-Core CPU Activity Mini-Bars across bottom of Health Card */
                if (hasCores)
                {
                    int nCores = numNucleosMonitorizados > 32 ? 32 : numNucleosMonitorizados;
                    int cx0 = healthCard.left + 16;
                    int cwAll = healthCard.right - 32 - cx0 + 16;
                    int barGap = (nCores > 16) ? 2 : 3;
                    int bW = (cwAll - (nCores - 1) * barGap) / nCores;
                    int barTop = healthCard.bottom - 34;
                    int barBot = healthCard.bottom - 10;
                    int barH = barBot - barTop;

                    if (bW >= 3 && barH >= 12)
                    {
                        RECT cl = {cx0, barTop - 14, healthCard.right - 16, barTop - 1};
                        char cLbl[48];
                        snprintf(cLbl, sizeof(cLbl), "Per-Core CPU Activity (%d logical cores)", numNucleosMonitorizados);
                        SetTextColor(mem, g_ui.textMuted);
                        DrawTextA(mem, cLbl, -1, &cl, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

                        for (i = 0; i < nCores; i++)
                        {
                            double cv = coresCpuAtuais[i];
                            int x = cx0 + i * (bW + barGap);
                            int fh;
                            RECT trk = {x, barTop, x + bW, barBot};
                            COLORREF cCol;
                            if (cv < 0.0) cv = 0.0;
                            if (cv > 100.0) cv = 100.0;
                            cCol = (cv >= 85.0) ? g_ui.alertText : (cv >= 60.0 ? g_ui.warnText : g_mainConfig.corGraficoCpu);
                            fh = (int)((cv / 100.0) * barH);
                            if (fh < 2 && cv > 0.5) fh = 2;
                            UiDrawRoundedRect(mem, trk, 2, UiBlendColor(g_ui.border, g_ui.bgCard, 110), g_ui.border, 0);
                            if (fh > 0)
                            {
                                RECT fil = {x, barBot - fh, x + bW, barBot};
                                UiDrawRoundedRect(mem, fil, 2, cCol, cCol, 0);
                            }
                        }
                    }
                }
            }

            /* ----------------------------------------------------------- */
            /* BOTTOM-RIGHT CARD: Storage, Connectivity & Quick Actions    */
            /* ----------------------------------------------------------- */
            UiDrawElevatedCard(mem, infraCard, 12, g_ui.bgCard, g_ui.border, 0);
            DashRefreshDrives();
            {
                int y = infraCard.top + 10;
                int x0 = infraCard.left + 16;
                int x1 = infraCard.right - 16;
                PingEstado pe;
                WifiEstado we;

                SelectObject(mem, fSub);
                SetTextColor(mem, g_ui.textPrimary);
                {
                    RECT hdr = {x0, y, x1, y + 20};
                    DrawTextA(mem, "Storage, Connectivity, Quick Actions", -1, &hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
                }
                y += 26;

                /* Mounted Fixed Drives with sleek usage bars */
                SelectObject(mem, fSmall);
                for (i = 0; i < g_dashDriveCount && (y + 22 < infraCard.bottom - 58); i++)
                {
                    const DashDriveInfo *d = &g_dashDrives[i];
                    char dLbl[64], dPct[24];
                    COLORREF dCol = (d->pctUsed >= 90.0) ? g_ui.alertText
                                  : (d->pctUsed >= 78.0) ? g_ui.warnText
                                                         : g_mainConfig.corGraficoDiscoRead;
                    RECT lr = {x0, y, x1 - 46, y + 13};
                    RECT pr = {x1 - 46, y, x1, y + 13};
                    RECT trk = {x0, y + 15, x1, y + 20};
                    RECT fil = trk;

                    snprintf(dLbl, sizeof(dLbl), "Drive %c:   %.0f GB free of %.0f GB", d->letter, d->freeGB, d->totalGB);
                    snprintf(dPct, sizeof(dPct), "%.0f%%", d->pctUsed);
                    SetTextColor(mem, g_ui.textSecondary);
                    DrawTextA(mem, dLbl, -1, &lr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                    SetTextColor(mem, dCol);
                    DrawTextA(mem, dPct, -1, &pr, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);

                    UiDrawRoundedRect(mem, trk, 2, UiBlendColor(g_ui.border, g_ui.bgCard, 130), g_ui.border, 0);
                    fil.right = trk.left + (int)(((double)(trk.right - trk.left) * d->pctUsed) / 100.0);
                    if (fil.right > fil.left + 2)
                        UiDrawRoundedRect(mem, fil, 2, dCol, dCol, 0);
                    y += 25;
                }

                /* Connectivity, DVR & Bottleneck live telemetry strip */
                PingWifiObter(&pe, &we);
                if (y + 18 <= infraCard.bottom - 66)
                {
                    char connTxt[200], pingStr[24], profName[32], bnTxt[48];
                    int bnSev = 0;
                    RECT cr = {x0, infraCard.bottom - 84, x1, infraCard.bottom - 66};
                    if (pe.ativo && !pe.semGateway && pe.ultimoMs >= 0.0)
                        snprintf(pingStr, sizeof(pingStr), "%.0f ms", pe.ultimoMs);
                    else
                        strcpy_s(pingStr, sizeof(pingStr), "-");
                    ProfilesLab_GetActiveProfileName(profName, sizeof(profName));
                    ProfilesLab_GetBottleneckSummary(bnTxt, sizeof(bnTxt), &bnSev);
                    snprintf(connTxt, sizeof(connTxt),
                             "DVR: %s (%df)  |  %s  |  %s  |  Ping %s",
                             Dvr_IsRecording() ? "REC" : "PAUSED", Dvr_GetFrameCount(),
                             profName, bnTxt, pingStr);
                    SetTextColor(mem, (bnSev >= 2) ? g_ui.alertText : ((bnSev == 1) ? g_ui.warnText : g_ui.textMuted));
                    DrawTextA(mem, connTxt, -1, &cr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                }

                /* 8 Clickable Quick Action Buttons (2 rows x 4 suites) */
                {
                    static const char *kQaLbl[8] = {
                        "DVR (Ctrl+T)", "Internals (U)", "Bottleneck (B)", "Storage (H)",
                        "3D Globe", "AutoPilot", "NetPro", "Cmd (Ctrl+P)"
                    };
                    COLORREF kQaCol[8] = {
                        RGB(239, 68, 68), RGB(245, 158, 11), RGB(236, 72, 153), RGB(6, 182, 212),
                        RGB(14, 165, 233), RGB(16, 185, 129), RGB(99, 102, 241), g_ui.accent
                    };
                    int qGap = 6;
                    int qW = ((x1 - x0) - qGap * 3) / 4;
                    int rowH = 24;
                    int row1Top = infraCard.bottom - 60;
                    int row2Top = infraCard.bottom - 32;
                    for (i = 0; i < 8 && qW > 40; i++)
                    {
                        int col = i % 4;
                        int top = (i < 4) ? row1Top : row2Top;
                        RECT qr = {x0 + col * (qW + qGap), top, x0 + col * (qW + qGap) + qW, top + rowH};
                        int hov = (g_dashHoverQuick == i);
                        g_dashQuickActRc[i] = qr;
                        UiDrawRoundedRect(mem, qr, 6,
                                          hov ? kQaCol[i] : UiBlendColor(kQaCol[i], g_ui.bgCard, g_ui.isDark ? 42 : 24),
                                          kQaCol[i], 1);
                        SetTextColor(mem, hov ? RGB(255, 255, 255) : g_ui.textPrimary);
                        DrawTextA(mem, kQaLbl[i], -1, &qr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                    }
                }
            }
        }
        else
        {
            RECT st = {16, 224, client.right - 16, 256};
            char txt[256];
            snprintf(txt, sizeof(txt),
                     "Top process: %.1f%% CPU   |   Samples: %d   |   Click a card to open the detailed chart   |   Raw Log mode active",
                     processoCpuAtual, historico.count);
            SelectObject(mem, fSmall);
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

/* ------------------------------------------------------------------------- */
/* Latency + Wi-Fi elevated sub-cards (Network tab bottom row)               */
/* ------------------------------------------------------------------------- */

static void DrawLatencySeries(HDC hdc, RECT rc, int start, int count,
                              double maxY, COLORREF cor, int thickness)
{
    static POINT pts[HISTORICO_PONTOS];
    HPEN pen = CreatePen(PS_SOLID, thickness, cor);
    HPEN penLoss = CreatePen(PS_SOLID, 1, g_ui.alertText);
    HPEN oldPen;
    int i, n = 0;

    if (!pen || !penLoss || count <= 0 || maxY <= 0.0 || count > HISTORICO_PONTOS)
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
            if (n >= 2)
                Polyline(hdc, pts, n);
            n = 0;
            continue;
        }
        if (v < 0.0) /* lost packet vertical marker */
        {
            if (n >= 2)
                Polyline(hdc, pts, n);
            n = 0;
            SelectObject(hdc, penLoss);
            MoveToEx(hdc, x, rc.bottom, NULL);
            LineTo(hdc, x, rc.top);
            SelectObject(hdc, pen);
            continue;
        }
        if (v > maxY)
            v = maxY;
        pts[n].x = x;
        pts[n].y = rc.bottom - (int)((v / maxY) * (rc.bottom - rc.top));
        n++;
    }
    if (n >= 2)
        Polyline(hdc, pts, n);

    SelectObject(hdc, oldPen);
    DeleteObject(pen);
    DeleteObject(penLoss);
}

static void DesenharPainelLatenciaWifi(HDC hdc, RECT area, RECT upperPlot,
                                       int viewStart, int viewCount)
{
    PingEstado p;
    WifiEstado w;
    RECT latCard, wifiCard, pr;
    HFONT oldFont;
    int gap = 12;
    int totalW = area.right - area.left;
    int latW;
    double maxY = 40.0;
    int i;
    char txt[160];
    GraphViewState *vw = &g_graphViews[GRAPH_NET];
    COLORREF latCol = g_ui.okText;

    SetRectEmpty(&g_pingTitleRect);
    if (area.bottom - area.top < 120 || totalW < 280 || viewCount <= 0)
        return;

    PingWifiObter(&p, &w);

    latW = (totalW >= 540) ? ((totalW - gap) * 60) / 100 : totalW;
    latCard = (RECT){area.left, area.top, area.left + latW, area.bottom};
    wifiCard = (RECT){latCard.right + gap, area.top, area.right, area.bottom};

    /* ---- Latency card ---- */
    UiDrawElevatedCard(hdc, latCard, 12, g_mainConfig.corFundoGrafico, g_ui.border, 0);

    oldFont = (HFONT)SelectObject(hdc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);

    {
        RECT tr = {latCard.left + 16, latCard.top + 10, latCard.left + 180, latCard.top + 32};
        SetTextColor(hdc, g_mainConfig.corTextoGrafico);
        DrawTextA(hdc, "Latency (Ping)", -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    /* Clickable target selector pill */
    {
        const char *alvo = p.ativo ? p.alvoNome : g_pingAlvoNome[g_pingAlvoIdx % PING_ALVOS];
        char pillTxt[96];
        SIZE psz = {0, 0};
        RECT targetRc;

        snprintf(pillTxt, sizeof(pillTxt), "Target: %s", alvo);
        SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        GetTextExtentPoint32A(hdc, pillTxt, (int)strlen(pillTxt), &psz);

        targetRc.right = latCard.right - 14;
        targetRc.left = targetRc.right - psz.cx - 24;
        if (targetRc.left < latCard.left + 140)
            targetRc.left = latCard.left + 140;
        targetRc.top = latCard.top + 10;
        targetRc.bottom = latCard.top + 32;

        GraphDrawPill(hdc, targetRc,
                      g_pingTargetHover ? g_ui.bgBtnHover : g_ui.bgBtn,
                      g_pingTargetHover ? g_ui.borderHover : g_ui.border,
                      g_ui.textPrimary, pillTxt, g_fontSmall, 0, 0);
        g_pingTitleRect = targetRc;
    }

    /* Stats line */
    SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    {
        RECT st = {latCard.left + 16, latCard.top + 35, latCard.right - 16, latCard.top + 52};
        if (p.ativo && !p.semGateway && !isnan(p.ultimoMs))
        {
            char ult[32];
            if (p.ultimoMs < 0.0)
                snprintf(ult, sizeof(ult), "lost");
            else if (p.ultimoMs < 1.0)
                snprintf(ult, sizeof(ult), "<1 ms");
            else
                snprintf(ult, sizeof(ult), "%.0f ms", p.ultimoMs);
            snprintf(txt, sizeof(txt),
                     "Current %s | Min %.0f | Avg %.1f | Max %.0f ms | Jitter %.1f | Loss %.1f%% (%lu/%lu)",
                     ult, p.minMs, p.mediaMs, p.maxMs, p.jitterMs, p.perdaJanela,
                     p.enviados - p.recebidos, p.enviados);
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextA(hdc, txt, -1, &st, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        else if (p.ativo && p.semGateway)
        {
            SetTextColor(hdc, g_ui.alertText);
            DrawTextA(hdc, "Gateway not found - click Target to switch", -1, &st,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        else
        {
            SetTextColor(hdc, g_ui.textMuted);
            DrawTextA(hdc, "Waiting for ICMP samples...", -1, &st,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    }

    /* Latency plot rect */
    pr.left = latCard.left + 60;
    pr.top = latCard.top + 58;
    pr.right = latCard.right - 18;
    pr.bottom = latCard.bottom - 26;

    if (pr.bottom - pr.top >= 36 && pr.right - pr.left >= 80)
    {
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

        DrawSeriesAreaView(hdc, pr, historico.ping, viewStart, viewCount,
                           maxY, latCol, g_mainConfig.corFundoGrafico);
        DrawGraphGridEx(hdc, pr, maxY, UNIT_MS);
        DrawLatencySeries(hdc, pr, viewStart, viewCount, maxY, latCol,
                          g_mainConfig.espessuraLinhas);
        DrawTimeLabelsView(hdc, pr, viewStart, viewCount);

        /* Synchronized crosshair with upper traffic graph */
        if (vw->isHovering && vw->hoverX >= upperPlot.left && vw->hoverX <= upperPlot.right)
        {
            double ratio = (double)(vw->hoverX - upperPlot.left) / (double)(upperPlot.right - upperPlot.left);
            int x = pr.left + (int)(ratio * (pr.right - pr.left));
            int off = (int)(ratio * (viewCount - 1));
            double v = historico.ping[HistoricoIndex(viewStart + off)];
            HPEN cp = CreatePen(PS_DOT, 1, g_ui.borderHover);
            HPEN op = (HPEN)SelectObject(hdc, cp);

            MoveToEx(hdc, x, pr.top, NULL);
            LineTo(hdc, x, pr.bottom);
            SelectObject(hdc, op);
            DeleteObject(cp);

            if (isnan(v))
                snprintf(txt, sizeof(txt), "no data");
            else if (v < 0.0)
                snprintf(txt, sizeof(txt), "lost");
            else
                snprintf(txt, sizeof(txt), "%.0f ms", v);

            {
                SIZE tsz = {0, 0};
                RECT tr;
                GetTextExtentPoint32A(hdc, txt, (int)strlen(txt), &tsz);
                tr.left = (x + 8 + tsz.cx + 16 > pr.right) ? (x - tsz.cx - 22) : (x + 8);
                tr.right = tr.left + tsz.cx + 16;
                tr.top = pr.top + 4;
                tr.bottom = pr.top + 24;
                GraphDrawPill(hdc, tr, g_ui.tooltipBg, g_ui.tooltipBorder,
                              (v < 0.0) ? g_ui.alertText : g_ui.tooltipText,
                              txt, g_fontSmall, 0, 0);
            }
        }
    }

    /* ---- Wi-Fi card ---- */
    if (wifiCard.right - wifiCard.left >= 180)
    {
        int wl = wifiCard.left + 16;
        int wr = wifiCard.right - 16;
        int y = wifiCard.top + 10;

        UiDrawElevatedCard(hdc, wifiCard, 12, g_mainConfig.corFundoGrafico, g_ui.border, 0);

        SelectObject(hdc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(hdc, g_mainConfig.corTextoGrafico);
        {
            RECT tr = {wl, y, wr - 96, y + 22};
            DrawTextA(hdc, "Wi-Fi", -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }

        /* Connection status badge */
        {
            const char *stTxt = !w.adaptador ? "No adapter" : (w.ligado ? "Connected" : "Offline");
            COLORREF sBg = (!w.adaptador || !w.ligado) ? g_ui.bgInput : g_ui.okBg;
            COLORREF sFg = (!w.adaptador || !w.ligado) ? g_ui.textMuted : g_ui.okText;
            COLORREF sBd = (!w.adaptador || !w.ligado) ? g_ui.border : UiBlendColor(sFg, sBg, 80);
            RECT sb = {wr - 92, y + 1, wr, y + 21};
            GraphDrawPill(hdc, sb, sBg, sBd, sFg, stTxt, g_fontSmall, w.ligado, sFg);
        }

        SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        y = wifiCard.top + 38;

        if (!w.adaptador)
        {
            RECT nr = {wl, y, wr, y + 36};
            SetTextColor(hdc, g_ui.textMuted);
            DrawTextA(hdc, "No Wi-Fi adapter detected\n(or WLAN service stopped)",
                      -1, &nr, DT_LEFT | DT_WORDBREAK);
        }
        else if (!w.ligado)
        {
            RECT nr = {wl, y, wr, y + 18};
            RECT ar = {wl, y + 20, wr, y + 38};
            SetTextColor(hdc, g_ui.textSecondary);
            DrawTextA(hdc, "Adapter disconnected", -1, &nr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            SetTextColor(hdc, g_ui.textMuted);
            DrawTextA(hdc, w.adaptadorNome, -1, &ar, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        else
        {
            RECT bar, bf, sparkBox, sparkPlot;
            COLORREF cb = w.qualidade >= 60 ? g_ui.okText
                          : w.qualidade >= 35 ? g_ui.warnText
                                              : g_ui.alertText;

            {
                RECT sr = {wl, y, wr, y + 18};
                snprintf(txt, sizeof(txt), "%s", w.ssid);
                SelectObject(hdc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(hdc, g_ui.textPrimary);
                DrawTextA(hdc, txt, -1, &sr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            }

            SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            {
                RECT qr = {wl, y + 20, wr, y + 36};
                snprintf(txt, sizeof(txt), "Signal %d%%  (~%.0f dBm)", w.qualidade, w.dbm);
                SetTextColor(hdc, g_ui.textSecondary);
                DrawTextA(hdc, txt, -1, &qr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            }

            bar = (RECT){wl, y + 40, wr, y + 47};
            bf = bar;
            bf.right = bar.left + ((bar.right - bar.left) * w.qualidade) / 100;
            UiDrawRoundedRect(hdc, bar, 4,
                              UiBlendColor(g_ui.border, g_mainConfig.corFundoGrafico, 160),
                              UiBlendColor(g_ui.border, g_mainConfig.corFundoGrafico, 160), 0);
            if (bf.right > bf.left + 3)
                UiDrawRoundedRect(hdc, bf, 4, cb, cb, 0);

            {
                RECT sp = {wl, y + 53, wr, y + 69};
                RECT ph = {wl, y + 70, wr, y + 86};
                snprintf(txt, sizeof(txt), "Link: RX %lu / TX %lu Mbps",
                         (unsigned long)(w.rxKbps / 1000), (unsigned long)(w.txKbps / 1000));
                SetTextColor(hdc, g_ui.textSecondary);
                DrawTextA(hdc, txt, -1, &sp, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

                snprintf(txt, sizeof(txt), "%s  |  %s", WifiPhyNome(w.phy), WifiAuthNome(w.auth));
                SetTextColor(hdc, g_ui.textMuted);
                DrawTextA(hdc, txt, -1, &ph, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            }

            sparkBox = (RECT){wl, y + 92, wr, wifiCard.bottom - 14};
            if (sparkBox.bottom - sparkBox.top >= 34)
            {
                UiDrawRoundedRect(hdc, sparkBox, 8, g_ui.bgInput, g_ui.border, 1);
                {
                    RECT sl = {sparkBox.left + 8, sparkBox.top + 3, sparkBox.right - 8, sparkBox.top + 17};
                    SetTextColor(hdc, g_ui.textMuted);
                    DrawTextA(hdc, "Signal history (%)", -1, &sl, DT_LEFT | DT_SINGLELINE);
                }
                sparkPlot = (RECT){sparkBox.left + 6, sparkBox.top + 18, sparkBox.right - 6, sparkBox.bottom - 5};
                if (sparkPlot.bottom - sparkPlot.top >= 10)
                {
                    DrawSeriesAreaView(hdc, sparkPlot, historico.wifiSinal, viewStart, viewCount,
                                       100.0, cb, g_ui.bgInput);
                    DrawSeriesView(hdc, sparkPlot, historico.wifiSinal, viewStart, viewCount,
                                   100.0, cb, 2);
                }
            }
        }
    }

    SelectObject(hdc, oldFont);
}

/* ------------------------------------------------------------------------- */
/* CPU Clock secondary axis & Per-Core mini-cards                            */
/* ------------------------------------------------------------------------- */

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
    static POINT pts[HISTORICO_PONTOS];
    HPEN pen, oldPen;
    HFONT oldFont;
    int i, n = 0;

    if (count <= 0 || maxMHz <= 0.0 || count > HISTORICO_PONTOS)
        return;

    pen = CreatePen(PS_SOLID, g_mainConfig.espessuraLinhas, color);
    if (!pen)
        return;
    oldPen = (HPEN)SelectObject(hdc, pen);

    for (i = 0; i < count; i++)
    {
        double value = historico.cpuFreqMHz[HistoricoIndex(start + i)];
        int x, y;
        if (isnan(value) || value <= 0.0)
        {
            if (n >= 2)
                Polyline(hdc, pts, n);
            n = 0;
            continue;
        }
        if (value > maxMHz)
            value = maxMHz;
        x = rc.left + (count == 1 ? 0 : (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));
        y = rc.bottom - (int)((value / maxMHz) * (rc.bottom - rc.top));
        pts[n].x = x;
        pts[n].y = y;
        n++;
    }
    if (n >= 2)
        Polyline(hdc, pts, n);

    SelectObject(hdc, oldPen);
    DeleteObject(pen);

    oldFont = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);

    for (i = 0; i <= 4; i++)
    {
        char label[24];
        double ghz = (maxMHz / 1000.0) * (1.0 - (double)i / 4.0);
        int y = rc.top + ((rc.bottom - rc.top) * i) / 4;
        RECT lr = {rc.right + 6, y - 8, rc.right + 52, y + 8};
        snprintf(label, sizeof(label), "%.1f G", ghz);
        DrawTextA(hdc, label, -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(hdc, oldFont);
}

static void DrawCpuCoreCards(HDC hdc, RECT area, int viewStart, int viewCount)
{
    int nCores = numNucleosMonitorizados;
    int cols, rows;
    int gap = 8;
    int cw, ch;
    int i;
    HFONT oldF;

    if (nCores <= 0 || area.bottom - area.top < 54 || area.right - area.left < 160)
        return;

    /* Elevated container for logical cores */
    UiDrawElevatedCard(hdc, area, 12, g_mainConfig.corFundoGrafico, g_ui.border, 0);

    oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);
    {
        char hdr[64];
        RECT hr = {area.left + 14, area.top + 6, area.right - 14, area.top + 22};
        snprintf(hdr, sizeof(hdr), "Logical Cores (%d)", nCores);
        SetTextColor(hdc, g_ui.textSecondary);
        DrawTextA(hdc, hdr, -1, &hr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    cols = (nCores <= 4) ? nCores : (nCores <= 8 ? 4 : (nCores <= 16 ? 8 : 8));
    rows = (nCores + cols - 1) / cols;
    {
        int innerL = area.left + 12;
        int innerT = area.top + 26;
        int innerW = (area.right - area.left) - 24;
        int innerH = (area.bottom - innerT) - 10;
        cw = (innerW - gap * (cols - 1)) / cols;
        ch = (innerH - gap * (rows - 1)) / rows;
        if (cw < 48 || ch < 26)
        {
            SelectObject(hdc, oldF);
            return;
        }

        for (i = 0; i < nCores; i++)
        {
            int col = i % cols;
            int row = i / cols;
            RECT sr = {
                innerL + col * (cw + gap),
                innerT + row * (ch + gap),
                innerL + col * (cw + gap) + cw,
                innerT + row * (ch + gap) + ch};
            RECT plot = {sr.left + 4, sr.top + 18, sr.right - 4, sr.bottom - 4};
            double cur = (historico.count > 0) ? historico.core[i][HistoricoIndex(historico.count - 1)] : 0.0;
            COLORREF colCore = g_mainConfig.corGraficoCore;
            char lbl[16], pctTxt[16];

            if (isnan(cur) || cur < 0.0) cur = 0.0;
            if (cur >= limiteCpuPercent)
                colCore = g_ui.alertText;
            else if (cur >= limiteCpuPercent * 0.85)
                colCore = g_ui.warnText;

            UiDrawRoundedRect(hdc, sr, 8, g_ui.bgInput, g_ui.border, 1);

            if (plot.bottom > plot.top + 6)
            {
                DrawSeriesAreaView(hdc, plot, historico.core[i], viewStart, viewCount,
                                   100.0, colCore, g_ui.bgInput);
                DrawSeriesView(hdc, plot, historico.core[i], viewStart, viewCount,
                               100.0, colCore, 1);
            }

            snprintf(lbl, sizeof(lbl), "C%d", i);
            snprintf(pctTxt, sizeof(pctTxt), "%.0f%%", cur);
            {
                RECT tr = {sr.left + 6, sr.top + 2, sr.right - 6, sr.top + 17};
                SetTextColor(hdc, g_ui.textMuted);
                DrawTextA(hdc, lbl, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                SetTextColor(hdc, g_ui.textPrimary);
                DrawTextA(hdc, pctTxt, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }
        }
    }

    SelectObject(hdc, oldF);
}

/* ------------------------------------------------------------------------- */
/* Storage Health (S.M.A.R.T. / NVMe) Fluent panel (Disk tab bottom row)     */
/* ------------------------------------------------------------------------- */

static void DrawDiskHealthPanel(HDC hdc, RECT area)
{
    int count = g_diskHealthCount;
    int cols, rows, gap = 10;
    int innerL, innerT, innerW, innerH, cw, ch;
    int i;
    HFONT oldF;

    SetRectEmpty(&g_diskRefreshRect);
    if (count <= 0 || area.bottom - area.top < 96 || area.right - area.left < 220)
        return;

    UiDrawElevatedCard(hdc, area, 12, g_mainConfig.corFundoGrafico, g_ui.border, 0);

    oldF = (HFONT)SelectObject(hdc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);

    {
        char hdr[80];
        RECT hr = {area.left + 16, area.top + 8, area.right - 110, area.top + 30};
        snprintf(hdr, sizeof(hdr), "Storage Health (S.M.A.R.T. / NVMe)  -  %d %s",
                 count, count == 1 ? "drive" : "drives");
        SetTextColor(hdc, g_mainConfig.corTextoGrafico);
        DrawTextA(hdc, hdr, -1, &hr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    /* Clickable Refresh pill */
    {
        RECT rr = {area.right - 88, area.top + 9, area.right - 14, area.top + 29};
        GraphDrawPill(hdc, rr,
                      g_diskRefreshHover ? g_ui.bgBtnHover : g_ui.bgBtn,
                      g_diskRefreshHover ? g_ui.borderHover : g_ui.border,
                      g_ui.textPrimary, "Refresh", g_fontSmall, 0, 0);
        g_diskRefreshRect = rr;
    }

    cols = (count <= 3) ? count : 3;
    if (area.right - area.left < 620 && cols > 2)
        cols = 2;
    rows = (count + cols - 1) / cols;

    innerL = area.left + 14;
    innerT = area.top + 36;
    innerW = (area.right - area.left) - 28;
    innerH = (area.bottom - innerT) - 12;
    cw = (innerW - gap * (cols - 1)) / cols;
    ch = (innerH - gap * (rows - 1)) / rows;

    if (cw >= 140 && ch >= 58)
    {
        for (i = 0; i < count; i++)
        {
            const DiskHealthInfo *d = &g_diskHealth[i];
            int col = i % cols;
            int row = i / cols;
            RECT dc = {
                innerL + col * (cw + gap),
                innerT + row * (ch + gap),
                innerL + col * (cw + gap) + cw,
                innerT + row * (ch + gap) + ch};
            COLORREF stBg, stFg, stBd;
            COLORREF tempCol = g_ui.textPrimary;
            char capTxt[32], metaTxt[96], tempTxt[24];
            int y = dc.top + 7;

            if (d->status == 2)
            {
                stBg = g_ui.alertBg;
                stFg = g_ui.alertText;
            }
            else if (d->status == 1)
            {
                stBg = UiBlendColor(g_ui.warnText, g_ui.bgInput, g_ui.isDark ? 45 : 32);
                stFg = g_ui.warnText;
            }
            else
            {
                stBg = g_ui.okBg;
                stFg = g_ui.okText;
            }
            stBd = UiBlendColor(stFg, stBg, 85);

            UiDrawRoundedRect(hdc, dc, 8, g_ui.bgInput,
                              d->status == 2 ? g_ui.alertText : g_ui.border, 1);

            /* Row 1: Drive model + Status pill */
            {
                RECT stRc = {dc.right - 84, y, dc.right - 8, y + 18};
                RECT modRc = {dc.left + 10, y, stRc.left - 6, y + 18};
                SelectObject(hdc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(hdc, g_ui.textPrimary);
                DrawTextA(hdc, d->model, -1, &modRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                GraphDrawPill(hdc, stRc, stBg, stBd, stFg, d->statusNote, g_fontSmall, 1, stFg);
            }

            y += 23;

            /* Row 2: Bus pill + Capacity + Temperature readout */
            {
                RECT busRc = {dc.left + 10, y + 1, dc.left + 58, y + 18};
                GraphDrawPill(hdc, busRc, g_ui.bgCard, g_ui.border, g_ui.textSecondary, d->busName, g_fontSmall, 0, 0);

                if (d->capacityGB >= 1024.0)
                    snprintf(capTxt, sizeof(capTxt), "%.1f TB", d->capacityGB / 1024.0);
                else if (d->capacityGB > 0.0)
                    snprintf(capTxt, sizeof(capTxt), "%.0f GB", d->capacityGB);
                else
                    snprintf(capTxt, sizeof(capTxt), "Drive %d", d->driveIndex);

                SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(hdc, g_ui.textSecondary);
                {
                    RECT cr = {busRc.right + 8, y, dc.right - 74, y + 19};
                    DrawTextA(hdc, capTxt, -1, &cr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                }

                if (d->hasTemp)
                {
                    snprintf(tempTxt, sizeof(tempTxt), "%d C", d->tempC);
                    if (d->tempC >= d->critTempC)
                        tempCol = g_ui.alertText;
                    else if (d->tempC >= d->warnTempC)
                        tempCol = g_ui.warnText;
                    else
                        tempCol = g_ui.okText;
                }
                else
                {
                    strcpy_s(tempTxt, sizeof(tempTxt), "Temp N/A");
                    tempCol = g_ui.textMuted;
                }

                SelectObject(hdc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(hdc, tempCol);
                {
                    RECT tr = {dc.right - 72, y - 1, dc.right - 10, y + 20};
                    DrawTextA(hdc, tempTxt, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                }
            }

            /* Row 3: TBW / Power-On Hours + Health % */
            if (ch >= 74)
            {
                RECT mr = {dc.left + 10, y + 23, dc.right - 10, y + 39};
                metaTxt[0] = '\0';
                if (d->hasTbw && d->hasHours)
                    snprintf(metaTxt, sizeof(metaTxt), "%.1f TBW  |  %lu h", d->tbwTB, d->powerOnHours);
                else if (d->hasTbw)
                    snprintf(metaTxt, sizeof(metaTxt), "%.1f TBW written", d->tbwTB);
                else if (d->hasHours)
                    snprintf(metaTxt, sizeof(metaTxt), "Power-on: %lu h", d->powerOnHours);
                else
                    snprintf(metaTxt, sizeof(metaTxt), "PhysicalDrive%d", d->driveIndex);

                SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(hdc, g_ui.textMuted);
                DrawTextA(hdc, metaTxt, -1, &mr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                if (d->hasHealth)
                {
                    char hpTxt[24];
                    snprintf(hpTxt, sizeof(hpTxt), "Health %d%%", d->healthPct);
                    SetTextColor(hdc, d->healthPct <= 10 ? g_ui.alertText : (d->healthPct <= 30 ? g_ui.warnText : g_ui.textSecondary));
                    DrawTextA(hdc, hpTxt, -1, &mr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                }
            }

            /* Bottom health bar */
            if (d->hasHealth && ch >= 82)
            {
                RECT bar = {dc.left + 10, dc.bottom - 9, dc.right - 10, dc.bottom - 4};
                RECT bf = bar;
                COLORREF bCol = d->healthPct <= 10 ? g_ui.alertText : (d->healthPct <= 30 ? g_ui.warnText : g_ui.okText);
                COLORREF track = UiBlendColor(g_ui.border, g_ui.bgInput, 150);
                int pct = d->healthPct < 0 ? 0 : (d->healthPct > 100 ? 100 : d->healthPct);
                bf.right = bar.left + ((bar.right - bar.left) * pct) / 100;
                UiDrawRoundedRect(hdc, bar, 3, track, track, 0);
                if (bf.right > bf.left + 3)
                    UiDrawRoundedRect(hdc, bf, 3, bCol, bCol, 0);
            }
        }
    }

    SelectObject(hdc, oldF);
}

/* ------------------------------------------------------------------------- */
/* Glowing hover dot marker helper                                           */
/* ------------------------------------------------------------------------- */

static void DrawHoverMarker(HDC hdc, RECT plot, int x, double value,
                            double maxScale, COLORREF color)
{
    double clamped;
    int py;
    HBRUSH ringBr, dotBr, ob;
    HPEN ringPen, op;

    if (maxScale <= 0.0 || isnan(value))
        return;

    clamped = value < 0.0 ? 0.0 : (value > maxScale ? maxScale : value);
    py = plot.bottom - (int)((clamped / maxScale) * (plot.bottom - plot.top));

    ringBr = CreateSolidBrush(UiBlendColor(color, g_mainConfig.corFundoGrafico, 95));
    dotBr = CreateSolidBrush(color);
    ringPen = CreatePen(PS_SOLID, 1, g_mainConfig.corFundoGrafico);
    ob = (HBRUSH)SelectObject(hdc, ringBr);
    op = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
    Ellipse(hdc, x - 7, py - 7, x + 7, py + 7);
    SelectObject(hdc, dotBr);
    SelectObject(hdc, ringPen);
    Ellipse(hdc, x - 4, py - 4, x + 4, py + 4);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(ringBr);
    DeleteObject(dotBr);
    DeleteObject(ringPen);
}

/* ------------------------------------------------------------------------- */
/* Main Chart Paint                                                          */
/* ------------------------------------------------------------------------- */

void PaintGraph(HWND hwnd, HDC hdc, GraphType type)
{
    RECT client;
    RECT card;
    RECT graph;
    RECT extraArea;
    HBRUSH bg;
    char currentText[128];
    char statsText[96];
    const char *names[4];
    COLORREF colors[4];
    int n = 0;
    int i;
    int viewStart = 0;
    int viewCount = 0;
    int isLive = 1;
    double plotMaxY = 100.0;
    double cpuFreqMaxMHz = 1000.0;
    double sMin = 0.0, sAvg = 0.0, sP95 = 0.0, sMax = 0.0;
    int sPeakOff = -1;
    int sValid = 0;
    int useSmooth = GraphToolEnabled(type, GRAPH_TOOL_SMOOTH);
    int useMA     = GraphToolEnabled(type, GRAPH_TOOL_MA);
    int useP95    = GraphToolEnabled(type, GRAPH_TOOL_P95);
    const double *primaryData = NULL;
    GraphUnitKind primaryUnit = UNIT_PERCENT;
    COLORREF primarySeriesCol = g_ui.accent;

    ObterFaixaGrafico(type, &viewStart, &viewCount);
    if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        isLive = (g_graphViews[type].endOffset == 0 && !GraphToolEnabled(type, GRAPH_TOOL_FREEZE));

    GetClientRect(hwnd, &client);
    bg = CreateSolidBrush(g_ui.bgWindow);
    FillRect(hdc, &client, bg);
    DeleteObject(bg);

    GraphComputeLayout(client, type, &card, &graph, &extraArea);

    if (card.right <= card.left + 40 || card.bottom <= card.top + 40)
        return;

    /* Main elevated chart card */
    UiDrawElevatedCard(hdc, card, 12, g_mainConfig.corFundoGrafico, g_ui.border, 0);

    if (graph.right <= graph.left + 20 || graph.bottom <= graph.top + 20)
        return;

    currentText[0] = '\0';
    statsText[0] = '\0';

    switch (type)
    {
    case GRAPH_CPU:
    {
        cpuFreqMaxMHz = CpuFreqMaxView(viewStart, viewCount);
        plotMaxY = 100.0;
        names[0] = "Usage (%)";
        names[1] = "Clock (GHz)";
        colors[0] = g_mainConfig.corGraficoCpu;
        colors[1] = RGB(245, 158, 11);
        n = 2;

        if (ultimoCpuFreqMHz > 0.0)
            snprintf(currentText, sizeof(currentText),
                     "%.1f%%  |  %.2f GHz",
                     ultimoCpuPercent, ultimoCpuFreqMHz / 1000.0);
        else
            snprintf(currentText, sizeof(currentText),
                     "%.1f%%  |  Clock N/A", ultimoCpuPercent);

        GraphComputeStatsEx(historico.cpu, viewStart, viewCount, &sMin, &sAvg, &sP95, &sMax, &sPeakOff, &sValid);
        primaryData = historico.cpu; primaryUnit = UNIT_PERCENT; primarySeriesCol = colors[0];
        if (sValid > 0)
            snprintf(statsText, sizeof(statsText), "Min %.1f%%  |  Avg %.1f%%  |  P95 %.1f%%  |  Peak %.1f%%", sMin, sAvg, sP95, sMax);

        DrawGraphHeader(hdc, card, type, "CPU Usage & Frequency",
                        names, colors, n, currentText, statsText, isLive);
        if (GraphSeriesVisible(type, 0))
        {
            DrawAlertRegionsView(hdc, graph, historico.cpu, viewStart, viewCount,
                                 100.0, limiteCpuPercent);
            DrawSeriesAreaView(hdc, graph, historico.cpu, viewStart, viewCount,
                               100.0, colors[0], g_mainConfig.corFundoGrafico);
        }
        DrawGraphGridEx(hdc, graph, 100.0, UNIT_PERCENT);
        if (GraphSeriesVisible(type, 0))
        {
            DrawSeriesViewEx(hdc, graph, historico.cpu, viewStart, viewCount,
                             100.0, colors[0], g_mainConfig.espessuraLinhas, useSmooth);
            if (useMA) DrawMovingAverageOverlay(hdc, graph, historico.cpu, viewStart, viewCount, 100.0, colors[0]);
            if (useP95 && sValid > 2) DrawP95AndPeakOverlay(hdc, graph, sP95, sMax, sPeakOff, viewCount, 100.0, UNIT_PERCENT, colors[0]);
        }
        if (GraphSeriesVisible(type, 1))
            DrawCpuFreqSeries(hdc, graph, viewStart, viewCount,
                              cpuFreqMaxMHz, colors[1]);
        DrawRangeMeasureOverlay(hdc, graph, type, historico.cpu, viewStart, viewCount, 100.0, UNIT_PERCENT);
        DrawSessionMarkers(hdc, graph, viewStart, viewCount);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        DrawGraphFooter(hdc, card, type, viewStart, viewCount);

        if (extraArea.bottom > extraArea.top)
            DrawCpuCoreCards(hdc, extraArea, viewStart, viewCount);
        break;
    }

    case GRAPH_RAM:
    {
        plotMaxY = 100.0;
        names[0] = "Used RAM";
        colors[0] = g_mainConfig.corGraficoRam;
        n = 1;

        snprintf(currentText, sizeof(currentText), "%.0f%%", ultimoRamPercent);
        GraphComputeStatsEx(historico.ram, viewStart, viewCount, &sMin, &sAvg, &sP95, &sMax, &sPeakOff, &sValid);
        primaryData = historico.ram; primaryUnit = UNIT_PERCENT; primarySeriesCol = colors[0];
        if (sValid > 0)
            snprintf(statsText, sizeof(statsText), "Min %.0f%%  |  Avg %.1f%%  |  P95 %.0f%%  |  Peak %.0f%%", sMin, sAvg, sP95, sMax);

        DrawGraphHeader(hdc, card, type, "Memory RAM",
                        names, colors, n, currentText, statsText, isLive);
        DrawAlertRegionsView(hdc, graph, historico.ram, viewStart, viewCount,
                             100.0, limiteRamPercent);
        DrawSeriesAreaView(hdc, graph, historico.ram, viewStart, viewCount,
                           100.0, colors[0], g_mainConfig.corFundoGrafico);
        DrawGraphGridEx(hdc, graph, 100.0, UNIT_PERCENT);
        DrawSeriesViewEx(hdc, graph, historico.ram, viewStart, viewCount,
                         100.0, colors[0], g_mainConfig.espessuraLinhas, useSmooth);
        if (useMA) DrawMovingAverageOverlay(hdc, graph, historico.ram, viewStart, viewCount, 100.0, colors[0]);
        if (useP95 && sValid > 2) DrawP95AndPeakOverlay(hdc, graph, sP95, sMax, sPeakOff, viewCount, 100.0, UNIT_PERCENT, colors[0]);
        DrawRangeMeasureOverlay(hdc, graph, type, historico.ram, viewStart, viewCount, 100.0, UNIT_PERCENT);
        DrawSessionMarkers(hdc, graph, viewStart, viewCount);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        DrawGraphFooter(hdc, card, type, viewStart, viewCount);
        break;
    }

    case GRAPH_TEMP:
    {
        double curTemp = numZonasTemp > 0 ? ObterTemperaturaMaxima() : 0.0;
        plotMaxY = 100.0;
        names[0] = "Temperature";
        colors[0] = RGB(245, 158, 11);
        n = 1;

        snprintf(currentText, sizeof(currentText), "%.1f C", curTemp);
        GraphComputeStatsEx(historico.temp, viewStart, viewCount, &sMin, &sAvg, &sP95, &sMax, &sPeakOff, &sValid);
        primaryData = historico.temp; primaryUnit = UNIT_TEMP_C; primarySeriesCol = colors[0];
        if (sValid > 0)
            snprintf(statsText, sizeof(statsText), "Min %.1f C  |  Avg %.1f C  |  P95 %.1f C  |  Peak %.1f C", sMin, sAvg, sP95, sMax);

        DrawGraphHeader(hdc, card, type, "Thermal Sensors",
                        names, colors, n, currentText, statsText, isLive);
        DrawSeriesAreaView(hdc, graph, historico.temp, viewStart, viewCount,
                           100.0, colors[0], g_mainConfig.corFundoGrafico);
        DrawGraphGridEx(hdc, graph, 100.0, UNIT_TEMP_C);
        DrawSeriesViewEx(hdc, graph, historico.temp, viewStart, viewCount,
                         100.0, colors[0], g_mainConfig.espessuraLinhas, useSmooth);
        if (useMA) DrawMovingAverageOverlay(hdc, graph, historico.temp, viewStart, viewCount, 100.0, colors[0]);
        if (useP95 && sValid > 2) DrawP95AndPeakOverlay(hdc, graph, sP95, sMax, sPeakOff, viewCount, 100.0, UNIT_TEMP_C, colors[0]);
        DrawRangeMeasureOverlay(hdc, graph, type, historico.temp, viewStart, viewCount, 100.0, UNIT_TEMP_C);
        DrawSessionMarkers(hdc, graph, viewStart, viewCount);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        DrawGraphFooter(hdc, card, type, viewStart, viewCount);
        break;
    }

    case GRAPH_DISK:
    {
        double maxVal = 1024.0 * 1024.0;
        double wAvg = 0.0, wMax = 0.0;
        int wValid = 0;
        for (i = 0; i < HISTORICO_PONTOS; i++)
        {
            if (historico.diskRead[i] > maxVal)
                maxVal = historico.diskRead[i];
            if (historico.diskWrite[i] > maxVal)
                maxVal = historico.diskWrite[i];
        }
        plotMaxY = maxVal;

        names[0] = "Read";
        names[1] = "Write";
        colors[0] = g_mainConfig.corGraficoDiscoRead;
        colors[1] = g_mainConfig.corGraficoDiscoWrite;
        n = 2;

        snprintf(currentText, sizeof(currentText),
                 "R %.2f  |  W %.2f MB/s",
                 ultimoDiskRead / 1048576.0,
                 ultimoDiskWrite / 1048576.0);

        GraphComputeStatsEx(historico.diskRead, viewStart, viewCount, NULL, &sAvg, &sP95, &sMax, &sPeakOff, &sValid);
        GraphComputeStats(historico.diskWrite, viewStart, viewCount, NULL, &wAvg, &wMax, &wValid);
        primaryData = historico.diskRead; primaryUnit = UNIT_BYTES_SEC; primarySeriesCol = colors[0];
        if (sValid > 0 || wValid > 0)
            snprintf(statsText, sizeof(statsText), "Avg %.1f MB/s  |  P95 R %.1f  |  Peak R %.1f / W %.1f MB/s",
                     (sAvg + wAvg) / 1048576.0, sP95 / 1048576.0, sMax / 1048576.0, wMax / 1048576.0);

        DrawGraphHeader(hdc, card, type, "Disk I/O",
                        names, colors, n, currentText, statsText, isLive);
        if (GraphSeriesVisible(type, 0))
            DrawSeriesAreaView(hdc, graph, historico.diskRead, viewStart, viewCount,
                               maxVal, colors[0], g_mainConfig.corFundoGrafico);
        DrawGraphGridEx(hdc, graph, maxVal, UNIT_BYTES_SEC);
        if (GraphSeriesVisible(type, 0))
        {
            DrawSeriesViewEx(hdc, graph, historico.diskRead, viewStart, viewCount,
                             maxVal, colors[0], g_mainConfig.espessuraLinhas, useSmooth);
            if (useMA) DrawMovingAverageOverlay(hdc, graph, historico.diskRead, viewStart, viewCount, maxVal, colors[0]);
            if (useP95 && sValid > 2) DrawP95AndPeakOverlay(hdc, graph, sP95, sMax, sPeakOff, viewCount, maxVal, UNIT_BYTES_SEC, colors[0]);
        }
        if (GraphSeriesVisible(type, 1))
            DrawSeriesViewEx(hdc, graph, historico.diskWrite, viewStart, viewCount,
                             maxVal, colors[1], g_mainConfig.espessuraLinhas, useSmooth);
        DrawRangeMeasureOverlay(hdc, graph, type, historico.diskRead, viewStart, viewCount, maxVal, UNIT_BYTES_SEC);
        DrawSessionMarkers(hdc, graph, viewStart, viewCount);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        DrawGraphFooter(hdc, card, type, viewStart, viewCount);
        if (extraArea.bottom > extraArea.top)
            DrawDiskHealthPanel(hdc, extraArea);
        break;
    }

    case GRAPH_NET:
    {
        double maxVal = 1024.0 * 1024.0;
        double uAvg = 0.0, uMax = 0.0;
        int uValid = 0;
        for (i = 0; i < HISTORICO_PONTOS; i++)
        {
            if (historico.netDown[i] > maxVal)
                maxVal = historico.netDown[i];
            if (historico.netUp[i] > maxVal)
                maxVal = historico.netUp[i];
        }
        plotMaxY = maxVal;

        names[0] = "Download";
        names[1] = "Upload";
        colors[0] = g_mainConfig.corGraficoNetDown;
        colors[1] = g_mainConfig.corGraficoNetUp;
        n = 2;

        snprintf(currentText, sizeof(currentText),
                 "D %.2f  |  U %.2f MB/s",
                 ultimoNetDown / 1048576.0,
                 ultimoNetUp / 1048576.0);

        GraphComputeStatsEx(historico.netDown, viewStart, viewCount, NULL, &sAvg, &sP95, &sMax, &sPeakOff, &sValid);
        GraphComputeStats(historico.netUp, viewStart, viewCount, NULL, &uAvg, &uMax, &uValid);
        primaryData = historico.netDown; primaryUnit = UNIT_BYTES_SEC; primarySeriesCol = colors[0];
        if (sValid > 0 || uValid > 0)
            snprintf(statsText, sizeof(statsText), "P95 D %.1f  |  Peak D %.1f / U %.1f MB/s  |  Avg %.1f MB/s",
                     sP95 / 1048576.0, sMax / 1048576.0, uMax / 1048576.0, (sAvg + uAvg) / 1048576.0);

        DrawGraphHeader(hdc, card, type, "Network Traffic",
                        names, colors, n, currentText, statsText, isLive);
        if (GraphSeriesVisible(type, 0))
            DrawSeriesAreaView(hdc, graph, historico.netDown, viewStart, viewCount,
                               maxVal, colors[0], g_mainConfig.corFundoGrafico);
        DrawGraphGridEx(hdc, graph, maxVal, UNIT_BYTES_SEC);
        if (GraphSeriesVisible(type, 0))
        {
            DrawSeriesViewEx(hdc, graph, historico.netDown, viewStart, viewCount,
                             maxVal, colors[0], g_mainConfig.espessuraLinhas, useSmooth);
            if (useMA) DrawMovingAverageOverlay(hdc, graph, historico.netDown, viewStart, viewCount, maxVal, colors[0]);
            if (useP95 && sValid > 2) DrawP95AndPeakOverlay(hdc, graph, sP95, sMax, sPeakOff, viewCount, maxVal, UNIT_BYTES_SEC, colors[0]);
        }
        if (GraphSeriesVisible(type, 1))
            DrawSeriesViewEx(hdc, graph, historico.netUp, viewStart, viewCount,
                             maxVal, colors[1], g_mainConfig.espessuraLinhas, useSmooth);
        DrawRangeMeasureOverlay(hdc, graph, type, historico.netDown, viewStart, viewCount, maxVal, UNIT_BYTES_SEC);
        DrawSessionMarkers(hdc, graph, viewStart, viewCount);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        DrawGraphFooter(hdc, card, type, viewStart, viewCount);

        if (extraArea.bottom > extraArea.top)
            DesenharPainelLatenciaWifi(hdc, extraArea, graph, viewStart, viewCount);
        break;
    }

    case GRAPH_GPU:
    {
        plotMaxY = 100.0;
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
                 "3D %.1f%%  |  Cp %.1f%%  |  En %.1f%%  |  De %.1f%%",
                 ultimoGpuPercent, ultimoGpuCopy,
                 ultimoGpuEncode, ultimoGpuDecode);

        GraphComputeStatsEx(historico.gpu, viewStart, viewCount, &sMin, &sAvg, &sP95, &sMax, &sPeakOff, &sValid);
        primaryData = historico.gpu; primaryUnit = UNIT_PERCENT; primarySeriesCol = colors[0];
        if (sValid > 0)
            snprintf(statsText, sizeof(statsText), "3D Min %.0f%%  |  Avg %.1f%%  |  P95 %.0f%%  |  Peak %.0f%%", sMin, sAvg, sP95, sMax);

        DrawGraphHeader(hdc, card, type, "GPU Usage by Engine",
                        names, colors, n, currentText, statsText, isLive);
        if (GraphSeriesVisible(type, 0))
            DrawSeriesAreaView(hdc, graph, historico.gpu, viewStart, viewCount,
                               100.0, colors[0], g_mainConfig.corFundoGrafico);
        DrawGraphGridEx(hdc, graph, 100.0, UNIT_PERCENT);
        if (GraphSeriesVisible(type, 0))
        {
            DrawSeriesViewEx(hdc, graph, historico.gpu, viewStart, viewCount,
                             100.0, colors[0], g_mainConfig.espessuraLinhas, useSmooth);
            if (useMA) DrawMovingAverageOverlay(hdc, graph, historico.gpu, viewStart, viewCount, 100.0, colors[0]);
            if (useP95 && sValid > 2) DrawP95AndPeakOverlay(hdc, graph, sP95, sMax, sPeakOff, viewCount, 100.0, UNIT_PERCENT, colors[0]);
        }
        if (GraphSeriesVisible(type, 1))
            DrawSeriesViewEx(hdc, graph, historico.gpuCopy, viewStart, viewCount,
                             100.0, colors[1], g_mainConfig.espessuraLinhas, useSmooth);
        if (GraphSeriesVisible(type, 2))
            DrawSeriesViewEx(hdc, graph, historico.gpuEncode, viewStart, viewCount,
                             100.0, colors[2], g_mainConfig.espessuraLinhas, useSmooth);
        if (GraphSeriesVisible(type, 3))
            DrawSeriesViewEx(hdc, graph, historico.gpuDecode, viewStart, viewCount,
                             100.0, colors[3], g_mainConfig.espessuraLinhas, useSmooth);
        DrawRangeMeasureOverlay(hdc, graph, type, historico.gpu, viewStart, viewCount, 100.0, UNIT_PERCENT);
        DrawSessionMarkers(hdc, graph, viewStart, viewCount);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        DrawGraphFooter(hdc, card, type, viewStart, viewCount);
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
        plotMaxY = maxCpu;

        names[0] = "Top Process CPU";
        colors[0] = g_mainConfig.corGraficoProcesso;
        n = 1;

        snprintf(currentText, sizeof(currentText),
                 "Peak %.1f%%  |  RAM %.0f MB",
                 processoCpuTop[historico.pos],
                 processoRamTop[historico.pos]);

        GraphComputeStats(processoCpuTop, viewStart, viewCount, &sMin, &sAvg, &sMax, &sValid);
        if (sValid > 0)
            snprintf(statsText, sizeof(statsText), "Min %.1f%%  |  Avg %.1f%%  |  Peak %.1f%%", sMin, sAvg, sMax);

        DrawGraphHeader(hdc, card, type, "Highest CPU Process",
                        names, colors, n, currentText, statsText, isLive);
        DrawSeriesAreaView(hdc, graph, processoCpuTop, viewStart, viewCount,
                           maxCpu, colors[0], g_mainConfig.corFundoGrafico);
        DrawGraphGridEx(hdc, graph, maxCpu, UNIT_PERCENT);
        DrawSeriesView(hdc, graph, processoCpuTop, viewStart, viewCount,
                       maxCpu, colors[0], g_mainConfig.espessuraLinhas);
        DrawSessionMarkers(hdc, graph, viewStart, viewCount);
        DrawTimeLabelsView(hdc, graph, viewStart, viewCount);
        DrawGraphFooter(hdc, card, type, viewStart, viewCount);
        break;
    }
    }

    /* Interactive hover crosshair, glowing curve markers & auto-sized 2-line Fluent tooltip */
    if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
    {
        GraphViewState *view = &g_graphViews[type];
        if (view->isHovering && view->hoverX >= graph.left && view->hoverX <= graph.right && viewCount > 0)
        {
            HPEN crossPen = CreatePen(PS_DOT, 1, g_ui.borderHover);
            HPEN oldPen = (HPEN)SelectObject(hdc, crossPen);
            double ratio = (double)(view->hoverX - graph.left) / (double)(graph.right - graph.left);
            int sampleOffset, idx;
            char tip[160];
            char culpritLine[128];
            SYSTEMTIME st;
            COLORREF primaryCol = g_ui.accent;

            culpritLine[0] = '\0';

            MoveToEx(hdc, view->hoverX, graph.top, NULL);
            LineTo(hdc, view->hoverX, graph.bottom);
            SelectObject(hdc, oldPen);
            DeleteObject(crossPen);

            if (ratio < 0.0) ratio = 0.0;
            if (ratio > 1.0) ratio = 1.0;

            sampleOffset = (int)(ratio * (viewCount - 1));
            idx = HistoricoIndex(viewStart + sampleOffset);
            st = historico.timestamp[idx];

            /* Horizontal crosshair hairline + glowing Y-axis value tag for primary series */
            if (primaryData && plotMaxY > 0.0)
            {
                double hv = primaryData[idx];
                if (!isnan(hv) && hv >= 0.0)
                {
                    double clamped = (hv > plotMaxY) ? plotMaxY : hv;
                    int hy = graph.bottom - (int)((clamped / plotMaxY) * (graph.bottom - graph.top));
                    HPEN hPen = CreatePen(PS_DOT, 1, UiBlendColor(primarySeriesCol, g_mainConfig.corFundoGrafico, 130));
                    char yTag[24];
                    if (hPen)
                    {
                        HPEN ohp = (HPEN)SelectObject(hdc, hPen);
                        MoveToEx(hdc, graph.left, hy, NULL);
                        LineTo(hdc, graph.right, hy);
                        SelectObject(hdc, ohp);
                        DeleteObject(hPen);
                    }
                    GraphFormatAxisValue(hv, plotMaxY, primaryUnit, yTag, sizeof(yTag));
                    {
                        RECT yRc = {graph.left - 58, hy - 9, graph.left - 4, hy + 9};
                        GraphDrawPill(hdc, yRc, primarySeriesCol, primarySeriesCol,
                                      RGB(255, 255, 255), yTag, g_fontSmall, 0, 0);
                    }
                }
            }

            switch (type)
            {
            case GRAPH_CPU:
                primaryCol = g_mainConfig.corGraficoCpu;
                if (GraphSeriesVisible(type, 0))
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.cpu[idx], 100.0, primaryCol);
                if (GraphSeriesVisible(type, 1) && !isnan(historico.cpuFreqMHz[idx]) && historico.cpuFreqMHz[idx] > 0.0)
                {
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.cpuFreqMHz[idx], cpuFreqMaxMHz, RGB(245, 158, 11));
                    snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  CPU %.1f%%  |  %.2f GHz",
                             st.wHour, st.wMinute, st.wSecond, historico.cpu[idx],
                             historico.cpuFreqMHz[idx] / 1000.0);
                }
                else
                {
                    snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  CPU %.1f%%",
                             st.wHour, st.wMinute, st.wSecond, historico.cpu[idx]);
                }
                if (historico.topCpuName[idx][0])
                    snprintf(culpritLine, sizeof(culpritLine), "Top CPU: %s (%.1f%%)",
                             historico.topCpuName[idx], historico.topCpuVal[idx]);
                break;

            case GRAPH_RAM:
                primaryCol = g_mainConfig.corGraficoRam;
                DrawHoverMarker(hdc, graph, view->hoverX, historico.ram[idx], 100.0, primaryCol);
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  RAM %.1f%%",
                         st.wHour, st.wMinute, st.wSecond, historico.ram[idx]);
                if (historico.topRamName[idx][0])
                    snprintf(culpritLine, sizeof(culpritLine), "Top RAM: %s (%.0f MB)",
                             historico.topRamName[idx], historico.topRamMB[idx]);
                break;

            case GRAPH_TEMP:
                primaryCol = RGB(245, 158, 11);
                DrawHoverMarker(hdc, graph, view->hoverX, historico.temp[idx], 100.0, primaryCol);
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  %.1f C",
                         st.wHour, st.wMinute, st.wSecond, historico.temp[idx]);
                if (historico.topCpuName[idx][0])
                    snprintf(culpritLine, sizeof(culpritLine), "Top CPU: %s (%.1f%%)",
                             historico.topCpuName[idx], historico.topCpuVal[idx]);
                break;

            case GRAPH_DISK:
                primaryCol = g_mainConfig.corGraficoDiscoRead;
                if (GraphSeriesVisible(type, 0))
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.diskRead[idx], plotMaxY, g_mainConfig.corGraficoDiscoRead);
                if (GraphSeriesVisible(type, 1))
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.diskWrite[idx], plotMaxY, g_mainConfig.corGraficoDiscoWrite);
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  R %.2f  W %.2f MB/s",
                         st.wHour, st.wMinute, st.wSecond,
                         historico.diskRead[idx] / 1048576.0,
                         historico.diskWrite[idx] / 1048576.0);
                break;

            case GRAPH_NET:
                primaryCol = g_mainConfig.corGraficoNetDown;
                if (GraphSeriesVisible(type, 0))
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.netDown[idx], plotMaxY, g_mainConfig.corGraficoNetDown);
                if (GraphSeriesVisible(type, 1))
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.netUp[idx], plotMaxY, g_mainConfig.corGraficoNetUp);
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  D %.2f  U %.2f MB/s",
                         st.wHour, st.wMinute, st.wSecond,
                         historico.netDown[idx] / 1048576.0,
                         historico.netUp[idx] / 1048576.0);
                if (historico.topNetName[idx][0] && historico.topNetBps[idx] > 0.0)
                {
                    if (historico.topNetBps[idx] >= 1048576.0)
                        snprintf(culpritLine, sizeof(culpritLine), "Top Net: %s (%.2f MB/s)",
                                 historico.topNetName[idx], historico.topNetBps[idx] / 1048576.0);
                    else
                        snprintf(culpritLine, sizeof(culpritLine), "Top Net: %s (%.0f KB/s)",
                                 historico.topNetName[idx], historico.topNetBps[idx] / 1024.0);
                }
                break;

            case GRAPH_GPU:
                primaryCol = g_mainConfig.corGraficoGpu;
                if (GraphSeriesVisible(type, 0))
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.gpu[idx], 100.0, g_mainConfig.corGraficoGpu);
                if (GraphSeriesVisible(type, 1))
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.gpuCopy[idx], 100.0, RGB(56, 189, 248));
                if (GraphSeriesVisible(type, 2))
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.gpuEncode[idx], 100.0, RGB(52, 211, 153));
                if (GraphSeriesVisible(type, 3))
                    DrawHoverMarker(hdc, graph, view->hoverX, historico.gpuDecode[idx], 100.0, RGB(251, 191, 36));
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  3D %.0f%%  Cp %.0f%%  En %.0f%%  De %.0f%%",
                         st.wHour, st.wMinute, st.wSecond,
                         historico.gpu[idx], historico.gpuCopy[idx],
                         historico.gpuEncode[idx], historico.gpuDecode[idx]);
                break;

            case GRAPH_PROCESS:
                primaryCol = g_mainConfig.corGraficoProcesso;
                DrawHoverMarker(hdc, graph, view->hoverX, processoCpuTop[idx], plotMaxY, primaryCol);
                snprintf(tip, sizeof(tip), "%02d:%02d:%02d  |  Top %.1f%%",
                         st.wHour, st.wMinute, st.wSecond, processoCpuTop[idx]);
                if (historico.topCpuName[idx][0])
                    snprintf(culpritLine, sizeof(culpritLine), "Process: %s", historico.topCpuName[idx]);
                break;
            }

            {
                HFONT oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SIZE tsz = {0, 0}, csz = {0, 0};
                int hasSub = (culpritLine[0] != '\0');
                int maxW, tipW, tipH;
                RECT tipRect, tr;

                GetTextExtentPoint32A(hdc, tip, (int)strlen(tip), &tsz);
                maxW = tsz.cx;
                if (hasSub)
                {
                    GetTextExtentPoint32A(hdc, culpritLine, (int)strlen(culpritLine), &csz);
                    if (csz.cx > maxW)
                        maxW = csz.cx;
                }

                tipW = maxW + 34;
                if (tipW < 150) tipW = 150;
                tipH = hasSub ? 44 : 28;

                tipRect.left = view->hoverX + 12;
                tipRect.right = tipRect.left + tipW;
                tipRect.top = graph.top + 8;
                tipRect.bottom = tipRect.top + tipH;

                if (tipRect.right > card.right - 12)
                {
                    tipRect.right = view->hoverX - 12;
                    tipRect.left = tipRect.right - tipW;
                }
                if (tipRect.left < card.left + 12)
                {
                    tipRect.left = card.left + 12;
                    tipRect.right = tipRect.left + tipW;
                }

                UiDrawElevatedCard(hdc, tipRect, 8, g_ui.tooltipBg, g_ui.tooltipBorder, 1);

                /* Series accent dot inside tooltip */
                {
                    int cy = hasSub ? (tipRect.top + 13) : ((tipRect.top + tipRect.bottom) / 2);
                    HBRUSH db = CreateSolidBrush(primaryCol);
                    HBRUSH ob = (HBRUSH)SelectObject(hdc, db);
                    HPEN op = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
                    Ellipse(hdc, tipRect.left + 10, cy - 4, tipRect.left + 18, cy + 4);
                    SelectObject(hdc, ob);
                    SelectObject(hdc, op);
                    DeleteObject(db);
                }

                SetBkMode(hdc, TRANSPARENT);
                if (hasSub)
                {
                    RECT tr1 = {tipRect.left + 22, tipRect.top + 4, tipRect.right - 10, tipRect.top + 22};
                    RECT tr2 = {tipRect.left + 22, tipRect.top + 22, tipRect.right - 10, tipRect.bottom - 4};
                    SetTextColor(hdc, g_ui.tooltipText);
                    DrawTextA(hdc, tip, -1, &tr1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    SetTextColor(hdc, g_ui.textSecondary);
                    DrawTextA(hdc, culpritLine, -1, &tr2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                }
                else
                {
                    tr = (RECT){tipRect.left + 22, tipRect.top, tipRect.right - 10, tipRect.bottom};
                    SetTextColor(hdc, g_ui.tooltipText);
                    DrawTextA(hdc, tip, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
                SelectObject(hdc, oldF);
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Graph Window Procedure                                                    */
/* ------------------------------------------------------------------------- */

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

    case WM_SETCURSOR:
        if ((type == GRAPH_NET && g_pingTargetHover) ||
            (type == GRAPH_DISK && g_diskRefreshHover) ||
            (g_legendHoverType == (int)type && g_legendHoverIdx >= 0) ||
            (g_presetHoverType == (int)type && g_presetHoverIdx >= 0) ||
            (g_toolHoverType == (int)type && g_toolHoverIdx >= 0))
        {
            SetCursor(LoadCursor(NULL, IDC_HAND));
            return TRUE;
        }
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS && g_graphViews[type].dragging)
        {
            SetCursor(LoadCursor(NULL, IDC_SIZEWE));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN:
    {
        POINT cp = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int k;

        if (type == GRAPH_NET && !IsRectEmpty(&g_pingTitleRect) && PtInRect(&g_pingTitleRect, cp))
        {
            PingCiclarAlvo();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (type == GRAPH_DISK && !IsRectEmpty(&g_diskRefreshRect) && PtInRect(&g_diskRefreshRect, cp))
        {
            DiskHealthAtualizar(1);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        {
            /* Click on legend pill: toggle series visibility */
            for (k = 0; k < g_legendChipCount[type]; k++)
            {
                if (PtInRect(&g_legendChipRects[type][k], cp))
                {
                    g_graphHiddenMask[type] ^= (1u << k);
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            /* Click on time-window preset pill: 30s / 1m / 5m / Max */
            for (k = 0; k < GRAPH_PRESET_COUNT; k++)
            {
                if (PtInRect(&g_presetRects[type][k], cp))
                {
                    g_graphToolMask[type] &= ~(1u << GRAPH_TOOL_FREEZE);
                    GraphApplyTimePreset(type, k);
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            /* Click on Pro Analytics pill: MA / P95 / Smooth / Freeze */
            for (k = 0; k < GRAPH_TOOL_COUNT; k++)
            {
                if (PtInRect(&g_toolRects[type][k], cp))
                {
                    GraphToggleTool(type, k);
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }

            /* Shift+Drag: start interactive range measurement band */
            if (GetKeyState(VK_SHIFT) & 0x8000)
            {
                g_graphMeasure[type].active = 1;
                g_graphMeasure[type].dragging = 1;
                g_graphMeasure[type].x1 = cp.x;
                g_graphMeasure[type].x2 = cp.x;
                SetCapture(hwnd);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            else if (g_graphMeasure[type].active)
            {
                g_graphMeasure[type].active = 0;
                g_graphMeasure[type].dragging = 0;
            }

            {
                GraphViewState *view = &g_graphViews[type];
                view->dragging = 1;
                view->dragX = cp.x;
                view->dragStartEnd = view->endOffset;
                SetCapture(hwnd);
            }
        }
        return 0;
    }

    case WM_MOUSEMOVE:
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        {
            GraphViewState *view = &g_graphViews[type];
            POINT cp = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int k, hitLegend = -1, hitPreset = -1, hitTool = -1;
            int needRepaint = 0;

            if (g_graphMeasure[type].dragging)
            {
                g_graphMeasure[type].x2 = cp.x;
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }

            if (type == GRAPH_NET)
            {
                int overPing = (!IsRectEmpty(&g_pingTitleRect) && PtInRect(&g_pingTitleRect, cp)) ? 1 : 0;
                if (overPing != g_pingTargetHover)
                {
                    g_pingTargetHover = overPing;
                    needRepaint = 1;
                }
            }
            if (type == GRAPH_DISK)
            {
                int overDiskRef = (!IsRectEmpty(&g_diskRefreshRect) && PtInRect(&g_diskRefreshRect, cp)) ? 1 : 0;
                if (overDiskRef != g_diskRefreshHover)
                {
                    g_diskRefreshHover = overDiskRef;
                    needRepaint = 1;
                }
            }

            for (k = 0; k < g_legendChipCount[type]; k++)
            {
                if (PtInRect(&g_legendChipRects[type][k], cp))
                {
                    hitLegend = k;
                    break;
                }
            }
            for (k = 0; k < GRAPH_PRESET_COUNT; k++)
            {
                if (PtInRect(&g_presetRects[type][k], cp))
                {
                    hitPreset = k;
                    break;
                }
            }
            for (k = 0; k < GRAPH_TOOL_COUNT; k++)
            {
                if (PtInRect(&g_toolRects[type][k], cp))
                {
                    hitTool = k;
                    break;
                }
            }

            if (hitLegend != (g_legendHoverType == (int)type ? g_legendHoverIdx : -1))
            {
                g_legendHoverType = (hitLegend >= 0) ? (int)type : -1;
                g_legendHoverIdx = hitLegend;
                needRepaint = 1;
            }
            if (hitPreset != (g_presetHoverType == (int)type ? g_presetHoverIdx : -1))
            {
                g_presetHoverType = (hitPreset >= 0) ? (int)type : -1;
                g_presetHoverIdx = hitPreset;
                needRepaint = 1;
            }
            if (hitTool != (g_toolHoverType == (int)type ? g_toolHoverIdx : -1))
            {
                g_toolHoverType = (hitTool >= 0) ? (int)type : -1;
                g_toolHoverIdx = hitTool;
                needRepaint = 1;
            }

            if (view->dragging && historico.count > 0)
            {
                RECT client, plot;
                int x = cp.x;
                int visible = view->visible;
                int width;
                int deltaSamples;
                int maxEnd;
                GetClientRect(hwnd, &client);
                GraphComputeLayout(client, type, NULL, &plot, NULL);
                width = plot.right - plot.left;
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
                int newX = cp.x;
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

                if (needRepaint || !wasHovering ||
                    (abs(newX - view->hoverX) >= 2 && (now - lastHoverTick) >= 16))
                {
                    view->hoverX = newX;
                    lastHoverTick = now;
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            else if (needRepaint)
            {
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;

    case WM_MOUSELEAVE:
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS)
        {
            g_graphViews[type].isHovering = 0;
            g_pingTargetHover = 0;
            g_diskRefreshHover = 0;
            g_legendHoverType = -1;
            g_legendHoverIdx = -1;
            g_presetHoverType = -1;
            g_presetHoverIdx = -1;
            g_toolHoverType = -1;
            g_toolHoverIdx = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_LBUTTONUP:
        if (type >= GRAPH_CPU && type <= GRAPH_PROCESS && g_graphMeasure[type].dragging)
        {
            g_graphMeasure[type].dragging = 0;
            if (abs(g_graphMeasure[type].x2 - g_graphMeasure[type].x1) < 6)
                g_graphMeasure[type].active = 0;
            ReleaseCapture();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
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
            ZoomGraph(type, delta > 0 ? 1 : -1, pt.x, client.right);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_RBUTTONUP:
    {
        HMENU menu = CreatePopupMenu();
        POINT pt;
        if (!menu)
            return 0;
        AppendMenuA(menu, MF_STRING, 1, "Save chart as PNG");
        AppendMenuA(menu, MF_STRING, 4, "Export visible window to CSV");
        AppendMenuA(menu, MF_STRING, 5, "Copy statistics summary");
        AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(menu, MF_STRING | (GraphToolEnabled(type, GRAPH_TOOL_MA) ? MF_CHECKED : MF_UNCHECKED),
                    10, "Moving Average trendline (MA)");
        AppendMenuA(menu, MF_STRING | (GraphToolEnabled(type, GRAPH_TOOL_P95) ? MF_CHECKED : MF_UNCHECKED),
                    11, "P95 guide line & Peak callout");
        AppendMenuA(menu, MF_STRING | (GraphToolEnabled(type, GRAPH_TOOL_SMOOTH) ? MF_CHECKED : MF_UNCHECKED),
                    12, "Smooth curves");
        AppendMenuA(menu, MF_STRING | (GraphToolEnabled(type, GRAPH_TOOL_FREEZE) ? MF_CHECKED : MF_UNCHECKED),
                    13, "Freeze / Pause live feed");
        AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(menu, MF_STRING, 2, "Back to live (reset zoom & range)");
        AppendMenuA(menu, MF_STRING, 3, "Add session marker [Ctrl+Shift+M]");
        GetCursorPos(&pt);
        {
            UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                      pt.x, pt.y, 0, hwnd, NULL);
            if (cmd == 1)
                ExportarGraficoPNG(hwnd);
            else if (cmd == 4)
                GraphExportVisibleCSV(hwnd, type);
            else if (cmd == 5)
                GraphCopyStatsClipboard(hwnd, type);
            else if (cmd >= 10 && cmd <= 13)
            {
                GraphToggleTool(type, (int)(cmd - 10));
                InvalidateRect(hwnd, NULL, FALSE);
            }
            else if (cmd == 2)
            {
                ResetGraphView(type);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            else if (cmd == 3)
            {
                SessaoAdicionarMarcador("Manual marker");
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        DestroyMenu(menu);
        return 0;
    }
    }

    return DefWindowProc(hwnd, msg, wParam, lParam);
}

HWND CriarGrafico(HWND parent, GraphType type)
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

/* ------------------------------------------------------------------------- */
/* Per-Process History & Detail Window (Fluent cards + persistent backbuffer)*/
/* ------------------------------------------------------------------------- */

ProcessoSerieHistorico *EncontrarSerieProcesso(DWORD pid, int criar)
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

void AtualizarHistoricoProcessos(void)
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
    static POINT pts[PROCESS_HISTORICO_PONTOS + 2];
    HPEN pen, oldPen;
    HBRUSH br, oldBr;
    int i, n = 0;

    if (count <= 0 || maxY <= 0.0 || count > PROCESS_HISTORICO_PONTOS)
        return;

    /* Area fill */
    br = CreateSolidBrush(UiBlendColor(color, g_mainConfig.corFundoGrafico, g_ui.isDark ? 42 : 26));
    if (br)
    {
        oldBr = (HBRUSH)SelectObject(hdc, br);
        oldPen = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
        for (i = 0; i < count; i++)
        {
            int idx = pos - (count - 1) + i;
            double value;
            while (idx < 0) idx += PROCESS_HISTORICO_PONTOS;
            while (idx >= PROCESS_HISTORICO_PONTOS) idx -= PROCESS_HISTORICO_PONTOS;
            value = data[idx];
            if (isnan(value))
            {
                if (n >= 2)
                {
                    pts[n].x = pts[n - 1].x; pts[n].y = rc.bottom;
                    pts[n + 1].x = pts[0].x; pts[n + 1].y = rc.bottom;
                    Polygon(hdc, pts, n + 2);
                }
                n = 0;
                continue;
            }
            if (value < 0.0) value = 0.0;
            if (value > maxY) value = maxY;
            pts[n].x = rc.left + (count == 1 ? 0 : (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));
            pts[n].y = rc.bottom - (int)((value / maxY) * (rc.bottom - rc.top));
            n++;
        }
        if (n >= 2)
        {
            pts[n].x = pts[n - 1].x; pts[n].y = rc.bottom;
            pts[n + 1].x = pts[0].x; pts[n + 1].y = rc.bottom;
            Polygon(hdc, pts, n + 2);
        }
        SelectObject(hdc, oldPen);
        SelectObject(hdc, oldBr);
        DeleteObject(br);
    }

    /* Polyline curve */
    pen = CreatePen(PS_SOLID, g_mainConfig.espessuraLinhas, color);
    if (!pen)
        return;
    oldPen = (HPEN)SelectObject(hdc, pen);
    n = 0;

    for (i = 0; i < count; i++)
    {
        int idx = pos - (count - 1) + i;
        double value;
        while (idx < 0) idx += PROCESS_HISTORICO_PONTOS;
        while (idx >= PROCESS_HISTORICO_PONTOS) idx -= PROCESS_HISTORICO_PONTOS;

        value = data[idx];
        if (isnan(value))
        {
            if (n >= 2)
                Polyline(hdc, pts, n);
            n = 0;
            continue;
        }
        if (value < 0.0) value = 0.0;
        if (value > maxY) value = maxY;
        pts[n].x = rc.left + (count == 1 ? 0 : (int)(((double)i / (double)(count - 1)) * (rc.right - rc.left)));
        pts[n].y = rc.bottom - (int)((value / maxY) * (rc.bottom - rc.top));
        n++;
    }
    if (n >= 2)
        Polyline(hdc, pts, n);

    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

static void DrawProcessTimeLabels(HDC hdc, RECT rc, int count)
{
    int i;
    HFONT oldF;
    if (count <= 0)
        return;

    oldF = (HFONT)SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, g_ui.textMuted);

    for (i = 0; i < 5; i++)
    {
        int x = rc.left + ((rc.right - rc.left) * i) / 4;
        char text[32];
        int secondsAgo = (int)(((long long)(count - 1) * (4 - i) * intervaloAtualizacaoMs) / 4000);
        RECT tr;
        UINT align;

        if (i == 4)
            strcpy_s(text, sizeof(text), "now");
        else
            snprintf(text, sizeof(text), "-%ds", secondsAgo);

        if (i == 0)
        {
            tr = (RECT){rc.left, rc.bottom + 4, rc.left + 64, rc.bottom + 20};
            align = DT_LEFT | DT_SINGLELINE;
        }
        else if (i == 4)
        {
            tr = (RECT){rc.right - 64, rc.bottom + 4, rc.right, rc.bottom + 20};
            align = DT_RIGHT | DT_SINGLELINE;
        }
        else
        {
            tr = (RECT){x - 32, rc.bottom + 4, x + 32, rc.bottom + 20};
            align = DT_CENTER | DT_SINGLELINE;
        }

        DrawTextA(hdc, text, -1, &tr, align);
    }

    SelectObject(hdc, oldF);
}

static void DesenharGraficoProcessoDetalhe(HDC hdc, RECT card,
                                           const char *titulo,
                                           const char *curText,
                                           const double *data, int count,
                                           int pos, double maxY,
                                           GraphUnitKind unit, COLORREF cor)
{
    RECT plot = {card.left + 64, card.top + 42, card.right - 18, card.bottom - 26};
    HFONT oldF;

    UiDrawElevatedCard(hdc, card, 12, g_mainConfig.corFundoGrafico, g_ui.border, 0);

    oldF = (HFONT)SelectObject(hdc, g_fontSubheading ? g_fontSubheading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(hdc, TRANSPARENT);
    {
        RECT tr = {card.left + 16, card.top + 10, card.right - 160, card.top + 32};
        SetTextColor(hdc, g_mainConfig.corTextoGrafico);
        DrawTextA(hdc, titulo, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    if (curText && curText[0])
    {
        SIZE sz = {0, 0};
        RECT pr;
        SelectObject(hdc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        GetTextExtentPoint32A(hdc, curText, (int)strlen(curText), &sz);
        pr = (RECT){card.right - sz.cx - 32, card.top + 11, card.right - 14, card.top + 31};
        GraphDrawPill(hdc, pr, g_ui.bgInput, g_ui.border, g_ui.textPrimary, curText, g_fontSmall, 1, cor);
    }
    SelectObject(hdc, oldF);

    if (plot.right > plot.left + 30 && plot.bottom > plot.top + 24)
    {
        DrawGraphGridEx(hdc, plot, maxY, unit);
        DrawSeriesProcessView(hdc, plot, data, count, pos, maxY, cor);
        DrawProcessTimeLabels(hdc, plot, count);
    }
}

LRESULT CALLBACK ProcessDetailProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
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
        HBRUSH bg;
        HFONT oldF;
        ProcessoSerieHistorico *serie;
        char titulo[320];
        double maxCpu = 100.0;
        double maxRam = 256.0;
        int i;
        int topY = 48;
        int botY;
        int cardH;

        GetClientRect(hwnd, &client);
        dc = UiBackBufferBegin(&g_uiProcDetailBB, paint, client.right, client.bottom);
        if (!dc)
        {
            EndPaint(hwnd, &ps);
            return 0;
        }

        bg = CreateSolidBrush(g_ui.bgWindow);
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

        snprintf(titulo, sizeof(titulo), "%s  (PID %lu)",
                 g_processDetailName[0] ? g_processDetailName : "Unknown process",
                 (unsigned long)g_processDetailPid);
        SetBkMode(dc, TRANSPARENT);
        oldF = (HFONT)SelectObject(dc, g_fontHeading ? g_fontHeading : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, g_ui.textPrimary);
        {
            RECT tr = {16, 10, client.right - 160, 38};
            DrawTextA(dc, titulo, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        {
            char ptsTxt[48];
            RECT pr = {client.right - 134, 14, client.right - 16, 34};
            snprintf(ptsTxt, sizeof(ptsTxt), "Samples: %d", serie ? serie->count : 0);
            GraphDrawPill(dc, pr, g_ui.bgCard, g_ui.border, g_ui.textSecondary, ptsTxt, g_fontSmall, 0, 0);
        }
        SelectObject(dc, oldF);

        botY = client.bottom - 14;
        cardH = (botY - topY - 12) / 2;
        if (cardH < 100)
            cardH = 100;

        {
            RECT cardCpu = {14, topY, client.right - 14, topY + cardH};
            RECT cardRam = {14, cardCpu.bottom + 12, client.right - 14, botY};
            char cpuCur[64], ramCur[64];

            if (serie)
            {
                double c = serie->cpu[serie->pos];
                double r = serie->ram[serie->pos];
                if (!isnan(c))
                    snprintf(cpuCur, sizeof(cpuCur), "%.1f%%", c);
                else
                    strcpy_s(cpuCur, sizeof(cpuCur), "N/A");
                if (!isnan(r))
                    snprintf(ramCur, sizeof(ramCur), "%.0f MB", r);
                else
                    strcpy_s(ramCur, sizeof(ramCur), "N/A");

                DesenharGraficoProcessoDetalhe(dc, cardCpu, "Process CPU", cpuCur,
                                               serie->cpu, serie->count, serie->pos,
                                               maxCpu, UNIT_PERCENT, g_mainConfig.corGraficoProcesso);
                DesenharGraficoProcessoDetalhe(dc, cardRam, "Process RAM", ramCur,
                                               serie->ram, serie->count, serie->pos,
                                               maxRam, UNIT_MB, g_mainConfig.corGraficoRam);
            }
            else
            {
                RECT emptyCard = {14, topY, client.right - 14, botY};
                UiDrawElevatedCard(dc, emptyCard, 12, g_mainConfig.corFundoGrafico, g_ui.border, 0);
                oldF = (HFONT)SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
                SetTextColor(dc, g_ui.textMuted);
                DrawTextA(dc, "No history available for this PID yet.", -1,
                          &emptyCard, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(dc, oldF);
            }
        }

        BitBlt(paint, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_GETMINMAXINFO:
    {
        MINMAXINFO *mmi = (MINMAXINFO *)lParam;
        mmi->ptMinTrackSize.x = 740;
        mmi->ptMinTrackSize.y = 480;
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        UiBackBufferFree(&g_uiProcDetailBB);
        hProcessDetail = NULL;
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

void AbrirDetalheProcesso(DWORD pid, const char *nome)
{
    WNDCLASSA wc;

    g_processDetailPid = pid;
    strncpy_s(g_processDetailName, sizeof(g_processDetailName),
              nome ? nome : "", _TRUNCATE);

    if (hProcessDetail && IsWindow(hProcessDetail))
    {
        char titulo[320];
        snprintf(titulo, sizeof(titulo), "WinMon - %s (PID %lu)",
                 g_processDetailName[0] ? g_processDetailName : "Process",
                 (unsigned long)pid);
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
        char titulo[320];
        snprintf(titulo, sizeof(titulo), "WinMon - %s (PID %lu)",
                 g_processDetailName[0] ? g_processDetailName : "Process",
                 (unsigned long)pid);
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
