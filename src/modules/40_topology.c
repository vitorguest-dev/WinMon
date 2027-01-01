#include "../exocet.h"
#include <winsvc.h>

/* ========================================================================= */
/* 40_topology.c                                                             */
/*   EXOCET Topology & Graph Explorer (Tab 16 + Pop-Out Tab Support)         */
/*   Base Graph Engine:                                                      */
/*     - Cursor-centered zoom, pan, node hit-test, drag-to-pin, Fit-to-View  */
/*     - 3 interchangeable layouts: Radial, Hierarchical Tree/DAG, Force     */
/*     - Curved Bezier edges, Upstream/Downstream BFS Blast Radius, Search   */
/*     - Live Topology Diff (Baseline snapshot: +NEW / -GONE highlights)     */
/*     - Minimap, Legend, Hover Tooltip, Right-Click Menu, PNG/DOT/Mermaid   */
/*   5 Modes:                                                                */
/*     0. Network / LAN & Traffic Flow (PC <-> Gateway <-> LAN + Proc -> IP) */
/*     1. Process Genealogy Tree (PPID -> PID, collapse/expand, anomalies)   */
/*     2. Windows Service Dependencies DAG (SCM Blast Radius + Start/Stop)   */
/*     3. Hardware & Bus Topology (CPU/NUMA/Cache, Physical Disk->Vol, USB)  */
/*     4. IPC & Local Loopback (127.0.0.1/::1 Process <-> Process + Ports)   */
/* ========================================================================= */

#define TOPO_WND_CLASS   "ExocetTopologyPanelClass"
#define TOPO_TIMER_ANIM  9840
#define TOPO_MAX_NODES   280
#define TOPO_MAX_EDGES   640
#define TOPO_PI          3.14159265358979323846
#define TOPO_TOPBAR_H    44
#define TOPO_BOTBAR_H    40

enum
{
    TOPO_LAYOUT_AUTO   = 0,
    TOPO_LAYOUT_RADIAL = 1,
    TOPO_LAYOUT_TREE   = 2,
    TOPO_LAYOUT_FORCE  = 3
};

enum
{
    TOPO_KIND_PC          = 0,
    TOPO_KIND_GATEWAY     = 1,
    TOPO_KIND_LAN_DEV     = 2,
    TOPO_KIND_LAN_NEW     = 3,
    TOPO_KIND_PROC        = 4,
    TOPO_KIND_PROC_WARN   = 5,
    TOPO_KIND_REMOTE      = 6,
    TOPO_KIND_REMOTE_WARN = 7,
    TOPO_KIND_SVC_RUN     = 8,
    TOPO_KIND_SVC_STOP    = 9,
    TOPO_KIND_HW_CPU      = 10,
    TOPO_KIND_HW_DISK     = 11,
    TOPO_KIND_HW_USB      = 12,
    TOPO_KIND_IPC_LISTEN  = 13
};

#define TOPO_BADGE_WARN      0x01
#define TOPO_BADGE_NET       0x02
#define TOPO_BADGE_NEW       0x04
#define TOPO_BADGE_COLLAPSED 0x08

typedef struct
{
    int id;
    int kind;
    char key[96];       /* stable key for preserving position / collapse / diff */
    char label[64];
    char sublabel[64];
    char detail[256];
    char ip[48];
    DWORD pid;
    DWORD ppid;
    double metric;
    double x, y;
    double vx, vy;
    int radius;
    int level;
    int pinned;
    int collapsed;
    int hidden;
    int childCount;
    int hiddenChildren;
    int hopState;       /* 0=normal, 1=selected, 2=upstream, 3=downstream, 4=dimmed */
    int matchSearch;
    int diffState;      /* 0=unchanged, 1=NEW since baseline, 2=GONE ghost */
    int badges;
    COLORREF color;
} TopoNode;

typedef struct
{
    int from;
    int to;
    double weight;      /* 0.0 .. 1.0 */
    int kind;           /* 0=LAN, 1=Flow, 2=ParentChild, 3=ServiceDep, 4=Alert, 5=Hardware, 6=IPC */
    int directed;
    char label[32];
} TopoEdge;

typedef struct
{
    char key[96];
    char label[64];
    char sublabel[64];
    int kind;
    double x, y;
} TopoBaselineNode;

static HWND g_hTopoPanel = NULL;
static HWND g_hTopoSearch = NULL;
static UiBackBuffer g_topoBB = {0};
static int g_topoVisible = 0;
static int g_topoMode = TOPO_MODE_NETWORK;
static int g_topoLayoutPref = TOPO_LAYOUT_AUTO;
static int g_topoPaused = 0;
static int g_topoClassReg = 0;

static TopoNode g_nodes[TOPO_MAX_NODES];
static int g_nodeCount = 0;
static TopoEdge g_edges[TOPO_MAX_EDGES];
static int g_edgeCount = 0;

/* Live Topology Diff baseline */
static int g_diffActive = 0;
static int g_diffMode = -1;
static TopoBaselineNode g_baseNodes[TOPO_MAX_NODES];
static int g_baseCount = 0;
static int g_diffNewCount = 0;
static int g_diffGoneCount = 0;

/* Camera & interaction state */
static double g_camX = 0.0;
static double g_camY = 0.0;
static double g_zoom = 1.0;
static int g_hoverIdx = -1;
static int g_selIdx = -1;
static char g_selKey[96] = "";
static int g_upCount = 0;
static int g_downCount = 0;
static int g_dragMode = 0;     /* 0=none, 1=pan, 2=drag node */
static int g_dragNodeIdx = -1;
static POINT g_dragStart = {0, 0};
static POINT g_mousePt = {-1, -1};
static double g_dragCamStartX = 0.0;
static double g_dragCamStartY = 0.0;
static int g_dragMoved = 0;
static float g_animPhase = 0.0f;
static int g_forceSettled = 0;
static int g_forceSteps = 0;
static char g_searchBuf[64] = "";
static ULONGLONG g_lastRebuildTick = 0;
static int g_needFit = 1;

/* Persistent collapsed PIDs for Process Tree */
#define TOPO_MAX_COLLAPSED 64
static DWORD g_collapsedPids[TOPO_MAX_COLLAPSED];
static int g_collapsedCount = 0;

/* Toolbar & bottom action button hit rects */
static RECT g_rcMode[5];
static RECT g_rcLayout;
static RECT g_rcDiff;
static RECT g_rcRefresh;
static RECT g_rcFit;
static RECT g_rcPause;
static RECT g_rcExport;
static RECT g_rcAct1, g_rcAct2, g_rcAct3;
static char g_act1Txt[32] = "";
static char g_act2Txt[32] = "";
static char g_act3Txt[32] = "";

/* ------------------------------------------------------------------------- */
/* Helpers: colors, coordinate transforms, collapse state                    */
/* ------------------------------------------------------------------------- */

static int TopoActiveLayout(void)
{
    if (g_topoLayoutPref != TOPO_LAYOUT_AUTO)
        return g_topoLayoutPref;
    if (g_topoMode == TOPO_MODE_NETWORK)
        return TOPO_LAYOUT_RADIAL;
    if (g_topoMode == TOPO_MODE_IPC)
        return TOPO_LAYOUT_FORCE;
    return TOPO_LAYOUT_TREE;
}

static COLORREF TopoKindColor(int kind)
{
    switch (kind)
    {
    case TOPO_KIND_PC:          return RGB(56, 189, 248);  /* Sky / Cyan */
    case TOPO_KIND_GATEWAY:     return RGB(168, 85, 247);  /* Violet */
    case TOPO_KIND_LAN_DEV:     return RGB(16, 185, 129);  /* Emerald */
    case TOPO_KIND_LAN_NEW:     return RGB(245, 158, 11);  /* Amber */
    case TOPO_KIND_PROC:        return RGB(59, 130, 246);  /* Blue */
    case TOPO_KIND_PROC_WARN:   return RGB(239, 68, 68);   /* Red */
    case TOPO_KIND_REMOTE:      return RGB(20, 184, 166);  /* Teal */
    case TOPO_KIND_REMOTE_WARN: return RGB(239, 68, 68);   /* Red */
    case TOPO_KIND_SVC_RUN:     return RGB(34, 197, 94);   /* Green */
    case TOPO_KIND_SVC_STOP:    return RGB(148, 163, 184); /* Slate */
    case TOPO_KIND_HW_CPU:      return RGB(56, 189, 248);  /* Cyan */
    case TOPO_KIND_HW_DISK:     return RGB(245, 158, 11);  /* Amber */
    case TOPO_KIND_HW_USB:      return RGB(168, 85, 247);  /* Violet */
    case TOPO_KIND_IPC_LISTEN:  return RGB(16, 185, 129);  /* Emerald */
    default:                    return RGB(56, 189, 248);
    }
}

static void TopoGetCanvasRect(HWND hwnd, RECT *out)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    out->left = 0;
    out->top = TOPO_TOPBAR_H;
    out->right = rc.right;
    out->bottom = rc.bottom - TOPO_BOTBAR_H;
    if (out->bottom < out->top + 40)
        out->bottom = out->top + 40;
}

static void TopoWorldToScreen(const RECT *canvas, double wx, double wy, int *sx, int *sy)
{
    double cx = (double)(canvas->left + canvas->right) * 0.5;
    double cy = (double)(canvas->top + canvas->bottom) * 0.5;
    *sx = (int)(cx + (wx - g_camX) * g_zoom);
    *sy = (int)(cy + (wy - g_camY) * g_zoom);
}

static void TopoScreenToWorld(const RECT *canvas, int sx, int sy, double *wx, double *wy)
{
    double cx = (double)(canvas->left + canvas->right) * 0.5;
    double cy = (double)(canvas->top + canvas->bottom) * 0.5;
    double z = (g_zoom > 0.05) ? g_zoom : 0.05;
    *wx = g_camX + ((double)sx - cx) / z;
    *wy = g_camY + ((double)sy - cy) / z;
}

static int TopoIsPidCollapsed(DWORD pid)
{
    int i;
    for (i = 0; i < g_collapsedCount; i++)
        if (g_collapsedPids[i] == pid)
            return 1;
    return 0;
}

static void TopoTogglePidCollapsed(DWORD pid)
{
    int i;
    for (i = 0; i < g_collapsedCount; i++)
    {
        if (g_collapsedPids[i] == pid)
        {
            memmove(&g_collapsedPids[i], &g_collapsedPids[i + 1],
                    (size_t)(g_collapsedCount - i - 1) * sizeof(DWORD));
            g_collapsedCount--;
            return;
        }
    }
    if (g_collapsedCount < TOPO_MAX_COLLAPSED)
        g_collapsedPids[g_collapsedCount++] = pid;
}

static int TopoContainsCI(const char *hay, const char *needle)
{
    size_t nlen;
    const char *p;
    if (!needle || !needle[0])
        return 0;
    if (!hay || !hay[0])
        return 0;
    nlen = strlen(needle);
    for (p = hay; *p; p++)
    {
        if (_strnicmp(p, needle, nlen) == 0)
            return 1;
    }
    return 0;
}

static int TopoAddNode(int kind, const char *key, const char *label,
                       const char *sublabel, const char *detail,
                       const char *ip, DWORD pid, DWORD ppid,
                       double metric, int radius, int badges)
{
    TopoNode *n;
    if (g_nodeCount >= TOPO_MAX_NODES)
        return -1;
    n = &g_nodes[g_nodeCount];
    ZeroMemory(n, sizeof(*n));
    n->id = g_nodeCount;
    n->kind = kind;
    strncpy_s(n->key, sizeof(n->key), key ? key : "", _TRUNCATE);
    strncpy_s(n->label, sizeof(n->label), label ? label : "", _TRUNCATE);
    strncpy_s(n->sublabel, sizeof(n->sublabel), sublabel ? sublabel : "", _TRUNCATE);
    strncpy_s(n->detail, sizeof(n->detail), detail ? detail : "", _TRUNCATE);
    strncpy_s(n->ip, sizeof(n->ip), ip ? ip : "", _TRUNCATE);
    n->pid = pid;
    n->ppid = ppid;
    n->metric = metric;
    n->radius = radius < 10 ? 10 : (radius > 30 ? 30 : radius);
    n->badges = badges;
    n->color = TopoKindColor(kind);
    return g_nodeCount++;
}

static int TopoFindEdge(int from, int to)
{
    int i;
    for (i = 0; i < g_edgeCount; i++)
        if (g_edges[i].from == from && g_edges[i].to == to)
            return i;
    return -1;
}

static void TopoAddEdge(int from, int to, double weight, int kind, int directed, const char *label)
{
    TopoEdge *e;
    if (from < 0 || to < 0 || from == to || from >= g_nodeCount || to >= g_nodeCount)
        return;
    if (TopoFindEdge(from, to) >= 0)
        return;
    if (g_edgeCount >= TOPO_MAX_EDGES)
        return;
    e = &g_edges[g_edgeCount++];
    ZeroMemory(e, sizeof(*e));
    e->from = from;
    e->to = to;
    e->weight = weight < 0.0 ? 0.0 : (weight > 1.0 ? 1.0 : weight);
    e->kind = kind;
    e->directed = directed;
    if (label)
        strncpy_s(e->label, sizeof(e->label), label, _TRUNCATE);
}

/* ------------------------------------------------------------------------- */
/* Live Topology Diff (Baseline Capture & Comparison)                        */
/* ------------------------------------------------------------------------- */

static void TopoCaptureBaseline(void)
{
    int i;
    g_baseCount = 0;
    for (i = 0; i < g_nodeCount && g_baseCount < TOPO_MAX_NODES; i++)
    {
        if (g_nodes[i].hidden || g_nodes[i].diffState == 2)
            continue;
        strncpy_s(g_baseNodes[g_baseCount].key, sizeof(g_baseNodes[0].key), g_nodes[i].key, _TRUNCATE);
        strncpy_s(g_baseNodes[g_baseCount].label, sizeof(g_baseNodes[0].label), g_nodes[i].label, _TRUNCATE);
        strncpy_s(g_baseNodes[g_baseCount].sublabel, sizeof(g_baseNodes[0].sublabel), g_nodes[i].sublabel, _TRUNCATE);
        g_baseNodes[g_baseCount].kind = g_nodes[i].kind;
        g_baseNodes[g_baseCount].x = g_nodes[i].x;
        g_baseNodes[g_baseCount].y = g_nodes[i].y;
        g_baseCount++;
    }
    g_diffActive = 1;
    g_diffMode = g_topoMode;
    g_diffNewCount = 0;
    g_diffGoneCount = 0;
}

static void TopoClearBaseline(void)
{
    g_diffActive = 0;
    g_diffMode = -1;
    g_baseCount = 0;
    g_diffNewCount = 0;
    g_diffGoneCount = 0;
}

static void TopoApplyDiffOverlay(void)
{
    int i, j;
    g_diffNewCount = 0;
    g_diffGoneCount = 0;

    if (!g_diffActive || g_diffMode != g_topoMode)
        return;

    /* Mark nodes that were NOT present in baseline as NEW (diffState = 1) */
    for (i = 0; i < g_nodeCount; i++)
    {
        int found = 0;
        for (j = 0; j < g_baseCount; j++)
        {
            if (strcmp(g_nodes[i].key, g_baseNodes[j].key) == 0)
            {
                found = 1;
                break;
            }
        }
        if (!found)
        {
            g_nodes[i].diffState = 1;
            g_diffNewCount++;
        }
    }

    /* Inject ghost nodes for baseline items that disappeared (diffState = 2) */
    for (j = 0; j < g_baseCount && g_nodeCount < TOPO_MAX_NODES; j++)
    {
        int found = 0;
        for (i = 0; i < g_nodeCount; i++)
        {
            if (strcmp(g_nodes[i].key, g_baseNodes[j].key) == 0)
            {
                found = 1;
                break;
            }
        }
        if (!found)
        {
            char det[256];
            int idx;
            snprintf(det, sizeof(det), "[REMOVED since baseline] %s (%s)",
                     g_baseNodes[j].label, g_baseNodes[j].sublabel);
            idx = TopoAddNode(g_baseNodes[j].kind, g_baseNodes[j].key,
                              g_baseNodes[j].label, "REMOVED", det, "",
                              0, 0, 0.0, 13, 0);
            if (idx >= 0)
            {
                g_nodes[idx].diffState = 2;
                g_nodes[idx].x = g_baseNodes[j].x;
                g_nodes[idx].y = g_baseNodes[j].y;
                g_nodes[idx].pinned = 1;
                g_diffGoneCount++;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Blast Radius (Upstream / Downstream BFS) & Search Highlighting            */
/* ------------------------------------------------------------------------- */

static void TopoComputeHighlight(void)
{
    int i;
    int q[TOPO_MAX_NODES];
    int head, tail;

    g_upCount = 0;
    g_downCount = 0;

    for (i = 0; i < g_nodeCount; i++)
    {
        g_nodes[i].hopState = 0;
        g_nodes[i].matchSearch = 0;
        if (g_searchBuf[0])
        {
            if (TopoContainsCI(g_nodes[i].label, g_searchBuf) ||
                TopoContainsCI(g_nodes[i].sublabel, g_searchBuf) ||
                TopoContainsCI(g_nodes[i].detail, g_searchBuf) ||
                TopoContainsCI(g_nodes[i].ip, g_searchBuf))
            {
                g_nodes[i].matchSearch = 1;
            }
        }
    }

    if (g_selIdx < 0 || g_selIdx >= g_nodeCount || g_nodes[g_selIdx].hidden)
        return;

    for (i = 0; i < g_nodeCount; i++)
        g_nodes[i].hopState = 4;

    g_nodes[g_selIdx].hopState = 1;

    /* Upstream BFS */
    head = tail = 0;
    q[tail++] = g_selIdx;
    while (head < tail)
    {
        int u = q[head++];
        for (i = 0; i < g_edgeCount; i++)
        {
            if (g_edges[i].to == u)
            {
                int v = g_edges[i].from;
                if (!g_nodes[v].hidden && g_nodes[v].hopState == 4)
                {
                    g_nodes[v].hopState = 2;
                    g_upCount++;
                    if (tail < TOPO_MAX_NODES)
                        q[tail++] = v;
                }
            }
        }
    }

    /* Downstream BFS */
    head = tail = 0;
    q[tail++] = g_selIdx;
    while (head < tail)
    {
        int u = q[head++];
        for (i = 0; i < g_edgeCount; i++)
        {
            if (g_edges[i].from == u)
            {
                int v = g_edges[i].to;
                if (!g_nodes[v].hidden && g_nodes[v].hopState == 4)
                {
                    g_nodes[v].hopState = 3;
                    g_downCount++;
                    if (tail < TOPO_MAX_NODES)
                        q[tail++] = v;
                }
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Layout Engines: Radial, Hierarchical Tree/DAG, Force-Directed             */
/* ------------------------------------------------------------------------- */

static void TopoLayoutRadial(void)
{
    int i;
    int lanIdx[TOPO_MAX_NODES], nLan = 0;
    int procIdx[TOPO_MAX_NODES], nProc = 0;
    int remIdx[TOPO_MAX_NODES], nRem = 0;
    int gwIdx = -1, pcIdx = -1;

    if (g_topoMode == TOPO_MODE_NETWORK)
    {
        for (i = 0; i < g_nodeCount; i++)
        {
            if (g_nodes[i].hidden) continue;
            if (g_nodes[i].kind == TOPO_KIND_PC) pcIdx = i;
            else if (g_nodes[i].kind == TOPO_KIND_GATEWAY) gwIdx = i;
            else if (g_nodes[i].kind == TOPO_KIND_LAN_DEV || g_nodes[i].kind == TOPO_KIND_LAN_NEW)
                lanIdx[nLan++] = i;
            else if (g_nodes[i].kind == TOPO_KIND_PROC || g_nodes[i].kind == TOPO_KIND_PROC_WARN)
                procIdx[nProc++] = i;
            else
                remIdx[nRem++] = i;
        }

        if (pcIdx >= 0 && !g_nodes[pcIdx].pinned) { g_nodes[pcIdx].x = 0.0; g_nodes[pcIdx].y = 0.0; }
        if (gwIdx >= 0 && !g_nodes[gwIdx].pinned) { g_nodes[gwIdx].x = -210.0; g_nodes[gwIdx].y = 0.0; }

        for (i = 0; i < nLan; i++)
        {
            int idx = lanIdx[i];
            double spread = TOPO_PI * 1.15;
            double ang = TOPO_PI - spread * 0.5 + (nLan > 1 ? spread * (double)i / (double)(nLan - 1) : spread * 0.5);
            double r = 175.0 + (i % 2) * 62.0;
            if (!g_nodes[idx].pinned)
            {
                g_nodes[idx].x = (gwIdx >= 0 ? -210.0 : 0.0) + cos(ang) * r;
                g_nodes[idx].y = sin(ang) * r;
            }
        }

        for (i = 0; i < nProc; i++)
        {
            int idx = procIdx[i];
            double spread = TOPO_PI * 0.88;
            double ang = -spread * 0.5 + (nProc > 1 ? spread * (double)i / (double)(nProc - 1) : spread * 0.5);
            double r = 195.0 + (i % 2) * 38.0;
            if (!g_nodes[idx].pinned)
            {
                g_nodes[idx].x = cos(ang) * r;
                g_nodes[idx].y = sin(ang) * r;
            }
        }

        for (i = 0; i < nRem; i++)
        {
            int idx = remIdx[i];
            double spread = TOPO_PI * 1.05;
            double ang = -spread * 0.5 + (nRem > 1 ? spread * (double)i / (double)(nRem - 1) : spread * 0.5);
            double r = 385.0 + (i % 2) * 68.0;
            if (!g_nodes[idx].pinned)
            {
                g_nodes[idx].x = cos(ang) * r;
                g_nodes[idx].y = sin(ang) * r;
            }
        }
        return;
    }

    {
        int lvlCounts[16] = {0};
        int lvlSlots[16] = {0};
        for (i = 0; i < g_nodeCount; i++)
        {
            int lv = g_nodes[i].level;
            if (g_nodes[i].hidden) continue;
            if (lv < 0) lv = 0;
            if (lv > 15) lv = 15;
            lvlCounts[lv]++;
        }
        for (i = 0; i < g_nodeCount; i++)
        {
            int lv, slot, tot;
            double r, ang;
            if (g_nodes[i].hidden || g_nodes[i].pinned) continue;
            lv = g_nodes[i].level;
            if (lv < 0) lv = 0;
            if (lv > 15) lv = 15;
            slot = lvlSlots[lv]++;
            tot = lvlCounts[lv] > 0 ? lvlCounts[lv] : 1;
            r = (lv == 0 && tot == 1) ? 0.0 : (95.0 + lv * 130.0 + (slot % 2) * 28.0);
            ang = (2.0 * TOPO_PI * (double)slot) / (double)tot - TOPO_PI * 0.5;
            g_nodes[i].x = cos(ang) * r;
            g_nodes[i].y = sin(ang) * r;
        }
    }
}

static void TopoLayoutHierarchical(void)
{
    int i, e, iter;
    int lvlCounts[24] = {0};
    int lvlSlots[24] = {0};
    int maxLvl = 0;
    double colStep = 220.0;
    double rowStep = 58.0;

    for (i = 0; i < g_nodeCount; i++)
        g_nodes[i].level = 0;

    for (iter = 0; iter < 12; iter++)
    {
        int changed = 0;
        for (e = 0; e < g_edgeCount; e++)
        {
            int u = g_edges[e].from;
            int v = g_edges[e].to;
            if (g_nodes[u].hidden || g_nodes[v].hidden) continue;
            if (g_nodes[v].level < g_nodes[u].level + 1 && g_nodes[u].level + 1 < 20)
            {
                g_nodes[v].level = g_nodes[u].level + 1;
                changed = 1;
            }
        }
        if (!changed) break;
    }

    for (i = 0; i < g_nodeCount; i++)
    {
        int lv;
        if (g_nodes[i].hidden) continue;
        lv = g_nodes[i].level;
        if (lv < 0) lv = 0;
        if (lv > 23) lv = 23;
        lvlCounts[lv]++;
        if (lv > maxLvl) maxLvl = lv;
    }

    for (i = 0; i < g_nodeCount; i++)
    {
        int lv, slot, tot;
        double x, y;
        if (g_nodes[i].hidden || g_nodes[i].pinned) continue;
        lv = g_nodes[i].level;
        if (lv < 0) lv = 0;
        if (lv > 23) lv = 23;
        slot = lvlSlots[lv]++;
        tot = lvlCounts[lv] > 0 ? lvlCounts[lv] : 1;
        x = ((double)lv - (double)maxLvl * 0.5) * colStep;
        y = ((double)slot - (double)(tot - 1) * 0.5) * rowStep;
        if (tot > 14)
            x += (slot % 2) * 34.0;
        g_nodes[i].x = x;
        g_nodes[i].y = y;
    }

    for (iter = 0; iter < 2; iter++)
    {
        for (i = 0; i < g_nodeCount; i++)
        {
            double sumY = 0.0;
            int cnt = 0;
            if (g_nodes[i].hidden || g_nodes[i].pinned || g_nodes[i].level == 0)
                continue;
            for (e = 0; e < g_edgeCount; e++)
            {
                if (g_edges[e].to == i && !g_nodes[g_edges[e].from].hidden)
                {
                    sumY += g_nodes[g_edges[e].from].y;
                    cnt++;
                }
            }
            if (cnt > 0)
                g_nodes[i].y = g_nodes[i].y * 0.45 + (sumY / (double)cnt) * 0.55;
        }
        for (int lv = 0; lv <= maxLvl && lv < 24; lv++)
        {
            int idx[TOPO_MAX_NODES], n = 0, a, b;
            for (i = 0; i < g_nodeCount; i++)
                if (!g_nodes[i].hidden && g_nodes[i].level == lv)
                    idx[n++] = i;
            for (a = 0; a < n; a++)
            {
                for (b = a + 1; b < n; b++)
                {
                    if (g_nodes[idx[b]].y < g_nodes[idx[a]].y)
                    {
                        int t = idx[a]; idx[a] = idx[b]; idx[b] = t;
                    }
                }
            }
            for (a = 1; a < n; a++)
            {
                double minGap = 48.0;
                if (!g_nodes[idx[a]].pinned && g_nodes[idx[a]].y < g_nodes[idx[a - 1]].y + minGap)
                    g_nodes[idx[a]].y = g_nodes[idx[a - 1]].y + minGap;
            }
        }
    }
}

static void TopoStepForceLayout(void)
{
    int i, j, e;
    double fx[TOPO_MAX_NODES] = {0};
    double fy[TOPO_MAX_NODES] = {0};
    double totalMove = 0.0;
    const double kRepel = 28000.0;
    const double kSpring = 0.018;
    const double kRestLen = 140.0;
    const double kGrav = 0.008;
    const double damping = 0.80;

    if (g_nodeCount <= 1 || g_forceSettled)
        return;

    for (i = 0; i < g_nodeCount; i++)
    {
        if (g_nodes[i].hidden) continue;
        for (j = i + 1; j < g_nodeCount; j++)
        {
            double dx, dy, dist2, dist, f;
            if (g_nodes[j].hidden) continue;
            dx = g_nodes[i].x - g_nodes[j].x;
            dy = g_nodes[i].y - g_nodes[j].y;
            dist2 = dx * dx + dy * dy + 25.0;
            if (dist2 > 360000.0) continue;
            dist = sqrt(dist2);
            f = kRepel / dist2;
            fx[i] += (dx / dist) * f;
            fy[i] += (dy / dist) * f;
            fx[j] -= (dx / dist) * f;
            fy[j] -= (dy / dist) * f;
        }
        fx[i] -= g_nodes[i].x * kGrav;
        fy[i] -= g_nodes[i].y * kGrav;
    }

    for (e = 0; e < g_edgeCount; e++)
    {
        int u = g_edges[e].from;
        int v = g_edges[e].to;
        double dx, dy, dist, f;
        if (g_nodes[u].hidden || g_nodes[v].hidden) continue;
        dx = g_nodes[v].x - g_nodes[u].x;
        dy = g_nodes[v].y - g_nodes[u].y;
        dist = sqrt(dx * dx + dy * dy) + 0.01;
        f = (dist - kRestLen) * kSpring;
        fx[u] += (dx / dist) * f;
        fy[u] += (dy / dist) * f;
        fx[v] -= (dx / dist) * f;
        fy[v] -= (dy / dist) * f;
    }

    for (i = 0; i < g_nodeCount; i++)
    {
        double speed;
        if (g_nodes[i].hidden || g_nodes[i].pinned) continue;
        g_nodes[i].vx = (g_nodes[i].vx + fx[i]) * damping;
        g_nodes[i].vy = (g_nodes[i].vy + fy[i]) * damping;
        speed = sqrt(g_nodes[i].vx * g_nodes[i].vx + g_nodes[i].vy * g_nodes[i].vy);
        if (speed > 24.0)
        {
            g_nodes[i].vx = (g_nodes[i].vx / speed) * 24.0;
            g_nodes[i].vy = (g_nodes[i].vy / speed) * 24.0;
            speed = 24.0;
        }
        g_nodes[i].x += g_nodes[i].vx;
        g_nodes[i].y += g_nodes[i].vy;
        totalMove += speed;
    }

    g_forceSteps++;
    if ((totalMove < 0.85 && g_forceSteps > 20) || g_forceSteps > 160)
        g_forceSettled = 1;
}

static void TopoApplyLayout(void)
{
    int lay = TopoActiveLayout();
    g_forceSettled = 0;
    g_forceSteps = 0;

    if (lay == TOPO_LAYOUT_RADIAL)
    {
        TopoLayoutRadial();
        g_forceSettled = 1;
    }
    else if (lay == TOPO_LAYOUT_TREE)
    {
        TopoLayoutHierarchical();
        g_forceSettled = 1;
    }
    else
    {
        TopoLayoutRadial();
        for (int k = 0; k < 28; k++)
            TopoStepForceLayout();
    }
}

static void TopoFitToView(HWND hwnd)
{
    RECT canvas;
    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    int vis = 0, i;
    double bw, bh, cw, ch, zx, zy;

    if (!hwnd) return;
    TopoGetCanvasRect(hwnd, &canvas);
    cw = (double)(canvas.right - canvas.left) - 90.0;
    ch = (double)(canvas.bottom - canvas.top) - 90.0;
    if (cw < 100.0) cw = 100.0;
    if (ch < 80.0) ch = 80.0;

    for (i = 0; i < g_nodeCount; i++)
    {
        if (g_nodes[i].hidden) continue;
        if (g_nodes[i].x - g_nodes[i].radius < minX) minX = g_nodes[i].x - g_nodes[i].radius;
        if (g_nodes[i].x + g_nodes[i].radius > maxX) maxX = g_nodes[i].x + g_nodes[i].radius;
        if (g_nodes[i].y - g_nodes[i].radius < minY) minY = g_nodes[i].y - g_nodes[i].radius;
        if (g_nodes[i].y + g_nodes[i].radius > maxY) maxY = g_nodes[i].y + g_nodes[i].radius;
        vis++;
    }

    if (vis == 0)
    {
        g_camX = 0.0; g_camY = 0.0; g_zoom = 1.0;
        return;
    }

    g_camX = (minX + maxX) * 0.5;
    g_camY = (minY + maxY) * 0.5;
    bw = (maxX - minX) + 80.0;
    bh = (maxY - minY) + 80.0;
    if (bw < 180.0) bw = 180.0;
    if (bh < 140.0) bh = 140.0;
    zx = cw / bw;
    zy = ch / bh;
    g_zoom = (zx < zy) ? zx : zy;
    if (g_zoom < 0.25) g_zoom = 0.25;
    if (g_zoom > 1.35) g_zoom = 1.35;
}

/* ------------------------------------------------------------------------- */
/* Mode 0: Network / LAN & Traffic Flow Builder                              */
/* ------------------------------------------------------------------------- */

static void TopoGetLocalGateway(char *gwIp, size_t gwSz, char *localIp, size_t locSz)
{
    ULONG sz = 0;
    IP_ADAPTER_INFO *info = NULL;
    gwIp[0] = '\0';
    localIp[0] = '\0';
    if (GetAdaptersInfo(NULL, &sz) == ERROR_BUFFER_OVERFLOW && sz > 0 && sz < 1048576)
    {
        info = (IP_ADAPTER_INFO *)malloc(sz);
        if (info && GetAdaptersInfo(info, &sz) == NO_ERROR)
        {
            IP_ADAPTER_INFO *a;
            for (a = info; a; a = a->Next)
            {
                const char *gw = a->GatewayList.IpAddress.String;
                const char *ip = a->IpAddressList.IpAddress.String;
                if (gw && gw[0] && strcmp(gw, "0.0.0.0") != 0)
                {
                    strncpy_s(gwIp, gwSz, gw, _TRUNCATE);
                    if (ip && ip[0])
                        strncpy_s(localIp, locSz, ip, _TRUNCATE);
                    break;
                }
            }
        }
        free(info);
    }
}

static void TopoBuildNetworkGraph(void)
{
    char hostName[64] = "This PC";
    char gwIp[32] = "";
    char localIp[32] = "";
    char sub[64], det[256];
    int pcIdx, gwIdx = -1;
    int i, lanAdded = 0;
    double maxBps = 1024.0;

    gethostname(hostName, (int)sizeof(hostName) - 1);
    TopoGetLocalGateway(gwIp, sizeof(gwIp), localIp, sizeof(localIp));

    snprintf(sub, sizeof(sub), "%s", localIp[0] ? localIp : "Local Host");
    snprintf(det, sizeof(det), "Host: %s | IP: %s | Down: %.1f KB/s | Up: %.1f KB/s",
             hostName, localIp[0] ? localIp : "-",
             ultimoNetDown / 1024.0, ultimoNetUp / 1024.0);
    pcIdx = TopoAddNode(TOPO_KIND_PC, "net:pc", hostName, sub, det, localIp, 0, 0,
                        (ultimoNetDown + ultimoNetUp) / 1024.0, 26, TOPO_BADGE_NET);

    if (gwIp[0])
    {
        snprintf(det, sizeof(det), "Default Gateway: %s | Local Interface: %s", gwIp, localIp);
        gwIdx = TopoAddNode(TOPO_KIND_GATEWAY, "net:gw", "Gateway", gwIp, det, gwIp, 0, 0, 0.0, 21, 0);
        TopoAddEdge(gwIdx, pcIdx, 0.75, 0, 0, "LAN");
    }

    for (i = 0; i < g_lanDeviceCount && lanAdded < 28; i++)
    {
        const LanDevice *d = &g_lanDevices[i];
        int isNew, nIdx;
        char key[96], lbl[64];
        if (d->self) continue;
        if (gwIp[0] && strcmp(d->ipText, gwIp) == 0) continue;
        isNew = (_stricmp(d->estado, "NOVO") == 0 || _stricmp(d->estado, "NEW") == 0);
        snprintf(key, sizeof(key), "lan:%s", d->ipText);
        snprintf(lbl, sizeof(lbl), "%s", d->host[0] ? d->host : d->ipText);
        snprintf(sub, sizeof(sub), "%s", d->vendor[0] ? d->vendor : d->ipText);
        snprintf(det, sizeof(det), "LAN Device | IP: %s | MAC: %s | Vendor: %s | Status: %s",
                 d->ipText, d->macText, d->vendor[0] ? d->vendor : "Unknown", d->estado);
        nIdx = TopoAddNode(isNew ? TOPO_KIND_LAN_NEW : TOPO_KIND_LAN_DEV,
                           key, lbl, sub, det, d->ipText, 0, 0, 0.0, 14,
                           isNew ? TOPO_BADGE_NEW : 0);
        TopoAddEdge(gwIdx >= 0 ? gwIdx : pcIdx, nIdx, 0.35, 0, 0, NULL);
        lanAdded++;
    }

    if (lanAdded == 0)
    {
        ULONG arpSz = 0;
        if (GetIpNetTable(NULL, &arpSz, FALSE) == ERROR_INSUFFICIENT_BUFFER && arpSz > 0 && arpSz < 524288)
        {
            MIB_IPNETTABLE *tbl = (MIB_IPNETTABLE *)malloc(arpSz);
            if (tbl && GetIpNetTable(tbl, &arpSz, FALSE) == NO_ERROR)
            {
                DWORD r;
                for (r = 0; r < tbl->dwNumEntries && lanAdded < 24; r++)
                {
                    const MIB_IPNETROW *row = &tbl->table[r];
                    struct in_addr ina;
                    char ipStr[32], macStr[24], key[96];
                    int nIdx;
                    if (row->dwType != MIB_IPNET_TYPE_DYNAMIC && row->dwType != MIB_IPNET_TYPE_STATIC)
                        continue;
                    if (row->dwPhysAddrLen != 6)
                        continue;
                    ina.s_addr = row->dwAddr;
                    if ((ntohl(row->dwAddr) & 0xF0000000UL) == 0xE0000000UL ||
                        (ntohl(row->dwAddr) & 0xFF000000UL) == 0x7F000000UL ||
                        (ntohl(row->dwAddr) & 0x000000FFUL) == 0xFFUL)
                        continue;
                    snprintf(ipStr, sizeof(ipStr), "%s", inet_ntoa(ina));
                    if (gwIp[0] && strcmp(ipStr, gwIp) == 0) continue;
                    if (localIp[0] && strcmp(ipStr, localIp) == 0) continue;
                    snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X",
                             row->bPhysAddr[0], row->bPhysAddr[1], row->bPhysAddr[2],
                             row->bPhysAddr[3], row->bPhysAddr[4], row->bPhysAddr[5]);
                    snprintf(key, sizeof(key), "lan:%s", ipStr);
                    snprintf(det, sizeof(det), "ARP Neighbor | IP: %s | MAC: %s | Type: %s",
                             ipStr, macStr, row->dwType == MIB_IPNET_TYPE_DYNAMIC ? "Dynamic" : "Static");
                    nIdx = TopoAddNode(TOPO_KIND_LAN_DEV, key, ipStr, macStr, det, ipStr, 0, 0, 0.0, 14, 0);
                    TopoAddEdge(gwIdx >= 0 ? gwIdx : pcIdx, nIdx, 0.30, 0, 0, NULL);
                    lanAdded++;
                }
            }
            free(tbl);
        }
    }

    if (g_conexoesTotal == 0)
        ConexoesRecolher();

    for (i = 0; i < totalListaProcessos; i++)
    {
        double bps = listaProcessos[i].netDownBps + listaProcessos[i].netUpBps;
        if (bps > maxBps) maxBps = bps;
    }

    {
        int procAdded = 0, remAdded = 0;
        for (i = 0; i < g_conexoesTotal && procAdded < 18 && remAdded < 32; i++)
        {
            const ConexaoInfo *c = &g_conexoes[i];
            char remIp[48] = "";
            char pKey[96], rKey[96], rLbl[64], pSub[64], edgeLbl[32];
            int pIdx = -1, rIdx = -1, k;
            double pBps = 0.0;
            int blocked;

            if (!c->estabelecida && !c->udp) continue;
            if (!c->remoto[0] || c->remoto[0] == '*') continue;
            if (!CxExtrairIP(c->remoto, remIp, sizeof(remIp))) continue;
            if (strcmp(remIp, "0.0.0.0") == 0 || strcmp(remIp, "::") == 0 ||
                strcmp(remIp, "127.0.0.1") == 0 || strcmp(remIp, "::1") == 0)
                continue;

            for (k = 0; k < totalListaProcessos; k++)
            {
                if (listaProcessos[k].pid == c->pid)
                {
                    pBps = listaProcessos[k].netDownBps + listaProcessos[k].netUpBps;
                    break;
                }
            }

            snprintf(pKey, sizeof(pKey), "proc:%lu", (unsigned long)c->pid);
            for (k = 0; k < g_nodeCount; k++)
                if (strcmp(g_nodes[k].key, pKey) == 0) { pIdx = k; break; }

            if (pIdx < 0)
            {
                if (procAdded >= 16) continue;
                blocked = FwIsProcessBlocked(c->proc);
                if (pBps >= 1024.0)
                    snprintf(pSub, sizeof(pSub), "%.1f KB/s", pBps / 1024.0);
                else
                    snprintf(pSub, sizeof(pSub), "PID %lu", (unsigned long)c->pid);
                snprintf(det, sizeof(det), "Process: %s (PID %lu) | Net: %.1f KB/s | Firewall: %s",
                         c->proc[0] ? c->proc : "Unknown", (unsigned long)c->pid,
                         pBps / 1024.0, blocked ? "BLOCKED" : "Allowed");
                pIdx = TopoAddNode(blocked ? TOPO_KIND_PROC_WARN : TOPO_KIND_PROC,
                                   pKey, c->proc[0] ? c->proc : "Process", pSub, det,
                                   "", c->pid, 0, pBps / 1024.0,
                                   15 + (int)((pBps / maxBps) * 8.0),
                                   TOPO_BADGE_NET | (blocked ? TOPO_BADGE_WARN : 0));
                TopoAddEdge(pcIdx, pIdx, 0.25 + 0.75 * (pBps / maxBps), 1, 1, NULL);
                procAdded++;
            }

            snprintf(rKey, sizeof(rKey), "rem:%s", remIp);
            for (k = 0; k < g_nodeCount; k++)
                if (strcmp(g_nodes[k].key, rKey) == 0) { rIdx = k; break; }

            if (rIdx < 0)
            {
                const char *dns = (c->dns[0] && strcmp(c->dns, remIp) != 0) ? c->dns : CxDnsNome(c->remoto);
                int warn = c->portaIncomum || FwIsIpBlocked(remIp);
                if (remAdded >= 28) continue;
                snprintf(rLbl, sizeof(rLbl), "%s", (dns && dns[0]) ? dns : remIp);
                snprintf(det, sizeof(det), "Remote: %s (%s) | Proto: %s | Endpoint: %s%s",
                         (dns && dns[0]) ? dns : remIp, remIp, CxProtoTxt(c), c->remoto,
                         c->portaIncomum ? " | [UNUSUAL PORT]" : "");
                rIdx = TopoAddNode(warn ? TOPO_KIND_REMOTE_WARN : TOPO_KIND_REMOTE,
                                   rKey, rLbl, remIp, det, remIp, 0, 0, 0.0, 14,
                                   warn ? TOPO_BADGE_WARN : 0);
                remAdded++;
            }

            snprintf(edgeLbl, sizeof(edgeLbl), "%s", CxProtoTxt(c));
            TopoAddEdge(pIdx, rIdx, 0.20 + 0.80 * (pBps / maxBps),
                        c->portaIncomum ? 4 : 1, 1, edgeLbl);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Mode 1: Process Genealogy Tree Builder (PPID -> PID)                      */
/* ------------------------------------------------------------------------- */

static int TopoIsSuspiciousChain(const char *parentExe, const char *childExe)
{
    static const char *kRiskyParents[] = {
        "winword.exe", "excel.exe", "powerpnt.exe", "outlook.exe",
        "acrord32.exe", "acrobat.exe", "chrome.exe", "msedge.exe", "firefox.exe"
    };
    static const char *kShellChildren[] = {
        "powershell.exe", "pwsh.exe", "cmd.exe", "wscript.exe",
        "cscript.exe", "mshta.exe", "rundll32.exe", "regsvr32.exe"
    };
    int i, j;
    if (!parentExe || !childExe) return 0;
    for (i = 0; i < (int)(sizeof(kRiskyParents) / sizeof(kRiskyParents[0])); i++)
    {
        if (_stricmp(parentExe, kRiskyParents[i]) == 0)
        {
            for (j = 0; j < (int)(sizeof(kShellChildren) / sizeof(kShellChildren[0])); j++)
                if (_stricmp(childExe, kShellChildren[j]) == 0)
                    return 1;
        }
    }
    return 0;
}

static void TopoMarkHiddenSubtree(int parentIdx)
{
    int e;
    for (e = 0; e < g_edgeCount; e++)
    {
        if (g_edges[e].from == parentIdx)
        {
            int c = g_edges[e].to;
            if (!g_nodes[c].hidden)
            {
                g_nodes[c].hidden = 1;
                TopoMarkHiddenSubtree(c);
            }
        }
    }
}

static void TopoBuildProcessTreeGraph(void)
{
    int keep[MAX_PROCESSES] = {0};
    double score[MAX_PROCESSES] = {0};
    int order[MAX_PROCESSES];
    int n = totalListaProcessos;
    int i, j, keptCount = 0;
    int pidToNode[MAX_PROCESSES];

    if (n > MAX_PROCESSES) n = MAX_PROCESSES;
    if (n <= 0) return;

    for (i = 0; i < n; i++)
    {
        const ProcessoInfo *p = &listaProcessos[i];
        double netKBs = (p->netDownBps + p->netUpBps) / 1024.0;
        double dskKBs = (p->diskReadBps + p->diskWriteBps) / 1024.0;
        score[i] = p->cpuPercent * 8.0 + (double)p->memUsageMB * 0.05 + netKBs * 0.3 + dskKBs * 0.08;
        order[i] = i;
        pidToNode[i] = -1;
        if (g_searchBuf[0] && TopoContainsCI(p->exeFile, g_searchBuf))
        {
            keep[i] = 1;
            keptCount++;
        }
    }

    for (i = 0; i < n && i < 65; i++)
    {
        int best = i;
        for (j = i + 1; j < n; j++)
            if (score[order[j]] > score[order[best]]) best = j;
        if (best != i)
        {
            int t = order[i]; order[i] = order[best]; order[best] = t;
        }
        if (keptCount < 90 && !keep[order[i]])
        {
            keep[order[i]] = 1;
            keptCount++;
        }
    }

    for (i = 0; i < n; i++)
    {
        DWORD curPpid;
        int depth = 0;
        if (!keep[i]) continue;
        curPpid = listaProcessos[i].ppid;
        while (curPpid > 0 && depth < 12)
        {
            int found = -1;
            for (j = 0; j < n; j++)
            {
                if (listaProcessos[j].pid == curPpid && listaProcessos[j].pid != listaProcessos[i].pid)
                {
                    found = j;
                    break;
                }
            }
            if (found < 0) break;
            if (!keep[found] && keptCount < 130)
            {
                keep[found] = 1;
                keptCount++;
            }
            curPpid = listaProcessos[found].ppid;
            depth++;
        }
    }

    for (i = 0; i < n && g_nodeCount < TOPO_MAX_NODES; i++)
    {
        const ProcessoInfo *p = &listaProcessos[i];
        char key[96], sub[64], det[256];
        double netKBs, dskKBs;
        int rad, badges = 0, kind = TOPO_KIND_PROC;
        int isCollapsed;

        if (!keep[i]) continue;
        netKBs = (p->netDownBps + p->netUpBps) / 1024.0;
        dskKBs = (p->diskReadBps + p->diskWriteBps) / 1024.0;
        if (netKBs >= 1.0) badges |= TOPO_BADGE_NET;
        if (p->cpuPercent >= 25.0) { badges |= TOPO_BADGE_WARN; kind = TOPO_KIND_PROC_WARN; }
        isCollapsed = TopoIsPidCollapsed(p->pid);
        if (isCollapsed) badges |= TOPO_BADGE_COLLAPSED;

        snprintf(key, sizeof(key), "pid:%lu", (unsigned long)p->pid);
        snprintf(sub, sizeof(sub), "%.1f%% | %lu MB", p->cpuPercent, (unsigned long)p->memUsageMB);
        snprintf(det, sizeof(det), "%s (PID %lu, PPID %lu) | CPU: %.1f%% | RAM: %lu MB | Disk: %.0f KB/s | Net: %.1f KB/s",
                 p->exeFile, (unsigned long)p->pid, (unsigned long)p->ppid,
                 p->cpuPercent, (unsigned long)p->memUsageMB, dskKBs, netKBs);

        rad = 12 + (int)(sqrt((double)p->memUsageMB) * 0.35);
        if (rad > 24) rad = 24;

        pidToNode[i] = TopoAddNode(kind, key, p->exeFile, sub, det, "",
                                   p->pid, p->ppid, p->cpuPercent, rad, badges);
        if (pidToNode[i] >= 0)
            g_nodes[pidToNode[i]].collapsed = isCollapsed;
    }

    for (i = 0; i < n; i++)
    {
        int childIdx = pidToNode[i];
        int parentIdx = -1;
        if (childIdx < 0) continue;
        for (j = 0; j < n; j++)
        {
            if (pidToNode[j] >= 0 && listaProcessos[j].pid == listaProcessos[i].ppid &&
                listaProcessos[j].pid != listaProcessos[i].pid)
            {
                parentIdx = pidToNode[j];
                break;
            }
        }
        if (parentIdx >= 0)
        {
            int susp = TopoIsSuspiciousChain(g_nodes[parentIdx].label, g_nodes[childIdx].label);
            if (susp)
            {
                g_nodes[childIdx].kind = TOPO_KIND_PROC_WARN;
                g_nodes[childIdx].color = TopoKindColor(TOPO_KIND_PROC_WARN);
                g_nodes[childIdx].badges |= TOPO_BADGE_WARN;
                strncat_s(g_nodes[childIdx].detail, sizeof(g_nodes[childIdx].detail),
                          " | [SUSPICIOUS SPAWN CHAIN]", _TRUNCATE);
            }
            TopoAddEdge(parentIdx, childIdx, susp ? 0.95 : 0.35, susp ? 4 : 2, 1, susp ? "ALERT" : NULL);
            g_nodes[parentIdx].childCount++;
        }
    }

    for (i = 0; i < g_nodeCount; i++)
    {
        if (g_nodes[i].collapsed && g_nodes[i].childCount > 0)
        {
            int before = 0, after = 0, k;
            for (k = 0; k < g_nodeCount; k++) if (g_nodes[k].hidden) before++;
            TopoMarkHiddenSubtree(i);
            for (k = 0; k < g_nodeCount; k++) if (g_nodes[k].hidden) after++;
            g_nodes[i].hiddenChildren = after - before;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Mode 2: Windows Service Dependencies DAG (SCM Blast Radius)               */
/* ------------------------------------------------------------------------- */

typedef struct
{
    char name[96];
    char disp[128];
    DWORD state;
    DWORD pid;
    char deps[384];
    int deg;
} SvcTmp;

static void TopoBuildServicesGraph(void)
{
    SC_HANDLE scm;
    DWORD needed = 0, returned = 0, resume = 0;
    BYTE *buf = NULL;
    ENUM_SERVICE_STATUS_PROCESSA *svcs = NULL;
    SvcTmp *list = NULL;
    int listN = 0, i, j;
    BYTE cfgBuf[4096];

    scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    if (!scm)
    {
        TopoAddNode(TOPO_KIND_SVC_STOP, "svc:err", "SCM Access Denied",
                    "Run as Admin for full view", "Could not open Service Control Manager.",
                    "", 0, 0, 0.0, 20, TOPO_BADGE_WARN);
        return;
    }

    EnumServicesStatusExA(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                          NULL, 0, &needed, &returned, &resume, NULL);
    if (needed == 0 || needed > 4 * 1024 * 1024)
    {
        CloseServiceHandle(scm);
        return;
    }

    buf = (BYTE *)malloc(needed);
    if (!buf)
    {
        CloseServiceHandle(scm);
        return;
    }

    if (!EnumServicesStatusExA(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                               buf, needed, &needed, &returned, &resume, NULL))
    {
        free(buf);
        CloseServiceHandle(scm);
        return;
    }

    svcs = (ENUM_SERVICE_STATUS_PROCESSA *)buf;
    list = (SvcTmp *)calloc(returned, sizeof(SvcTmp));
    if (!list)
    {
        free(buf);
        CloseServiceHandle(scm);
        return;
    }

    for (i = 0; i < (int)returned; i++)
    {
        SC_HANDLE hs;
        DWORD cfgNeed = 0;
        SvcTmp *st = &list[listN];

        strncpy_s(st->name, sizeof(st->name), svcs[i].lpServiceName ? svcs[i].lpServiceName : "", _TRUNCATE);
        strncpy_s(st->disp, sizeof(st->disp), svcs[i].lpDisplayName ? svcs[i].lpDisplayName : st->name, _TRUNCATE);
        st->state = svcs[i].ServiceStatusProcess.dwCurrentState;
        st->pid = svcs[i].ServiceStatusProcess.dwProcessId;
        st->deps[0] = '\0';
        st->deg = (st->state == SERVICE_RUNNING) ? 1 : 0;

        hs = OpenServiceA(scm, st->name, SERVICE_QUERY_CONFIG);
        if (hs)
        {
            if (QueryServiceConfigA(hs, (LPQUERY_SERVICE_CONFIGA)cfgBuf, sizeof(cfgBuf), &cfgNeed))
            {
                LPQUERY_SERVICE_CONFIGA cfg = (LPQUERY_SERVICE_CONFIGA)cfgBuf;
                if (cfg->lpDependencies && cfg->lpDependencies[0])
                {
                    const char *p = cfg->lpDependencies;
                    while (*p)
                    {
                        if (*p != '+')
                        {
                            if (st->deps[0])
                                strncat_s(st->deps, sizeof(st->deps), ",", _TRUNCATE);
                            strncat_s(st->deps, sizeof(st->deps), p, _TRUNCATE);
                            st->deg += 2;
                        }
                        p += strlen(p) + 1;
                    }
                }
            }
            CloseServiceHandle(hs);
        }
        listN++;
    }

    for (i = 0; i < listN; i++)
    {
        char tmp[384], *ctx = NULL, *tok;
        if (!list[i].deps[0]) continue;
        strncpy_s(tmp, sizeof(tmp), list[i].deps, _TRUNCATE);
        tok = strtok_s(tmp, ",", &ctx);
        while (tok)
        {
            for (j = 0; j < listN; j++)
            {
                if (_stricmp(list[j].name, tok) == 0)
                {
                    list[j].deg += 4;
                    break;
                }
            }
            tok = strtok_s(NULL, ",", &ctx);
        }
    }

    {
        int sel[2048] = {0};
        int idxMap[2048];
        int selCount = 0;
        if (listN > 2048) listN = 2048;
        for (i = 0; i < listN; i++) idxMap[i] = -1;

        for (i = 0; i < listN; i++)
        {
            if (g_searchBuf[0] &&
                (TopoContainsCI(list[i].name, g_searchBuf) || TopoContainsCI(list[i].disp, g_searchBuf)))
            {
                sel[i] = 1;
                selCount++;
            }
        }

        for (i = 0; i < listN && selCount < 105; i++)
        {
            if (!sel[i] && list[i].deg >= 3 && list[i].state == SERVICE_RUNNING)
            {
                sel[i] = 1;
                selCount++;
            }
        }
        for (i = 0; i < listN && selCount < 115; i++)
        {
            if (!sel[i] && list[i].deg >= 3)
            {
                sel[i] = 1;
                selCount++;
            }
        }

        for (i = 0; i < listN; i++)
        {
            char tmp[384], *ctx = NULL, *tok;
            if (!sel[i] || !list[i].deps[0]) continue;
            strncpy_s(tmp, sizeof(tmp), list[i].deps, _TRUNCATE);
            tok = strtok_s(tmp, ",", &ctx);
            while (tok)
            {
                for (j = 0; j < listN; j++)
                {
                    if (_stricmp(list[j].name, tok) == 0 && !sel[j] && selCount < 150)
                    {
                        sel[j] = 1;
                        selCount++;
                        break;
                    }
                }
                tok = strtok_s(NULL, ",", &ctx);
            }
        }

        for (i = 0; i < listN && g_nodeCount < TOPO_MAX_NODES; i++)
        {
            char key[96], sub[64], det[256];
            int run = (list[i].state == SERVICE_RUNNING);
            int rad = 12 + (list[i].deg > 20 ? 12 : list[i].deg / 2);
            if (!sel[i]) continue;
            snprintf(key, sizeof(key), "svc:%s", list[i].name);
            if (run && list[i].pid > 0)
                snprintf(sub, sizeof(sub), "RUN | PID %lu", (unsigned long)list[i].pid);
            else
                snprintf(sub, sizeof(sub), "%s", run ? "RUNNING" : "STOPPED");
            snprintf(det, sizeof(det), "%s (%s) | State: %s | PID: %lu | Requires: %s",
                     list[i].disp, list[i].name,
                     run ? "Running" : "Stopped",
                     (unsigned long)list[i].pid,
                     list[i].deps[0] ? list[i].deps : "None");
            idxMap[i] = TopoAddNode(run ? TOPO_KIND_SVC_RUN : TOPO_KIND_SVC_STOP,
                                    key, list[i].name, sub, det, "",
                                    list[i].pid, 0, (double)list[i].deg, rad, 0);
        }

        for (i = 0; i < listN; i++)
        {
            char tmp[384], *ctx = NULL, *tok;
            if (idxMap[i] < 0 || !list[i].deps[0]) continue;
            strncpy_s(tmp, sizeof(tmp), list[i].deps, _TRUNCATE);
            tok = strtok_s(tmp, ",", &ctx);
            while (tok)
            {
                for (j = 0; j < listN; j++)
                {
                    if (idxMap[j] >= 0 && _stricmp(list[j].name, tok) == 0)
                    {
                        TopoAddEdge(idxMap[j], idxMap[i], 0.45, 3, 1, NULL);
                        break;
                    }
                }
                tok = strtok_s(NULL, ",", &ctx);
            }
        }
    }

    free(list);
    free(buf);
    CloseServiceHandle(scm);
}

static void TopoControlService(HWND hwnd, const char *svcName, int action)
{
    /* action: 0 = Start, 1 = Stop, 2 = Restart */
    char prompt[256];
    const char *actName = (action == 0) ? "START" : (action == 1) ? "STOP" : "RESTART";
    SC_HANDLE scm, hs;
    SERVICE_STATUS st;

    snprintf(prompt, sizeof(prompt), "Are you sure you want to %s Windows service '%s'?", actName, svcName);
    if (MessageBoxA(hwnd, prompt, "Service Control", MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;

    scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm)
    {
        MessageBoxA(hwnd, "Administrator privileges are required to control Windows services.",
                    "Service Control", MB_OK | MB_ICONWARNING);
        return;
    }

    hs = OpenServiceA(scm, svcName, SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!hs)
    {
        CloseServiceHandle(scm);
        MessageBoxA(hwnd, "Access denied opening service. Try running EXOCET as Administrator.",
                    "Service Control", MB_OK | MB_ICONWARNING);
        return;
    }

    if (action == 1 || action == 2)
    {
        ControlService(hs, SERVICE_CONTROL_STOP, &st);
        if (action == 2)
            Sleep(600);
    }
    if (action == 0 || action == 2)
    {
        StartServiceA(hs, 0, NULL);
    }

    CloseServiceHandle(hs);
    CloseServiceHandle(scm);
    TtsAnunciarServico(svcName, actName);
}

/* ------------------------------------------------------------------------- */
/* Mode 3: Hardware & Bus Topology (CPU/NUMA/Cache, Disk->Vol, USB, Display) */
/* ------------------------------------------------------------------------- */

typedef PVOID HDEVINFO_L;
typedef struct
{
    DWORD cbSize;
    GUID ClassGuid;
    DWORD DevInst;
    ULONG_PTR Reserved;
} SP_DEVINFO_DATA_L;

typedef HDEVINFO_L (WINAPI *PfnSetupDiGetClassDevsA)(const GUID *, PCSTR, HWND, DWORD);
typedef BOOL (WINAPI *PfnSetupDiEnumDeviceInfo)(HDEVINFO_L, DWORD, SP_DEVINFO_DATA_L *);
typedef BOOL (WINAPI *PfnSetupDiGetDeviceRegistryPropertyA)(HDEVINFO_L, SP_DEVINFO_DATA_L *, DWORD, PDWORD, PBYTE, DWORD, PDWORD);
typedef BOOL (WINAPI *PfnSetupDiDestroyDeviceInfoList)(HDEVINFO_L);

static void TopoBuildHardwareGraph(void)
{
    char hostName[64] = "System";
    int rootIdx, cpuHub, storHub, usbHub, dispHub;
    int physCores = 0, numaNodes = 0;
    DWORD l1KB = 0, l2KB = 0, l3KB = 0;
    DWORD len = 0;

    gethostname(hostName, (int)sizeof(hostName) - 1);
    rootIdx = TopoAddNode(TOPO_KIND_PC, "hw:root", hostName, "System Hardware",
                          "Root Motherboard / Hardware Bus Topology", "", 0, 0, 0.0, 24, 0);

    /* 1. CPU, NUMA & Caches via GetLogicalProcessorInformation */
    GetLogicalProcessorInformation(NULL, &len);
    if (len > 0 && len < 1048576)
    {
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION *buf = (SYSTEM_LOGICAL_PROCESSOR_INFORMATION *)malloc(len);
        if (buf && GetLogicalProcessorInformation(buf, &len))
        {
            DWORD count = len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
            DWORD k;
            for (k = 0; k < count; k++)
            {
                if (buf[k].Relationship == RelationProcessorCore) physCores++;
                else if (buf[k].Relationship == RelationNumaNode) numaNodes++;
                else if (buf[k].Relationship == RelationCache)
                {
                    if (buf[k].Cache.Level == 1) l1KB += buf[k].Cache.Size / 1024;
                    else if (buf[k].Cache.Level == 2) l2KB += buf[k].Cache.Size / 1024;
                    else if (buf[k].Cache.Level == 3) l3KB += buf[k].Cache.Size / 1024;
                }
            }
        }
        free(buf);
    }

    {
        char sub[64], det[256];
        snprintf(sub, sizeof(sub), "%dC / %dT", physCores > 0 ? physCores : numProcessadores, numProcessadores);
        snprintf(det, sizeof(det), "CPU: %d Physical Cores, %d Logical Threads | NUMA Nodes: %d | Load: %.1f%% | %.0f MHz",
                 physCores > 0 ? physCores : numProcessadores, numProcessadores,
                 numaNodes > 0 ? numaNodes : 1, ultimoCpuPercent, ultimoCpuFreqMHz);
        cpuHub = TopoAddNode(TOPO_KIND_HW_CPU, "hw:cpu", "CPU Complex", sub, det, "", 0, 0, ultimoCpuPercent, 19, 0);
        TopoAddEdge(rootIdx, cpuHub, 0.7, 5, 1, "Bus");

        if (l1KB > 0 || l2KB > 0 || l3KB > 0)
        {
            int c1, c2, c3;
            snprintf(sub, sizeof(sub), "%lu KB", (unsigned long)l1KB);
            snprintf(det, sizeof(det), "L1 Cache Total: %lu KB across %d cores", (unsigned long)l1KB, physCores);
            c1 = TopoAddNode(TOPO_KIND_HW_CPU, "hw:l1", "L1 Cache", sub, det, "", 0, 0, 0.0, 12, 0);
            TopoAddEdge(cpuHub, c1, 0.4, 5, 1, NULL);

            snprintf(sub, sizeof(sub), "%.1f MB", (double)l2KB / 1024.0);
            snprintf(det, sizeof(det), "L2 Cache Total: %lu KB (%.1f MB)", (unsigned long)l2KB, (double)l2KB / 1024.0);
            c2 = TopoAddNode(TOPO_KIND_HW_CPU, "hw:l2", "L2 Cache", sub, det, "", 0, 0, 0.0, 13, 0);
            TopoAddEdge(cpuHub, c2, 0.4, 5, 1, NULL);

            if (l3KB > 0)
            {
                snprintf(sub, sizeof(sub), "%.1f MB", (double)l3KB / 1024.0);
                snprintf(det, sizeof(det), "L3 Shared Cache: %lu KB (%.1f MB)", (unsigned long)l3KB, (double)l3KB / 1024.0);
                c3 = TopoAddNode(TOPO_KIND_HW_CPU, "hw:l3", "L3 Shared Cache", sub, det, "", 0, 0, 0.0, 14, 0);
                TopoAddEdge(cpuHub, c3, 0.5, 5, 1, NULL);
            }
        }
    }

    /* 2. Storage Controller -> Physical Drives -> Logical Volumes (C:, D:, ...) */
    storHub = TopoAddNode(TOPO_KIND_HW_DISK, "hw:storage", "Storage Bus", "NVMe / SATA",
                          "Physical Disks mapped to Logical Drive Volumes", "", 0, 0, 0.0, 18, 0);
    TopoAddEdge(rootIdx, storHub, 0.6, 5, 1, "PCIe/SATA");

    {
        int diskNodeIdx[16];
        int d;
        char drives[256] = "";
        for (d = 0; d < 16; d++) diskNodeIdx[d] = -1;

        for (d = 0; d < 8; d++)
        {
            char devPath[32];
            HANDLE hDisk;
            snprintf(devPath, sizeof(devPath), "\\\\.\\PhysicalDrive%d", d);
            hDisk = CreateFileA(devPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (hDisk != INVALID_HANDLE_VALUE)
            {
                STORAGE_PROPERTY_QUERY q;
                BYTE outBuf[1024];
                DWORD ret = 0;
                char model[96] = "";
                char key[48], sub[48], det[256];

                ZeroMemory(&q, sizeof(q));
                q.PropertyId = StorageDeviceProperty;
                q.QueryType = PropertyStandardQuery;
                if (DeviceIoControl(hDisk, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q),
                                    outBuf, sizeof(outBuf), &ret, NULL) && ret >= sizeof(STORAGE_DEVICE_DESCRIPTOR))
                {
                    STORAGE_DEVICE_DESCRIPTOR *desc = (STORAGE_DEVICE_DESCRIPTOR *)outBuf;
                    if (desc->ProductIdOffset > 0 && desc->ProductIdOffset < ret)
                        strncpy_s(model, sizeof(model), (const char *)(outBuf + desc->ProductIdOffset), _TRUNCATE);
                }
                CloseHandle(hDisk);

                snprintf(key, sizeof(key), "hw:disk%d", d);
                snprintf(sub, sizeof(sub), "Disk #%d", d);
                snprintf(det, sizeof(det), "PhysicalDrive%d | Model: %s", d, model[0] ? model : "Generic Disk");
                diskNodeIdx[d] = TopoAddNode(TOPO_KIND_HW_DISK, key,
                                             model[0] ? model : sub, sub, det, "", 0, 0, 0.0, 15, 0);
                TopoAddEdge(storHub, diskNodeIdx[d], 0.5, 5, 1, NULL);
            }
        }

        if (GetLogicalDriveStringsA((DWORD)sizeof(drives) - 1, drives) > 0)
        {
            const char *p = drives;
            while (*p)
            {
                UINT dtype = GetDriveTypeA(p);
                if (dtype == DRIVE_FIXED || dtype == DRIVE_REMOVABLE)
                {
                    char volPath[16], key[48], sub[48], det[256];
                    HANDLE hVol;
                    int parentDisk = storHub;
                    ULARGE_INTEGER freeB = {0}, totB = {0};
                    GetDiskFreeSpaceExA(p, &freeB, &totB, NULL);

                    snprintf(volPath, sizeof(volPath), "\\\\.\\%c:", p[0]);
                    hVol = CreateFileA(volPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
                    if (hVol != INVALID_HANDLE_VALUE)
                    {
                        STORAGE_DEVICE_NUMBER sdn;
                        DWORD ret = 0;
                        if (DeviceIoControl(hVol, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0,
                                            &sdn, sizeof(sdn), &ret, NULL) &&
                            sdn.DeviceNumber < 8 && diskNodeIdx[sdn.DeviceNumber] >= 0)
                        {
                            parentDisk = diskNodeIdx[sdn.DeviceNumber];
                        }
                        CloseHandle(hVol);
                    }

                    snprintf(key, sizeof(key), "hw:vol:%c", p[0]);
                    snprintf(sub, sizeof(sub), "%.0f / %.0f GB",
                             (double)(totB.QuadPart - freeB.QuadPart) / 1073741824.0,
                             (double)totB.QuadPart / 1073741824.0);
                    snprintf(det, sizeof(det), "Volume %s | Type: %s | Used: %.1f GB of %.1f GB",
                             p, dtype == DRIVE_FIXED ? "Fixed" : "Removable",
                             (double)(totB.QuadPart - freeB.QuadPart) / 1073741824.0,
                             (double)totB.QuadPart / 1073741824.0);
                    {
                        int vIdx = TopoAddNode(TOPO_KIND_HW_DISK, key, p, sub, det, "", 0, 0, 0.0, 12, 0);
                        TopoAddEdge(parentDisk, vIdx, 0.35, 5, 1, NULL);
                    }
                }
                p += strlen(p) + 1;
            }
        }
    }

    /* 3. Display / GPU Adapters via EnumDisplayDevicesA */
    dispHub = TopoAddNode(TOPO_KIND_HW_CPU, "hw:gpu", "Display / GPU", "PCIe x16",
                          "Active Display Adapters & Monitors", "", 0, 0, ultimoGpuPercent, 17, 0);
    TopoAddEdge(rootIdx, dispHub, 0.65, 5, 1, "PCIe");
    {
        DISPLAY_DEVICEA dd;
        DWORD idx = 0;
        int addedGpu = 0;
        char seen[4][128] = {{0}};
        ZeroMemory(&dd, sizeof(dd));
        dd.cb = sizeof(dd);
        while (EnumDisplayDevicesA(NULL, idx++, &dd, 0) && addedGpu < 4)
        {
            int dup = 0, k;
            if (!(dd.StateFlags & DISPLAY_DEVICE_ACTIVE)) continue;
            for (k = 0; k < addedGpu; k++)
                if (_stricmp(seen[k], dd.DeviceString) == 0) { dup = 1; break; }
            if (dup) continue;
            strncpy_s(seen[addedGpu], sizeof(seen[0]), dd.DeviceString, _TRUNCATE);
            {
                char key[48], sub[48], det[256];
                int gIdx;
                snprintf(key, sizeof(key), "hw:disp%d", addedGpu);
                snprintf(sub, sizeof(sub), "GPU %.0f%%", ultimoGpuPercent);
                snprintf(det, sizeof(det), "Display Adapter: %s | Device: %s | 3D Load: %.0f%%",
                         dd.DeviceString, dd.DeviceName, ultimoGpuPercent);
                gIdx = TopoAddNode(TOPO_KIND_HW_CPU, key, dd.DeviceString, sub, det, "", 0, 0, ultimoGpuPercent, 14, 0);
                TopoAddEdge(dispHub, gIdx, 0.45, 5, 1, NULL);
            }
            addedGpu++;
        }
    }

    /* 4. Present USB Devices via dynamic setupapi.dll (zero extra linker flags) */
    usbHub = TopoAddNode(TOPO_KIND_HW_USB, "hw:usb", "USB Root Hub", "Active PnP",
                         "Connected USB Controllers, Hubs & Peripherals", "", 0, 0, 0.0, 18, 0);
    TopoAddEdge(rootIdx, usbHub, 0.55, 5, 1, "USB");

    {
        HMODULE hSetup = LoadLibraryExA("setupapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (hSetup)
        {
            PfnSetupDiGetClassDevsA pGetDevs = (PfnSetupDiGetClassDevsA)(void *)GetProcAddress(hSetup, "SetupDiGetClassDevsA");
            PfnSetupDiEnumDeviceInfo pEnumInfo = (PfnSetupDiEnumDeviceInfo)(void *)GetProcAddress(hSetup, "SetupDiEnumDeviceInfo");
            PfnSetupDiGetDeviceRegistryPropertyA pGetProp = (PfnSetupDiGetDeviceRegistryPropertyA)(void *)GetProcAddress(hSetup, "SetupDiGetDeviceRegistryPropertyA");
            PfnSetupDiDestroyDeviceInfoList pDestroy = (PfnSetupDiDestroyDeviceInfoList)(void *)GetProcAddress(hSetup, "SetupDiDestroyDeviceInfoList");

            if (pGetDevs && pEnumInfo && pGetProp && pDestroy)
            {
                HDEVINFO_L hDev = pGetDevs(NULL, "USB", NULL, 0x00000002 | 0x00000004);
                if (hDev && hDev != INVALID_HANDLE_VALUE)
                {
                    SP_DEVINFO_DATA_L di;
                    DWORD i = 0;
                    int usbAdded = 0;
                    ZeroMemory(&di, sizeof(di));
                    di.cbSize = sizeof(di);
                    while (pEnumInfo(hDev, i++, &di) && usbAdded < 24)
                    {
                        char name[128] = "", mfg[96] = "", key[64], det[256];
                        int uIdx;
                        if (!pGetProp(hDev, &di, 0x0000000C, NULL, (PBYTE)name, (DWORD)sizeof(name), NULL) || !name[0])
                            pGetProp(hDev, &di, 0x00000000, NULL, (PBYTE)name, (DWORD)sizeof(name), NULL);
                        pGetProp(hDev, &di, 0x0000000B, NULL, (PBYTE)mfg, (DWORD)sizeof(mfg), NULL);
                        if (!name[0]) continue;
                        snprintf(key, sizeof(key), "hw:usb:%lu", (unsigned long)di.DevInst);
                        snprintf(det, sizeof(det), "USB Device: %s | Manufacturer: %s",
                                 name, mfg[0] ? mfg : "Standard");
                        uIdx = TopoAddNode(TOPO_KIND_HW_USB, key, name, mfg[0] ? mfg : "USB", det, "", 0, 0, 0.0, 12, 0);
                        TopoAddEdge(usbHub, uIdx, 0.30, 5, 1, NULL);
                        usbAdded++;
                    }
                    pDestroy(hDev);
                }
            }
            FreeLibrary(hSetup);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Mode 4: IPC & Local Loopback Graph (127.0.0.1 / ::1 Process <-> Process)  */
/* ------------------------------------------------------------------------- */

static int TopoExtractPort(const char *endpoint)
{
    const char *colon;
    if (!endpoint || !endpoint[0]) return 0;
    colon = strrchr(endpoint, ':');
    if (!colon) return 0;
    return atoi(colon + 1);
}

static int TopoIsLoopbackIp(const char *ip)
{
    return (strcmp(ip, "127.0.0.1") == 0 || strcmp(ip, "::1") == 0);
}

static void TopoBuildIpcGraph(void)
{
    int i, j, k;
    int hubIdx;

    if (g_conexoesTotal == 0)
        ConexoesRecolher();

    hubIdx = TopoAddNode(TOPO_KIND_IPC_LISTEN, "ipc:localhost", "localhost (127.0.0.1)",
                         "Local Loopback Bus", "Local TCP/UDP Listeners and Process-to-Process Loopback IPC",
                         "127.0.0.1", 0, 0, 0.0, 22, TOPO_BADGE_NET);

    /* 1. Direct Process <-> Process Loopback IPC pairs */
    for (i = 0; i < g_conexoesTotal && g_nodeCount < TOPO_MAX_NODES - 4; i++)
    {
        const ConexaoInfo *a = &g_conexoes[i];
        char ipA[48] = "", remA[48] = "";
        int lPortA, rPortA;

        if (!a->estabelecida || a->udp) continue;
        if (!CxExtrairIP(a->local, ipA, sizeof(ipA)) || !CxExtrairIP(a->remoto, remA, sizeof(remA)))
            continue;
        if (!TopoIsLoopbackIp(ipA) || !TopoIsLoopbackIp(remA))
            continue;

        lPortA = TopoExtractPort(a->local);
        rPortA = TopoExtractPort(a->remoto);
        if (lPortA <= 0 || rPortA <= 0) continue;

        /* Find matching peer socket (b.localPort == rPortA && b.remotePort == lPortA) */
        for (j = i + 1; j < g_conexoesTotal; j++)
        {
            const ConexaoInfo *b = &g_conexoes[j];
            int lPortB, rPortB;
            char keyA[64], keyB[64], detA[256], detB[256], subA[48], subB[48], eLbl[32];
            int nA = -1, nB = -1;

            if (!b->estabelecida || b->udp) continue;
            lPortB = TopoExtractPort(b->local);
            rPortB = TopoExtractPort(b->remoto);
            if (lPortB != rPortA || rPortB != lPortA) continue;

            snprintf(keyA, sizeof(keyA), "ipc:pid:%lu", (unsigned long)a->pid);
            snprintf(keyB, sizeof(keyB), "ipc:pid:%lu", (unsigned long)b->pid);
            for (k = 0; k < g_nodeCount; k++)
            {
                if (strcmp(g_nodes[k].key, keyA) == 0) nA = k;
                if (strcmp(g_nodes[k].key, keyB) == 0) nB = k;
            }

            if (nA < 0)
            {
                snprintf(subA, sizeof(subA), "PID %lu", (unsigned long)a->pid);
                snprintf(detA, sizeof(detA), "Local IPC Process: %s (PID %lu) | Socket: %s <-> %s",
                         a->proc[0] ? a->proc : "Process", (unsigned long)a->pid, a->local, a->remoto);
                nA = TopoAddNode(TOPO_KIND_PROC, keyA, a->proc[0] ? a->proc : "Process", subA, detA,
                                 "127.0.0.1", a->pid, 0, 0.0, 16, TOPO_BADGE_NET);
            }
            if (nB < 0)
            {
                snprintf(subB, sizeof(subB), "PID %lu", (unsigned long)b->pid);
                snprintf(detB, sizeof(detB), "Local IPC Process: %s (PID %lu) | Socket: %s <-> %s",
                         b->proc[0] ? b->proc : "Process", (unsigned long)b->pid, b->local, b->remoto);
                nB = TopoAddNode(TOPO_KIND_PROC, keyB, b->proc[0] ? b->proc : "Process", subB, detB,
                                 "127.0.0.1", b->pid, 0, 0.0, 16, TOPO_BADGE_NET);
            }

            snprintf(eLbl, sizeof(eLbl), ":%d", (lPortA < rPortA) ? lPortA : rPortA);
            TopoAddEdge(nA, nB, 0.75, 6, 1, eLbl);
            break;
        }
    }

    /* 2. Active Local Listening Ports (servers/daemons waiting on localhost or any) */
    {
        int listenAdded = 0;
        for (i = 0; i < g_conexoesTotal && listenAdded < 28 && g_nodeCount < TOPO_MAX_NODES; i++)
        {
            const ConexaoInfo *c = &g_conexoes[i];
            int port, pIdx = -1;
            char key[64], sub[48], det[256], eLbl[32];

            if (c->udp || c->estado != MIB_TCP_STATE_LISTEN) continue;
            if (c->pid <= 4) continue;
            port = TopoExtractPort(c->local);
            if (port <= 0) continue;

            snprintf(key, sizeof(key), "ipc:pid:%lu", (unsigned long)c->pid);
            for (k = 0; k < g_nodeCount; k++)
                if (strcmp(g_nodes[k].key, key) == 0) { pIdx = k; break; }

            if (pIdx < 0)
            {
                snprintf(sub, sizeof(sub), "LISTEN :%d", port);
                snprintf(det, sizeof(det), "Local Listener: %s (PID %lu) | Listening on %s",
                         c->proc[0] ? c->proc : "Service", (unsigned long)c->pid, c->local);
                pIdx = TopoAddNode(TOPO_KIND_IPC_LISTEN, key, c->proc[0] ? c->proc : "Listener",
                                   sub, det, "127.0.0.1", c->pid, 0, 0.0, 14, TOPO_BADGE_NET);
                listenAdded++;
            }
            snprintf(eLbl, sizeof(eLbl), ":%d", port);
            TopoAddEdge(hubIdx, pIdx, 0.40, 6, 0, eLbl);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Graph Rebuild with Position / Pin / Selection / Diff Preservation         */
/* ------------------------------------------------------------------------- */

static void TopoRebuildGraph(int resetLayout)
{
    typedef struct { char key[96]; double x, y; int pinned; } SavedPos;
    SavedPos saved[TOPO_MAX_NODES];
    int savedN = g_nodeCount;
    int i, j;

    for (i = 0; i < savedN; i++)
    {
        strncpy_s(saved[i].key, sizeof(saved[i].key), g_nodes[i].key, _TRUNCATE);
        saved[i].x = g_nodes[i].x;
        saved[i].y = g_nodes[i].y;
        saved[i].pinned = g_nodes[i].pinned;
    }

    g_nodeCount = 0;
    g_edgeCount = 0;
    g_hoverIdx = -1;
    g_selIdx = -1;

    if (g_topoMode == TOPO_MODE_NETWORK)
        TopoBuildNetworkGraph();
    else if (g_topoMode == TOPO_MODE_PROCESS)
        TopoBuildProcessTreeGraph();
    else if (g_topoMode == TOPO_MODE_SERVICES)
        TopoBuildServicesGraph();
    else if (g_topoMode == TOPO_MODE_HARDWARE)
        TopoBuildHardwareGraph();
    else
        TopoBuildIpcGraph();

    if (!resetLayout)
    {
        for (i = 0; i < g_nodeCount; i++)
        {
            for (j = 0; j < savedN; j++)
            {
                if (strcmp(g_nodes[i].key, saved[j].key) == 0)
                {
                    if (saved[j].pinned)
                    {
                        g_nodes[i].x = saved[j].x;
                        g_nodes[i].y = saved[j].y;
                        g_nodes[i].pinned = 1;
                    }
                    break;
                }
            }
        }
    }

    TopoApplyDiffOverlay();

    if (g_selKey[0])
    {
        for (i = 0; i < g_nodeCount; i++)
        {
            if (strcmp(g_nodes[i].key, g_selKey) == 0 && !g_nodes[i].hidden)
            {
                g_selIdx = i;
                break;
            }
        }
    }

    TopoApplyLayout();
    TopoComputeHighlight();
    g_lastRebuildTick = GetTickCount64();

    if ((resetLayout || g_needFit) && g_hTopoPanel)
    {
        TopoFitToView(g_hTopoPanel);
        g_needFit = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Export: Graphviz (.dot) & Mermaid (.mmd)                                  */
/* ------------------------------------------------------------------------- */

static void TopoExportTextGraph(HWND hwnd, int isMermaid)
{
    OPENFILENAMEA ofn;
    char path[MAX_PATH];
    FILE *f = NULL;
    int i;

    snprintf(path, sizeof(path), isMermaid ? "exocet_topology.mmd" : "exocet_topology.dot");
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = isMermaid
                          ? "Mermaid Diagram (*.mmd)\0*.mmd\0All Files (*.*)\0*.*\0"
                          : "Graphviz DOT (*.dot)\0*.dot\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrDefExt = isMermaid ? "mmd" : "dot";

    if (!GetSaveFileNameA(&ofn))
        return;

    if (fopen_s(&f, path, "wb") != 0 || !f)
    {
        MessageBoxA(hwnd, "Could not write topology export file.", "Topology Export", MB_OK | MB_ICONERROR);
        return;
    }

    if (isMermaid)
    {
        fprintf(f, "flowchart LR\n");
        for (i = 0; i < g_nodeCount; i++)
        {
            if (g_nodes[i].hidden) continue;
            fprintf(f, "    N%d[\"%s\"]\n", i, g_nodes[i].label);
        }
        for (i = 0; i < g_edgeCount; i++)
        {
            int u = g_edges[i].from, v = g_edges[i].to;
            if (g_nodes[u].hidden || g_nodes[v].hidden) continue;
            if (g_edges[i].label[0])
                fprintf(f, "    N%d -->|%s| N%d\n", u, g_edges[i].label, v);
            else
                fprintf(f, "    N%d --> N%d\n", u, v);
        }
    }
    else
    {
        fprintf(f, "digraph ExocetTopology {\n");
        fprintf(f, "  rankdir=LR;\n");
        fprintf(f, "  node [shape=box, style=rounded, fontname=\"Segoe UI\"];\n");
        for (i = 0; i < g_nodeCount; i++)
        {
            if (g_nodes[i].hidden) continue;
            fprintf(f, "  N%d [label=\"%s\\n%s\"];\n", i, g_nodes[i].label, g_nodes[i].sublabel);
        }
        for (i = 0; i < g_edgeCount; i++)
        {
            int u = g_edges[i].from, v = g_edges[i].to;
            if (g_nodes[u].hidden || g_nodes[v].hidden) continue;
            if (g_edges[i].label[0])
                fprintf(f, "  N%d -> N%d [label=\"%s\"];\n", u, v, g_edges[i].label);
            else
                fprintf(f, "  N%d -> N%d;\n", u, v);
        }
        fprintf(f, "}\n");
    }

    fclose(f);
    MessageBoxA(hwnd, isMermaid ? "Topology exported to Mermaid (.mmd)." : "Topology exported to Graphviz (.dot).",
                "Topology Export", MB_OK | MB_ICONINFORMATION);
}

/* ------------------------------------------------------------------------- */
/* Hit Testing                                                               */
/* ------------------------------------------------------------------------- */

static int TopoHitTestNode(HWND hwnd, int mx, int my)
{
    RECT canvas;
    int i;
    TopoGetCanvasRect(hwnd, &canvas);
    if (!PtInRect(&canvas, (POINT){mx, my}))
        return -1;

    for (i = g_nodeCount - 1; i >= 0; i--)
    {
        int sx, sy, r;
        double dx, dy;
        if (g_nodes[i].hidden) continue;
        TopoWorldToScreen(&canvas, g_nodes[i].x, g_nodes[i].y, &sx, &sy);
        r = (int)(g_nodes[i].radius * g_zoom);
        if (r < 10) r = 10;
        dx = (double)(mx - sx);
        dy = (double)(my - sy);
        if (dx * dx + dy * dy <= (double)((r + 4) * (r + 4)))
            return i;
    }
    return -1;
}

/* ------------------------------------------------------------------------- */
/* GDI Rendering (with Smooth Cubic Bezier Curves + Diff Badges)             */
/* ------------------------------------------------------------------------- */

static void TopoDrawChip(HDC dc, RECT rc, const char *txt, int active, COLORREF col)
{
    int hov = PtInRect(&rc, g_mousePt);
    COLORREF bg = active ? col : (hov ? g_ui.bgBtnHover : g_ui.bgBtn);
    COLORREF bd = active ? col : (hov ? g_ui.accent : g_ui.border);
    COLORREF fg = active ? RGB(255, 255, 255) : g_ui.textPrimary;
    UiDrawRoundedRect(dc, rc, 6, bg, bd, 1);
    SetTextColor(dc, fg);
    DrawTextA(dc, txt, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static void TopoDrawArrow(HDC dc, int fromX, int fromY, int toX, int toY, int targetR, COLORREF col)
{
    double dx = (double)(toX - fromX);
    double dy = (double)(toY - fromY);
    double len = sqrt(dx * dx + dy * dy);
    double ux, uy, tipX, tipY, aLen = 8.0, aW = 4.0;
    POINT tri[3];
    HBRUSH br, ob;
    HPEN pen, op;

    if (len < (double)targetR + 10.0) return;
    ux = dx / len;
    uy = dy / len;
    tipX = (double)toX - ux * (double)(targetR + 2);
    tipY = (double)toY - uy * (double)(targetR + 2);

    tri[0].x = (LONG)tipX;
    tri[0].y = (LONG)tipY;
    tri[1].x = (LONG)(tipX - ux * aLen - uy * aW);
    tri[1].y = (LONG)(tipY - uy * aLen + ux * aW);
    tri[2].x = (LONG)(tipX - ux * aLen + uy * aW);
    tri[2].y = (LONG)(tipY - uy * aLen - ux * aW);

    br = CreateSolidBrush(col);
    pen = CreatePen(PS_SOLID, 1, col);
    ob = (HBRUSH)SelectObject(dc, br);
    op = (HPEN)SelectObject(dc, pen);
    Polygon(dc, tri, 3);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

static void TopoDrawMinimap(HDC dc, const RECT *canvas)
{
    int mw = 156, mh = 104, i;
    RECT mm = {canvas->right - mw - 12, canvas->bottom - mh - 12,
               canvas->right - 12, canvas->bottom - 12};
    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    double bw, bh, sx, sy, sc;

    if (g_nodeCount == 0 || (canvas->right - canvas->left) < 420 || (canvas->bottom - canvas->top) < 260)
        return;

    for (i = 0; i < g_nodeCount; i++)
    {
        if (g_nodes[i].hidden) continue;
        if (g_nodes[i].x < minX) minX = g_nodes[i].x;
        if (g_nodes[i].x > maxX) maxX = g_nodes[i].x;
        if (g_nodes[i].y < minY) minY = g_nodes[i].y;
        if (g_nodes[i].y > maxY) maxY = g_nodes[i].y;
    }
    if (minX > maxX) return;
    minX -= 60.0; maxX += 60.0; minY -= 60.0; maxY += 60.0;
    bw = maxX - minX; bh = maxY - minY;
    if (bw < 10.0) bw = 10.0;
    if (bh < 10.0) bh = 10.0;
    sx = (double)(mw - 12) / bw;
    sy = (double)(mh - 12) / bh;
    sc = (sx < sy) ? sx : sy;

    UiDrawRoundedRect(dc, mm, 8, UiBlendColor(g_ui.bgCard, g_ui.bgWindow, 220), g_ui.border, 1);

    for (i = 0; i < g_nodeCount; i++)
    {
        int px, py;
        COLORREF c;
        if (g_nodes[i].hidden) continue;
        px = mm.left + 6 + (int)((g_nodes[i].x - minX) * sc);
        py = mm.top + 6 + (int)((g_nodes[i].y - minY) * sc);
        c = (g_nodes[i].diffState == 1) ? RGB(34, 197, 94)
          : (g_nodes[i].diffState == 2) ? RGB(100, 116, 139)
          : (g_nodes[i].hopState == 1)  ? RGB(255, 255, 255)
          : (g_nodes[i].hopState == 2)  ? RGB(56, 189, 248)
          : (g_nodes[i].hopState == 3)  ? RGB(245, 158, 11)
          : g_nodes[i].color;
        SetPixel(dc, px, py, c);
        SetPixel(dc, px + 1, py, c);
        SetPixel(dc, px, py + 1, c);
        SetPixel(dc, px + 1, py + 1, c);
    }

    {
        double wL, wT, wR, wB;
        RECT vp;
        HPEN pen, op;
        HBRUSH ob;
        TopoScreenToWorld(canvas, canvas->left, canvas->top, &wL, &wT);
        TopoScreenToWorld(canvas, canvas->right, canvas->bottom, &wR, &wB);
        vp.left   = mm.left + 6 + (int)((wL - minX) * sc);
        vp.top    = mm.top  + 6 + (int)((wT - minY) * sc);
        vp.right  = mm.left + 6 + (int)((wR - minX) * sc);
        vp.bottom = mm.top  + 6 + (int)((wB - minY) * sc);
        if (vp.left < mm.left + 2) vp.left = mm.left + 2;
        if (vp.top < mm.top + 2) vp.top = mm.top + 2;
        if (vp.right > mm.right - 2) vp.right = mm.right - 2;
        if (vp.bottom > mm.bottom - 2) vp.bottom = mm.bottom - 2;
        pen = CreatePen(PS_SOLID, 1, g_ui.accent);
        op = (HPEN)SelectObject(dc, pen);
        ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, vp.left, vp.top, vp.right, vp.bottom);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(pen);
    }
}

static void TopoPaint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC target = BeginPaint(hwnd, &ps);
    RECT rc, canvas;
    HDC dc;
    int w, h, i, e;
    int useCurves = (TopoActiveLayout() == TOPO_LAYOUT_TREE);
    HFONT fBody = g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    HFONT fSmall = g_fontSmall ? g_fontSmall : fBody;
    HFONT oldFont;

    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0)
    {
        EndPaint(hwnd, &ps);
        return;
    }

    dc = UiBackBufferBegin(&g_topoBB, target, w, h);
    if (!dc) dc = target;

    TopoGetCanvasRect(hwnd, &canvas);

    {
        HBRUSH bg = CreateSolidBrush(g_ui.bgWindow);
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
    }

    SetBkMode(dc, TRANSPARENT);
    oldFont = (HFONT)SelectObject(dc, fSmall);

    /* --- 1. World-space dot grid --- */
    {
        double step = 50.0;
        double wL, wT, wR, wB, gx, gy;
        COLORREF dotCol = UiBlendColor(g_ui.border, g_ui.bgWindow, 125);
        while (step * g_zoom < 26.0) step *= 2.0;
        TopoScreenToWorld(&canvas, canvas.left, canvas.top, &wL, &wT);
        TopoScreenToWorld(&canvas, canvas.right, canvas.bottom, &wR, &wB);
        for (gx = floor(wL / step) * step; gx <= wR; gx += step)
        {
            for (gy = floor(wT / step) * step; gy <= wB; gy += step)
            {
                int sx, sy;
                TopoWorldToScreen(&canvas, gx, gy, &sx, &sy);
                if (sx > canvas.left && sx < canvas.right && sy > canvas.top && sy < canvas.bottom)
                    SetPixel(dc, sx, sy, dotCol);
            }
        }
    }

    {
        HRGN rgn = CreateRectRgn(canvas.left, canvas.top, canvas.right, canvas.bottom);
        SelectClipRgn(dc, rgn);

        /* --- 2. Draw Edges (Curved Cubic Bezier in Tree layout, crisp lines in Radial/Force) --- */
        for (e = 0; e < g_edgeCount; e++)
        {
            const TopoEdge *ed = &g_edges[e];
            const TopoNode *u = &g_nodes[ed->from];
            const TopoNode *v = &g_nodes[ed->to];
            int x1, y1, x2, y2, penW = 1;
            int mx, my;
            COLORREF col;
            HPEN pen, op;
            int highlighted = 0;

            if (u->hidden || v->hidden) continue;
            TopoWorldToScreen(&canvas, u->x, u->y, &x1, &y1);
            TopoWorldToScreen(&canvas, v->x, v->y, &x2, &y2);

            if ((x1 < canvas.left - 80 && x2 < canvas.left - 80) ||
                (x1 > canvas.right + 80 && x2 > canvas.right + 80) ||
                (y1 < canvas.top - 80 && y2 < canvas.top - 80) ||
                (y1 > canvas.bottom + 80 && y2 > canvas.bottom + 80))
                continue;

            if (g_selIdx >= 0)
            {
                if ((u->hopState == 1 || u->hopState == 2) && (v->hopState == 1 || v->hopState == 2))
                {
                    col = RGB(56, 189, 248);
                    penW = 2;
                    highlighted = 1;
                }
                else if ((u->hopState == 1 || u->hopState == 3) && (v->hopState == 1 || v->hopState == 3))
                {
                    col = RGB(245, 158, 11);
                    penW = 2;
                    highlighted = 1;
                }
                else
                {
                    col = UiBlendColor(g_ui.border, g_ui.bgWindow, 70);
                }
            }
            else if (ed->kind == 4)
            {
                col = RGB(239, 68, 68);
                penW = 2;
                highlighted = 1;
            }
            else
            {
                col = UiBlendColor(v->color, g_ui.bgWindow, 125 + (int)(ed->weight * 90.0));
                penW = (ed->weight > 0.65) ? 2 : 1;
            }

            pen = CreatePen(PS_SOLID, penW, col);
            op = (HPEN)SelectObject(dc, pen);

            if (useCurves && abs(x2 - x1) > 24)
            {
                int dx = (x2 - x1) / 2;
                POINT bz[4] = {
                    {x1, y1},
                    {x1 + dx, y1},
                    {x2 - dx, y2},
                    {x2, y2}
                };
                PolyBezier(dc, bz, 4);
                mx = (x1 + x2) / 2;
                my = (y1 + y2) / 2;
                SelectObject(dc, op);
                DeleteObject(pen);
                if (ed->directed && (g_zoom >= 0.45 || highlighted))
                {
                    int tr = (int)(v->radius * g_zoom);
                    if (tr < 8) tr = 8;
                    TopoDrawArrow(dc, bz[2].x, bz[2].y, x2, y2, tr, col);
                }
            }
            else
            {
                MoveToEx(dc, x1, y1, NULL);
                LineTo(dc, x2, y2);
                mx = (x1 + x2) / 2;
                my = (y1 + y2) / 2;
                SelectObject(dc, op);
                DeleteObject(pen);
                if (ed->directed && (g_zoom >= 0.45 || highlighted))
                {
                    int tr = (int)(v->radius * g_zoom);
                    if (tr < 8) tr = 8;
                    TopoDrawArrow(dc, x1, y1, x2, y2, tr, col);
                }
            }

            /* Animated flow pulse on Network and IPC edges */
            if (!g_topoPaused && (ed->kind == 1 || ed->kind == 6) && ed->weight > 0.15 && (g_selIdx < 0 || highlighted))
            {
                float t = fmodf(g_animPhase + (float)(e % 11) * 0.09f, 1.0f);
                int px = x1 + (int)((double)(x2 - x1) * (double)t);
                int py = y1 + (int)((double)(y2 - y1) * (double)t);
                HBRUSH pb = CreateSolidBrush(highlighted ? RGB(255, 255, 255) : v->color);
                HBRUSH ob = (HBRUSH)SelectObject(dc, pb);
                HPEN np = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
                Ellipse(dc, px - 3, py - 3, px + 3, py + 3);
                SelectObject(dc, np);
                SelectObject(dc, ob);
                DeleteObject(pb);
            }

            if (ed->label[0] && (g_zoom >= 0.78 || highlighted))
            {
                RECT lr = {mx - 36, my - 9, mx + 36, my + 9};
                SetTextColor(dc, highlighted ? g_ui.textPrimary : g_ui.textMuted);
                DrawTextA(dc, ed->label, -1, &lr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }

        /* --- 3. Draw Nodes --- */
        for (i = 0; i < g_nodeCount; i++)
        {
            const TopoNode *n = &g_nodes[i];
            int sx, sy, r;
            COLORREF fill, ring;
            HBRUSH br, ob;
            HPEN pen, op;
            int isSel = (i == g_selIdx);
            int isHov = (i == g_hoverIdx);
            int dimmed = (n->hopState == 4 && !n->matchSearch) || (n->diffState == 2);

            if (n->hidden) continue;
            TopoWorldToScreen(&canvas, n->x, n->y, &sx, &sy);
            r = (int)(n->radius * g_zoom);
            if (r < 7) r = 7;
            if (r > 36) r = 36;

            if (sx + r < canvas.left - 80 || sx - r > canvas.right + 80 ||
                sy + r < canvas.top - 40 || sy - r > canvas.bottom + 40)
                continue;

            ring = n->color;
            if (n->diffState == 1) ring = RGB(34, 197, 94);
            else if (n->diffState == 2) ring = RGB(148, 163, 184);
            else if (n->hopState == 2) ring = RGB(56, 189, 248);
            else if (n->hopState == 3) ring = RGB(245, 158, 11);
            else if (n->matchSearch) ring = RGB(250, 204, 21);

            if (dimmed)
            {
                fill = UiBlendColor(g_ui.bgCard, g_ui.bgWindow, 160);
                ring = UiBlendColor(ring, g_ui.bgWindow, 85);
            }
            else
            {
                fill = UiBlendColor(ring, g_ui.bgCard, (isSel || isHov || n->diffState == 1) ? 105 : 52);
            }

            if (isSel || isHov || n->matchSearch || n->diffState == 1 || (n->badges & TOPO_BADGE_WARN))
            {
                int pulse = (n->diffState == 1) ? (4 + (int)(2.5 * sin((double)g_animPhase * 4.0))) : 4;
                HPEN gp = CreatePen(PS_SOLID, 2, UiBlendColor(ring, g_ui.bgWindow, 130));
                HPEN ogp = (HPEN)SelectObject(dc, gp);
                HBRUSH ogb = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
                Ellipse(dc, sx - r - pulse, sy - r - pulse, sx + r + pulse, sy + r + pulse);
                SelectObject(dc, ogb);
                SelectObject(dc, ogp);
                DeleteObject(gp);
            }

            br = CreateSolidBrush(fill);
            pen = CreatePen(n->diffState == 2 ? PS_DOT : PS_SOLID,
                            (isSel || isHov || n->pinned || n->diffState == 1) ? 2 : 1,
                            isSel ? RGB(255, 255, 255) : ring);
            ob = (HBRUSH)SelectObject(dc, br);
            op = (HPEN)SelectObject(dc, pen);
            Ellipse(dc, sx - r, sy - r, sx + r, sy + r);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(br);
            DeleteObject(pen);

            /* Diff badge (+NEW / -GONE) */
            if (n->diffState == 1 || n->diffState == 2)
            {
                RECT brRc = {sx + r - 8, sy - r - 8, sx + r + 26, sy - r + 8};
                COLORREF bCol = (n->diffState == 1) ? RGB(34, 197, 94) : RGB(100, 116, 139);
                UiDrawRoundedRect(dc, brRc, 5, bCol, bCol, 1);
                SetTextColor(dc, RGB(255, 255, 255));
                DrawTextA(dc, n->diffState == 1 ? "NEW" : "GONE", -1, &brRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            else if (n->collapsed && n->hiddenChildren > 0)
            {
                char bTxt[16];
                RECT brRc = {sx + r - 6, sy - r - 6, sx + r + 20, sy - r + 10};
                snprintf(bTxt, sizeof(bTxt), "+%d", n->hiddenChildren);
                UiDrawRoundedRect(dc, brRc, 5, RGB(245, 158, 11), RGB(245, 158, 11), 1);
                SetTextColor(dc, RGB(15, 23, 42));
                DrawTextA(dc, bTxt, -1, &brRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            if (g_zoom >= 0.48 || isSel || isHov || n->matchSearch || n->diffState > 0 ||
                n->kind == TOPO_KIND_PC || n->kind == TOPO_KIND_GATEWAY)
            {
                RECT tr = {sx - 78, sy + r + 2, sx + 78, sy + r + 17};
                SetTextColor(dc, dimmed ? g_ui.textMuted : g_ui.textPrimary);
                DrawTextA(dc, n->label, -1, &tr, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (g_zoom >= 0.78 && n->sublabel[0] && !dimmed)
                {
                    RECT sr = {sx - 78, sy + r + 15, sx + 78, sy + r + 29};
                    SetTextColor(dc, g_ui.textSecondary);
                    DrawTextA(dc, n->sublabel, -1, &sr, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                }
            }
        }

        /* --- 4. Legend Pill --- */
        {
            char leg[192];
            RECT lr = {canvas.left + 12, canvas.top + 10, canvas.left + 490, canvas.top + 34};
            if (g_diffActive && g_diffMode == g_topoMode)
                snprintf(leg, sizeof(leg), "LIVE DIFF ACTIVE:   +%d New (Green)   |   -%d Removed (Ghost)   |   Click Diff to clear",
                         g_diffNewCount, g_diffGoneCount);
            else if (g_selIdx >= 0)
                snprintf(leg, sizeof(leg), "Blast Radius:  [Cyan] Upstream: %d   |   [Amber] Downstream: %d   |   Esc: Clear",
                         g_upCount, g_downCount);
            else if (g_topoMode == TOPO_MODE_NETWORK)
                snprintf(leg, sizeof(leg), "PC (Cyan) <-> Gateway (Violet) <-> LAN (Green)   |   Procs (Blue) -> Remote (Teal)");
            else if (g_topoMode == TOPO_MODE_PROCESS)
                snprintf(leg, sizeof(leg), "PPID -> PID Tree   |   Double-click parent to Collapse/Expand   |   Red = Alert/High CPU");
            else if (g_topoMode == TOPO_MODE_SERVICES)
                snprintf(leg, sizeof(leg), "Windows SCM DAG   |   Green = Running, Slate = Stopped   |   Right-click to Start/Stop");
            else if (g_topoMode == TOPO_MODE_HARDWARE)
                snprintf(leg, sizeof(leg), "Hardware Bus:  CPU/Cache/GPU (Cyan)   |   Disks & Volumes (Amber)   |   USB PnP (Violet)");
            else
                snprintf(leg, sizeof(leg), "Local IPC:  127.0.0.1 Listeners (Emerald)   |   Process <-> Process Loopback (Blue)");

            UiDrawRoundedRect(dc, lr, 6, UiBlendColor(g_ui.bgCard, g_ui.bgWindow, 225),
                              (g_diffActive && g_diffMode == g_topoMode) ? RGB(34, 197, 94) : g_ui.border, 1);
            lr.left += 10; lr.right -= 8;
            SetTextColor(dc, g_ui.textSecondary);
            DrawTextA(dc, leg, -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        /* --- 5. Minimap --- */
        TopoDrawMinimap(dc, &canvas);

        /* --- 6. Hover Tooltip --- */
        if (g_hoverIdx >= 0 && g_hoverIdx < g_nodeCount && !g_nodes[g_hoverIdx].hidden && g_dragMode == 0)
        {
            const TopoNode *hn = &g_nodes[g_hoverIdx];
            int tw = 310, th = 58;
            int tx = g_mousePt.x + 16, ty = g_mousePt.y + 16;
            RECT tip, t1, t2;
            if (tx + tw > canvas.right - 10) tx = g_mousePt.x - tw - 12;
            if (ty + th > canvas.bottom - 10) ty = g_mousePt.y - th - 12;
            if (tx < canvas.left + 8) tx = canvas.left + 8;
            if (ty < canvas.top + 8) ty = canvas.top + 8;
            SetRect(&tip, tx, ty, tx + tw, ty + th);
            UiDrawRoundedRect(dc, tip, 8, g_ui.tooltipBg, hn->color, 1);
            SetRect(&t1, tip.left + 10, tip.top + 6, tip.right - 10, tip.top + 24);
            SetRect(&t2, tip.left + 10, tip.top + 24, tip.right - 10, tip.bottom - 6);
            SelectObject(dc, fBody);
            SetTextColor(dc, g_ui.tooltipText);
            DrawTextA(dc, hn->label, -1, &t1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(dc, fSmall);
            SetTextColor(dc, g_ui.textSecondary);
            DrawTextA(dc, hn->detail, -1, &t2, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
        }

        SelectClipRgn(dc, NULL);
        DeleteObject(rgn);
    }

    /* --- 7. Top Toolbar --- */
    {
        RECT bar = {0, 0, w, TOPO_TOPBAR_H};
        HBRUSH hb = CreateSolidBrush(g_ui.bgHeader);
        HPEN bp = CreatePen(PS_SOLID, 1, g_ui.border);
        HPEN obp;
        int x = 10, rx = w - 10;
        const char *modeLbl[5] = {"Network", "Processes", "Services", "Hardware", "IPC"};
        const int modeW[5]     = {66, 72, 66, 70, 44};
        const char *layLbl;

        FillRect(dc, &bar, hb);
        DeleteObject(hb);
        obp = (HPEN)SelectObject(dc, bp);
        MoveToEx(dc, 0, TOPO_TOPBAR_H - 1, NULL);
        LineTo(dc, w, TOPO_TOPBAR_H - 1);
        SelectObject(dc, obp);
        DeleteObject(bp);

        SelectObject(dc, fSmall);
        for (i = 0; i < 5; i++)
        {
            SetRect(&g_rcMode[i], x, 8, x + modeW[i], 35);
            TopoDrawChip(dc, g_rcMode[i], modeLbl[i], g_topoMode == i, g_ui.accent);
            x += modeW[i] + 4;
        }

        layLbl = (g_topoLayoutPref == TOPO_LAYOUT_AUTO)   ? "Auto"
               : (g_topoLayoutPref == TOPO_LAYOUT_RADIAL) ? "Radial"
               : (g_topoLayoutPref == TOPO_LAYOUT_TREE)   ? "Tree"
                                                          : "Force";
        SetRect(&g_rcLayout, x + 4, 8, x + 64, 35);
        TopoDrawChip(dc, g_rcLayout, layLbl, g_topoLayoutPref != TOPO_LAYOUT_AUTO, RGB(124, 58, 237));

        /* Right-aligned action chips */
        SetRect(&g_rcExport,  rx - 54, 8, rx, 35); rx -= 58;
        SetRect(&g_rcPause,   rx - 54, 8, rx, 35); rx -= 58;
        SetRect(&g_rcFit,     rx - 36, 8, rx, 35); rx -= 40;
        SetRect(&g_rcDiff,    rx - 48, 8, rx, 35); rx -= 52;
        SetRect(&g_rcRefresh, rx - 58, 8, rx, 35);

        TopoDrawChip(dc, g_rcRefresh, "Refresh", 0, g_ui.accent);
        TopoDrawChip(dc, g_rcDiff,    (g_diffActive && g_diffMode == g_topoMode) ? "Diff ON" : "Diff",
                     (g_diffActive && g_diffMode == g_topoMode), RGB(34, 197, 94));
        TopoDrawChip(dc, g_rcFit,     "Fit",     0, g_ui.accent);
        TopoDrawChip(dc, g_rcPause,   g_topoPaused ? "Resume" : "Pause", g_topoPaused, RGB(245, 158, 11));
        TopoDrawChip(dc, g_rcExport,  "Export",  0, g_ui.accent);
    }

    /* --- 8. Bottom Inspector & Action Strip --- */
    {
        RECT bot = {0, h - TOPO_BOTBAR_H, w, h};
        HBRUSH bb = CreateSolidBrush(g_ui.bgHeader);
        HPEN bp = CreatePen(PS_SOLID, 1, g_ui.border);
        HPEN obp;
        RECT infoRc = {12, h - TOPO_BOTBAR_H + 4, w - 340, h - 4};
        int rx = w - 12;

        FillRect(dc, &bot, bb);
        DeleteObject(bb);
        obp = (HPEN)SelectObject(dc, bp);
        MoveToEx(dc, 0, h - TOPO_BOTBAR_H, NULL);
        LineTo(dc, w, h - TOPO_BOTBAR_H);
        SelectObject(dc, obp);
        DeleteObject(bp);

        SetRectEmpty(&g_rcAct1); SetRectEmpty(&g_rcAct2); SetRectEmpty(&g_rcAct3);
        g_act1Txt[0] = g_act2Txt[0] = g_act3Txt[0] = '\0';

        SelectObject(dc, fSmall);
        if (g_selIdx >= 0 && g_selIdx < g_nodeCount && !g_nodes[g_selIdx].hidden)
        {
            const TopoNode *sn = &g_nodes[g_selIdx];
            char line[320];
            snprintf(line, sizeof(line), "[%s]  %s   |   Up: %d  Down: %d",
                     sn->label, sn->detail, g_upCount, g_downCount);
            SetTextColor(dc, g_ui.textPrimary);
            DrawTextA(dc, line, -1, &infoRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            SetRect(&g_rcAct3, rx - 76, h - TOPO_BOTBAR_H + 6, rx, h - 6); rx -= 82;
            strcpy_s(g_act3Txt, sizeof(g_act3Txt), "Copy Info");
            TopoDrawChip(dc, g_rcAct3, g_act3Txt, 0, g_ui.accent);

            if (sn->pid > 4 && (sn->kind == TOPO_KIND_PROC || sn->kind == TOPO_KIND_PROC_WARN || sn->kind == TOPO_KIND_IPC_LISTEN))
            {
                SetRect(&g_rcAct2, rx - 82, h - TOPO_BOTBAR_H + 6, rx, h - 6); rx -= 88;
                strcpy_s(g_act2Txt, sizeof(g_act2Txt), FwIsProcessBlocked(sn->label) ? "Unblock FW" : "Block FW");
                TopoDrawChip(dc, g_rcAct2, g_act2Txt, FwIsProcessBlocked(sn->label), RGB(239, 68, 68));

                SetRect(&g_rcAct1, rx - 94, h - TOPO_BOTBAR_H + 6, rx, h - 6);
                strcpy_s(g_act1Txt, sizeof(g_act1Txt), "Deep Inspect");
                TopoDrawChip(dc, g_rcAct1, g_act1Txt, 1, g_ui.accent);
            }
            else if (sn->kind == TOPO_KIND_SVC_RUN || sn->kind == TOPO_KIND_SVC_STOP)
            {
                SetRect(&g_rcAct2, rx - 76, h - TOPO_BOTBAR_H + 6, rx, h - 6); rx -= 82;
                strcpy_s(g_act2Txt, sizeof(g_act2Txt), "Restart");
                TopoDrawChip(dc, g_rcAct2, g_act2Txt, 0, RGB(245, 158, 11));

                SetRect(&g_rcAct1, rx - 76, h - TOPO_BOTBAR_H + 6, rx, h - 6);
                strcpy_s(g_act1Txt, sizeof(g_act1Txt), sn->kind == TOPO_KIND_SVC_RUN ? "Stop Svc" : "Start Svc");
                TopoDrawChip(dc, g_rcAct1, g_act1Txt, 1, sn->kind == TOPO_KIND_SVC_RUN ? RGB(239, 68, 68) : RGB(34, 197, 94));
            }
            else if (sn->ip[0] && sn->kind != TOPO_KIND_PC)
            {
                SetRect(&g_rcAct2, rx - 82, h - TOPO_BOTBAR_H + 6, rx, h - 6); rx -= 88;
                strcpy_s(g_act2Txt, sizeof(g_act2Txt), FwIsIpBlocked(sn->ip) ? "Unblock IP" : "Block IP");
                TopoDrawChip(dc, g_rcAct2, g_act2Txt, FwIsIpBlocked(sn->ip), RGB(239, 68, 68));

                SetRect(&g_rcAct1, rx - 68, h - TOPO_BOTBAR_H + 6, rx, h - 6);
                strcpy_s(g_act1Txt, sizeof(g_act1Txt), "Ping IP");
                TopoDrawChip(dc, g_rcAct1, g_act1Txt, 1, RGB(16, 185, 129));
            }
        }
        else
        {
            char stat[220];
            int visN = 0;
            for (i = 0; i < g_nodeCount; i++) if (!g_nodes[i].hidden) visN++;
            snprintf(stat, sizeof(stat),
                     "Nodes: %d   |   Edges: %d   |   Zoom: %.0f%%   |   Drag canvas to Pan  *  Wheel to Zoom  *  Diff = Baseline  *  Ctrl+M = Pop Out",
                     visN, g_edgeCount, g_zoom * 100.0);
            infoRc.right = w - 12;
            SetTextColor(dc, g_ui.textSecondary);
            DrawTextA(dc, stat, -1, &infoRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }

    SelectObject(dc, oldFont);

    if (dc != target)
        BitBlt(target, 0, 0, w, h, dc, 0, 0, SRCCOPY);

    EndPaint(hwnd, &ps);
}

/* ------------------------------------------------------------------------- */
/* Node Context Menu & Export Menu                                           */
/* ------------------------------------------------------------------------- */

static void TopoShowNodeMenu(HWND hwnd, int idx, int xScreen, int yScreen)
{
    const TopoNode *n;
    HMENU m;
    UINT cmd;

    if (idx < 0 || idx >= g_nodeCount) return;
    n = &g_nodes[idx];
    m = CreatePopupMenu();
    if (!m) return;

    if (n->pid > 4 && (n->kind == TOPO_KIND_PROC || n->kind == TOPO_KIND_PROC_WARN || n->kind == TOPO_KIND_IPC_LISTEN))
    {
        AppendMenuA(m, MF_STRING, 1, "Deep Process Inspector...");
        AppendMenuA(m, MF_STRING, 2, FwIsProcessBlocked(n->label) ? "Unblock in Windows Firewall" : "Block in Windows Firewall");
        if (g_topoMode == TOPO_MODE_PROCESS && n->childCount > 0)
            AppendMenuA(m, MF_STRING, 3, n->collapsed ? "Expand Child Branch" : "Collapse Child Branch");
        AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    }
    else if (n->kind == TOPO_KIND_SVC_RUN || n->kind == TOPO_KIND_SVC_STOP)
    {
        if (n->kind == TOPO_KIND_SVC_STOP)
            AppendMenuA(m, MF_STRING, 10, "Start Service...");
        else
            AppendMenuA(m, MF_STRING, 11, "Stop Service...");
        AppendMenuA(m, MF_STRING, 12, "Restart Service...");
        AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    }
    else if (n->ip[0] && n->kind != TOPO_KIND_PC)
    {
        AppendMenuA(m, MF_STRING, 4, "Ping IP Address");
        AppendMenuA(m, MF_STRING, 5, FwIsIpBlocked(n->ip) ? "Unblock IP in Windows Firewall" : "Block IP in Windows Firewall");
        AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    }

    if (n->pinned)
        AppendMenuA(m, MF_STRING, 6, "Unpin Node Position");
    AppendMenuA(m, MF_STRING, 7, "Copy Node Details");
    AppendMenuA(m, MF_STRING, 8, "Clear Selection");

    SetForegroundWindow(hwnd);
    cmd = (UINT)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, xScreen, yScreen, 0, hwnd, NULL);
    PostMessageA(hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);

    if (cmd == 1)
        DeepProcInspector_Open(hMainWindow, n->pid, n->label);
    else if (cmd == 2)
    {
        FwToggleProcessBlock(hMainWindow, n->pid, n->label);
        TopoRebuildGraph(0);
    }
    else if (cmd == 3)
    {
        TopoTogglePidCollapsed(n->pid);
        TopoRebuildGraph(0);
    }
    else if (cmd == 4)
        GeoRadar_PingIp(n->ip);
    else if (cmd == 5)
    {
        FwToggleIpBlock(hMainWindow, n->ip);
        TopoRebuildGraph(0);
    }
    else if (cmd == 10 || cmd == 11 || cmd == 12)
    {
        TopoControlService(hwnd, n->label, (int)(cmd - 10));
        TopoRebuildGraph(0);
    }
    else if (cmd == 6)
    {
        g_nodes[idx].pinned = 0;
        TopoApplyLayout();
    }
    else if (cmd == 7)
        CopiarTextoClipboard(hwnd, n->detail);
    else if (cmd == 8)
    {
        g_selIdx = -1;
        g_selKey[0] = '\0';
        TopoComputeHighlight();
    }
    InvalidateRect(hwnd, NULL, FALSE);
}

static void TopoShowExportMenu(HWND hwnd)
{
    HMENU m = CreatePopupMenu();
    POINT pt;
    UINT cmd;
    if (!m) return;

    AppendMenuA(m, MF_STRING, 1, "Export Graph as PNG Image...");
    AppendMenuA(m, MF_STRING, 2, "Export as Mermaid Flowchart (.mmd)...");
    AppendMenuA(m, MF_STRING, 3, "Export as Graphviz DOT (.dot)...");

    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    cmd = (UINT)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageA(hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);

    if (cmd == 1) ExportarGraficoPNG(hwnd);
    else if (cmd == 2) TopoExportTextGraph(hwnd, 1);
    else if (cmd == 3) TopoExportTextGraph(hwnd, 0);
}

/* ------------------------------------------------------------------------- */
/* Window Procedure                                                          */
/* ------------------------------------------------------------------------- */

static void TopoPositionSearchBox(HWND hwnd)
{
    RECT rc;
    int sx, sw;
    if (!g_hTopoSearch) return;
    GetClientRect(hwnd, &rc);
    sx = 412;
    sw = (rc.right - 286) - sx;
    if (sw > 220) sw = 220;
    if (sw >= 78)
    {
        MoveWindow(g_hTopoSearch, sx, 10, sw, 24, TRUE);
        ShowWindow(g_hTopoSearch, SW_SHOW);
    }
    else
    {
        ShowWindow(g_hTopoSearch, SW_HIDE);
    }
}

static LRESULT CALLBACK TopologyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
        g_hTopoSearch = CreateWindowExA(
            WS_EX_CLIENTEDGE, "EDIT", "",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            412, 10, 150, 24, hwnd, (HMENU)(UINT_PTR)IDC_TOPO_SEARCH,
            GetModuleHandleA(NULL), NULL);
        if (g_hTopoSearch)
        {
            if (g_fontSmall)
                SendMessage(g_hTopoSearch, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            SendMessageW(g_hTopoSearch, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search node / IP / port...");
            UiApplyControlTheme(g_hTopoSearch);
        }
        return 0;

    case WM_SIZE:
        TopoPositionSearchBox(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_CTLCOLOREDIT:
    {
        HDC dc = (HDC)wParam;
        SetBkColor(dc, g_ui.bgInput);
        SetTextColor(dc, g_ui.textPrimary);
        return (LRESULT)(g_brInput ? g_brInput : GetStockObject(NULL_BRUSH));
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_TOPO_SEARCH && HIWORD(wParam) == EN_CHANGE)
        {
            int i;
            GetWindowTextA(g_hTopoSearch, g_searchBuf, (int)sizeof(g_searchBuf));
            TopoComputeHighlight();
            if (strlen(g_searchBuf) >= 2)
            {
                for (i = 0; i < g_nodeCount; i++)
                {
                    if (!g_nodes[i].hidden && g_nodes[i].matchSearch)
                    {
                        g_camX = g_nodes[i].x;
                        g_camY = g_nodes[i].y;
                        break;
                    }
                }
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;

    case WM_TIMER:
        if (wParam == TOPO_TIMER_ANIM && g_topoVisible)
        {
            int dirty = 0;
            if (!g_topoPaused)
            {
                if (g_topoMode == TOPO_MODE_NETWORK || g_topoMode == TOPO_MODE_IPC || (g_diffActive && g_diffNewCount > 0))
                {
                    g_animPhase += 0.025f;
                    if (g_animPhase > 100.0f) g_animPhase -= 100.0f;
                    dirty = 1;
                }
                if (TopoActiveLayout() == TOPO_LAYOUT_FORCE && !g_forceSettled)
                {
                    TopoStepForceLayout();
                    dirty = 1;
                }
            }
            if (dirty)
                InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;

    case WM_MOUSEMOVE:
    {
        int mx = GET_X_LPARAM(lParam);
        int my = GET_Y_LPARAM(lParam);
        g_mousePt.x = mx;
        g_mousePt.y = my;

        if (g_dragMode == 1)
        {
            double dx = (double)(mx - g_dragStart.x) / (g_zoom > 0.05 ? g_zoom : 0.05);
            double dy = (double)(my - g_dragStart.y) / (g_zoom > 0.05 ? g_zoom : 0.05);
            g_camX = g_dragCamStartX - dx;
            g_camY = g_dragCamStartY - dy;
            if (abs(mx - g_dragStart.x) > 3 || abs(my - g_dragStart.y) > 3)
                g_dragMoved = 1;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (g_dragMode == 2 && g_dragNodeIdx >= 0 && g_dragNodeIdx < g_nodeCount)
        {
            RECT canvas;
            double wx, wy;
            TopoGetCanvasRect(hwnd, &canvas);
            TopoScreenToWorld(&canvas, mx, my, &wx, &wy);
            g_nodes[g_dragNodeIdx].x = wx;
            g_nodes[g_dragNodeIdx].y = wy;
            g_nodes[g_dragNodeIdx].pinned = 1;
            if (abs(mx - g_dragStart.x) > 3 || abs(my - g_dragStart.y) > 3)
                g_dragMoved = 1;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        g_hoverIdx = TopoHitTestNode(hwnd, mx, my);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT)
        {
            if (g_dragMode == 1)
            {
                SetCursor(LoadCursor(NULL, IDC_SIZEALL));
                return TRUE;
            }
            if (g_hoverIdx >= 0 || g_mousePt.y < TOPO_TOPBAR_H ||
                PtInRect(&g_rcAct1, g_mousePt) || PtInRect(&g_rcAct2, g_mousePt) || PtInRect(&g_rcAct3, g_mousePt))
            {
                SetCursor(LoadCursor(NULL, IDC_HAND));
                return TRUE;
            }
        }
        break;

    case WM_LBUTTONDOWN:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int i, hit;
        SetFocus(hwnd);

        for (i = 0; i < 5; i++)
        {
            if (PtInRect(&g_rcMode[i], pt))
            {
                Topology_SetMode(i);
                return 0;
            }
        }
        if (PtInRect(&g_rcLayout, pt))
        {
            g_topoLayoutPref = (g_topoLayoutPref + 1) % 4;
            TopoApplyLayout();
            TopoFitToView(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (PtInRect(&g_rcDiff, pt))
        {
            if (g_diffActive && g_diffMode == g_topoMode)
                TopoClearBaseline();
            else
                TopoCaptureBaseline();
            TopoRebuildGraph(0);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (PtInRect(&g_rcRefresh, pt))
        {
            if (g_topoMode == TOPO_MODE_NETWORK && g_lanDeviceCount == 0 && !InterlockedCompareExchange(&g_lanScanRunning, 0, 0))
                LanIniciarPesquisa(hMainWindow);
            TopoRebuildGraph(1);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (PtInRect(&g_rcFit, pt))
        {
            TopoFitToView(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (PtInRect(&g_rcPause, pt))
        {
            g_topoPaused = !g_topoPaused;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (PtInRect(&g_rcExport, pt))
        {
            TopoShowExportMenu(hwnd);
            return 0;
        }

        if (g_selIdx >= 0 && g_selIdx < g_nodeCount)
        {
            const TopoNode *sn = &g_nodes[g_selIdx];
            if (PtInRect(&g_rcAct3, pt))
            {
                CopiarTextoClipboard(hwnd, sn->detail);
                return 0;
            }
            if (PtInRect(&g_rcAct1, pt))
            {
                if (sn->pid > 4 && (sn->kind == TOPO_KIND_PROC || sn->kind == TOPO_KIND_PROC_WARN || sn->kind == TOPO_KIND_IPC_LISTEN))
                    DeepProcInspector_Open(hMainWindow, sn->pid, sn->label);
                else if (sn->kind == TOPO_KIND_SVC_RUN || sn->kind == TOPO_KIND_SVC_STOP)
                {
                    TopoControlService(hwnd, sn->label, sn->kind == TOPO_KIND_SVC_RUN ? 1 : 0);
                    TopoRebuildGraph(0);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                else if (sn->ip[0])
                    GeoRadar_PingIp(sn->ip);
                return 0;
            }
            if (PtInRect(&g_rcAct2, pt))
            {
                if (sn->pid > 4 && (sn->kind == TOPO_KIND_PROC || sn->kind == TOPO_KIND_PROC_WARN || sn->kind == TOPO_KIND_IPC_LISTEN))
                {
                    FwToggleProcessBlock(hMainWindow, sn->pid, sn->label);
                    TopoRebuildGraph(0);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                else if (sn->kind == TOPO_KIND_SVC_RUN || sn->kind == TOPO_KIND_SVC_STOP)
                {
                    TopoControlService(hwnd, sn->label, 2);
                    TopoRebuildGraph(0);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                else if (sn->ip[0])
                {
                    FwToggleIpBlock(hMainWindow, sn->ip);
                    TopoRebuildGraph(0);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            }
        }

        hit = TopoHitTestNode(hwnd, pt.x, pt.y);
        g_dragStart = pt;
        g_dragMoved = 0;
        SetCapture(hwnd);

        if (hit >= 0)
        {
            g_dragMode = 2;
            g_dragNodeIdx = hit;
            g_selIdx = hit;
            strncpy_s(g_selKey, sizeof(g_selKey), g_nodes[hit].key, _TRUNCATE);
            TopoComputeHighlight();
        }
        else
        {
            g_dragMode = 1;
            g_dragNodeIdx = -1;
            g_dragCamStartX = g_camX;
            g_dragCamStartY = g_camY;
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_LBUTTONUP:
        if (g_dragMode != 0)
        {
            if (g_dragMode == 1 && !g_dragMoved)
            {
                g_selIdx = -1;
                g_selKey[0] = '\0';
                TopoComputeHighlight();
                InvalidateRect(hwnd, NULL, FALSE);
            }
            g_dragMode = 0;
            g_dragNodeIdx = -1;
            ReleaseCapture();
        }
        return 0;

    case WM_LBUTTONDBLCLK:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int hit = TopoHitTestNode(hwnd, pt.x, pt.y);
        if (hit >= 0)
        {
            const TopoNode *n = &g_nodes[hit];
            if (g_topoMode == TOPO_MODE_PROCESS && n->childCount > 0)
            {
                TopoTogglePidCollapsed(n->pid);
                TopoRebuildGraph(0);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            else if (n->pid > 4 && (n->kind == TOPO_KIND_PROC || n->kind == TOPO_KIND_PROC_WARN || n->kind == TOPO_KIND_IPC_LISTEN))
            {
                DeepProcInspector_Open(hMainWindow, n->pid, n->label);
            }
            else if (n->ip[0] && n->kind != TOPO_KIND_PC)
            {
                GeoRadar_PingIp(n->ip);
            }
        }
        else
        {
            TopoFitToView(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_RBUTTONUP:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        POINT scr = pt;
        int hit = TopoHitTestNode(hwnd, pt.x, pt.y);
        ClientToScreen(hwnd, &scr);
        if (hit >= 0)
        {
            g_selIdx = hit;
            strncpy_s(g_selKey, sizeof(g_selKey), g_nodes[hit].key, _TRUNCATE);
            TopoComputeHighlight();
            InvalidateRect(hwnd, NULL, FALSE);
            TopoShowNodeMenu(hwnd, hit, scr.x, scr.y);
        }
        return 0;
    }

    case WM_MOUSEWHEEL:
    {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT canvas;
        double wxBefore, wyBefore, wxAfter, wyAfter;
        short delta = GET_WHEEL_DELTA_WPARAM(wParam);
        double factor = (delta > 0) ? 1.15 : (1.0 / 1.15);

        ScreenToClient(hwnd, &pt);
        TopoGetCanvasRect(hwnd, &canvas);
        if (!PtInRect(&canvas, pt))
            return 0;

        TopoScreenToWorld(&canvas, pt.x, pt.y, &wxBefore, &wyBefore);
        g_zoom *= factor;
        if (g_zoom < 0.22) g_zoom = 0.22;
        if (g_zoom > 2.80) g_zoom = 2.80;
        TopoScreenToWorld(&canvas, pt.x, pt.y, &wxAfter, &wyAfter);
        g_camX += (wxBefore - wxAfter);
        g_camY += (wyBefore - wyAfter);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_KEYDOWN:
        if (wParam == 'F')
        {
            TopoFitToView(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (wParam == VK_SPACE)
        {
            g_topoPaused = !g_topoPaused;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (wParam == VK_ESCAPE)
        {
            g_selIdx = -1;
            g_selKey[0] = '\0';
            TopoComputeHighlight();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (wParam == 'R')
        {
            TopoRebuildGraph(1);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (wParam == 'D')
        {
            if (g_diffActive && g_diffMode == g_topoMode) TopoClearBaseline();
            else TopoCaptureBaseline();
            TopoRebuildGraph(0);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (wParam == VK_OEM_PLUS || wParam == VK_ADD)
        {
            g_zoom *= 1.18;
            if (g_zoom > 2.8) g_zoom = 2.8;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (wParam == VK_OEM_MINUS || wParam == VK_SUBTRACT)
        {
            g_zoom /= 1.18;
            if (g_zoom < 0.22) g_zoom = 0.22;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;

    case WM_PAINT:
        TopoPaint(hwnd);
        return 0;
    }

    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

/* ------------------------------------------------------------------------- */
/* Public Module Interface                                                   */
/* ------------------------------------------------------------------------- */

void Topology_CreatePanel(HWND hwndParent)
{
    HINSTANCE hi = GetModuleHandleA(NULL);
    if (!g_topoClassReg)
    {
        WNDCLASSEXA wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = TopologyWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = TOPO_WND_CLASS;
        RegisterClassExA(&wc);
        g_topoClassReg = 1;
    }

    g_hTopoPanel = CreateWindowExA(
        0, TOPO_WND_CLASS, "",
        WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0, 0, 100, 100,
        hwndParent, NULL, hi, NULL);
}

HWND Topology_GetPanelHwnd(void)
{
    return g_hTopoPanel;
}

void Topology_SetMode(int mode)
{
    if (mode < TOPO_MODE_NETWORK || mode > TOPO_MODE_IPC)
        mode = TOPO_MODE_NETWORK;
    if (g_topoMode != mode || g_nodeCount == 0)
    {
        g_topoMode = mode;
        g_selIdx = -1;
        g_selKey[0] = '\0';
        g_needFit = 1;
        TopoRebuildGraph(1);
    }
    if (g_hTopoPanel)
        InvalidateRect(g_hTopoPanel, NULL, FALSE);
}

void Topology_Show(int visible)
{
    g_topoVisible = visible ? 1 : 0;
    if (!g_hTopoPanel) return;

    if (g_topoVisible)
    {
        ShowWindow(g_hTopoPanel, SW_SHOW);
        SetTimer(g_hTopoPanel, TOPO_TIMER_ANIM, 45, NULL);
        if (g_nodeCount == 0)
            TopoRebuildGraph(1);
        else
            TopoRebuildGraph(0);
        InvalidateRect(g_hTopoPanel, NULL, FALSE);
    }
    else
    {
        KillTimer(g_hTopoPanel, TOPO_TIMER_ANIM);
        ShowWindow(g_hTopoPanel, SW_HIDE);
        UiBackBufferFree(&g_topoBB);
    }
}

void Topology_Layout(const RECT *rc)
{
    if (!g_hTopoPanel || !rc) return;
    MoveWindow(g_hTopoPanel, rc->left, rc->top,
               rc->right - rc->left, rc->bottom - rc->top, TRUE);
}

void Topology_Tick(void)
{
    ULONGLONG now;
    if (!g_topoVisible || !g_hTopoPanel || g_topoPaused || g_dragMode != 0)
        return;

    now = GetTickCount64();
    if ((g_topoMode == TOPO_MODE_NETWORK || g_topoMode == TOPO_MODE_PROCESS || g_topoMode == TOPO_MODE_IPC) &&
        (now - g_lastRebuildTick) >= 3000ULL)
    {
        TopoRebuildGraph(0);
        InvalidateRect(g_hTopoPanel, NULL, FALSE);
    }
}

void Topology_ApplyTheme(void)
{
    if (g_hTopoSearch)
        UiApplyControlTheme(g_hTopoSearch);
    if (g_hTopoPanel && IsWindow(g_hTopoPanel))
        InvalidateRect(g_hTopoPanel, NULL, FALSE);
}

void Topology_Cleanup(void)
{
    if (g_hTopoPanel && IsWindow(g_hTopoPanel))
        KillTimer(g_hTopoPanel, TOPO_TIMER_ANIM);
    UiBackBufferFree(&g_topoBB);
    g_hTopoPanel = NULL;
    g_hTopoSearch = NULL;
}
