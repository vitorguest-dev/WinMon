#include "../winmon.h"
#include <stdint.h>

/* ========================================================================= */
/* 22_netpro_suite.c — WinMon NetPro Suite (Phase 1)                         */
/*   Tab 0: Live MTR (Continuous Multi-Hop ICMP Traceroute + ECMP + CSV)     */
/*   Tab 1: Live Packet Sniffer (Raw Socket SIO_RCVALL + Dissector + .pcap)  */
/*   Tab 2: Wi-Fi Spectrum Analyzer (2.4 / 5 GHz GDI Channel Map + Advisor)  */
/* ========================================================================= */

#ifndef SIO_RCVALL
#define SIO_RCVALL 0x98000001u
#endif
#ifndef RCVALL_ON
#define RCVALL_ON 1u
#endif

/* Window & control IDs */
#define NP_WND_CLASS        "WinMonNetProSuiteClass"
#define NP_WIFI_CANVAS_CLS  "WinMonNetProWifiCanvas"
#define NP_WF_CANVAS_CLS    "WinMonNetProWaterfallCanvas"

#define NP_TAB_COUNT        9
#define IDC_NP_TAB_MTR      8801
#define IDC_NP_TAB_SNIFF    8802
#define IDC_NP_TAB_WIFI     8803
#define IDC_NP_TAB_DNS      8804
#define IDC_NP_TAB_HTTP     8805
#define IDC_NP_TAB_SPEED    8806
#define IDC_NP_TAB_ARP      8807
#define IDC_NP_TAB_RECON    8808
#define IDC_NP_TAB_VLSM     8809

/* MTR controls */
#define IDC_NP_MTR_TARGET   8810
#define IDC_NP_MTR_START    8811
#define IDC_NP_MTR_RESET    8812
#define IDC_NP_MTR_CSV      8813
#define IDC_NP_MTR_RDNS     8814
#define IDC_NP_MTR_LIST     8815

/* Sniffer controls */
#define IDC_NP_SNF_IFACE    8820
#define IDC_NP_SNF_FILTER   8821
#define IDC_NP_SNF_START    8822
#define IDC_NP_SNF_CLEAR    8823
#define IDC_NP_SNF_PCAP     8824
#define IDC_NP_SNF_LIST     8825
#define IDC_NP_SNF_DETAIL   8826

/* Wi-Fi controls */
#define IDC_NP_WIF_24       8830
#define IDC_NP_WIF_5        8831
#define IDC_NP_WIF_SCAN     8832
#define IDC_NP_WIF_AUTO     8833
#define IDC_NP_WIF_LIST     8834

/* DNS Pro controls (Tab 3) */
#define IDC_NP_DNS_DOM      8840
#define IDC_NP_DNS_TYPE     8841
#define IDC_NP_DNS_SRV      8842
#define IDC_NP_DNS_DIG      8843
#define IDC_NP_DNS_PROP     8844
#define IDC_NP_DNS_DOH      8845
#define IDC_NP_DNS_OUT      8846

/* HTTP/TLS Waterfall controls (Tab 4) */
#define IDC_NP_HTTP_URL     8850
#define IDC_NP_HTTP_GO      8851
#define IDC_NP_HTTP_OUT     8852

/* Speed & Bufferbloat controls (Tab 5) */
#define IDC_NP_SPD_HOST     8860
#define IDC_NP_SPD_PORT     8861
#define IDC_NP_SPD_BLOAT    8862
#define IDC_NP_SPD_SRV      8863
#define IDC_NP_SPD_CLI      8864
#define IDC_NP_SPD_STOP     8865
#define IDC_NP_SPD_OUT      8866

/* ARP Guard controls (Tab 6) */
#define IDC_NP_ARP_ARM      8870
#define IDC_NP_ARP_SNAP     8871
#define IDC_NP_ARP_CLEAR    8872
#define IDC_NP_ARP_OUT      8873

/* Recon & Audit controls (Tab 7) */
#define IDC_NP_REC_INPUT    8880
#define IDC_NP_REC_RDAP     8881
#define IDC_NP_REC_BANNER   8882
#define IDC_NP_REC_LISTEN   8883
#define IDC_NP_REC_OUT      8884

/* VLSM & IPv6 controls (Tab 8) */
#define IDC_NP_VLS_BASE     8890
#define IDC_NP_VLS_SPEC     8891
#define IDC_NP_VLS_CALC4    8892
#define IDC_NP_VLS_CALC6    8893
#define IDC_NP_VLS_OUT      8894

/* Messages & Timers */
#define WM_NP_MTR_UPDATE    (WM_APP + 50)
#define WM_NP_SNF_UPDATE    (WM_APP + 51)
#define WM_NP_WIFI_DONE     (WM_APP + 52)
#define WM_NP_DNS_DONE      (WM_APP + 53)
#define WM_NP_HTTP_DONE     (WM_APP + 54)
#define WM_NP_SPD_LINE      (WM_APP + 55)
#define WM_NP_SPD_DONE      (WM_APP + 56)
#define WM_NP_ARP_LINE      (WM_APP + 57)
#define WM_NP_ARP_DONE      (WM_APP + 58)
#define WM_NP_REC_DONE      (WM_APP + 59)
#define TIMER_NP_UI         55
#define TIMER_NP_WIFI_AUTO  56

/* Limits */
#define NP_MTR_MAX_HOPS     30
#define NP_SNF_MAX_PKTS     4096
#define NP_SNF_SNAPLEN      1600
#define NP_WIFI_MAX_APS     256

/* ========================================================================= */
/* Data Structures                                                           */
/* ========================================================================= */

typedef struct
{
    int ttl;
    DWORD ip;              /* network byte order; 0 = none seen yet */
    DWORD prevIp;          /* detect ECMP / route changes */
    int routeChanges;
    char ipText[20];
    char host[96];
    int dnsQueried;
    int reachedTarget;
    unsigned long sent;
    unsigned long recv;
    double lastMs;
    double minMs;
    double maxMs;
    double sumMs;
    double prevMs;
    double jitterMs;
} NpMtrHop;

typedef struct
{
    DWORD seqNum;
    uint32_t tsSec;
    uint32_t tsUsec;
    uint16_t capLen;
    uint16_t origLen;
    uint8_t proto;
    uint8_t tcpFlags;
    uint8_t ttl;
    uint32_t srcIp;        /* network byte order */
    uint32_t dstIp;        /* network byte order */
    uint16_t srcPort;      /* host byte order */
    uint16_t dstPort;      /* host byte order */
    char info[96];
    uint8_t raw[NP_SNF_SNAPLEN];
} NpPacket;

typedef struct
{
    char label[128];
    char ipText[20];
    DWORD ipAddr;          /* network byte order */
} NpIfaceItem;

typedef struct
{
    char ssid[36];
    BYTE bssid[6];
    char bssidText[20];
    char vendor[32];
    int channel;
    int widthMHz;          /* 20, 40, 80, 160 */
    int freqMHz;
    int band5GHz;          /* 0 = 2.4GHz, 1 = 5GHz */
    LONG rssi;             /* dBm */
    ULONG quality;         /* 0..100 */
    int phyType;
    char security[24];
    COLORREF color;
} NpWifiAp;

/* ========================================================================= */
/* Module State                                                              */
/* ========================================================================= */

static HWND g_npWnd = NULL;
static int g_npTab = 0; /* 0=MTR, 1=Sniffer, 2=Wi-Fi, 3=DNS, 4=HTTP/TLS, 5=Speed */

static HWND g_npTabBtn[NP_TAB_COUNT] = {NULL};

/* MTR UI & state */
static HWND g_npMtrTarget = NULL;
static HWND g_npMtrStart = NULL;
static HWND g_npMtrReset = NULL;
static HWND g_npMtrCsv = NULL;
static HWND g_npMtrRdns = NULL;
static HWND g_npMtrList = NULL;

static CRITICAL_SECTION g_mtrLock;
static int g_mtrLockReady = 0;
static HANDLE g_mtrThread = NULL;
static volatile LONG g_mtrStop = 0;
static volatile LONG g_mtrRunning = 0;
static NpMtrHop g_mtrHops[NP_MTR_MAX_HOPS];
static int g_mtrHopCount = 0;
static unsigned long g_mtrRound = 0;
static char g_mtrTargetStr[128] = "1.1.1.1";
static char g_mtrResolvedIp[20] = "";
static char g_mtrStatusText[200] = "Enter a target IP or hostname and click Start MTR.";
static int g_mtrResolveNames = 1;

/* Sniffer UI & state */
static HWND g_npSnfIface = NULL;
static HWND g_npSnfFilter = NULL;
static HWND g_npSnfStart = NULL;
static HWND g_npSnfClear = NULL;
static HWND g_npSnfPcap = NULL;
static HWND g_npSnfList = NULL;
static HWND g_npSnfDetail = NULL;

static CRITICAL_SECTION g_snfLock;
static int g_snfLockReady = 0;
static HANDLE g_snfThread = NULL;
static volatile LONG g_snfStop = 0;
static volatile LONG g_snfRunning = 0;
static NpPacket *g_snfRing = NULL; /* heap-allocated NP_SNF_MAX_PKTS */
static int g_snfHead = 0;
static int g_snfCount = 0;
static DWORD g_snfSeqCounter = 0;
static uint64_t g_snfTotalBytes = 0;
static uint64_t g_snfCntTcp = 0, g_snfCntUdp = 0, g_snfCntIcmp = 0, g_snfCntOther = 0;
static int g_snfDirty = 0;
static int g_snfVisIdx[NP_SNF_MAX_PKTS];
static int g_snfVisCount = 0;
static char g_snfFilterText[128] = "";
static char g_snfStatusText[220] = "Select a local interface and click Start Capture (Admin required for raw sockets).";
static NpIfaceItem g_snfIfaces[32];
static int g_snfIfaceCount = 0;

/* Wi-Fi UI & state */
static HWND g_npWif24 = NULL;
static HWND g_npWif5 = NULL;
static HWND g_npWifScan = NULL;
static HWND g_npWifAuto = NULL;
static HWND g_npWifCanvas = NULL;
static HWND g_npWifList = NULL;

static CRITICAL_SECTION g_wifLock;
static int g_wifLockReady = 0;
static HANDLE g_wifThread = NULL;
static volatile LONG g_wifScanning = 0;
static NpWifiAp g_wifAps[NP_WIFI_MAX_APS];
static int g_wifApCount = 0;
static int g_wifBand5 = 0;
static int g_wifBestCh24 = 1;
static int g_wifBestCh5 = 36;
static char g_wifStatusText[220] = "Click Scan Wi-Fi to map nearby 2.4 GHz and 5 GHz access points.";
static UiBackBuffer g_wifBB = {0};

/* Tab 3: DNS Pro UI & state */
static HWND g_npDnsDom = NULL;
static HWND g_npDnsType = NULL;
static HWND g_npDnsSrv = NULL;
static HWND g_npDnsDig = NULL;
static HWND g_npDnsProp = NULL;
static HWND g_npDnsDoh = NULL;
static HWND g_npDnsOut = NULL;
static HANDLE g_dnsThread = NULL;
static volatile LONG g_dnsRunning = 0;
static char g_dnsStatusText[200] = "Enter a domain (e.g. cloudflare.com) and run dig, Propagation, or DoH & Leak Test.";

/* Tab 4: HTTP/TLS Waterfall UI & state */
static HWND g_npHttpUrl = NULL;
static HWND g_npHttpGo = NULL;
static HWND g_npHttpCanvas = NULL;
static HWND g_npHttpOut = NULL;
static HANDLE g_httpThread = NULL;
static volatile LONG g_httpRunning = 0;
static NpWaterfallMetrics g_httpMetrics = {0};
static UiBackBuffer g_wfBB = {0};
static char g_httpStatusText[220] = "Enter an HTTPS or HTTP URL and click Analyze to view the timing waterfall & X.509 cert.";

/* Tab 5: Speed & Bufferbloat UI & state */
static HWND g_npSpdHost = NULL;
static HWND g_npSpdPort = NULL;
static HWND g_npSpdBloat = NULL;
static HWND g_npSpdSrv = NULL;
static HWND g_npSpdCli = NULL;
static HWND g_npSpdStop = NULL;
static HWND g_npSpdOut = NULL;
static HANDLE g_spdThread = NULL;
static volatile LONG g_spdCancel = 0;
static volatile LONG g_spdRunning = 0;
static char g_spdStatusText[220] = "Run Bufferbloat Test (A+ to F) or use Mini-iPerf TCP Server/Client to benchmark LAN speed.";

/* Tab 6: ARP Guard UI & state */
static HWND g_npArpArm = NULL;
static HWND g_npArpSnap = NULL;
static HWND g_npArpClear = NULL;
static HWND g_npArpOut = NULL;
static HANDLE g_arpThread = NULL;
static volatile LONG g_arpCancel = 0;
static volatile LONG g_arpRunning = 0;
static int g_arpAlertActive = 0;
static char g_arpStatusText[220] = "Click Arm ARP Guard to monitor Gateway MAC & detect ARP spoofing / MITM in real time.";

/* Tab 7: Recon & Audit UI & state */
static HWND g_npRecInput = NULL;
static HWND g_npRecRdap = NULL;
static HWND g_npRecBanner = NULL;
static HWND g_npRecListen = NULL;
static HWND g_npRecOut = NULL;
static HANDLE g_recThread = NULL;
static volatile LONG g_recRunning = 0;
static char g_recStatusText[220] = "Enter an IP/domain for RDAP/WHOIS, host+ports for Banner Grab, or click Audit Listeners.";

/* Tab 8: VLSM & IPv6 UI & state */
static HWND g_npVlsBase = NULL;
static HWND g_npVlsSpec = NULL;
static HWND g_npVlsCalc4 = NULL;
static HWND g_npVlsCalc6 = NULL;
static HWND g_npVlsOut = NULL;
static char g_vlsStatusText[220] = "IPv4 VLSM (e.g. 10.0.0.0/22 + 200,100,50,20,2) or IPv6 Subnetter (e.g. 2001:db8:abcd::/48 + /64).";

/* ========================================================================= */
/* Common Helpers                                                            */
/* ========================================================================= */

static void NpEnsureLocks(void)
{
    if (!g_mtrLockReady) { InitializeCriticalSection(&g_mtrLock); g_mtrLockReady = 1; }
    if (!g_snfLockReady) { InitializeCriticalSection(&g_snfLock); g_snfLockReady = 1; }
    if (!g_wifLockReady) { InitializeCriticalSection(&g_wifLock); g_wifLockReady = 1; }
}

static void NpAddCol(HWND lv, int idx, const char *title, int width, int fmt)
{
    LVCOLUMNA col;
    ZeroMemory(&col, sizeof(col));
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    col.pszText = (LPSTR)title;
    col.cx = width;
    col.fmt = fmt;
    ListView_InsertColumn(lv, idx, &col);
}

static void NpIpToStr(DWORD ipNetOrder, char *out, size_t cap)
{
    struct in_addr a;
    a.s_addr = ipNetOrder;
    if (!inet_ntop(AF_INET, &a, out, (socklen_t)cap))
        snprintf(out, cap, "0.0.0.0");
}

static const char *NpLookupOui(const BYTE mac[6])
{
    static const struct { BYTE b0, b1, b2; const char *vendor; } kOui[] = {
        {0x00, 0x1A, 0x2B, "Ayecom"},
        {0x00, 0x0C, 0x29, "VMware"},
        {0x00, 0x50, 0x56, "VMware"},
        {0x00, 0x15, 0x5D, "Microsoft"},
        {0x00, 0x1B, 0x63, "Apple"},
        {0x3C, 0x15, 0xC2, "Apple"},
        {0xA4, 0x83, 0xE7, "Apple"},
        {0xF0, 0x18, 0x98, "Apple"},
        {0x00, 0x1E, 0x58, "D-Link"},
        {0x1C, 0x7E, 0xE5, "D-Link"},
        {0xB0, 0xC5, 0x54, "D-Link"},
        {0x00, 0x1D, 0x7E, "Cisco-Linksys"},
        {0x00, 0x23, 0x69, "Cisco-Linksys"},
        {0x00, 0x0E, 0x83, "Cisco"},
        {0x00, 0x1B, 0xD5, "Cisco"},
        {0x58, 0xAC, 0x78, "Cisco"},
        {0x00, 0x18, 0x0A, "Meraki"},
        {0x88, 0x15, 0x44, "Meraki"},
        {0xE0, 0xCB, 0xBC, "Meraki"},
        {0x04, 0x18, 0xD6, "Ubiquiti"},
        {0x18, 0xE8, 0x29, "Ubiquiti"},
        {0x24, 0x5A, 0x4C, "Ubiquiti"},
        {0x44, 0xD9, 0xE7, "Ubiquiti"},
        {0x68, 0x72, 0x51, "Ubiquiti"},
        {0x74, 0x83, 0xC2, "Ubiquiti"},
        {0x78, 0x8A, 0x20, "Ubiquiti"},
        {0x80, 0x2A, 0xA8, "Ubiquiti"},
        {0xB4, 0xFB, 0xE4, "Ubiquiti"},
        {0xDC, 0x9F, 0xDB, "Ubiquiti"},
        {0xE0, 0x63, 0xDA, "Ubiquiti"},
        {0xFC, 0xEC, 0xDA, "Ubiquiti"},
        {0x14, 0xCC, 0x20, "TP-Link"},
        {0x18, 0xA6, 0xF7, "TP-Link"},
        {0x50, 0xC7, 0xBF, "TP-Link"},
        {0x60, 0xE3, 0x27, "TP-Link"},
        {0x74, 0xDA, 0x88, "TP-Link"},
        {0x98, 0xDA, 0xC4, "TP-Link"},
        {0xA4, 0x2B, 0xB0, "TP-Link"},
        {0xB0, 0x4E, 0x26, "TP-Link"},
        {0xC0, 0x25, 0xE9, "TP-Link"},
        {0xD8, 0x07, 0xB6, "TP-Link"},
        {0xE8, 0x94, 0xF6, "TP-Link"},
        {0xF4, 0xF2, 0x6D, "TP-Link"},
        {0x00, 0x1F, 0x33, "Netgear"},
        {0x20, 0x4E, 0x7F, "Netgear"},
        {0x28, 0xC6, 0x8E, "Netgear"},
        {0x44, 0x94, 0xFC, "Netgear"},
        {0x84, 0x1B, 0x5E, "Netgear"},
        {0xA0, 0x21, 0xB7, "Netgear"},
        {0xC0, 0x3F, 0x0E, "Netgear"},
        {0xE0, 0x46, 0x9A, "Netgear"},
        {0x04, 0x92, 0x26, "ASUS"},
        {0x08, 0x60, 0x6E, "ASUS"},
        {0x1C, 0x87, 0x2C, "ASUS"},
        {0x2C, 0x56, 0xDC, "ASUS"},
        {0x38, 0xD5, 0x47, "ASUS"},
        {0x50, 0x46, 0x5D, "ASUS"},
        {0x70, 0x8B, 0xCD, "ASUS"},
        {0xAC, 0x9E, 0x17, "ASUS"},
        {0xB0, 0x6E, 0xBF, "ASUS"},
        {0xF0, 0x2F, 0x74, "ASUS"},
        {0x00, 0x0C, 0x42, "MikroTik"},
        {0x4C, 0x5E, 0x0C, "MikroTik"},
        {0x64, 0xD1, 0x54, "MikroTik"},
        {0x6C, 0x3B, 0x6B, "MikroTik"},
        {0x74, 0x4D, 0x28, "MikroTik"},
        {0xB8, 0x69, 0xF4, "MikroTik"},
        {0xCC, 0x2D, 0xE0, "MikroTik"},
        {0xD4, 0xCA, 0x6D, "MikroTik"},
        {0xE4, 0x8D, 0x8C, "MikroTik"},
        {0x00, 0x1A, 0x1E, "Aruba/HPE"},
        {0x24, 0xDE, 0xC6, "Aruba/HPE"},
        {0x6C, 0xF3, 0x7F, "Aruba/HPE"},
        {0x9C, 0x1C, 0x12, "Aruba/HPE"},
        {0x00, 0x18, 0x82, "Huawei"},
        {0x00, 0x25, 0x9E, "Huawei"},
        {0x28, 0x6E, 0xD4, "Huawei"},
        {0x48, 0x46, 0xFB, "Huawei"},
        {0x70, 0x72, 0x3C, "Huawei"},
        {0xAC, 0xE2, 0x15, "Huawei"},
        {0x00, 0x24, 0xD7, "Intel"},
        {0x3C, 0xA9, 0xF4, "Intel"},
        {0x8C, 0x8D, 0x28, "Intel"},
        {0xD4, 0x3B, 0x04, "Intel"},
        {0x24, 0x0A, 0xC4, "Espressif"},
        {0x30, 0xAE, 0xA4, "Espressif"},
        {0xCC, 0x50, 0xE3, "Espressif"},
        {0x34, 0xCE, 0x00, "Xiaomi"},
        {0x64, 0x09, 0x80, "Xiaomi"},
        {0x78, 0x11, 0xDC, "Xiaomi"},
        {0x00, 0x11, 0x32, "Synology"},
        {0x00, 0x09, 0x0F, "Fortinet"},
        {0x90, 0x6C, 0xAC, "Fortinet"},
        {0x00, 0x22, 0x7F, "Ruckus"},
        {0x58, 0xB6, 0x33, "Ruckus"},
        {0x30, 0xB5, 0xC2, "TP-Link"},
        {0x40, 0xED, 0x00, "TP-Link"},
        {0xF8, 0xD1, 0x11, "TP-Link"},
        {0x94, 0x10, 0x3E, "Belkin"},
        {0x00, 0x13, 0x49, "Zyxel"},
        {0x40, 0x4A, 0x03, "Zyxel"},
        {0x50, 0x67, 0xF0, "Zyxel"},
        {0x3C, 0x5A, 0xB4, "Google"},
        {0x54, 0x60, 0x09, "Google"},
        {0xF4, 0xF5, 0xD8, "Google"},
        {0x44, 0x65, 0x0D, "Amazon/Eero"},
        {0x74, 0xC2, 0x46, "Amazon/Eero"},
        {0xB0, 0xFC, 0x36, "Sagemcom"},
        {0xE8, 0xAD, 0xA6, "Sagemcom"},
        {0x78, 0x94, 0xB4, "Sercomm"},
        {0x00, 0x26, 0x5A, "D-Link"},
        {0x10, 0x62, 0xEB, "D-Link"},
        {0x00, 0x14, 0xBF, "Linksys"},
        {0xC0, 0x56, 0x27, "Linksys"},
        {0x28, 0xEE, 0x52, "TP-Link"}
    };
    size_t i;
    if (mac[0] & 0x02)
        return "Local/Random MAC";
    for (i = 0; i < sizeof(kOui) / sizeof(kOui[0]); i++)
    {
        if (kOui[i].b0 == mac[0] && kOui[i].b1 == mac[1] && kOui[i].b2 == mac[2])
            return kOui[i].vendor;
    }
    return "Unknown";
}

static const char *NpWellKnownPort(uint16_t port)
{
    switch (port)
    {
    case 20: case 21: return "FTP";
    case 22: return "SSH";
    case 23: return "TELNET";
    case 25: return "SMTP";
    case 53: return "DNS";
    case 67: case 68: return "DHCP";
    case 80: return "HTTP";
    case 110: return "POP3";
    case 123: return "NTP";
    case 135: return "RPC";
    case 137: case 138: case 139: return "NetBIOS";
    case 143: return "IMAP";
    case 161: case 162: return "SNMP";
    case 389: return "LDAP";
    case 443: return "HTTPS";
    case 445: return "SMB";
    case 465: case 587: return "SMTPS";
    case 514: return "SYSLOG";
    case 546: case 547: return "DHCPv6";
    case 853: return "DoT";
    case 993: return "IMAPS";
    case 995: return "POP3S";
    case 1194: return "OpenVPN";
    case 1433: return "MSSQL";
    case 1900: return "SSDP";
    case 3306: return "MySQL";
    case 3389: return "RDP";
    case 5353: return "mDNS";
    case 5355: return "LLMNR";
    case 5432: return "PostgreSQL";
    case 5900: return "VNC";
    case 6379: return "Redis";
    case 8080: return "HTTP-Alt";
    case 8443: return "HTTPS-Alt";
    case 51820: return "WireGuard";
    default: return NULL;
    }
}

/* ========================================================================= */
/* TAB 0: LIVE MTR ENGINE                                                    */
/* ========================================================================= */

typedef struct
{
    DWORD ip;
    int hopIdx;
} NpRdnsArg;

static DWORD WINAPI NpMtrRdnsThread(LPVOID param)
{
    NpRdnsArg *a = (NpRdnsArg *)param;
    struct sockaddr_in sa;
    char host[96] = "";
    if (!a)
        return 0;
    ZeroMemory(&sa, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = a->ip;
    if (getnameinfo((struct sockaddr *)&sa, sizeof(sa), host, (DWORD)sizeof(host), NULL, 0, 0) == 0 && host[0])
    {
        NpEnsureLocks();
        EnterCriticalSection(&g_mtrLock);
        if (a->hopIdx >= 0 && a->hopIdx < NP_MTR_MAX_HOPS && g_mtrHops[a->hopIdx].ip == a->ip)
            strncpy_s(g_mtrHops[a->hopIdx].host, sizeof(g_mtrHops[a->hopIdx].host), host, _TRUNCATE);
        LeaveCriticalSection(&g_mtrLock);
        if (g_npWnd && IsWindow(g_npWnd))
            PostMessageA(g_npWnd, WM_NP_MTR_UPDATE, 0, 0);
    }
    free(a);
    return 0;
}

static DWORD WINAPI NpMtrWorkerThread(LPVOID param)
{
    WSADATA wsa;
    HANDLE hIcmp = INVALID_HANDLE_VALUE;
    struct addrinfo hints, *res = NULL;
    DWORD targetIp = 0;
    char targetCopy[128];
    char ipStr[20];
    int maxTtl = NP_MTR_MAX_HOPS;
    BYTE sendBuf[32];
    BYTE replyBuf[sizeof(ICMP_ECHO_REPLY) + 64];
    int i;

    (void)param;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        InterlockedExchange(&g_mtrRunning, 0);
        return 0;
    }

    NpEnsureLocks();
    EnterCriticalSection(&g_mtrLock);
    strncpy_s(targetCopy, sizeof(targetCopy), g_mtrTargetStr, _TRUNCATE);
    LeaveCriticalSection(&g_mtrLock);

    ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(targetCopy, NULL, &hints, &res) != 0 || !res)
    {
        EnterCriticalSection(&g_mtrLock);
        snprintf(g_mtrStatusText, sizeof(g_mtrStatusText), "Failed to resolve host: %s", targetCopy);
        LeaveCriticalSection(&g_mtrLock);
        if (g_npWnd && IsWindow(g_npWnd))
            PostMessageA(g_npWnd, WM_NP_MTR_UPDATE, 1, 0);
        WSACleanup();
        InterlockedExchange(&g_mtrRunning, 0);
        return 0;
    }

    targetIp = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
    NpIpToStr(targetIp, ipStr, sizeof(ipStr));
    freeaddrinfo(res);

    hIcmp = IcmpCreateFile();
    if (hIcmp == INVALID_HANDLE_VALUE)
    {
        EnterCriticalSection(&g_mtrLock);
        snprintf(g_mtrStatusText, sizeof(g_mtrStatusText), "Failed to open ICMP handle (IcmpCreateFile).");
        LeaveCriticalSection(&g_mtrLock);
        if (g_npWnd && IsWindow(g_npWnd))
            PostMessageA(g_npWnd, WM_NP_MTR_UPDATE, 1, 0);
        WSACleanup();
        InterlockedExchange(&g_mtrRunning, 0);
        return 0;
    }

    memset(sendBuf, 'M', sizeof(sendBuf));

    EnterCriticalSection(&g_mtrLock);
    ZeroMemory(g_mtrHops, sizeof(g_mtrHops));
    for (i = 0; i < NP_MTR_MAX_HOPS; i++)
    {
        g_mtrHops[i].ttl = i + 1;
        g_mtrHops[i].minMs = 1e9;
        g_mtrHops[i].lastMs = -1.0;
        g_mtrHops[i].prevMs = -1.0;
    }
    strncpy_s(g_mtrResolvedIp, sizeof(g_mtrResolvedIp), ipStr, _TRUNCATE);
    g_mtrHopCount = 0;
    g_mtrRound = 0;
    snprintf(g_mtrStatusText, sizeof(g_mtrStatusText), "MTR active -> %s (%s) | Discovering path...", targetCopy, ipStr);
    LeaveCriticalSection(&g_mtrLock);
    if (g_npWnd && IsWindow(g_npWnd))
        PostMessageA(g_npWnd, WM_NP_MTR_UPDATE, 0, 0);

    while (!InterlockedCompareExchange(&g_mtrStop, 0, 0))
    {
        int ttl;
        int reachedAt = 0;
        int consecTimeout = 0;
        ULONGLONG roundStart = GetTickCount64();

        EnterCriticalSection(&g_mtrLock);
        g_mtrRound++;
        LeaveCriticalSection(&g_mtrLock);

        for (ttl = 1; ttl <= maxTtl && !InterlockedCompareExchange(&g_mtrStop, 0, 0); ttl++)
        {
            IP_OPTION_INFORMATION opt;
            DWORD ret;
            LARGE_INTEGER f, t0, t1;
            double rttMs = -1.0;
            DWORD hopIp = 0;
            int gotReply = 0;
            int idx = ttl - 1;

            ZeroMemory(&opt, sizeof(opt));
            opt.Ttl = (UCHAR)ttl;

            QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&t0);
            ret = IcmpSendEcho(hIcmp, targetIp, sendBuf, (WORD)sizeof(sendBuf), &opt,
                               replyBuf, (DWORD)sizeof(replyBuf), 650);
            QueryPerformanceCounter(&t1);

            if (ret > 0)
            {
                ICMP_ECHO_REPLY *rep = (ICMP_ECHO_REPLY *)replyBuf;
                if (rep->Status == IP_SUCCESS || rep->Status == IP_TTL_EXPIRED_TRANSIT ||
                    rep->Status == IP_TTL_EXPIRED_REASSEM)
                {
                    hopIp = rep->Address;
                    rttMs = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
                    if (rttMs < 0.05) rttMs = (double)rep->RoundTripTime;
                    gotReply = 1;
                    consecTimeout = 0;
                    if (hopIp == targetIp || rep->Status == IP_SUCCESS)
                        reachedAt = ttl;
                }
            }
            if (!gotReply)
                consecTimeout++;

            /* Update hop stats under lock */
            {
                int needRdns = 0;
                EnterCriticalSection(&g_mtrLock);
                NpMtrHop *h = &g_mtrHops[idx];
                h->sent++;
                if (gotReply)
                {
                    h->recv++;
                    h->lastMs = rttMs;
                    h->sumMs += rttMs;
                    if (rttMs < h->minMs) h->minMs = rttMs;
                    if (rttMs > h->maxMs) h->maxMs = rttMs;
                    if (h->prevMs >= 0.0)
                    {
                        double diff = fabs(rttMs - h->prevMs);
                        h->jitterMs = (h->recv <= 2) ? diff : (h->jitterMs * 0.75 + diff * 0.25);
                    }
                    h->prevMs = rttMs;

                    if (h->ip != 0 && h->ip != hopIp)
                    {
                        h->prevIp = h->ip;
                        h->routeChanges++;
                        h->dnsQueried = 0;
                        h->host[0] = '\0';
                    }
                    h->ip = hopIp;
                    NpIpToStr(hopIp, h->ipText, sizeof(h->ipText));
                    if (hopIp == targetIp)
                        h->reachedTarget = 1;

                    if (g_mtrResolveNames && !h->dnsQueried)
                    {
                        h->dnsQueried = 1;
                        needRdns = 1;
                    }
                }
                else
                {
                    h->lastMs = -1.0;
                }

                if (ttl > g_mtrHopCount)
                    g_mtrHopCount = ttl;
                if (reachedAt > 0)
                {
                    maxTtl = reachedAt;
                    if (g_mtrHopCount > reachedAt)
                        g_mtrHopCount = reachedAt;
                }
                snprintf(g_mtrStatusText, sizeof(g_mtrStatusText),
                         "MTR LIVE -> %s (%s) | Hops: %d | Round: #%lu",
                         targetCopy, ipStr, g_mtrHopCount, g_mtrRound);
                LeaveCriticalSection(&g_mtrLock);

                if (needRdns)
                {
                    NpRdnsArg *ra = (NpRdnsArg *)malloc(sizeof(NpRdnsArg));
                    if (ra)
                    {
                        HANDLE ht;
                        ra->ip = hopIp;
                        ra->hopIdx = idx;
                        ht = CreateThread(NULL, 0, NpMtrRdnsThread, ra, 0, NULL);
                        if (ht) CloseHandle(ht);
                        else free(ra);
                    }
                }
            }

            if (g_npWnd && IsWindow(g_npWnd))
                PostMessageA(g_npWnd, WM_NP_MTR_UPDATE, 0, 0);

            if (reachedAt > 0)
                break;
            if (g_mtrRound == 1 && consecTimeout >= 5 && ttl >= 8)
            {
                maxTtl = ttl;
                break;
            }
        }

        /* Pace rounds to ~1 second */
        while (!InterlockedCompareExchange(&g_mtrStop, 0, 0))
        {
            ULONGLONG elapsed = GetTickCount64() - roundStart;
            if (elapsed >= 1000)
                break;
            Sleep(50);
        }
    }

    IcmpCloseHandle(hIcmp);
    WSACleanup();

    EnterCriticalSection(&g_mtrLock);
    snprintf(g_mtrStatusText, sizeof(g_mtrStatusText),
             "MTR stopped -> %s (%s) | Hops: %d | Rounds: %lu",
             targetCopy, ipStr, g_mtrHopCount, g_mtrRound);
    LeaveCriticalSection(&g_mtrLock);

    InterlockedExchange(&g_mtrRunning, 0);
    if (g_npWnd && IsWindow(g_npWnd))
        PostMessageA(g_npWnd, WM_NP_MTR_UPDATE, 1, 0);
    return 0;
}

static void NpMtrRefreshList(void)
{
    int i, count;
    if (!g_npMtrList || !IsWindow(g_npMtrList))
        return;

    NpEnsureLocks();
    EnterCriticalSection(&g_mtrLock);
    count = g_mtrHopCount;
    if (count > NP_MTR_MAX_HOPS) count = NP_MTR_MAX_HOPS;

    SendMessageA(g_npMtrList, WM_SETREDRAW, FALSE, 0);
    while (ListView_GetItemCount(g_npMtrList) > count)
        ListView_DeleteItem(g_npMtrList, ListView_GetItemCount(g_npMtrList) - 1);

    for (i = 0; i < count; i++)
    {
        const NpMtrHop *h = &g_mtrHops[i];
        char buf[128];
        double loss = (h->sent > 0) ? (100.0 * (double)(h->sent - h->recv) / (double)h->sent) : 0.0;

        if (i >= ListView_GetItemCount(g_npMtrList))
        {
            LVITEMA lvi;
            ZeroMemory(&lvi, sizeof(lvi));
            lvi.mask = LVIF_TEXT;
            lvi.iItem = i;
            snprintf(buf, sizeof(buf), "%d", h->ttl);
            lvi.pszText = buf;
            ListView_InsertItem(g_npMtrList, &lvi);
        }
        else
        {
            snprintf(buf, sizeof(buf), "%d", h->ttl);
            ListView_SetItemText(g_npMtrList, i, 0, buf);
        }

        ListView_SetItemText(g_npMtrList, i, 1, (LPSTR)(h->ip ? h->ipText : "* * *"));
        ListView_SetItemText(g_npMtrList, i, 2, (LPSTR)(h->host[0] ? h->host : (h->ip ? "-" : "Request timed out")));

        snprintf(buf, sizeof(buf), "%.1f%%", loss);
        ListView_SetItemText(g_npMtrList, i, 3, buf);

        snprintf(buf, sizeof(buf), "%lu", h->sent);
        ListView_SetItemText(g_npMtrList, i, 4, buf);

        if (h->lastMs >= 0.0) snprintf(buf, sizeof(buf), "%.1f", h->lastMs);
        else snprintf(buf, sizeof(buf), "*");
        ListView_SetItemText(g_npMtrList, i, 5, buf);

        if (h->recv > 0)
        {
            snprintf(buf, sizeof(buf), "%.1f", h->sumMs / (double)h->recv);
            ListView_SetItemText(g_npMtrList, i, 6, buf);
            snprintf(buf, sizeof(buf), "%.1f", h->minMs);
            ListView_SetItemText(g_npMtrList, i, 7, buf);
            snprintf(buf, sizeof(buf), "%.1f", h->maxMs);
            ListView_SetItemText(g_npMtrList, i, 8, buf);
            snprintf(buf, sizeof(buf), "%.1f", h->jitterMs);
            ListView_SetItemText(g_npMtrList, i, 9, buf);
        }
        else
        {
            ListView_SetItemText(g_npMtrList, i, 6, "-");
            ListView_SetItemText(g_npMtrList, i, 7, "-");
            ListView_SetItemText(g_npMtrList, i, 8, "-");
            ListView_SetItemText(g_npMtrList, i, 9, "-");
        }

        if (h->routeChanges > 0)
            snprintf(buf, sizeof(buf), "ECMP / %d chg", h->routeChanges);
        else if (h->reachedTarget)
            snprintf(buf, sizeof(buf), "Target reached");
        else if (loss >= 20.0 && h->sent >= 3)
            snprintf(buf, sizeof(buf), "High loss!");
        else
            buf[0] = '\0';
        ListView_SetItemText(g_npMtrList, i, 10, buf);
    }

    LeaveCriticalSection(&g_mtrLock);
    SendMessageA(g_npMtrList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_npMtrList, NULL, FALSE);
}

static void NpMtrExportCsv(HWND hwnd)
{
    OPENFILENAMEA ofn;
    char path[MAX_PATH] = "winmon_mtr_report.csv";
    FILE *f = NULL;
    int i;

    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrFilter = "CSV Files (*.csv)\0*.csv\0All Files (*.*)\0*.*\0";
    ofn.lpstrDefExt = "csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameA(&ofn))
        return;

    if (fopen_s(&f, path, "wb") != 0 || !f)
    {
        MessageBoxA(hwnd, "Could not write CSV file.", "WinMon NetPro", MB_OK | MB_ICONERROR);
        return;
    }

    NpEnsureLocks();
    EnterCriticalSection(&g_mtrLock);
    fprintf(f, "Hop,IP,Hostname,LossPct,Sent,Recv,LastMs,AvgMs,BestMs,WorstMs,JitterMs,RouteChanges\r\n");
    for (i = 0; i < g_mtrHopCount && i < NP_MTR_MAX_HOPS; i++)
    {
        const NpMtrHop *h = &g_mtrHops[i];
        double loss = (h->sent > 0) ? (100.0 * (double)(h->sent - h->recv) / (double)h->sent) : 0.0;
        double avg = (h->recv > 0) ? (h->sumMs / (double)h->recv) : 0.0;
        double best = (h->recv > 0) ? h->minMs : 0.0;
        fprintf(f, "%d,%s,\"%s\",%.2f,%lu,%lu,%.2f,%.2f,%.2f,%.2f,%.2f,%d\r\n",
                h->ttl, h->ip ? h->ipText : "*", h->host, loss, h->sent, h->recv,
                h->lastMs >= 0.0 ? h->lastMs : -1.0, avg, best, h->maxMs, h->jitterMs, h->routeChanges);
    }
    LeaveCriticalSection(&g_mtrLock);
    fclose(f);
    MessageBoxA(hwnd, "MTR report exported successfully.", "WinMon NetPro", MB_OK | MB_ICONINFORMATION);
}

static void NpMtrStop(void)
{
    if (g_mtrThread)
    {
        InterlockedExchange(&g_mtrStop, 1);
        WaitForSingleObject(g_mtrThread, 2500);
        CloseHandle(g_mtrThread);
        g_mtrThread = NULL;
    }
    InterlockedExchange(&g_mtrRunning, 0);
}

static void NpMtrStartOrStop(void)
{
    if (InterlockedCompareExchange(&g_mtrRunning, 0, 0) || g_mtrThread)
    {
        NpMtrStop();
        if (g_npMtrStart) SetWindowTextA(g_npMtrStart, "Start MTR");
        return;
    }

    NpEnsureLocks();
    EnterCriticalSection(&g_mtrLock);
    if (g_npMtrTarget)
        GetWindowTextA(g_npMtrTarget, g_mtrTargetStr, (int)sizeof(g_mtrTargetStr));
    if (!g_mtrTargetStr[0])
        strncpy_s(g_mtrTargetStr, sizeof(g_mtrTargetStr), "1.1.1.1", _TRUNCATE);
    g_mtrResolveNames = (g_npMtrRdns && Button_GetCheck(g_npMtrRdns) == BST_CHECKED) ? 1 : 0;
    LeaveCriticalSection(&g_mtrLock);

    InterlockedExchange(&g_mtrStop, 0);
    InterlockedExchange(&g_mtrRunning, 1);
    g_mtrThread = CreateThread(NULL, 0, NpMtrWorkerThread, NULL, 0, NULL);
    if (!g_mtrThread)
    {
        InterlockedExchange(&g_mtrRunning, 0);
        return;
    }
    if (g_npMtrStart) SetWindowTextA(g_npMtrStart, "Stop MTR");
}

/* ========================================================================= */
/* TAB 1: LIVE PACKET SNIFFER + DISSECTOR + .PCAP EXPORT                     */
/* ========================================================================= */

static void NpSnfEnumInterfaces(void)
{
    ULONG sz = 16384, rc = ERROR_BUFFER_OVERFLOW;
    IP_ADAPTER_ADDRESSES *buf = NULL, *a;
    int tries = 0;

    g_snfIfaceCount = 0;
    while (rc == ERROR_BUFFER_OVERFLOW && tries < 4)
    {
        free(buf);
        buf = (IP_ADAPTER_ADDRESSES *)malloc(sz);
        if (!buf) return;
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  NULL, buf, &sz);
        tries++;
    }
    if (rc != NO_ERROR || !buf)
    {
        free(buf);
        return;
    }

    for (a = buf; a && g_snfIfaceCount < 32; a = a->Next)
    {
        IP_ADAPTER_UNICAST_ADDRESS *u;
        char friendly[64] = "";
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        if (a->FriendlyName)
            WideCharToMultiByte(CP_ACP, 0, a->FriendlyName, -1, friendly, (int)sizeof(friendly), NULL, NULL);

        for (u = a->FirstUnicastAddress; u && g_snfIfaceCount < 32; u = u->Next)
        {
            if (u->Address.lpSockaddr && u->Address.lpSockaddr->sa_family == AF_INET)
            {
                struct sockaddr_in *sin = (struct sockaddr_in *)u->Address.lpSockaddr;
                NpIfaceItem *it = &g_snfIfaces[g_snfIfaceCount++];
                char ipTmp[20];
                it->ipAddr = sin->sin_addr.s_addr;
                NpIpToStr(it->ipAddr, ipTmp, sizeof(ipTmp));
                strncpy_s(it->ipText, sizeof(it->ipText), ipTmp, _TRUNCATE);
                snprintf(it->label, sizeof(it->label), "%s  (%s)", ipTmp, friendly[0] ? friendly : "Adapter");
            }
        }
    }
    free(buf);

    if (g_npSnfIface && IsWindow(g_npSnfIface))
    {
        int i;
        SendMessageA(g_npSnfIface, CB_RESETCONTENT, 0, 0);
        for (i = 0; i < g_snfIfaceCount; i++)
            SendMessageA(g_npSnfIface, CB_ADDSTRING, 0, (LPARAM)g_snfIfaces[i].label);
        if (g_snfIfaceCount > 0)
            SendMessageA(g_npSnfIface, CB_SETCURSEL, 0, 0);
    }
}

static void NpSnfPeekDnsName(const uint8_t *dns, size_t len, char *out, size_t cap)
{
    size_t pos = 12, o = 0;
    out[0] = '\0';
    if (len < 14) return;
    while (pos < len && dns[pos] != 0 && o + 2 < cap)
    {
        uint8_t lab = dns[pos++];
        if ((lab & 0xC0) == 0xC0 || pos + lab > len)
            break;
        if (o > 0 && o + 1 < cap) out[o++] = '.';
        while (lab-- && o + 1 < cap)
        {
            uint8_t c = dns[pos++];
            out[o++] = (c >= 32 && c < 127) ? (char)c : '?';
        }
    }
    out[o] = '\0';
}

static void NpSnfParsePacket(NpPacket *p, const uint8_t *buf, int len)
{
    FILETIME ft;
    ULARGE_INTEGER uli;
    uint8_t ihl;
    int cap = (len > NP_SNF_SNAPLEN) ? NP_SNF_SNAPLEN : len;

    GetSystemTimeAsFileTime(&ft);
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    /* Convert Windows FILETIME (100ns since 1601) to Unix epoch */
    {
        uint64_t unixUs = (uli.QuadPart - 116444736000000000ULL) / 10ULL;
        p->tsSec = (uint32_t)(unixUs / 1000000ULL);
        p->tsUsec = (uint32_t)(unixUs % 1000000ULL);
    }

    p->capLen = (uint16_t)cap;
    p->origLen = (uint16_t)len;
    memcpy(p->raw, buf, (size_t)cap);

    p->proto = 0;
    p->tcpFlags = 0;
    p->ttl = 0;
    p->srcIp = p->dstIp = 0;
    p->srcPort = p->dstPort = 0;
    p->info[0] = '\0';

    if (cap < 20 || (buf[0] >> 4) != 4)
    {
        snprintf(p->info, sizeof(p->info), "Non-IPv4 / truncated (%d bytes)", len);
        return;
    }

    ihl = (uint8_t)((buf[0] & 0x0F) * 4);
    if (ihl < 20 || ihl > cap)
        ihl = 20;

    p->ttl = buf[8];
    p->proto = buf[9];
    memcpy(&p->srcIp, buf + 12, 4);
    memcpy(&p->dstIp, buf + 16, 4);

    if (p->proto == IPPROTO_TCP && cap >= ihl + 20)
    {
        const uint8_t *tcp = buf + ihl;
        uint16_t win;
        uint8_t hdrLen = (uint8_t)((tcp[12] >> 4) * 4);
        int payload = len - ihl - hdrLen;
        char flags[32] = "";
        const char *svc;

        if (payload < 0) payload = 0;
        p->srcPort = (uint16_t)((tcp[0] << 8) | tcp[1]);
        p->dstPort = (uint16_t)((tcp[2] << 8) | tcp[3]);
        p->tcpFlags = tcp[13];
        win = (uint16_t)((tcp[14] << 8) | tcp[15]);

        if (p->tcpFlags & 0x02) strcat_s(flags, sizeof(flags), "SYN ");
        if (p->tcpFlags & 0x10) strcat_s(flags, sizeof(flags), "ACK ");
        if (p->tcpFlags & 0x08) strcat_s(flags, sizeof(flags), "PSH ");
        if (p->tcpFlags & 0x01) strcat_s(flags, sizeof(flags), "FIN ");
        if (p->tcpFlags & 0x04) strcat_s(flags, sizeof(flags), "RST ");
        if (p->tcpFlags & 0x20) strcat_s(flags, sizeof(flags), "URG ");
        if (!flags[0]) strcpy_s(flags, sizeof(flags), "NONE");

        svc = NpWellKnownPort(p->dstPort);
        if (!svc) svc = NpWellKnownPort(p->srcPort);
        snprintf(p->info, sizeof(p->info), "[%s] %s%sWin=%u Len=%d TTL=%u",
                 flags, svc ? svc : "", svc ? " " : "", win, payload, p->ttl);
    }
    else if (p->proto == IPPROTO_UDP && cap >= ihl + 8)
    {
        const uint8_t *udp = buf + ihl;
        int payload = len - ihl - 8;
        const char *svc;
        if (payload < 0) payload = 0;
        p->srcPort = (uint16_t)((udp[0] << 8) | udp[1]);
        p->dstPort = (uint16_t)((udp[2] << 8) | udp[3]);
        svc = NpWellKnownPort(p->dstPort);
        if (!svc) svc = NpWellKnownPort(p->srcPort);

        if ((p->srcPort == 53 || p->dstPort == 53) && cap > ihl + 20)
        {
            char qname[64];
            int isResp = (udp[8 + 2] & 0x80) != 0;
            NpSnfPeekDnsName(udp + 8, (size_t)(cap - ihl - 8), qname, sizeof(qname));
            snprintf(p->info, sizeof(p->info), "DNS %s %s (Len=%d)",
                     isResp ? "Response" : "Query", qname[0] ? qname : "?", payload);
        }
        else
        {
            snprintf(p->info, sizeof(p->info), "%s%sLen=%d TTL=%u",
                     svc ? svc : "UDP", svc ? " " : " ", payload, p->ttl);
        }
    }
    else if (p->proto == IPPROTO_ICMP && cap >= ihl + 4)
    {
        uint8_t t = buf[ihl], c = buf[ihl + 1];
        const char *tn = "ICMP";
        if (t == 8) tn = "Echo Request (Ping)";
        else if (t == 0) tn = "Echo Reply (Pong)";
        else if (t == 3) tn = "Dest Unreachable";
        else if (t == 11) tn = "Time Exceeded (TTL)";
        else if (t == 5) tn = "Redirect";
        snprintf(p->info, sizeof(p->info), "%s (type=%u code=%u TTL=%u)", tn, t, c, p->ttl);
    }
    else
    {
        snprintf(p->info, sizeof(p->info), "IP Proto %u | Len=%d TTL=%u", p->proto, len, p->ttl);
    }
}

static DWORD WINAPI NpSnfWorkerThread(LPVOID param)
{
    DWORD bindIp = (DWORD)(uintptr_t)param;
    WSADATA wsa;
    SOCKET s = INVALID_SOCKET;
    struct sockaddr_in sa;
    DWORD rcvAll = RCVALL_ON;
    DWORD bytesRet = 0;
    uint8_t rxBuf[65536];

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        InterlockedExchange(&g_snfRunning, 0);
        return 0;
    }

    s = socket(AF_INET, SOCK_RAW, IPPROTO_IP);
    if (s == INVALID_SOCKET)
    {
        int err = WSAGetLastError();
        NpEnsureLocks();
        EnterCriticalSection(&g_snfLock);
        if (err == WSAEACCES)
            snprintf(g_snfStatusText, sizeof(g_snfStatusText),
                     "ACCESS DENIED (10013): Raw socket packet capture requires running WinMon as Administrator.");
        else
            snprintf(g_snfStatusText, sizeof(g_snfStatusText),
                     "Failed to create raw socket (WSA error %d).", err);
        LeaveCriticalSection(&g_snfLock);
        WSACleanup();
        InterlockedExchange(&g_snfRunning, 0);
        if (g_npWnd && IsWindow(g_npWnd))
            PostMessageA(g_npWnd, WM_NP_SNF_UPDATE, 1, 0);
        return 0;
    }

    ZeroMemory(&sa, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = bindIp;
    sa.sin_port = 0;

    if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) == SOCKET_ERROR)
    {
        int err = WSAGetLastError();
        NpEnsureLocks();
        EnterCriticalSection(&g_snfLock);
        snprintf(g_snfStatusText, sizeof(g_snfStatusText), "bind() failed on interface (WSA error %d).", err);
        LeaveCriticalSection(&g_snfLock);
        closesocket(s);
        WSACleanup();
        InterlockedExchange(&g_snfRunning, 0);
        if (g_npWnd && IsWindow(g_npWnd))
            PostMessageA(g_npWnd, WM_NP_SNF_UPDATE, 1, 0);
        return 0;
    }

    if (WSAIoctl(s, SIO_RCVALL, &rcvAll, sizeof(rcvAll), NULL, 0, &bytesRet, NULL, NULL) == SOCKET_ERROR)
    {
        int err = WSAGetLastError();
        NpEnsureLocks();
        EnterCriticalSection(&g_snfLock);
        snprintf(g_snfStatusText, sizeof(g_snfStatusText),
                 "SIO_RCVALL failed (WSA error %d). Ensure WinMon is running as Administrator.", err);
        LeaveCriticalSection(&g_snfLock);
        closesocket(s);
        WSACleanup();
        InterlockedExchange(&g_snfRunning, 0);
        if (g_npWnd && IsWindow(g_npWnd))
            PostMessageA(g_npWnd, WM_NP_SNF_UPDATE, 1, 0);
        return 0;
    }

    {
        int rcvBufSz = 1024 * 1024;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&rcvBufSz, sizeof(rcvBufSz));
    }

    {
        char ipStr[20];
        NpIpToStr(bindIp, ipStr, sizeof(ipStr));
        NpEnsureLocks();
        EnterCriticalSection(&g_snfLock);
        snprintf(g_snfStatusText, sizeof(g_snfStatusText), "CAPTURING LIVE on %s (promiscuous IPv4)...", ipStr);
        LeaveCriticalSection(&g_snfLock);
        if (g_npWnd && IsWindow(g_npWnd))
            PostMessageA(g_npWnd, WM_NP_SNF_UPDATE, 0, 0);
    }

    while (!InterlockedCompareExchange(&g_snfStop, 0, 0))
    {
        fd_set rfds;
        struct timeval tv;
        int sel;

        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        tv.tv_sec = 0;
        tv.tv_usec = 120000;
        sel = select(0, &rfds, NULL, NULL, &tv);
        if (sel > 0 && FD_ISSET(s, &rfds))
        {
            int n = recv(s, (char *)rxBuf, (int)sizeof(rxBuf), 0);
            if (n > 0)
            {
                NpPacket pkt;
                NpSnfParsePacket(&pkt, rxBuf, n);
                EnterCriticalSection(&g_snfLock);
                if (g_snfRing)
                {
                    pkt.seqNum = ++g_snfSeqCounter;
                    g_snfRing[g_snfHead] = pkt;
                    g_snfHead = (g_snfHead + 1) % NP_SNF_MAX_PKTS;
                    if (g_snfCount < NP_SNF_MAX_PKTS)
                        g_snfCount++;
                    g_snfTotalBytes += (uint64_t)n;
                    if (pkt.proto == IPPROTO_TCP) g_snfCntTcp++;
                    else if (pkt.proto == IPPROTO_UDP) g_snfCntUdp++;
                    else if (pkt.proto == IPPROTO_ICMP) g_snfCntIcmp++;
                    else g_snfCntOther++;
                    g_snfDirty = 1;
                }
                LeaveCriticalSection(&g_snfLock);
            }
        }
    }

    closesocket(s);
    WSACleanup();

    EnterCriticalSection(&g_snfLock);
    snprintf(g_snfStatusText, sizeof(g_snfStatusText),
             "Capture stopped | Captured: %lu pkts (TCP %llu / UDP %llu / ICMP %llu)",
             (unsigned long)g_snfSeqCounter, (unsigned long long)g_snfCntTcp,
             (unsigned long long)g_snfCntUdp, (unsigned long long)g_snfCntIcmp);
    LeaveCriticalSection(&g_snfLock);

    InterlockedExchange(&g_snfRunning, 0);
    if (g_npWnd && IsWindow(g_npWnd))
        PostMessageA(g_npWnd, WM_NP_SNF_UPDATE, 1, 0);
    return 0;
}

static int NpSnfMatchesFilter(const NpPacket *p, const char *filter)
{
    char fcopy[128], *tok, *ctx = NULL;
    char srcStr[20], dstStr[20];
    if (!filter || !filter[0])
        return 1;

    strncpy_s(fcopy, sizeof(fcopy), filter, _TRUNCATE);
    NpIpToStr(p->srcIp, srcStr, sizeof(srcStr));
    NpIpToStr(p->dstIp, dstStr, sizeof(dstStr));

    for (tok = strtok_s(fcopy, " ,;", &ctx); tok; tok = strtok_s(NULL, " ,;", &ctx))
    {
        if (_stricmp(tok, "tcp") == 0) { if (p->proto != IPPROTO_TCP) return 0; }
        else if (_stricmp(tok, "udp") == 0) { if (p->proto != IPPROTO_UDP) return 0; }
        else if (_stricmp(tok, "icmp") == 0) { if (p->proto != IPPROTO_ICMP) return 0; }
        else if (_stricmp(tok, "syn") == 0) { if (p->proto != IPPROTO_TCP || !(p->tcpFlags & 0x02)) return 0; }
        else if (_stricmp(tok, "rst") == 0) { if (p->proto != IPPROTO_TCP || !(p->tcpFlags & 0x04)) return 0; }
        else if (_stricmp(tok, "fin") == 0) { if (p->proto != IPPROTO_TCP || !(p->tcpFlags & 0x01)) return 0; }
        else if (_stricmp(tok, "dns") == 0) { if (p->srcPort != 53 && p->dstPort != 53) return 0; }
        else if (_strnicmp(tok, "port:", 5) == 0)
        {
            int pt = atoi(tok + 5);
            if (p->srcPort != pt && p->dstPort != pt) return 0;
        }
        else if (_strnicmp(tok, "ip:", 3) == 0)
        {
            if (!strstr(srcStr, tok + 3) && !strstr(dstStr, tok + 3)) return 0;
        }
        else
        {
            /* Free-text match against IP, port, or info */
            char pbuf[16];
            snprintf(pbuf, sizeof(pbuf), "%u", p->dstPort);
            if (!strstr(srcStr, tok) && !strstr(dstStr, tok) &&
                !strstr(p->info, tok) && strcmp(pbuf, tok) != 0)
                return 0;
        }
    }
    return 1;
}

static void NpSnfRebuildVisible(void)
{
    int i, start;
    if (!g_npSnfList || !IsWindow(g_npSnfList))
        return;

    NpEnsureLocks();
    EnterCriticalSection(&g_snfLock);
    g_snfVisCount = 0;
    if (g_snfRing && g_snfCount > 0)
    {
        start = (g_snfHead - g_snfCount + NP_SNF_MAX_PKTS) % NP_SNF_MAX_PKTS;
        for (i = 0; i < g_snfCount; i++)
        {
            int idx = (start + i) % NP_SNF_MAX_PKTS;
            if (NpSnfMatchesFilter(&g_snfRing[idx], g_snfFilterText))
                g_snfVisIdx[g_snfVisCount++] = idx;
        }
    }
    g_snfDirty = 0;
    LeaveCriticalSection(&g_snfLock);

    ListView_SetItemCountEx(g_npSnfList, g_snfVisCount, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    InvalidateRect(g_npSnfList, NULL, FALSE);
}

static void NpSnfShowPacketDetail(int visRow)
{
    NpPacket pkt;
    char out[8192];
    size_t off = 0;
    char srcStr[20], dstStr[20];
    int ihl, i;

    if (!g_npSnfDetail || !IsWindow(g_npSnfDetail))
        return;

    NpEnsureLocks();
    EnterCriticalSection(&g_snfLock);
    if (!g_snfRing || visRow < 0 || visRow >= g_snfVisCount)
    {
        LeaveCriticalSection(&g_snfLock);
        return;
    }
    pkt = g_snfRing[g_snfVisIdx[visRow]];
    LeaveCriticalSection(&g_snfLock);

    NpIpToStr(pkt.srcIp, srcStr, sizeof(srcStr));
    NpIpToStr(pkt.dstIp, dstStr, sizeof(dstStr));
    ihl = (pkt.capLen >= 1) ? (int)((pkt.raw[0] & 0x0F) * 4) : 20;

    off += (size_t)snprintf(out + off, sizeof(out) - off,
        "Packet #%lu  |  Captured: %u / %u bytes  |  IPv4 Header (%d B): %s -> %s  |  TTL=%u  Proto=%u\r\n",
        (unsigned long)pkt.seqNum, pkt.capLen, pkt.origLen, ihl, srcStr, dstStr, pkt.ttl, pkt.proto);

    if (pkt.proto == IPPROTO_TCP && pkt.capLen >= ihl + 20)
    {
        const uint8_t *t = pkt.raw + ihl;
        uint32_t seq = ((uint32_t)t[4] << 24) | ((uint32_t)t[5] << 16) | ((uint32_t)t[6] << 8) | t[7];
        uint32_t ack = ((uint32_t)t[8] << 24) | ((uint32_t)t[9] << 16) | ((uint32_t)t[10] << 8) | t[11];
        uint16_t win = (uint16_t)((t[14] << 8) | t[15]);
        off += (size_t)snprintf(out + off, sizeof(out) - off,
            "TCP: %u -> %u  |  Seq=%u  Ack=%u  Win=%u  |  %s\r\n",
            pkt.srcPort, pkt.dstPort, seq, ack, win, pkt.info);
    }
    else if (pkt.proto == IPPROTO_UDP && pkt.capLen >= ihl + 8)
    {
        off += (size_t)snprintf(out + off, sizeof(out) - off,
            "UDP: %u -> %u  |  %s\r\n", pkt.srcPort, pkt.dstPort, pkt.info);
    }
    else
    {
        off += (size_t)snprintf(out + off, sizeof(out) - off, "Info: %s\r\n", pkt.info);
    }

    off += (size_t)snprintf(out + off, sizeof(out) - off,
        "------------------------------------------------------------------------------\r\n");

    /* Hex + ASCII dump (up to first 256 bytes for snappy UI) */
    {
        int dumpLen = (pkt.capLen > 256) ? 256 : pkt.capLen;
        for (i = 0; i < dumpLen && off + 90 < sizeof(out); i += 16)
        {
            int j;
            off += (size_t)snprintf(out + off, sizeof(out) - off, "%04X  ", i);
            for (j = 0; j < 16; j++)
            {
                if (i + j < dumpLen)
                    off += (size_t)snprintf(out + off, sizeof(out) - off, "%02X ", pkt.raw[i + j]);
                else
                    off += (size_t)snprintf(out + off, sizeof(out) - off, "   ");
                if (j == 7)
                    off += (size_t)snprintf(out + off, sizeof(out) - off, " ");
            }
            off += (size_t)snprintf(out + off, sizeof(out) - off, " |");
            for (j = 0; j < 16 && i + j < dumpLen; j++)
            {
                uint8_t c = pkt.raw[i + j];
                out[off++] = (c >= 32 && c < 127) ? (char)c : '.';
            }
            off += (size_t)snprintf(out + off, sizeof(out) - off, "|\r\n");
        }
        if (pkt.capLen > dumpLen && off + 64 < sizeof(out))
            snprintf(out + off, sizeof(out) - off, "... (%u more bytes; export .pcap for full Wireshark view)\r\n",
                     (unsigned)(pkt.capLen - dumpLen));
    }

    SetWindowTextA(g_npSnfDetail, out);
}

static void NpSnfExportPcap(HWND hwnd)
{
    OPENFILENAMEA ofn;
    char path[MAX_PATH] = "winmon_capture.pcap";
    FILE *f = NULL;
    int i;
    /* Standard libpcap v2.4 global header (LINKTYPE_RAW = 101 for raw IPv4) */
    struct {
        uint32_t magic;
        uint16_t vMaj, vMin;
        int32_t  thiszone;
        uint32_t sigfigs;
        uint32_t snaplen;
        uint32_t network;
    } ghdr = { 0xa1b2c3d4u, 2, 4, 0, 0, 65535, 101 };

    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrFilter = "PCAP Capture (*.pcap)\0*.pcap\0All Files (*.*)\0*.*\0";
    ofn.lpstrDefExt = "pcap";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameA(&ofn))
        return;

    if (fopen_s(&f, path, "wb") != 0 || !f)
    {
        MessageBoxA(hwnd, "Could not create .pcap file.", "WinMon NetPro", MB_OK | MB_ICONERROR);
        return;
    }

    fwrite(&ghdr, sizeof(ghdr), 1, f);

    NpEnsureLocks();
    EnterCriticalSection(&g_snfLock);
    for (i = 0; i < g_snfVisCount; i++)
    {
        const NpPacket *p = &g_snfRing[g_snfVisIdx[i]];
        struct { uint32_t tsSec, tsUsec, inclLen, origLen; } rhdr;
        rhdr.tsSec = p->tsSec;
        rhdr.tsUsec = p->tsUsec;
        rhdr.inclLen = p->capLen;
        rhdr.origLen = p->origLen;
        fwrite(&rhdr, sizeof(rhdr), 1, f);
        fwrite(p->raw, 1, p->capLen, f);
    }
    LeaveCriticalSection(&g_snfLock);
    fclose(f);

    {
        char msg[256];
        snprintf(msg, sizeof(msg), "Exported %d packets to .pcap (Wireshark compatible):\r\n%s",
                 g_snfVisCount, path);
        MessageBoxA(hwnd, msg, "WinMon NetPro", MB_OK | MB_ICONINFORMATION);
    }
}

static void NpSnfStop(void)
{
    if (g_snfThread)
    {
        InterlockedExchange(&g_snfStop, 1);
        WaitForSingleObject(g_snfThread, 2000);
        CloseHandle(g_snfThread);
        g_snfThread = NULL;
    }
    InterlockedExchange(&g_snfRunning, 0);
}

static void NpSnfStartOrStop(void)
{
    int sel;
    if (InterlockedCompareExchange(&g_snfRunning, 0, 0) || g_snfThread)
    {
        NpSnfStop();
        if (g_npSnfStart) SetWindowTextA(g_npSnfStart, "Start Capture");
        return;
    }

    if (!g_snfRing)
    {
        g_snfRing = (NpPacket *)calloc(NP_SNF_MAX_PKTS, sizeof(NpPacket));
        if (!g_snfRing)
            return;
    }

    sel = g_npSnfIface ? (int)SendMessageA(g_npSnfIface, CB_GETCURSEL, 0, 0) : -1;
    if (sel < 0 || sel >= g_snfIfaceCount)
    {
        MessageBoxA(g_npWnd, "No active IPv4 network interface selected.", "WinMon NetPro", MB_OK | MB_ICONWARNING);
        return;
    }

    InterlockedExchange(&g_snfStop, 0);
    InterlockedExchange(&g_snfRunning, 1);
    g_snfThread = CreateThread(NULL, 0, NpSnfWorkerThread, (LPVOID)(uintptr_t)g_snfIfaces[sel].ipAddr, 0, NULL);
    if (!g_snfThread)
    {
        InterlockedExchange(&g_snfRunning, 0);
        return;
    }
    if (g_npSnfStart) SetWindowTextA(g_npSnfStart, "Stop Capture");
}

/* ========================================================================= */
/* TAB 2: WI-FI SPECTRUM & CHANNEL ANALYZER (2.4 / 5 GHz)                    */
/* ========================================================================= */

static int NpWifiFreqToChannel(ULONG freqKHz, int *is5GHz)
{
    int mhz = (int)(freqKHz / 1000UL);
    *is5GHz = 0;
    if (mhz == 2484) return 14;
    if (mhz >= 2412 && mhz <= 2472) return (mhz - 2407) / 5;
    if (mhz >= 5180 && mhz <= 5885)
    {
        *is5GHz = 1;
        return (mhz - 5000) / 5;
    }
    return 0;
}

static void NpWifiParseIEs(const BYTE *ies, DWORD ieSize, int *widthMHz, char *secOut, size_t secCap)
{
    DWORD pos = 0;
    int hasRsn = 0, hasWpa = 0, hasWpa3 = 0;
    int w = 20;

    while (pos + 2 <= ieSize)
    {
        BYTE id = ies[pos];
        BYTE len = ies[pos + 1];
        if (pos + 2 + len > ieSize)
            break;
        const BYTE *d = ies + pos + 2;

        if (id == 61 && len >= 2) /* HT Operation */
        {
            BYTE secOff = d[1] & 0x03;
            if (secOff == 1 || secOff == 3)
                if (w < 40) w = 40;
        }
        else if (id == 192 && len >= 1) /* VHT Operation */
        {
            if (d[0] == 1 && w < 80) w = 80;
            else if ((d[0] == 2 || d[0] == 3) && w < 160) w = 160;
        }
        else if (id == 48) /* RSN (WPA2/WPA3) */
        {
            hasRsn = 1;
            /* Check for SAE AKM (00-0F-AC-08) indicating WPA3 */
            if (len >= 16)
            {
                DWORD k;
                for (k = 0; k + 4 <= len; k++)
                {
                    if (d[k] == 0x00 && d[k + 1] == 0x0F && d[k + 2] == 0xAC && d[k + 3] == 0x08)
                        hasWpa3 = 1;
                }
            }
        }
        else if (id == 221 && len >= 4 && d[0] == 0x00 && d[1] == 0x50 && d[2] == 0xF2 && d[3] == 0x01)
        {
            hasWpa = 1;
        }

        pos += 2 + len;
    }

    *widthMHz = w;
    if (hasWpa3) snprintf(secOut, secCap, "WPA3-SAE");
    else if (hasRsn) snprintf(secOut, secCap, "WPA2-AES");
    else if (hasWpa) snprintf(secOut, secCap, "WPA");
    else snprintf(secOut, secCap, "Open / WEP");
}

static COLORREF NpWifiColorForIndex(int idx)
{
    static const COLORREF kPal[] = {
        RGB(56, 189, 248),  /* sky */
        RGB(52, 211, 153),  /* emerald */
        RGB(251, 146, 60),  /* orange */
        RGB(167, 139, 250), /* violet */
        RGB(244, 114, 182), /* pink */
        RGB(250, 204, 21),  /* yellow */
        RGB(45, 212, 191),  /* teal */
        RGB(248, 113, 113), /* red */
        RGB(96, 165, 250),  /* blue */
        RGB(163, 230, 53)   /* lime */
    };
    return kPal[(unsigned)idx % (sizeof(kPal) / sizeof(kPal[0]))];
}

static int NpWifiCmpRssi(const void *a, const void *b)
{
    const NpWifiAp *pa = (const NpWifiAp *)a;
    const NpWifiAp *pb = (const NpWifiAp *)b;
    return (pb->rssi > pa->rssi) ? 1 : (pb->rssi < pa->rssi) ? -1 : 0;
}

static void NpWifiComputeRecommendations(void)
{
    static const int ch24[] = {1, 6, 11};
    static const int ch5[] = {36, 40, 44, 48, 149, 153, 157, 161, 165};
    double bestScore24 = 1e18, bestScore5 = 1e18;
    int i, j;

    g_wifBestCh24 = 1;
    for (i = 0; i < 3; i++)
    {
        int c = ch24[i];
        double score = 0.0;
        for (j = 0; j < g_wifApCount; j++)
        {
            if (g_wifAps[j].band5GHz) continue;
            int dist = abs(g_wifAps[j].channel - c);
            if (dist <= 4)
            {
                double weight = (double)(5 - dist) / 5.0;
                double power = (double)(g_wifAps[j].rssi + 100);
                if (power < 5.0) power = 5.0;
                score += power * weight;
            }
        }
        if (score < bestScore24) { bestScore24 = score; g_wifBestCh24 = c; }
    }

    g_wifBestCh5 = 36;
    for (i = 0; i < (int)(sizeof(ch5) / sizeof(ch5[0])); i++)
    {
        int c = ch5[i];
        double score = 0.0;
        for (j = 0; j < g_wifApCount; j++)
        {
            if (!g_wifAps[j].band5GHz) continue;
            int dist = abs(g_wifAps[j].channel - c);
            int span = (g_wifAps[j].widthMHz >= 80) ? 12 : (g_wifAps[j].widthMHz >= 40) ? 6 : 2;
            if (dist <= span)
            {
                double power = (double)(g_wifAps[j].rssi + 100);
                if (power < 5.0) power = 5.0;
                score += power;
            }
        }
        if (score < bestScore5) { bestScore5 = score; g_wifBestCh5 = c; }
    }
}

static DWORD WINAPI NpWifiScanThread(LPVOID param)
{
    HANDLE hClient = NULL;
    DWORD negVer = 0;
    PWLAN_INTERFACE_INFO_LIST pIfList = NULL;
    NpWifiAp localAps[NP_WIFI_MAX_APS];
    int localCount = 0;
    DWORD i;
    int doActiveScan = (int)(intptr_t)param;

    if (WlanOpenHandle(2, NULL, &negVer, &hClient) != ERROR_SUCCESS || !hClient)
    {
        NpEnsureLocks();
        EnterCriticalSection(&g_wifLock);
        snprintf(g_wifStatusText, sizeof(g_wifStatusText),
                 "WLAN AutoConfig service unavailable or no Wi-Fi adapter detected.");
        LeaveCriticalSection(&g_wifLock);
        InterlockedExchange(&g_wifScanning, 0);
        if (g_npWnd && IsWindow(g_npWnd)) PostMessageA(g_npWnd, WM_NP_WIFI_DONE, 0, 0);
        return 0;
    }

    if (WlanEnumInterfaces(hClient, NULL, &pIfList) == ERROR_SUCCESS && pIfList)
    {
        for (i = 0; i < pIfList->dwNumberOfItems; i++)
        {
            GUID *gid = &pIfList->InterfaceInfo[i].InterfaceGuid;
            PWLAN_BSS_LIST pBss = NULL;

            if (doActiveScan)
            {
                WlanScan(hClient, gid, NULL, NULL, NULL);
                Sleep(900);
            }

            if (WlanGetNetworkBssList(hClient, gid, NULL, dot11_BSS_type_any, FALSE, NULL, &pBss) == ERROR_SUCCESS && pBss)
            {
                DWORD b;
                for (b = 0; b < pBss->dwNumberOfItems && localCount < NP_WIFI_MAX_APS; b++)
                {
                    const WLAN_BSS_ENTRY *e = &pBss->wlanBssEntries[b];
                    NpWifiAp *ap = &localAps[localCount];
                    int is5 = 0;
                    int ch = NpWifiFreqToChannel(e->ulChCenterFrequency, &is5);
                    if (ch <= 0) continue;

                    ZeroMemory(ap, sizeof(*ap));
                    if (e->dot11Ssid.uSSIDLength > 0)
                    {
                        DWORD sl = e->dot11Ssid.uSSIDLength;
                        if (sl > 32) sl = 32;
                        memcpy(ap->ssid, e->dot11Ssid.ucSSID, sl);
                        ap->ssid[sl] = '\0';
                    }
                    else
                    {
                        strcpy_s(ap->ssid, sizeof(ap->ssid), "<Hidden SSID>");
                    }

                    memcpy(ap->bssid, e->dot11Bssid, 6);
                    snprintf(ap->bssidText, sizeof(ap->bssidText), "%02X:%02X:%02X:%02X:%02X:%02X",
                             ap->bssid[0], ap->bssid[1], ap->bssid[2],
                             ap->bssid[3], ap->bssid[4], ap->bssid[5]);
                    strncpy_s(ap->vendor, sizeof(ap->vendor), NpLookupOui(ap->bssid), _TRUNCATE);
                    ap->channel = ch;
                    ap->freqMHz = (int)(e->ulChCenterFrequency / 1000UL);
                    ap->band5GHz = is5;
                    ap->rssi = e->lRssi;
                    ap->quality = e->uLinkQuality;
                    ap->phyType = (int)e->dot11BssPhyType;
                    ap->widthMHz = 20;
                    strcpy_s(ap->security, sizeof(ap->security), (e->usCapabilityInformation & 0x0010) ? "Encrypted" : "Open");

                    if (e->ulIeSize > 0 && e->ulIeOffset >= sizeof(WLAN_BSS_ENTRY))
                    {
                        const BYTE *ies = (const BYTE *)e + e->ulIeOffset;
                        NpWifiParseIEs(ies, e->ulIeSize, &ap->widthMHz, ap->security, sizeof(ap->security));
                    }

                    localCount++;
                }
                WlanFreeMemory(pBss);
            }
        }
        WlanFreeMemory(pIfList);
    }

    WlanCloseHandle(hClient, NULL);

    if (localCount > 1)
        qsort(localAps, (size_t)localCount, sizeof(NpWifiAp), NpWifiCmpRssi);

    for (i = 0; i < (DWORD)localCount; i++)
        localAps[i].color = NpWifiColorForIndex((int)i);

    NpEnsureLocks();
    EnterCriticalSection(&g_wifLock);
    memcpy(g_wifAps, localAps, (size_t)localCount * sizeof(NpWifiAp));
    g_wifApCount = localCount;
    NpWifiComputeRecommendations();
    {
        int c24 = 0, c5 = 0;
        for (i = 0; i < (DWORD)localCount; i++)
            if (localAps[i].band5GHz) c5++; else c24++;
        snprintf(g_wifStatusText, sizeof(g_wifStatusText),
                 "Found %d APs (%d on 2.4 GHz, %d on 5 GHz)  |  Best 2.4 GHz: Ch %d  |  Best 5 GHz: Ch %d",
                 localCount, c24, c5, g_wifBestCh24, g_wifBestCh5);
    }
    LeaveCriticalSection(&g_wifLock);

    InterlockedExchange(&g_wifScanning, 0);
    if (g_npWnd && IsWindow(g_npWnd))
        PostMessageA(g_npWnd, WM_NP_WIFI_DONE, 0, 0);
    return 0;
}

static void NpWifiStartScan(int activeScan)
{
    if (InterlockedCompareExchange(&g_wifScanning, 1, 0) != 0)
        return;
    NpEnsureLocks();
    EnterCriticalSection(&g_wifLock);
    snprintf(g_wifStatusText, sizeof(g_wifStatusText), "Scanning nearby Wi-Fi networks...");
    LeaveCriticalSection(&g_wifLock);
    if (g_npWnd) InvalidateRect(g_npWnd, NULL, FALSE);

    g_wifThread = CreateThread(NULL, 0, NpWifiScanThread, (LPVOID)(intptr_t)activeScan, 0, NULL);
    if (!g_wifThread)
        InterlockedExchange(&g_wifScanning, 0);
}

static void NpWifiPopulateList(void)
{
    int i, row = 0;
    if (!g_npWifList || !IsWindow(g_npWifList))
        return;

    SendMessageA(g_npWifList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_npWifList);

    NpEnsureLocks();
    EnterCriticalSection(&g_wifLock);
    for (i = 0; i < g_wifApCount; i++)
    {
        const NpWifiAp *ap = &g_wifAps[i];
        LVITEMA lvi;
        char buf[64];

        ZeroMemory(&lvi, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = row;
        lvi.pszText = (LPSTR)ap->ssid;
        ListView_InsertItem(g_npWifList, &lvi);

        ListView_SetItemText(g_npWifList, row, 1, (LPSTR)ap->bssidText);
        ListView_SetItemText(g_npWifList, row, 2, (LPSTR)ap->vendor);

        snprintf(buf, sizeof(buf), "%d", ap->channel);
        ListView_SetItemText(g_npWifList, row, 3, buf);

        snprintf(buf, sizeof(buf), "%d MHz", ap->widthMHz);
        ListView_SetItemText(g_npWifList, row, 4, buf);

        ListView_SetItemText(g_npWifList, row, 5, (LPSTR)(ap->band5GHz ? "5 GHz" : "2.4 GHz"));

        snprintf(buf, sizeof(buf), "%ld dBm", ap->rssi);
        ListView_SetItemText(g_npWifList, row, 6, buf);

        snprintf(buf, sizeof(buf), "%lu%%", ap->quality);
        ListView_SetItemText(g_npWifList, row, 7, buf);

        snprintf(buf, sizeof(buf), "%s / %s", WifiPhyNome(ap->phyType), ap->security);
        ListView_SetItemText(g_npWifList, row, 8, buf);

        row++;
    }
    LeaveCriticalSection(&g_wifLock);

    SendMessageA(g_npWifList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_npWifList, NULL, FALSE);
}

static LRESULT CALLBACK NpWifiCanvasProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC dc;
        int w, h;
        int padL = 52, padR = 20, padT = 28, padB = 34;
        int plotW, plotH;
        HFONT oldF;
        int dbm;

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        dc = UiBackBufferBegin(&g_wifBB, hdc, w, h);
        if (!dc) dc = hdc;

        /* Background card */
        {
            HBRUSH br = CreateSolidBrush(g_ui.bgWindow);
            FillRect(dc, &rc, br);
            DeleteObject(br);
            UiDrawRoundedRect(dc, rc, 8, g_ui.bgCard, g_ui.border, 1);
        }

        plotW = w - padL - padR;
        plotH = h - padT - padB;
        if (plotW > 60 && plotH > 40)
        {
            HPEN gridPen = CreatePen(PS_DOT, 1, g_ui.border);
            HPEN oldPen = (HPEN)SelectObject(dc, gridPen);
            oldF = (HFONT)SelectObject(dc, g_fontSmall ? g_fontSmall : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, g_ui.textMuted);

            /* Y-axis: -20 dBm (top) to -100 dBm (bottom) */
            for (dbm = -20; dbm >= -100; dbm -= 20)
            {
                int y = padT + (int)((double)(-20 - dbm) / 80.0 * plotH);
                char lbl[16];
                RECT tr;
                MoveToEx(dc, padL, y, NULL);
                LineTo(dc, padL + plotW, y);
                snprintf(lbl, sizeof(lbl), "%d", dbm);
                SetRect(&tr, 4, y - 8, padL - 6, y + 8);
                DrawTextA(dc, lbl, -1, &tr, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
            }

            /* X-axis channels */
            if (!g_wifBand5)
            {
                int ch;
                for (ch = 1; ch <= 14; ch++)
                {
                    int x = padL + (int)((double)(ch - 1) / 13.0 * plotW);
                    char lbl[8];
                    RECT tr;
                    snprintf(lbl, sizeof(lbl), "%d", ch);
                    SetRect(&tr, x - 14, padT + plotH + 6, x + 14, h - 4);
                    SetTextColor(dc, (ch == g_wifBestCh24) ? g_ui.okText : g_ui.textSecondary);
                    DrawTextA(dc, lbl, -1, &tr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                }
            }
            else
            {
                static const int ticks[] = {36, 44, 52, 60, 100, 116, 132, 149, 157, 165};
                size_t ti;
                for (ti = 0; ti < sizeof(ticks) / sizeof(ticks[0]); ti++)
                {
                    int c = ticks[ti];
                    int x = padL + (int)((double)(c - 32) / (170.0 - 32.0) * plotW);
                    char lbl[8];
                    RECT tr;
                    snprintf(lbl, sizeof(lbl), "%d", c);
                    SetRect(&tr, x - 16, padT + plotH + 6, x + 16, h - 4);
                    SetTextColor(dc, (c == g_wifBestCh5) ? g_ui.okText : g_ui.textSecondary);
                    DrawTextA(dc, lbl, -1, &tr, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
                }
            }

            /* Draw AP channel curves */
            NpEnsureLocks();
            EnterCriticalSection(&g_wifLock);
            {
                int i;
                for (i = g_wifApCount - 1; i >= 0; i--)
                {
                    const NpWifiAp *ap = &g_wifAps[i];
                    int cx, halfW, topY, baseY;
                    POINT pts[5];
                    HPEN apPen;

                    if (ap->band5GHz != g_wifBand5)
                        continue;

                    if (!g_wifBand5)
                    {
                        cx = padL + (int)((double)(ap->channel - 1) / 13.0 * plotW);
                        halfW = (int)((double)(ap->widthMHz >= 40 ? 4.0 : 2.0) / 13.0 * plotW);
                    }
                    else
                    {
                        double spanCh = (ap->widthMHz >= 160) ? 16.0 : (ap->widthMHz >= 80) ? 8.0 : (ap->widthMHz >= 40) ? 4.0 : 2.0;
                        cx = padL + (int)((double)(ap->channel - 32) / (170.0 - 32.0) * plotW);
                        halfW = (int)(spanCh / (170.0 - 32.0) * plotW);
                    }
                    if (halfW < 10) halfW = 10;

                    {
                        LONG r = ap->rssi;
                        if (r > -20) r = -20;
                        if (r < -100) r = -100;
                        topY = padT + (int)((double)(-20 - r) / 80.0 * plotH);
                    }
                    baseY = padT + plotH;

                    pts[0].x = cx - halfW;             pts[0].y = baseY;
                    pts[1].x = cx - (halfW * 2) / 3;   pts[1].y = topY;
                    pts[2].x = cx + (halfW * 2) / 3;   pts[2].y = topY;
                    pts[3].x = cx + halfW;             pts[3].y = baseY;
                    pts[4] = pts[0];

                    /* Clamp X inside plot */
                    {
                        int k;
                        for (k = 0; k < 5; k++)
                        {
                            if (pts[k].x < padL) pts[k].x = padL;
                            if (pts[k].x > padL + plotW) pts[k].x = padL + plotW;
                        }
                    }

                    apPen = CreatePen(PS_SOLID, 2, ap->color);
                    SelectObject(dc, apPen);
                    Polyline(dc, pts, 4);
                    DeleteObject(apPen);

                    /* Label strongest APs at peak */
                    if (i < 10)
                    {
                        RECT lr;
                        SetRect(&lr, cx - 70, topY - 16, cx + 70, topY - 1);
                        SetTextColor(dc, ap->color);
                        DrawTextA(dc, ap->ssid, -1, &lr, DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    }
                }
            }
            LeaveCriticalSection(&g_wifLock);

            /* Header legend inside canvas */
            {
                char hdr[128];
                RECT hr;
                SetRect(&hr, padL, 5, w - padR, 24);
                SetTextColor(dc, g_ui.textPrimary);
                snprintf(hdr, sizeof(hdr), "%s Spectrum (dBm vs Channel)   |   Recommended cleanest channel: Ch %d",
                         g_wifBand5 ? "5 GHz" : "2.4 GHz",
                         g_wifBand5 ? g_wifBestCh5 : g_wifBestCh24);
                DrawTextA(dc, hdr, -1, &hr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            }

            SelectObject(dc, oldPen);
            DeleteObject(gridPen);
            SelectObject(dc, oldF);
        }

        if (dc != hdc)
            BitBlt(hdc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* ========================================================================= */
/* PHASE 2 UI HELPERS: DNS PRO, HTTP/TLS WATERFALL CANVAS, SPEED/BLOAT       */
/* ========================================================================= */

typedef struct
{
    int mode; /* 0=dig, 1=prop, 2=doh+leak */
    char domain[128];
    char typeStr[16];
    char serverIp[64];
} NpDnsJob;

static DWORD WINAPI NpDnsWorkerThread(LPVOID param)
{
    NpDnsJob *j = (NpDnsJob *)param;
    char *out = (char *)malloc(32768);
    if (j && out)
    {
        out[0] = '\0';
        if (j->mode == 0)
            NpP2_DnsRunDig(j->domain, j->typeStr, j->serverIp, out, 32768);
        else if (j->mode == 1)
            NpP2_DnsRunPropagation(j->domain, j->typeStr, out, 32768);
        else
            NpP2_DnsRunDohAndLeak(j->domain, j->typeStr, out, 32768);

        snprintf(g_dnsStatusText, sizeof(g_dnsStatusText),
                 "DNS %s complete for %s (%s)",
                 j->mode == 0 ? "dig" : (j->mode == 1 ? "propagation" : "DoH & Leak"),
                 j->domain, j->typeStr);

        if (g_npWnd && IsWindow(g_npWnd))
        {
            if (!PostMessageA(g_npWnd, WM_NP_DNS_DONE, 0, (LPARAM)out))
                free(out);
        }
        else
            free(out);
    }
    else
    {
        free(out);
    }
    free(j);
    InterlockedExchange(&g_dnsRunning, 0);
    return 0;
}

static void NpDnsStart(int mode)
{
    NpDnsJob *j;
    if (InterlockedCompareExchange(&g_dnsRunning, 1, 0) != 0)
        return;
    j = (NpDnsJob *)calloc(1, sizeof(*j));
    if (!j) { InterlockedExchange(&g_dnsRunning, 0); return; }
    j->mode = mode;
    if (g_npDnsDom) GetWindowTextA(g_npDnsDom, j->domain, (int)sizeof(j->domain));
    if (!j->domain[0]) strcpy_s(j->domain, sizeof(j->domain), "cloudflare.com");
    if (g_npDnsType) GetWindowTextA(g_npDnsType, j->typeStr, (int)sizeof(j->typeStr));
    if (!j->typeStr[0]) strcpy_s(j->typeStr, sizeof(j->typeStr), "A");
    if (g_npDnsSrv) GetWindowTextA(g_npDnsSrv, j->serverIp, (int)sizeof(j->serverIp));

    snprintf(g_dnsStatusText, sizeof(g_dnsStatusText), "Running DNS query for %s (%s)...", j->domain, j->typeStr);
    if (g_npWnd) InvalidateRect(g_npWnd, NULL, FALSE);

    g_dnsThread = CreateThread(NULL, 0, NpDnsWorkerThread, j, 0, NULL);
    if (!g_dnsThread)
    {
        free(j);
        InterlockedExchange(&g_dnsRunning, 0);
    }
}

typedef struct
{
    char url[256];
} NpHttpJob;

static DWORD WINAPI NpHttpWorkerThread(LPVOID param)
{
    NpHttpJob *j = (NpHttpJob *)param;
    char *report = (char *)malloc(32768);
    if (j && report)
    {
        NpWaterfallMetrics m;
        NpP2_HttpRunWaterfall(j->url, &m, report, 32768);
        g_httpMetrics = m;
        strncpy_s(g_httpStatusText, sizeof(g_httpStatusText),
                  m.summary[0] ? m.summary : "HTTP/TLS analysis complete.", _TRUNCATE);
        if (g_npWnd && IsWindow(g_npWnd))
        {
            if (!PostMessageA(g_npWnd, WM_NP_HTTP_DONE, 0, (LPARAM)report))
                free(report);
        }
        else
            free(report);
    }
    else
    {
        free(report);
    }
    free(j);
    InterlockedExchange(&g_httpRunning, 0);
    return 0;
}

static void NpHttpStart(void)
{
    NpHttpJob *j;
    if (InterlockedCompareExchange(&g_httpRunning, 1, 0) != 0)
        return;
    j = (NpHttpJob *)calloc(1, sizeof(*j));
    if (!j) { InterlockedExchange(&g_httpRunning, 0); return; }
    if (g_npHttpUrl) GetWindowTextA(g_npHttpUrl, j->url, (int)sizeof(j->url));
    if (!j->url[0]) strcpy_s(j->url, sizeof(j->url), "https://cloudflare.com/");

    snprintf(g_httpStatusText, sizeof(g_httpStatusText), "Analyzing %.140s (DNS -> TCP -> TLS -> TTFB -> Download)...", j->url);
    if (g_npWnd) InvalidateRect(g_npWnd, NULL, FALSE);

    g_httpThread = CreateThread(NULL, 0, NpHttpWorkerThread, j, 0, NULL);
    if (!g_httpThread)
    {
        free(j);
        InterlockedExchange(&g_httpRunning, 0);
    }
}

static LRESULT CALLBACK NpWaterfallCanvasProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        HDC dc;
        int w, h;
        HFONT oldF;

        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        dc = UiBackBufferBegin(&g_wfBB, hdc, w, h);
        if (!dc) dc = hdc;

        {
            HBRUSH br = CreateSolidBrush(g_ui.bgWindow);
            FillRect(dc, &rc, br);
            DeleteObject(br);
            UiDrawRoundedRect(dc, rc, 8, g_ui.bgCard, g_ui.border, 1);
        }

        oldF = (HFONT)SelectObject(dc, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);

        if (!g_httpMetrics.valid)
        {
            SetTextColor(dc, g_ui.textMuted);
            DrawTextA(dc, "HTTP/TLS Timing Waterfall will appear here after clicking Analyze.", -1, &rc,
                      DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }
        else
        {
            const struct { const char *name; double ms; COLORREF col; } phases[5] = {
                {"DNS Lookup",    g_httpMetrics.dnsMs,      RGB(56, 189, 248)},
                {"TCP Connect",   g_httpMetrics.tcpMs,      RGB(251, 146, 60)},
                {"TLS Handshake", g_httpMetrics.tlsMs,      RGB(167, 139, 250)},
                {"TTFB (Server)", g_httpMetrics.ttfbMs,     RGB(52, 211, 153)},
                {"Download",      g_httpMetrics.downloadMs, RGB(45, 212, 191)}
            };
            double total = g_httpMetrics.totalMs > 0.1 ? g_httpMetrics.totalMs : 1.0;
            double accum = 0.0;
            int padL = 128, padR = 92, padT = 16;
            int barAreaW = w - padL - padR;
            int rowH = (h - padT - 14) / 5;
            int i;

            if (rowH < 20) rowH = 20;
            if (barAreaW < 60) barAreaW = 60;

            for (i = 0; i < 5; i++)
            {
                int y = padT + i * rowH;
                int x0 = padL + (int)((accum / total) * barAreaW);
                int bw = (int)((phases[i].ms / total) * barAreaW);
                RECT lr, brRc, vr;
                char vtxt[32];

                if (phases[i].ms > 0.01 && bw < 4) bw = 4;
                if (x0 + bw > padL + barAreaW) bw = padL + barAreaW - x0;
                if (bw < 0) bw = 0;

                SetRect(&lr, 14, y, padL - 8, y + rowH - 4);
                SetTextColor(dc, g_ui.textSecondary);
                DrawTextA(dc, phases[i].name, -1, &lr, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);

                /* Track background */
                SetRect(&brRc, padL, y + 4, padL + barAreaW, y + rowH - 8);
                UiDrawRoundedRect(dc, brRc, 4, g_ui.bgWindow, g_ui.border, 1);

                /* Active phase bar */
                if (bw > 0)
                {
                    RECT activeRc;
                    SetRect(&activeRc, x0, y + 4, x0 + bw, y + rowH - 8);
                    UiDrawRoundedRect(dc, activeRc, 4, phases[i].col, phases[i].col, 1);
                }

                snprintf(vtxt, sizeof(vtxt), "%.1f ms", phases[i].ms);
                SetRect(&vr, padL + barAreaW + 8, y, w - 10, y + rowH - 4);
                SetTextColor(dc, g_ui.textPrimary);
                DrawTextA(dc, vtxt, -1, &vr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

                accum += phases[i].ms;
            }
        }

        SelectObject(dc, oldF);
        if (dc != hdc)
            BitBlt(hdc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

typedef struct
{
    int mode; /* 0=bufferbloat, 1=iperf server, 2=iperf client */
    char host[128];
    int port;
} NpSpdJob;

static void NpSpdPostLine(const char *line, void *ctx)
{
    HWND w = (HWND)ctx;
    char *copy;
    size_t len;
    if (!w || !IsWindow(w) || !line) return;
    len = strlen(line);
    copy = (char *)malloc(len + 4);
    if (!copy) return;
    memcpy(copy, line, len);
    copy[len] = '\r';
    copy[len + 1] = '\n';
    copy[len + 2] = '\0';
    if (!PostMessageA(w, WM_NP_SPD_LINE, 0, (LPARAM)copy))
        free(copy);
}

static DWORD WINAPI NpSpdWorkerThread(LPVOID param)
{
    NpSpdJob *j = (NpSpdJob *)param;
    if (j)
    {
        if (j->mode == 0)
        {
            char grade[16] = "", sum[200] = "";
            NpP2_RunBufferbloat(j->host, &g_spdCancel, NpSpdPostLine, g_npWnd,
                                grade, sizeof(grade), sum, sizeof(sum));
            if (sum[0])
                strncpy_s(g_spdStatusText, sizeof(g_spdStatusText), sum, _TRUNCATE);
        }
        else if (j->mode == 1)
        {
            snprintf(g_spdStatusText, sizeof(g_spdStatusText),
                     "Mini-iPerf TCP Server listening on port %d...", j->port);
            if (g_npWnd && IsWindow(g_npWnd)) InvalidateRect(g_npWnd, NULL, FALSE);
            NpP2_RunIperfServer(j->port, &g_spdCancel, NpSpdPostLine, g_npWnd);
            snprintf(g_spdStatusText, sizeof(g_spdStatusText), "Mini-iPerf TCP Server stopped.");
        }
        else
        {
            snprintf(g_spdStatusText, sizeof(g_spdStatusText),
                     "Mini-iPerf Client benchmarking %s:%d...", j->host, j->port);
            if (g_npWnd && IsWindow(g_npWnd)) InvalidateRect(g_npWnd, NULL, FALSE);
            NpP2_RunIperfClient(j->host, j->port, 5, &g_spdCancel, NpSpdPostLine, g_npWnd);
            snprintf(g_spdStatusText, sizeof(g_spdStatusText), "Mini-iPerf Client test complete.");
        }
    }
    free(j);
    InterlockedExchange(&g_spdRunning, 0);
    if (g_npWnd && IsWindow(g_npWnd))
        PostMessageA(g_npWnd, WM_NP_SPD_DONE, 0, 0);
    return 0;
}

static void NpSpdStop(void)
{
    if (g_spdThread)
    {
        InterlockedExchange(&g_spdCancel, 1);
        WaitForSingleObject(g_spdThread, 3000);
        CloseHandle(g_spdThread);
        g_spdThread = NULL;
    }
    InterlockedExchange(&g_spdRunning, 0);
}

static void NpSpdStart(int mode)
{
    NpSpdJob *j;
    char portBuf[16] = "5201";
    if (InterlockedCompareExchange(&g_spdRunning, 1, 0) != 0)
        return;

    if (g_npSpdOut) SetWindowTextA(g_npSpdOut, "");
    j = (NpSpdJob *)calloc(1, sizeof(*j));
    if (!j) { InterlockedExchange(&g_spdRunning, 0); return; }
    j->mode = mode;
    if (g_npSpdHost) GetWindowTextA(g_npSpdHost, j->host, (int)sizeof(j->host));
    if (!j->host[0]) strcpy_s(j->host, sizeof(j->host), mode == 0 ? "1.1.1.1" : "127.0.0.1");
    if (g_npSpdPort) GetWindowTextA(g_npSpdPort, portBuf, (int)sizeof(portBuf));
    j->port = atoi(portBuf);
    if (j->port <= 0 || j->port > 65535) j->port = 5201;

    InterlockedExchange(&g_spdCancel, 0);
    snprintf(g_spdStatusText, sizeof(g_spdStatusText),
             mode == 0 ? "Running Bufferbloat Test (unloaded vs. loaded latency)..." :
             mode == 1 ? "Starting Mini-iPerf TCP Server..." :
                         "Running Mini-iPerf TCP Client...");
    if (g_npWnd) InvalidateRect(g_npWnd, NULL, FALSE);

    g_spdThread = CreateThread(NULL, 0, NpSpdWorkerThread, j, 0, NULL);
    if (!g_spdThread)
    {
        free(j);
        InterlockedExchange(&g_spdRunning, 0);
    }
}

/* ========================================================================= */
/* PHASE 3 UI HELPERS: ARP GUARD, RECON & AUDIT, VLSM / IPv6                 */
/* ========================================================================= */

static void NpArpPostLine(const char *line, int isAlert, void *ctx)
{
    HWND w = (HWND)ctx;
    char *copy;
    size_t len;
    if (!w || !IsWindow(w) || !line) return;
    if (isAlert)
    {
        g_arpAlertActive = 1;
        strncpy_s(g_arpStatusText, sizeof(g_arpStatusText), line, _TRUNCATE);
    }
    len = strlen(line);
    copy = (char *)malloc(len + 4);
    if (!copy) return;
    memcpy(copy, line, len);
    copy[len] = '\r';
    copy[len + 1] = '\n';
    copy[len + 2] = '\0';
    if (!PostMessageA(w, WM_NP_ARP_LINE, (WPARAM)isAlert, (LPARAM)copy))
        free(copy);
}

static DWORD WINAPI NpArpWorkerThread(LPVOID param)
{
    (void)param;
    NpP3_ArpGuardLoop(&g_arpCancel, NpArpPostLine, g_npWnd);
    InterlockedExchange(&g_arpRunning, 0);
    if (g_npWnd && IsWindow(g_npWnd))
        PostMessageA(g_npWnd, WM_NP_ARP_DONE, 0, 0);
    return 0;
}

static void NpArpStop(void)
{
    if (g_arpThread)
    {
        InterlockedExchange(&g_arpCancel, 1);
        WaitForSingleObject(g_arpThread, 3000);
        CloseHandle(g_arpThread);
        g_arpThread = NULL;
    }
    InterlockedExchange(&g_arpRunning, 0);
}

static void NpArpToggle(void)
{
    if (InterlockedCompareExchange(&g_arpRunning, 0, 0) || g_arpThread)
    {
        NpArpStop();
        if (g_npArpArm) SetWindowTextA(g_npArpArm, "Arm ARP Guard");
        snprintf(g_arpStatusText, sizeof(g_arpStatusText), "ARP Guard disarmed.");
        if (g_npWnd) InvalidateRect(g_npWnd, NULL, FALSE);
        return;
    }
    g_arpAlertActive = 0;
    InterlockedExchange(&g_arpCancel, 0);
    InterlockedExchange(&g_arpRunning, 1);
    snprintf(g_arpStatusText, sizeof(g_arpStatusText),
             "ARP GUARD ARMED — monitoring Gateway MAC & LAN ARP cache every 2s...");
    g_arpThread = CreateThread(NULL, 0, NpArpWorkerThread, NULL, 0, NULL);
    if (!g_arpThread)
    {
        InterlockedExchange(&g_arpRunning, 0);
        return;
    }
    if (g_npArpArm) SetWindowTextA(g_npArpArm, "Disarm Guard");
    if (g_npWnd) InvalidateRect(g_npWnd, NULL, FALSE);
}

typedef struct
{
    int mode; /* 0=rdap, 1=banner, 2=listeners */
    char arg[256];
} NpRecJob;

static DWORD WINAPI NpRecWorkerThread(LPVOID param)
{
    NpRecJob *j = (NpRecJob *)param;
    char *out = (char *)malloc(32768);
    if (j && out)
    {
        out[0] = '\0';
        if (j->mode == 0)
        {
            NpP3_RdapLookup(j->arg, out, 32768);
            snprintf(g_recStatusText, sizeof(g_recStatusText), "RDAP / WHOIS lookup complete for %.120s", j->arg);
        }
        else if (j->mode == 1)
        {
            NpP3_BannerGrab(j->arg, out, 32768);
            snprintf(g_recStatusText, sizeof(g_recStatusText), "TCP Banner Grab complete for %.120s", j->arg);
        }
        else
        {
            NpP3_AuditListeners(out, 32768);
            snprintf(g_recStatusText, sizeof(g_recStatusText), "Local TCPv4 listening ports audit complete.");
        }
        if (g_npWnd && IsWindow(g_npWnd))
        {
            if (!PostMessageA(g_npWnd, WM_NP_REC_DONE, 0, (LPARAM)out))
                free(out);
        }
        else
            free(out);
    }
    else
        free(out);
    free(j);
    InterlockedExchange(&g_recRunning, 0);
    return 0;
}

static void NpRecStart(int mode)
{
    NpRecJob *j;
    if (InterlockedCompareExchange(&g_recRunning, 1, 0) != 0)
        return;
    j = (NpRecJob *)calloc(1, sizeof(*j));
    if (!j) { InterlockedExchange(&g_recRunning, 0); return; }
    j->mode = mode;
    if (g_npRecInput) GetWindowTextA(g_npRecInput, j->arg, (int)sizeof(j->arg));
    if (!j->arg[0] && mode != 2) strcpy_s(j->arg, sizeof(j->arg), "1.1.1.1");

    snprintf(g_recStatusText, sizeof(g_recStatusText),
             mode == 0 ? "Querying RDAP / WHOIS..." :
             mode == 1 ? "Probing TCP ports & grabbing service banners..." :
                         "Auditing local TCPv4 listening sockets...");
    if (g_npWnd) InvalidateRect(g_npWnd, NULL, FALSE);

    g_recThread = CreateThread(NULL, 0, NpRecWorkerThread, j, 0, NULL);
    if (!g_recThread)
    {
        free(j);
        InterlockedExchange(&g_recRunning, 0);
    }
}

/* ========================================================================= */
/* WINDOW LAYOUT & MODE SWITCHING                                            */
/* ========================================================================= */

static void NpLayout(HWND hwnd)
{
    RECT rc;
    int cw, ch, yBar = 104, yMain = 140;
    GetClientRect(hwnd, &rc);
    cw = rc.right - rc.left;
    ch = rc.bottom - rc.top;
    if (cw < 400 || ch < 300) return;

    /* Top tab pills (9 tabs distributed evenly) */
    {
        int i, x = 16;
        int gap = 5;
        int tabW = (cw - 32 - gap * (NP_TAB_COUNT - 1)) / NP_TAB_COUNT;
        if (tabW < 76) tabW = 76;
        for (i = 0; i < NP_TAB_COUNT; i++)
        {
            if (g_npTabBtn[i])
                MoveWindow(g_npTabBtn[i], x, 12, tabW, 30, TRUE);
            x += tabW + gap;
        }
    }

    /* Tab 0: MTR */
    if (g_npMtrTarget) MoveWindow(g_npMtrTarget, 16, yBar, 210, 26, TRUE);
    if (g_npMtrStart)  MoveWindow(g_npMtrStart, 234, yBar, 100, 26, TRUE);
    if (g_npMtrReset)  MoveWindow(g_npMtrReset, 342, yBar, 92, 26, TRUE);
    if (g_npMtrCsv)    MoveWindow(g_npMtrCsv, 442, yBar, 98, 26, TRUE);
    if (g_npMtrRdns)   MoveWindow(g_npMtrRdns, 552, yBar + 2, 145, 22, TRUE);
    if (g_npMtrList)   MoveWindow(g_npMtrList, 16, yMain, cw - 32, ch - yMain - 14, TRUE);

    /* Tab 1: Sniffer */
    if (g_npSnfIface)  MoveWindow(g_npSnfIface, 16, yBar, 240, 220, TRUE);
    if (g_npSnfFilter) MoveWindow(g_npSnfFilter, 264, yBar, cw - 264 - 326 > 120 ? cw - 264 - 326 : 120, 26, TRUE);
    if (g_npSnfStart)  MoveWindow(g_npSnfStart, cw - 318, yBar, 110, 26, TRUE);
    if (g_npSnfClear)  MoveWindow(g_npSnfClear, cw - 200, yBar, 76, 26, TRUE);
    if (g_npSnfPcap)   MoveWindow(g_npSnfPcap, cw - 116, yBar, 100, 26, TRUE);
    {
        int availH = ch - yMain - 14;
        int listH = (availH * 60) / 100;
        int detH = availH - listH - 8;
        if (listH < 80) listH = 80;
        if (detH < 70) detH = 70;
        if (g_npSnfList)   MoveWindow(g_npSnfList, 16, yMain, cw - 32, listH, TRUE);
        if (g_npSnfDetail) MoveWindow(g_npSnfDetail, 16, yMain + listH + 8, cw - 32, detH, TRUE);
    }

    /* Tab 2: Wi-Fi */
    if (g_npWif24)   MoveWindow(g_npWif24, 16, yBar, 96, 26, TRUE);
    if (g_npWif5)    MoveWindow(g_npWif5, 118, yBar, 96, 26, TRUE);
    if (g_npWifScan) MoveWindow(g_npWifScan, 226, yBar, 110, 26, TRUE);
    if (g_npWifAuto) MoveWindow(g_npWifAuto, 348, yBar + 2, 160, 22, TRUE);
    {
        int availH = ch - yMain - 14;
        int canvasH = (availH * 50) / 100;
        int listH = availH - canvasH - 8;
        if (canvasH < 120) canvasH = 120;
        if (listH < 90) listH = 90;
        if (g_npWifCanvas) MoveWindow(g_npWifCanvas, 16, yMain, cw - 32, canvasH, TRUE);
        if (g_npWifList)   MoveWindow(g_npWifList, 16, yMain + canvasH + 8, cw - 32, listH, TRUE);
    }

    /* Tab 3: DNS Pro */
    if (g_npDnsDom)  MoveWindow(g_npDnsDom, 16, yBar, 210, 26, TRUE);
    if (g_npDnsType) MoveWindow(g_npDnsType, 232, yBar, 82, 220, TRUE);
    if (g_npDnsSrv)  MoveWindow(g_npDnsSrv, 320, yBar, 140, 26, TRUE);
    if (g_npDnsDig)  MoveWindow(g_npDnsDig, 468, yBar, 96, 26, TRUE);
    if (g_npDnsProp) MoveWindow(g_npDnsProp, 570, yBar, 118, 26, TRUE);
    if (g_npDnsDoh)  MoveWindow(g_npDnsDoh, 694, yBar, 118, 26, TRUE);
    if (g_npDnsOut)  MoveWindow(g_npDnsOut, 16, yMain, cw - 32, ch - yMain - 14, TRUE);

    /* Tab 4: HTTP/TLS Waterfall */
    if (g_npHttpUrl) MoveWindow(g_npHttpUrl, 16, yBar, cw - 32 - 118 > 160 ? cw - 32 - 118 : 160, 26, TRUE);
    if (g_npHttpGo)  MoveWindow(g_npHttpGo, cw - 126, yBar, 110, 26, TRUE);
    {
        int availH = ch - yMain - 14;
        int wfH = 165;
        int outH = availH - wfH - 8;
        if (outH < 100) outH = 100;
        if (g_npHttpCanvas) MoveWindow(g_npHttpCanvas, 16, yMain, cw - 32, wfH, TRUE);
        if (g_npHttpOut)    MoveWindow(g_npHttpOut, 16, yMain + wfH + 8, cw - 32, outH, TRUE);
    }

    /* Tab 5: Speed & Bufferbloat */
    if (g_npSpdHost)  MoveWindow(g_npSpdHost, 16, yBar, 180, 26, TRUE);
    if (g_npSpdPort)  MoveWindow(g_npSpdPort, 202, yBar, 66, 26, TRUE);
    if (g_npSpdBloat) MoveWindow(g_npSpdBloat, 276, yBar, 134, 26, TRUE);
    if (g_npSpdSrv)   MoveWindow(g_npSpdSrv, 416, yBar, 118, 26, TRUE);
    if (g_npSpdCli)   MoveWindow(g_npSpdCli, 540, yBar, 118, 26, TRUE);
    if (g_npSpdStop)  MoveWindow(g_npSpdStop, 664, yBar, 76, 26, TRUE);
    if (g_npSpdOut)   MoveWindow(g_npSpdOut, 16, yMain, cw - 32, ch - yMain - 14, TRUE);

    /* Tab 6: ARP Guard */
    if (g_npArpArm)   MoveWindow(g_npArpArm, 16, yBar, 134, 26, TRUE);
    if (g_npArpSnap)  MoveWindow(g_npArpSnap, 158, yBar, 128, 26, TRUE);
    if (g_npArpClear) MoveWindow(g_npArpClear, 294, yBar, 88, 26, TRUE);
    if (g_npArpOut)   MoveWindow(g_npArpOut, 16, yMain, cw - 32, ch - yMain - 14, TRUE);

    /* Tab 7: Recon & Audit */
    if (g_npRecInput)  MoveWindow(g_npRecInput, 16, yBar, cw - 32 - 392 > 140 ? cw - 32 - 392 : 140, 26, TRUE);
    if (g_npRecRdap)   MoveWindow(g_npRecRdap, cw - 396, yBar, 122, 26, TRUE);
    if (g_npRecBanner) MoveWindow(g_npRecBanner, cw - 268, yBar, 122, 26, TRUE);
    if (g_npRecListen) MoveWindow(g_npRecListen, cw - 140, yBar, 124, 26, TRUE);
    if (g_npRecOut)    MoveWindow(g_npRecOut, 16, yMain, cw - 32, ch - yMain - 14, TRUE);

    /* Tab 8: VLSM & IPv6 */
    if (g_npVlsBase)  MoveWindow(g_npVlsBase, 16, yBar, 210, 26, TRUE);
    if (g_npVlsSpec)  MoveWindow(g_npVlsSpec, 232, yBar, cw - 232 - 270 > 120 ? cw - 232 - 270 : 120, 26, TRUE);
    if (g_npVlsCalc4) MoveWindow(g_npVlsCalc4, cw - 262, yBar, 120, 26, TRUE);
    if (g_npVlsCalc6) MoveWindow(g_npVlsCalc6, cw - 136, yBar, 120, 26, TRUE);
    if (g_npVlsOut)   MoveWindow(g_npVlsOut, 16, yMain, cw - 32, ch - yMain - 14, TRUE);
}

static void NpUpdateVisibility(void)
{
    int m0 = (g_npTab == 0) ? SW_SHOW : SW_HIDE;
    int m1 = (g_npTab == 1) ? SW_SHOW : SW_HIDE;
    int m2 = (g_npTab == 2) ? SW_SHOW : SW_HIDE;
    int m3 = (g_npTab == 3) ? SW_SHOW : SW_HIDE;
    int m4 = (g_npTab == 4) ? SW_SHOW : SW_HIDE;
    int m5 = (g_npTab == 5) ? SW_SHOW : SW_HIDE;
    int m6 = (g_npTab == 6) ? SW_SHOW : SW_HIDE;
    int m7 = (g_npTab == 7) ? SW_SHOW : SW_HIDE;
    int m8 = (g_npTab == 8) ? SW_SHOW : SW_HIDE;

    if (g_npMtrTarget) ShowWindow(g_npMtrTarget, m0);
    if (g_npMtrStart)  ShowWindow(g_npMtrStart, m0);
    if (g_npMtrReset)  ShowWindow(g_npMtrReset, m0);
    if (g_npMtrCsv)    ShowWindow(g_npMtrCsv, m0);
    if (g_npMtrRdns)   ShowWindow(g_npMtrRdns, m0);
    if (g_npMtrList)   ShowWindow(g_npMtrList, m0);

    if (g_npSnfIface)  ShowWindow(g_npSnfIface, m1);
    if (g_npSnfFilter) ShowWindow(g_npSnfFilter, m1);
    if (g_npSnfStart)  ShowWindow(g_npSnfStart, m1);
    if (g_npSnfClear)  ShowWindow(g_npSnfClear, m1);
    if (g_npSnfPcap)   ShowWindow(g_npSnfPcap, m1);
    if (g_npSnfList)   ShowWindow(g_npSnfList, m1);
    if (g_npSnfDetail) ShowWindow(g_npSnfDetail, m1);

    if (g_npWif24)     ShowWindow(g_npWif24, m2);
    if (g_npWif5)      ShowWindow(g_npWif5, m2);
    if (g_npWifScan)   ShowWindow(g_npWifScan, m2);
    if (g_npWifAuto)   ShowWindow(g_npWifAuto, m2);
    if (g_npWifCanvas) ShowWindow(g_npWifCanvas, m2);
    if (g_npWifList)   ShowWindow(g_npWifList, m2);

    if (g_npDnsDom)    ShowWindow(g_npDnsDom, m3);
    if (g_npDnsType)   ShowWindow(g_npDnsType, m3);
    if (g_npDnsSrv)    ShowWindow(g_npDnsSrv, m3);
    if (g_npDnsDig)    ShowWindow(g_npDnsDig, m3);
    if (g_npDnsProp)   ShowWindow(g_npDnsProp, m3);
    if (g_npDnsDoh)    ShowWindow(g_npDnsDoh, m3);
    if (g_npDnsOut)    ShowWindow(g_npDnsOut, m3);

    if (g_npHttpUrl)    ShowWindow(g_npHttpUrl, m4);
    if (g_npHttpGo)     ShowWindow(g_npHttpGo, m4);
    if (g_npHttpCanvas) ShowWindow(g_npHttpCanvas, m4);
    if (g_npHttpOut)    ShowWindow(g_npHttpOut, m4);

    if (g_npSpdHost)   ShowWindow(g_npSpdHost, m5);
    if (g_npSpdPort)   ShowWindow(g_npSpdPort, m5);
    if (g_npSpdBloat)  ShowWindow(g_npSpdBloat, m5);
    if (g_npSpdSrv)    ShowWindow(g_npSpdSrv, m5);
    if (g_npSpdCli)    ShowWindow(g_npSpdCli, m5);
    if (g_npSpdStop)   ShowWindow(g_npSpdStop, m5);
    if (g_npSpdOut)    ShowWindow(g_npSpdOut, m5);

    if (g_npArpArm)    ShowWindow(g_npArpArm, m6);
    if (g_npArpSnap)   ShowWindow(g_npArpSnap, m6);
    if (g_npArpClear)  ShowWindow(g_npArpClear, m6);
    if (g_npArpOut)    ShowWindow(g_npArpOut, m6);

    if (g_npRecInput)  ShowWindow(g_npRecInput, m7);
    if (g_npRecRdap)   ShowWindow(g_npRecRdap, m7);
    if (g_npRecBanner) ShowWindow(g_npRecBanner, m7);
    if (g_npRecListen) ShowWindow(g_npRecListen, m7);
    if (g_npRecOut)    ShowWindow(g_npRecOut, m7);

    if (g_npVlsBase)   ShowWindow(g_npVlsBase, m8);
    if (g_npVlsSpec)   ShowWindow(g_npVlsSpec, m8);
    if (g_npVlsCalc4)  ShowWindow(g_npVlsCalc4, m8);
    if (g_npVlsCalc6)  ShowWindow(g_npVlsCalc6, m8);
    if (g_npVlsOut)    ShowWindow(g_npVlsOut, m8);

    if (g_npWnd)
        InvalidateRect(g_npWnd, NULL, TRUE);
}

/* ========================================================================= */
/* MAIN WINDOW PROCEDURE                                                     */
/* ========================================================================= */

static LRESULT CALLBACK NetProWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandleA(NULL);
        HFONT fUi = g_fontBody ? g_fontBody : (hFontUI ? hFontUI : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
        HFONT fMono = hFontMonitor ? hFontMonitor : (HFONT)GetStockObject(ANSI_FIXED_FONT);
        static const char *tabNames[NP_TAB_COUNT] = {
            "MTR", "Sniffer", "Wi-Fi",
            "DNS Pro", "HTTP/TLS", "Speed",
            "ARP Guard", "Recon", "VLSM/IPv6"
        };
        int i;

        for (i = 0; i < NP_TAB_COUNT; i++)
        {
            g_npTabBtn[i] = CreateWindowExA(0, "BUTTON", tabNames[i],
                                            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)(IDC_NP_TAB_MTR + i), hi, NULL);
            SendMessageA(g_npTabBtn[i], WM_SETFONT, (WPARAM)fUi, TRUE);
            UiEnableHoverButton(g_npTabBtn[i]);
        }

        /* --- Tab 0: MTR --- */
        g_npMtrTarget = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", g_mtrTargetStr,
                                        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_MTR_TARGET, hi, NULL);
        g_npMtrStart = CreateWindowExA(0, "BUTTON", "Start MTR", WS_CHILD | BS_OWNERDRAW,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_MTR_START, hi, NULL);
        g_npMtrReset = CreateWindowExA(0, "BUTTON", "Reset", WS_CHILD | BS_OWNERDRAW,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_MTR_RESET, hi, NULL);
        g_npMtrCsv = CreateWindowExA(0, "BUTTON", "Export CSV", WS_CHILD | BS_OWNERDRAW,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_MTR_CSV, hi, NULL);
        g_npMtrRdns = CreateWindowExA(0, "BUTTON", "Resolve Hostnames", WS_CHILD | BS_AUTOCHECKBOX,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_MTR_RDNS, hi, NULL);
        g_npMtrList = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
                                      WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_MTR_LIST, hi, NULL);
        ListView_SetExtendedListViewStyle(g_npMtrList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        UiApplyListViewTheme(g_npMtrList);
        Button_SetCheck(g_npMtrRdns, BST_CHECKED);

        NpAddCol(g_npMtrList, 0, "Hop", 44, LVCFMT_RIGHT);
        NpAddCol(g_npMtrList, 1, "IP Address", 122, LVCFMT_LEFT);
        NpAddCol(g_npMtrList, 2, "Hostname", 215, LVCFMT_LEFT);
        NpAddCol(g_npMtrList, 3, "Loss %", 64, LVCFMT_RIGHT);
        NpAddCol(g_npMtrList, 4, "Sent", 52, LVCFMT_RIGHT);
        NpAddCol(g_npMtrList, 5, "Last ms", 66, LVCFMT_RIGHT);
        NpAddCol(g_npMtrList, 6, "Avg ms", 66, LVCFMT_RIGHT);
        NpAddCol(g_npMtrList, 7, "Best ms", 66, LVCFMT_RIGHT);
        NpAddCol(g_npMtrList, 8, "Worst ms", 70, LVCFMT_RIGHT);
        NpAddCol(g_npMtrList, 9, "Jitter", 64, LVCFMT_RIGHT);
        NpAddCol(g_npMtrList, 10, "Route / Notes", 118, LVCFMT_LEFT);

        SendMessageA(g_npMtrTarget, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npMtrStart, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npMtrReset, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npMtrCsv, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npMtrRdns, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npMtrList, WM_SETFONT, (WPARAM)fUi, TRUE);
        UiEnableHoverButton(g_npMtrStart);
        UiEnableHoverButton(g_npMtrReset);
        UiEnableHoverButton(g_npMtrCsv);

        /* --- Tab 1: Packet Sniffer --- */
        g_npSnfIface = CreateWindowExA(0, "COMBOBOX", "",
                                       WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SNF_IFACE, hi, NULL);
        g_npSnfFilter = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SNF_FILTER, hi, NULL);
        SendMessageA(g_npSnfFilter, EM_SETCUEBANNER, TRUE,
                     (LPARAM)L"Filter: tcp, udp, icmp, syn, rst, dns, port:443, ip:1.1.1.1");
        g_npSnfStart = CreateWindowExA(0, "BUTTON", "Start Capture", WS_CHILD | BS_OWNERDRAW,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SNF_START, hi, NULL);
        g_npSnfClear = CreateWindowExA(0, "BUTTON", "Clear", WS_CHILD | BS_OWNERDRAW,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SNF_CLEAR, hi, NULL);
        g_npSnfPcap = CreateWindowExA(0, "BUTTON", "Export .pcap", WS_CHILD | BS_OWNERDRAW,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SNF_PCAP, hi, NULL);
        g_npSnfList = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
                                      WS_CHILD | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SNF_LIST, hi, NULL);
        ListView_SetExtendedListViewStyle(g_npSnfList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        UiApplyListViewTheme(g_npSnfList);
        g_npSnfDetail = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
                                        "Select a captured packet to inspect decoded headers & Hex/ASCII payload.\r\n"
                                        "Tip: Export .pcap to open captured traffic directly in Wireshark.",
                                        WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY,
                                        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SNF_DETAIL, hi, NULL);

        NpAddCol(g_npSnfList, 0, "#", 56, LVCFMT_RIGHT);
        NpAddCol(g_npSnfList, 1, "Time", 86, LVCFMT_LEFT);
        NpAddCol(g_npSnfList, 2, "Proto", 58, LVCFMT_LEFT);
        NpAddCol(g_npSnfList, 3, "Source", 168, LVCFMT_LEFT);
        NpAddCol(g_npSnfList, 4, "Destination", 168, LVCFMT_LEFT);
        NpAddCol(g_npSnfList, 5, "Len", 56, LVCFMT_RIGHT);
        NpAddCol(g_npSnfList, 6, "Flags / Protocol Info", 340, LVCFMT_LEFT);

        SendMessageA(g_npSnfIface, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSnfFilter, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSnfStart, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSnfClear, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSnfPcap, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSnfList, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSnfDetail, WM_SETFONT, (WPARAM)fMono, TRUE);
        UiEnableHoverButton(g_npSnfStart);
        UiEnableHoverButton(g_npSnfClear);
        UiEnableHoverButton(g_npSnfPcap);
        NpSnfEnumInterfaces();

        /* --- Tab 2: Wi-Fi Spectrum --- */
        g_npWif24 = CreateWindowExA(0, "BUTTON", "2.4 GHz", WS_CHILD | BS_OWNERDRAW,
                                    0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_WIF_24, hi, NULL);
        g_npWif5 = CreateWindowExA(0, "BUTTON", "5 GHz", WS_CHILD | BS_OWNERDRAW,
                                   0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_WIF_5, hi, NULL);
        g_npWifScan = CreateWindowExA(0, "BUTTON", "Scan Wi-Fi", WS_CHILD | BS_OWNERDRAW,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_WIF_SCAN, hi, NULL);
        g_npWifAuto = CreateWindowExA(0, "BUTTON", "Auto-Refresh (5s)", WS_CHILD | BS_AUTOCHECKBOX,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_WIF_AUTO, hi, NULL);
        g_npWifCanvas = CreateWindowExA(0, NP_WIFI_CANVAS_CLS, "", WS_CHILD,
                                        0, 0, 10, 10, hwnd, NULL, hi, NULL);
        g_npWifList = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
                                      WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_WIF_LIST, hi, NULL);
        ListView_SetExtendedListViewStyle(g_npWifList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        UiApplyListViewTheme(g_npWifList);

        NpAddCol(g_npWifList, 0, "SSID", 185, LVCFMT_LEFT);
        NpAddCol(g_npWifList, 1, "BSSID (MAC)", 135, LVCFMT_LEFT);
        NpAddCol(g_npWifList, 2, "Vendor", 115, LVCFMT_LEFT);
        NpAddCol(g_npWifList, 3, "Ch", 44, LVCFMT_RIGHT);
        NpAddCol(g_npWifList, 4, "Width", 68, LVCFMT_RIGHT);
        NpAddCol(g_npWifList, 5, "Band", 64, LVCFMT_LEFT);
        NpAddCol(g_npWifList, 6, "RSSI", 76, LVCFMT_RIGHT);
        NpAddCol(g_npWifList, 7, "Signal", 60, LVCFMT_RIGHT);
        NpAddCol(g_npWifList, 8, "PHY / Security", 165, LVCFMT_LEFT);

        SendMessageA(g_npWif24, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npWif5, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npWifScan, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npWifAuto, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npWifList, WM_SETFONT, (WPARAM)fUi, TRUE);
        UiEnableHoverButton(g_npWif24);
        UiEnableHoverButton(g_npWif5);
        UiEnableHoverButton(g_npWifScan);

        /* --- Tab 3: DNS Pro (dig / Propagation / DoH & Leak) --- */
        g_npDnsDom = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "cloudflare.com",
                                     WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_DNS_DOM, hi, NULL);
        g_npDnsType = CreateWindowExA(0, "COMBOBOX", "",
                                      WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_DNS_TYPE, hi, NULL);
        {
            static const char *types[] = {"A", "AAAA", "MX", "TXT", "NS", "CNAME", "SOA", "SRV", "CAA", "PTR", "ALL"};
            size_t ti;
            for (ti = 0; ti < sizeof(types) / sizeof(types[0]); ti++)
                SendMessageA(g_npDnsType, CB_ADDSTRING, 0, (LPARAM)types[ti]);
            SendMessageA(g_npDnsType, CB_SETCURSEL, 0, 0);
        }
        g_npDnsSrv = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                                     WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_DNS_SRV, hi, NULL);
        SendMessageA(g_npDnsSrv, EM_SETCUEBANNER, TRUE, (LPARAM)L"Server (e.g. 1.1.1.1)");
        g_npDnsDig = CreateWindowExA(0, "BUTTON", "dig Query", WS_CHILD | BS_OWNERDRAW,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_DNS_DIG, hi, NULL);
        g_npDnsProp = CreateWindowExA(0, "BUTTON", "Propagation", WS_CHILD | BS_OWNERDRAW,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_DNS_PROP, hi, NULL);
        g_npDnsDoh = CreateWindowExA(0, "BUTTON", "DoH & Leak", WS_CHILD | BS_OWNERDRAW,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_DNS_DOH, hi, NULL);
        g_npDnsOut = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
                                     "WinMon DNS Pro — RFC 1035 wire-protocol dig, global propagation & VPN DNS leak test.\r\n",
                                     WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_DNS_OUT, hi, NULL);
        SendMessageA(g_npDnsDom, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npDnsType, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npDnsSrv, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npDnsDig, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npDnsProp, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npDnsDoh, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npDnsOut, WM_SETFONT, (WPARAM)fMono, TRUE);
        UiEnableHoverButton(g_npDnsDig);
        UiEnableHoverButton(g_npDnsProp);
        UiEnableHoverButton(g_npDnsDoh);

        /* --- Tab 4: HTTP/TLS Waterfall --- */
        g_npHttpUrl = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "https://cloudflare.com/",
                                      WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_HTTP_URL, hi, NULL);
        g_npHttpGo = CreateWindowExA(0, "BUTTON", "Analyze URL", WS_CHILD | BS_OWNERDRAW,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_HTTP_GO, hi, NULL);
        g_npHttpCanvas = CreateWindowExA(0, NP_WF_CANVAS_CLS, "", WS_CHILD,
                                         0, 0, 10, 10, hwnd, NULL, hi, NULL);
        g_npHttpOut = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
                                      "Enter any HTTP/HTTPS URL and click Analyze URL to inspect DNS/TCP/TLS/TTFB/Download timing, security headers and X.509 certificate.\r\n",
                                      WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_HTTP_OUT, hi, NULL);
        SendMessageA(g_npHttpUrl, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npHttpGo, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npHttpOut, WM_SETFONT, (WPARAM)fMono, TRUE);
        UiEnableHoverButton(g_npHttpGo);

        /* --- Tab 5: Speed & Bufferbloat --- */
        g_npSpdHost = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "1.1.1.1",
                                      WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SPD_HOST, hi, NULL);
        g_npSpdPort = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "5201",
                                      WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SPD_PORT, hi, NULL);
        g_npSpdBloat = CreateWindowExA(0, "BUTTON", "Bufferbloat Test", WS_CHILD | BS_OWNERDRAW,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SPD_BLOAT, hi, NULL);
        g_npSpdSrv = CreateWindowExA(0, "BUTTON", "iPerf Server", WS_CHILD | BS_OWNERDRAW,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SPD_SRV, hi, NULL);
        g_npSpdCli = CreateWindowExA(0, "BUTTON", "iPerf Client", WS_CHILD | BS_OWNERDRAW,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SPD_CLI, hi, NULL);
        g_npSpdStop = CreateWindowExA(0, "BUTTON", "Stop", WS_CHILD | BS_OWNERDRAW,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SPD_STOP, hi, NULL);
        g_npSpdOut = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
                                     "Bufferbloat Test: measures unloaded vs. loaded latency (Grade A+ to F).\r\n"
                                     "Mini-iPerf LAN: start 'iPerf Server' on PC #1, then run 'iPerf Client' with PC #1's IP on PC #2.\r\n",
                                     WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_SPD_OUT, hi, NULL);
        SendMessageA(g_npSpdHost, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSpdPort, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSpdBloat, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSpdSrv, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSpdCli, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSpdStop, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npSpdOut, WM_SETFONT, (WPARAM)fMono, TRUE);
        UiEnableHoverButton(g_npSpdBloat);
        UiEnableHoverButton(g_npSpdSrv);
        UiEnableHoverButton(g_npSpdCli);
        UiEnableHoverButton(g_npSpdStop);

        /* --- Tab 6: ARP Guard --- */
        g_npArpArm = CreateWindowExA(0, "BUTTON", "Arm ARP Guard", WS_CHILD | BS_OWNERDRAW,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_ARP_ARM, hi, NULL);
        g_npArpSnap = CreateWindowExA(0, "BUTTON", "ARP Snapshot", WS_CHILD | BS_OWNERDRAW,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_ARP_SNAP, hi, NULL);
        g_npArpClear = CreateWindowExA(0, "BUTTON", "Clear Log", WS_CHILD | BS_OWNERDRAW,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_ARP_CLEAR, hi, NULL);
        g_npArpOut = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
                                     "WinMon ARP Guard — Passive MITM / ARP Spoofing & Gateway MAC Watcher.\r\n"
                                     "Click 'Arm ARP Guard' to continuously monitor LAN integrity, or 'ARP Snapshot' for an instant check.\r\n",
                                     WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_ARP_OUT, hi, NULL);
        SendMessageA(g_npArpArm, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npArpSnap, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npArpClear, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npArpOut, WM_SETFONT, (WPARAM)fMono, TRUE);
        UiEnableHoverButton(g_npArpArm);
        UiEnableHoverButton(g_npArpSnap);
        UiEnableHoverButton(g_npArpClear);

        /* --- Tab 7: Recon & Audit --- */
        g_npRecInput = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "1.1.1.1",
                                       WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_REC_INPUT, hi, NULL);
        SendMessageA(g_npRecInput, EM_SETCUEBANNER, TRUE,
                     (LPARAM)L"IP/domain for RDAP, or 'host 22,80,443' for Banner Grab");
        g_npRecRdap = CreateWindowExA(0, "BUTTON", "RDAP / WHOIS", WS_CHILD | BS_OWNERDRAW,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_REC_RDAP, hi, NULL);
        g_npRecBanner = CreateWindowExA(0, "BUTTON", "Banner Grab", WS_CHILD | BS_OWNERDRAW,
                                        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_REC_BANNER, hi, NULL);
        g_npRecListen = CreateWindowExA(0, "BUTTON", "Audit Listeners", WS_CHILD | BS_OWNERDRAW,
                                        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_REC_LISTEN, hi, NULL);
        g_npRecOut = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
                                     "RDAP / WHOIS: lookup IP ownership, CIDR prefix, org & abuse contacts.\r\n"
                                     "Banner Grab: probe TCP services and read SSH/HTTP/SMTP/FTP banners.\r\n"
                                     "Audit Listeners: list all local TCPv4 listening sockets with exposure scope & owning PID.\r\n",
                                     WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_REC_OUT, hi, NULL);
        SendMessageA(g_npRecInput, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npRecRdap, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npRecBanner, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npRecListen, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npRecOut, WM_SETFONT, (WPARAM)fMono, TRUE);
        UiEnableHoverButton(g_npRecRdap);
        UiEnableHoverButton(g_npRecBanner);
        UiEnableHoverButton(g_npRecListen);

        /* --- Tab 8: VLSM & IPv6 --- */
        g_npVlsBase = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "10.0.0.0/22",
                                      WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_VLS_BASE, hi, NULL);
        g_npVlsSpec = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "200, 100, 50, 20, 2, 2",
                                      WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                      0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_VLS_SPEC, hi, NULL);
        g_npVlsCalc4 = CreateWindowExA(0, "BUTTON", "Plan IPv4 VLSM", WS_CHILD | BS_OWNERDRAW,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_VLS_CALC4, hi, NULL);
        g_npVlsCalc6 = CreateWindowExA(0, "BUTTON", "IPv6 Subnetter", WS_CHILD | BS_OWNERDRAW,
                                       0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_VLS_CALC6, hi, NULL);
        g_npVlsOut = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
                                     "IPv4 VLSM: Base CIDR in left box (10.0.0.0/22), host counts in right box (200, 100, 50, 20, 2).\r\n"
                                     "IPv6 Subnetter: IPv6/prefix in left box (2001:db8:abcd::/48), target split prefix in right box (/64).\r\n",
                                     WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IDC_NP_VLS_OUT, hi, NULL);
        SendMessageA(g_npVlsBase, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npVlsSpec, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npVlsCalc4, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npVlsCalc6, WM_SETFONT, (WPARAM)fUi, TRUE);
        SendMessageA(g_npVlsOut, WM_SETFONT, (WPARAM)fMono, TRUE);
        UiEnableHoverButton(g_npVlsCalc4);
        UiEnableHoverButton(g_npVlsCalc6);

        SetTimer(hwnd, TIMER_NP_UI, 250, NULL);
        NpLayout(hwnd);
        NpUpdateVisibility();
        return 0;
    }

    case WM_SIZE:
        if (wp != SIZE_MINIMIZED)
            NpLayout(hwnd);
        return 0;

    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)lp)->ptMinTrackSize.x = 780;
        ((MINMAXINFO *)lp)->ptMinTrackSize.y = 520;
        return 0;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    {
        HDC dc = (HDC)wp;
        SetBkColor(dc, g_ui.bgWindow);
        SetTextColor(dc, g_ui.textPrimary);
        return (LRESULT)(g_brWindow ? g_brWindow : GetStockObject(NULL_BRUSH));
    }

    case WM_CTLCOLOREDIT:
    {
        HDC dc = (HDC)wp;
        SetBkColor(dc, g_ui.bgInput);
        SetTextColor(dc, g_ui.textPrimary);
        return (LRESULT)(g_brInput ? g_brInput : GetStockObject(NULL_BRUSH));
    }

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lp;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int isAccent = 0;
            if (dis->CtlID >= IDC_NP_TAB_MTR && dis->CtlID < IDC_NP_TAB_MTR + NP_TAB_COUNT)
                isAccent = (g_npTab == (int)(dis->CtlID - IDC_NP_TAB_MTR));
            else if (dis->CtlID == IDC_NP_MTR_START) isAccent = (InterlockedCompareExchange(&g_mtrRunning, 0, 0) != 0);
            else if (dis->CtlID == IDC_NP_SNF_START) isAccent = (InterlockedCompareExchange(&g_snfRunning, 0, 0) != 0);
            else if (dis->CtlID == IDC_NP_WIF_24) isAccent = (!g_wifBand5);
            else if (dis->CtlID == IDC_NP_WIF_5) isAccent = (g_wifBand5 != 0);
            else if (dis->CtlID == IDC_NP_SPD_STOP) isAccent = (InterlockedCompareExchange(&g_spdRunning, 0, 0) != 0);
            else if (dis->CtlID == IDC_NP_ARP_ARM) isAccent = (InterlockedCompareExchange(&g_arpRunning, 0, 0) != 0);
            UiDrawToolbarButton(dis, isAccent);
            return TRUE;
        }
        break;
    }

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc, banner;
        HBRUSH br = CreateSolidBrush(g_ui.bgWindow);
        HFONT oldF;
        char status[256] = "";
        int isLive = 0;

        GetClientRect(hwnd, &rc);
        FillRect(paint, &rc, br);
        DeleteObject(br);

        SetRect(&banner, 16, 52, rc.right - 16, 92);
        NpEnsureLocks();
        if (g_npTab == 0)
        {
            isLive = (InterlockedCompareExchange(&g_mtrRunning, 0, 0) != 0);
            EnterCriticalSection(&g_mtrLock);
            strncpy_s(status, sizeof(status), g_mtrStatusText, _TRUNCATE);
            LeaveCriticalSection(&g_mtrLock);
        }
        else if (g_npTab == 1)
        {
            isLive = (InterlockedCompareExchange(&g_snfRunning, 0, 0) != 0);
            EnterCriticalSection(&g_snfLock);
            if (isLive)
                snprintf(status, sizeof(status),
                         "CAPTURING LIVE | Visible: %d / %d pkts | TCP %llu  UDP %llu  ICMP %llu  Total %.1f KB",
                         g_snfVisCount, g_snfCount, (unsigned long long)g_snfCntTcp,
                         (unsigned long long)g_snfCntUdp, (unsigned long long)g_snfCntIcmp,
                         (double)g_snfTotalBytes / 1024.0);
            else
                strncpy_s(status, sizeof(status), g_snfStatusText, _TRUNCATE);
            LeaveCriticalSection(&g_snfLock);
        }
        else if (g_npTab == 2)
        {
            isLive = (g_wifApCount > 0);
            EnterCriticalSection(&g_wifLock);
            strncpy_s(status, sizeof(status), g_wifStatusText, _TRUNCATE);
            LeaveCriticalSection(&g_wifLock);
        }
        else if (g_npTab == 3)
        {
            isLive = (InterlockedCompareExchange(&g_dnsRunning, 0, 0) != 0);
            strncpy_s(status, sizeof(status), g_dnsStatusText, _TRUNCATE);
        }
        else if (g_npTab == 4)
        {
            isLive = (g_httpMetrics.valid && g_httpMetrics.httpStatus >= 200 && g_httpMetrics.httpStatus < 400);
            strncpy_s(status, sizeof(status), g_httpStatusText, _TRUNCATE);
        }
        else if (g_npTab == 5)
        {
            isLive = (InterlockedCompareExchange(&g_spdRunning, 0, 0) != 0);
            strncpy_s(status, sizeof(status), g_spdStatusText, _TRUNCATE);
        }
        else if (g_npTab == 6)
        {
            isLive = (InterlockedCompareExchange(&g_arpRunning, 0, 0) != 0);
            strncpy_s(status, sizeof(status), g_arpStatusText, _TRUNCATE);
        }
        else if (g_npTab == 7)
        {
            isLive = (InterlockedCompareExchange(&g_recRunning, 0, 0) != 0);
            strncpy_s(status, sizeof(status), g_recStatusText, _TRUNCATE);
        }
        else
        {
            isLive = 0;
            strncpy_s(status, sizeof(status), g_vlsStatusText, _TRUNCATE);
        }

        {
            int isAlert = (g_npTab == 6 && g_arpAlertActive);
            UiDrawRoundedRect(paint, banner, 8,
                              isAlert ? g_ui.alertBg : (isLive ? g_ui.okBg : g_ui.bgCard),
                              isAlert ? g_ui.alertText : (isLive ? g_ui.okText : g_ui.border), 1);
            oldF = (HFONT)SelectObject(paint, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));
            SetBkMode(paint, TRANSPARENT);
            SetTextColor(paint, isAlert ? g_ui.alertText : (isLive ? g_ui.okText : g_ui.textPrimary));
        }
        DrawTextA(paint, status, -1, &banner, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        SelectObject(paint, oldF);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_TIMER:
        if (wp == TIMER_NP_UI && g_npTab == 1 && g_snfDirty)
        {
            NpSnfRebuildVisible();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        else if (wp == TIMER_NP_WIFI_AUTO && g_npTab == 2)
        {
            if (g_npWifAuto && Button_GetCheck(g_npWifAuto) == BST_CHECKED)
                NpWifiStartScan(0);
        }
        return 0;

    case WM_NP_MTR_UPDATE:
        if (wp == 1 && g_npMtrStart)
            SetWindowTextA(g_npMtrStart, "Start MTR");
        NpMtrRefreshList();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_NP_SNF_UPDATE:
        if (wp == 1 && g_npSnfStart)
            SetWindowTextA(g_npSnfStart, "Start Capture");
        NpSnfRebuildVisible();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_NP_WIFI_DONE:
        if (g_wifThread)
        {
            CloseHandle(g_wifThread);
            g_wifThread = NULL;
        }
        NpWifiPopulateList();
        if (g_npWifCanvas) InvalidateRect(g_npWifCanvas, NULL, FALSE);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_NP_DNS_DONE:
    {
        char *out = (char *)lp;
        if (g_dnsThread) { CloseHandle(g_dnsThread); g_dnsThread = NULL; }
        if (out)
        {
            if (g_npDnsOut) SetWindowTextA(g_npDnsOut, out);
            free(out);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_NP_HTTP_DONE:
    {
        char *rep = (char *)lp;
        if (g_httpThread) { CloseHandle(g_httpThread); g_httpThread = NULL; }
        if (rep)
        {
            if (g_npHttpOut) SetWindowTextA(g_npHttpOut, rep);
            free(rep);
        }
        if (g_npHttpCanvas) InvalidateRect(g_npHttpCanvas, NULL, FALSE);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_NP_SPD_LINE:
    {
        char *line = (char *)lp;
        if (line)
        {
            if (g_npSpdOut)
            {
                SendMessageA(g_npSpdOut, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
                SendMessageA(g_npSpdOut, EM_REPLACESEL, FALSE, (LPARAM)line);
            }
            free(line);
        }
        return 0;
    }

    case WM_NP_SPD_DONE:
        if (g_spdThread) { CloseHandle(g_spdThread); g_spdThread = NULL; }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_NP_ARP_LINE:
    {
        char *line = (char *)lp;
        if (line)
        {
            if (g_npArpOut)
            {
                SendMessageA(g_npArpOut, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
                SendMessageA(g_npArpOut, EM_REPLACESEL, FALSE, (LPARAM)line);
            }
            free(line);
        }
        if (wp) InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_NP_ARP_DONE:
        if (g_arpThread) { CloseHandle(g_arpThread); g_arpThread = NULL; }
        if (g_npArpArm) SetWindowTextA(g_npArpArm, "Arm ARP Guard");
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_NP_REC_DONE:
    {
        char *out = (char *)lp;
        if (g_recThread) { CloseHandle(g_recThread); g_recThread = NULL; }
        if (out)
        {
            if (g_npRecOut) SetWindowTextA(g_npRecOut, out);
            free(out);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_NOTIFY:
    {
        NMHDR *hdr = (NMHDR *)lp;
        if (!hdr) break;

        if (hdr->hwndFrom == g_npMtrList && hdr->code == NM_CUSTOMDRAW)
        {
            NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)lp;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
            {
                int row = (int)cd->nmcd.dwItemSpec;
                if (row >= 0 && row < g_mtrHopCount && row < NP_MTR_MAX_HOPS)
                {
                    const NpMtrHop *h = &g_mtrHops[row];
                    double loss = (h->sent > 0) ? (100.0 * (double)(h->sent - h->recv) / (double)h->sent) : 0.0;
                    if (loss >= 20.0 && h->sent >= 2)
                    {
                        cd->clrText = g_ui.alertText;
                        cd->clrTextBk = g_ui.alertBg;
                    }
                    else if (loss > 0.0 || h->routeChanges > 0)
                    {
                        cd->clrText = g_ui.warnText;
                    }
                    else if (h->reachedTarget)
                    {
                        cd->clrText = g_ui.okText;
                    }
                }
                return CDRF_DODEFAULT;
            }
        }
        else if (hdr->hwndFrom == g_npSnfList)
        {
            if (hdr->code == LVN_GETDISPINFOA)
            {
                NMLVDISPINFOA *di = (NMLVDISPINFOA *)lp;
                int row = di->item.iItem;
                if ((di->item.mask & LVIF_TEXT) && row >= 0 && row < g_snfVisCount && g_snfRing)
                {
                    NpPacket p;
                    NpEnsureLocks();
                    EnterCriticalSection(&g_snfLock);
                    p = g_snfRing[g_snfVisIdx[row]];
                    LeaveCriticalSection(&g_snfLock);

                    switch (di->item.iSubItem)
                    {
                    case 0:
                        snprintf(di->item.pszText, (size_t)di->item.cchTextMax, "%lu", (unsigned long)p.seqNum);
                        break;
                    case 1:
                    {
                        uint32_t s = p.tsSec % 86400u;
                        snprintf(di->item.pszText, (size_t)di->item.cchTextMax, "%02u:%02u:%02u.%03u",
                                 s / 3600u, (s % 3600u) / 60u, s % 60u, p.tsUsec / 1000u);
                        break;
                    }
                    case 2:
                        snprintf(di->item.pszText, (size_t)di->item.cchTextMax, "%s",
                                 p.proto == IPPROTO_TCP ? "TCP" :
                                 p.proto == IPPROTO_UDP ? "UDP" :
                                 p.proto == IPPROTO_ICMP ? "ICMP" : "OTHER");
                        break;
                    case 3:
                    {
                        char ip[20];
                        NpIpToStr(p.srcIp, ip, sizeof(ip));
                        if (p.srcPort)
                            snprintf(di->item.pszText, (size_t)di->item.cchTextMax, "%s:%u", ip, p.srcPort);
                        else
                            snprintf(di->item.pszText, (size_t)di->item.cchTextMax, "%s", ip);
                        break;
                    }
                    case 4:
                    {
                        char ip[20];
                        NpIpToStr(p.dstIp, ip, sizeof(ip));
                        if (p.dstPort)
                            snprintf(di->item.pszText, (size_t)di->item.cchTextMax, "%s:%u", ip, p.dstPort);
                        else
                            snprintf(di->item.pszText, (size_t)di->item.cchTextMax, "%s", ip);
                        break;
                    }
                    case 5:
                        snprintf(di->item.pszText, (size_t)di->item.cchTextMax, "%u", p.origLen);
                        break;
                    case 6:
                        snprintf(di->item.pszText, (size_t)di->item.cchTextMax, "%s", p.info);
                        break;
                    }
                }
                return 0;
            }
            if (hdr->code == NM_CUSTOMDRAW)
            {
                NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)lp;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
                {
                    int row = (int)cd->nmcd.dwItemSpec;
                    if (row >= 0 && row < g_snfVisCount && g_snfRing)
                    {
                        const NpPacket *p = &g_snfRing[g_snfVisIdx[row]];
                        if (p->proto == IPPROTO_TCP && (p->tcpFlags & 0x04))
                            cd->clrText = g_ui.alertText;
                        else if (p->proto == IPPROTO_TCP && (p->tcpFlags & 0x02))
                            cd->clrText = g_ui.accent;
                        else if (p->proto == IPPROTO_ICMP)
                            cd->clrText = g_ui.warnText;
                        else if (p->proto == IPPROTO_UDP)
                            cd->clrText = g_ui.okText;
                    }
                    return CDRF_DODEFAULT;
                }
            }
            if (hdr->code == LVN_ITEMCHANGED)
            {
                NMLISTVIEW *lv = (NMLISTVIEW *)lp;
                if ((lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED))
                    NpSnfShowPacketDetail(lv->iItem);
                return 0;
            }
        }
        break;
    }

    case WM_COMMAND:
        if (LOWORD(wp) == IDC_NP_SNF_FILTER && HIWORD(wp) == EN_CHANGE)
        {
            GetWindowTextA(g_npSnfFilter, g_snfFilterText, (int)sizeof(g_snfFilterText));
            NpSnfRebuildVisible();
            return 0;
        }
        if (HIWORD(wp) == BN_CLICKED)
        {
            switch (LOWORD(wp))
            {
            case IDC_NP_TAB_MTR:
                g_npTab = 0;
                NpUpdateVisibility();
                return 0;
            case IDC_NP_TAB_SNIFF:
                g_npTab = 1;
                NpUpdateVisibility();
                return 0;
            case IDC_NP_TAB_WIFI:
                g_npTab = 2;
                NpUpdateVisibility();
                if (g_wifApCount == 0)
                    NpWifiStartScan(0);
                return 0;
            case IDC_NP_TAB_DNS:
                g_npTab = 3;
                NpUpdateVisibility();
                return 0;
            case IDC_NP_TAB_HTTP:
                g_npTab = 4;
                NpUpdateVisibility();
                return 0;
            case IDC_NP_TAB_SPEED:
                g_npTab = 5;
                NpUpdateVisibility();
                return 0;
            case IDC_NP_TAB_ARP:
                g_npTab = 6;
                NpUpdateVisibility();
                return 0;
            case IDC_NP_TAB_RECON:
                g_npTab = 7;
                NpUpdateVisibility();
                return 0;
            case IDC_NP_TAB_VLSM:
                g_npTab = 8;
                NpUpdateVisibility();
                return 0;

            case IDC_NP_ARP_ARM:
                NpArpToggle();
                return 0;
            case IDC_NP_ARP_SNAP:
            {
                char *out = (char *)malloc(32768);
                if (out)
                {
                    g_arpAlertActive = 0;
                    NpP3_ArpSnapshot(out, 32768, g_arpStatusText, sizeof(g_arpStatusText));
                    if (strstr(g_arpStatusText, "WARNING")) g_arpAlertActive = 1;
                    if (g_npArpOut) SetWindowTextA(g_npArpOut, out);
                    free(out);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            }
            case IDC_NP_ARP_CLEAR:
                g_arpAlertActive = 0;
                if (g_npArpOut) SetWindowTextA(g_npArpOut, "");
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;

            case IDC_NP_REC_RDAP:
                NpRecStart(0);
                return 0;
            case IDC_NP_REC_BANNER:
                NpRecStart(1);
                return 0;
            case IDC_NP_REC_LISTEN:
                NpRecStart(2);
                return 0;

            case IDC_NP_VLS_CALC4:
            {
                char base[128] = "", spec[256] = "";
                char *out = (char *)malloc(32768);
                if (out)
                {
                    if (g_npVlsBase) GetWindowTextA(g_npVlsBase, base, (int)sizeof(base));
                    if (g_npVlsSpec) GetWindowTextA(g_npVlsSpec, spec, (int)sizeof(spec));
                    NpP3_CalcVlsm(base, spec, out, 32768);
                    if (g_npVlsOut) SetWindowTextA(g_npVlsOut, out);
                    snprintf(g_vlsStatusText, sizeof(g_vlsStatusText), "IPv4 VLSM plan computed for %.64s", base[0] ? base : "10.0.0.0/22");
                    free(out);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            }
            case IDC_NP_VLS_CALC6:
            {
                char base[128] = "", spec[256] = "";
                char *out = (char *)malloc(32768);
                if (out)
                {
                    if (g_npVlsBase) GetWindowTextA(g_npVlsBase, base, (int)sizeof(base));
                    if (g_npVlsSpec) GetWindowTextA(g_npVlsSpec, spec, (int)sizeof(spec));
                    /* If user still has default IPv4 values in boxes, switch to IPv6 example */
                    if (!strchr(base, ':'))
                    {
                        strcpy_s(base, sizeof(base), "2001:db8:abcd::1/48");
                        strcpy_s(spec, sizeof(spec), "/64");
                        if (g_npVlsBase) SetWindowTextA(g_npVlsBase, base);
                        if (g_npVlsSpec) SetWindowTextA(g_npVlsSpec, spec);
                    }
                    NpP3_CalcIpv6(base, spec, out, 32768);
                    if (g_npVlsOut) SetWindowTextA(g_npVlsOut, out);
                    snprintf(g_vlsStatusText, sizeof(g_vlsStatusText), "IPv6 subnet breakdown computed for %.64s", base);
                    free(out);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            }

            case IDC_NP_DNS_DIG:
                NpDnsStart(0);
                return 0;
            case IDC_NP_DNS_PROP:
                NpDnsStart(1);
                return 0;
            case IDC_NP_DNS_DOH:
                NpDnsStart(2);
                return 0;

            case IDC_NP_HTTP_GO:
                NpHttpStart();
                return 0;

            case IDC_NP_SPD_BLOAT:
                NpSpdStart(0);
                return 0;
            case IDC_NP_SPD_SRV:
                NpSpdStart(1);
                return 0;
            case IDC_NP_SPD_CLI:
                NpSpdStart(2);
                return 0;
            case IDC_NP_SPD_STOP:
                NpSpdStop();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;

            case IDC_NP_MTR_START:
                NpMtrStartOrStop();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            case IDC_NP_MTR_RESET:
            {
                int i;
                NpEnsureLocks();
                EnterCriticalSection(&g_mtrLock);
                for (i = 0; i < NP_MTR_MAX_HOPS; i++)
                {
                    g_mtrHops[i].sent = 0;
                    g_mtrHops[i].recv = 0;
                    g_mtrHops[i].sumMs = 0.0;
                    g_mtrHops[i].minMs = 1e9;
                    g_mtrHops[i].maxMs = 0.0;
                    g_mtrHops[i].lastMs = -1.0;
                    g_mtrHops[i].prevMs = -1.0;
                    g_mtrHops[i].jitterMs = 0.0;
                    g_mtrHops[i].routeChanges = 0;
                }
                g_mtrRound = 0;
                LeaveCriticalSection(&g_mtrLock);
                NpMtrRefreshList();
                return 0;
            }
            case IDC_NP_MTR_CSV:
                NpMtrExportCsv(hwnd);
                return 0;

            case IDC_NP_SNF_START:
                NpSnfStartOrStop();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            case IDC_NP_SNF_CLEAR:
                NpEnsureLocks();
                EnterCriticalSection(&g_snfLock);
                g_snfHead = 0;
                g_snfCount = 0;
                g_snfSeqCounter = 0;
                g_snfTotalBytes = 0;
                g_snfCntTcp = g_snfCntUdp = g_snfCntIcmp = g_snfCntOther = 0;
                g_snfVisCount = 0;
                LeaveCriticalSection(&g_snfLock);
                ListView_SetItemCountEx(g_npSnfList, 0, 0);
                SetWindowTextA(g_npSnfDetail, "Capture buffer cleared.");
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            case IDC_NP_SNF_PCAP:
                if (g_snfVisCount == 0)
                    MessageBoxA(hwnd, "No packets to export.", "WinMon NetPro", MB_OK | MB_ICONINFORMATION);
                else
                    NpSnfExportPcap(hwnd);
                return 0;

            case IDC_NP_WIF_24:
                g_wifBand5 = 0;
                if (g_npWif24) InvalidateRect(g_npWif24, NULL, FALSE);
                if (g_npWif5) InvalidateRect(g_npWif5, NULL, FALSE);
                if (g_npWifCanvas) InvalidateRect(g_npWifCanvas, NULL, FALSE);
                return 0;
            case IDC_NP_WIF_5:
                g_wifBand5 = 1;
                if (g_npWif24) InvalidateRect(g_npWif24, NULL, FALSE);
                if (g_npWif5) InvalidateRect(g_npWif5, NULL, FALSE);
                if (g_npWifCanvas) InvalidateRect(g_npWifCanvas, NULL, FALSE);
                return 0;
            case IDC_NP_WIF_SCAN:
                NpWifiStartScan(1);
                return 0;
            case IDC_NP_WIF_AUTO:
                if (Button_GetCheck(g_npWifAuto) == BST_CHECKED)
                    SetTimer(hwnd, TIMER_NP_WIFI_AUTO, 5000, NULL);
                else
                    KillTimer(hwnd, TIMER_NP_WIFI_AUTO);
                return 0;
            }
        }
        break;

    case WM_CLOSE:
        KillTimer(hwnd, TIMER_NP_UI);
        KillTimer(hwnd, TIMER_NP_WIFI_AUTO);
        NpMtrStop();
        NpSnfStop();
        NpSpdStop();
        NpArpStop();
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        UiBackBufferFree(&g_wifBB);
        UiBackBufferFree(&g_wfBB);
        g_npWnd = NULL;
        { int ti; for (ti = 0; ti < NP_TAB_COUNT; ti++) g_npTabBtn[ti] = NULL; }
        g_npMtrTarget = g_npMtrStart = g_npMtrReset = g_npMtrCsv = g_npMtrRdns = g_npMtrList = NULL;
        g_npSnfIface = g_npSnfFilter = g_npSnfStart = g_npSnfClear = g_npSnfPcap = g_npSnfList = g_npSnfDetail = NULL;
        g_npWif24 = g_npWif5 = g_npWifScan = g_npWifAuto = g_npWifCanvas = g_npWifList = NULL;
        g_npDnsDom = g_npDnsType = g_npDnsSrv = g_npDnsDig = g_npDnsProp = g_npDnsDoh = g_npDnsOut = NULL;
        g_npHttpUrl = g_npHttpGo = g_npHttpCanvas = g_npHttpOut = NULL;
        g_npSpdHost = g_npSpdPort = g_npSpdBloat = g_npSpdSrv = g_npSpdCli = g_npSpdStop = g_npSpdOut = NULL;
        g_npArpArm = g_npArpSnap = g_npArpClear = g_npArpOut = NULL;
        g_npRecInput = g_npRecRdap = g_npRecBanner = g_npRecListen = g_npRecOut = NULL;
        g_npVlsBase = g_npVlsSpec = g_npVlsCalc4 = g_npVlsCalc6 = g_npVlsOut = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* ========================================================================= */
/* PUBLIC API                                                                */
/* ========================================================================= */

void NetPro_Open(HWND hwndParent, int initialTab)
{
    static int clsReg = 0;
    HINSTANCE hi = GetModuleHandleA(NULL);

    NpEnsureLocks();

    if (!clsReg)
    {
        WNDCLASSA wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = NetProWndProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        wc.lpszClassName = NP_WND_CLASS;
        RegisterClassA(&wc);

        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = NpWifiCanvasProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        wc.lpszClassName = NP_WIFI_CANVAS_CLS;
        RegisterClassA(&wc);

        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = NpWaterfallCanvasProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        wc.lpszClassName = NP_WF_CANVAS_CLS;
        RegisterClassA(&wc);
        clsReg = 1;
    }

    if (initialTab >= 0 && initialTab < NP_TAB_COUNT)
        g_npTab = initialTab;

    if (g_npWnd && IsWindow(g_npWnd))
    {
        ShowWindow(g_npWnd, SW_RESTORE);
        SetForegroundWindow(g_npWnd);
        NpUpdateVisibility();
        return;
    }

    g_npWnd = CreateWindowExA(0, NP_WND_CLASS,
                              "WinMon NetPro Suite — MTR | Sniffer | Wi-Fi | DNS Pro | HTTP/TLS | Speed",
                              WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              CW_USEDEFAULT, CW_USEDEFAULT, 1080, 680,
                              hwndParent, NULL, hi, NULL);
    if (g_npWnd)
        UiApplyWindowFrame(g_npWnd);
}

void NetPro_Cleanup(void)
{
    NpMtrStop();
    NpSnfStop();
    NpSpdStop();
    NpArpStop();
    if (g_wifThread)
    {
        WaitForSingleObject(g_wifThread, 2000);
        CloseHandle(g_wifThread);
        g_wifThread = NULL;
    }
    if (g_dnsThread)
    {
        WaitForSingleObject(g_dnsThread, 2000);
        CloseHandle(g_dnsThread);
        g_dnsThread = NULL;
    }
    if (g_httpThread)
    {
        WaitForSingleObject(g_httpThread, 2000);
        CloseHandle(g_httpThread);
        g_httpThread = NULL;
    }
    if (g_recThread)
    {
        WaitForSingleObject(g_recThread, 2000);
        CloseHandle(g_recThread);
        g_recThread = NULL;
    }
    if (g_npWnd && IsWindow(g_npWnd))
    {
        DestroyWindow(g_npWnd);
        g_npWnd = NULL;
    }
    free(g_snfRing);
    g_snfRing = NULL;
    if (g_mtrLockReady) { DeleteCriticalSection(&g_mtrLock); g_mtrLockReady = 0; }
    if (g_snfLockReady) { DeleteCriticalSection(&g_snfLock); g_snfLockReady = 0; }
    if (g_wifLockReady) { DeleteCriticalSection(&g_wifLock); g_wifLockReady = 0; }
}
