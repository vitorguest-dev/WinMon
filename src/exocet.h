#ifndef EXOCET_MAIN_H
#define EXOCET_MAIN_H

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#ifndef PDH_MORE_DATA
#define PDH_MORE_DATA ((PDH_STATUS)0x800007D2L)
#endif
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <pdh.h>
#include <tlhelp32.h>
#include <iphlpapi.h>
#include <psapi.h>
#include <dxgi.h>
#include <shellapi.h>
#include <richedit.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>
#include <errno.h>
#include <ctype.h>
#include <wincodec.h>
#include <icmpapi.h>
#include <wlanapi.h>
#include <winhttp.h>
#include <dbt.h>
#pragma comment(lib, "pdh.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "wbemuuid.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "wlanapi.lib")
#pragma comment(lib, "winhttp.lib")
#define _WIN32_DCOM
#include <wbemidl.h>
extern const CLSID LOCAL_CLSID_WbemLocator;
extern const IID LOCAL_IID_IWbemLocator;
#define CLSID_WbemLocator LOCAL_CLSID_WbemLocator
#define IID_IWbemLocator LOCAL_IID_IWbemLocator
#define TIMER_ID 1
#define TIMER_ID_SEARCH_TTS 2
#define BUFFER_SIZE 16384
#define MAX_PROCESSES 2048
#define MAX_ALERT_RANGES 32
#define ID_EXPORT_SNAPSHOT 1001
#define WM_TRAYICON (WM_APP + 1)
#define ID_TRAY_ICON 1
#define MAX_CORES 64
#define MAX_GPU_COUNTERS 256
#define MAX_SERVICE_NAME     256
#define MAX_SERVICE_DISPLAY  256
#define MAX_SERVICE_PATH     1024
#define MAX_SERVICE_DESC     512
#define GPU_ENG_3D 0
#define GPU_ENG_COPY 1
#define GPU_ENG_ENCODE 2
#define GPU_ENG_DECODE 3
#define GPU_ENG_COUNT 4
#define LIMITE_RAM_PERCENT_DEFAULT 90.0
#define LIMITE_DISCO_PERCENT_DEFAULT 95.0
#define LIMITE_CPU_PERCENT_DEFAULT 90.0
#define LOG_INTERVALO_SEGUNDOS 10
#define ID_TOGGLE_LOG 1002
#define ID_CONFIG_ALERTAS 1003
#define ID_TOGGLE_OVERLAY 1004
#define ID_CONFIG_OVERLAY 1005
#define ID_CYCLE_INTERVAL 1006
#define ID_TRAY_EXIT 1007
#define ID_TRAY_RESTORE 1008
#define ID_CONFIG_ESTILO_MAIN 1009
#define ID_CONFIG_TRAY 1010
#define ID_CONFIG_SETTINGS 1011
#define ID_EXPORT_GRAPH_PNG 1012
#define ID_TOGGLE_COMPACT 1013
#define ID_SESSION_EXPORT 1014
#define ID_SESSION_RESET 1015
#define ID_SETTINGS_HELP 8021
#define ID_NET_EXTRAS 1016 /* abre as ferramentas de rede (12_network_extras.inc) */
#define OVERLAY_CLASS_NAME "ExocetOverlayClass"
#define HOTKEY_ID_OVERLAY 1
#define HOTKEY_ID_COMPACT 2
#define HOTKEY_MOD_OVERLAY (MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT)
#define HOTKEY_VK_OVERLAY 'O'
#define HOTKEY_MOD_COMPACT (MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT)
#define HOTKEY_VK_COMPACT 'C'
#define HOTKEY_ID_MARKER 3
#define HOTKEY_MOD_MARKER (MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT)
#define HOTKEY_VK_MARKER 'M'
#define HOTKEY_ID_VOICE 4
#define HOTKEY_MOD_VOICE (MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT)
#define HOTKEY_VK_VOICE 'V'
#define HOTKEY_ID_PTT 5
#define HOTKEY_MOD_PTT (MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT)
#define HOTKEY_VK_PTT VK_SPACE
#define WM_TTS_PTT_RESULT      (WM_APP + 55)
#define WM_TTS_CAPTION_CHANGED (WM_APP + 56)
#define SESSION_MAX_SAMPLES 100000
#define SESSION_MAX_MARKERS 256
#define OV_FONT_MIN 8
#define OV_FONT_MAX 32
#define OV_SNAP_DIST 40
#define OV_MAX_PERFIS 16
#define OV_NOME_MAX 32
#define TAB_RESUMO 2001
#define TAB_CPU 2002
#define TAB_MEMORIA 2003
#define TAB_TEMPERATURA 2004
#define TAB_DISCO 2005
#define TAB_REDE 2006
#define TAB_GPU 2007
#define TAB_PROCESSOS 2008
#define TAB_LIGACOES 2009
#define TAB_DEFINICOES 2010
#define TAB_REDE_LOCAL 2011
#define TAB_SERVICOS 2012
#define TAB_ENERGIA 2013
#define TAB_VENTOINHAS 2014
#define TAB_SISTEMA 2015
#define TAB_TOPOLOGIA 2016
#define WM_SYSINFO_DONE (WM_APP + 30) /* aba Sistema: texto WMI pronto (15_system_info.inc) */
#define NAV_LARGURA 204
#define NUM_ABAS 16
#define ALERT_HISTORY_MAX 100
#define MAX_TEMP_ZONAS 16
#define BALLOON_COOLDOWN_SEGUNDOS 30
#define HISTORICO_PONTOS 2048
#define PROCESS_HISTORICO_PONTOS 120
#define MAX_HISTORICO MAX_PROCESSES
#define GRAPH_DEFAULT_VISIBLE 120
#define GRAPH_MIN_VISIBLE 15
typedef struct
{
    DWORD pid;
    SIZE_T memUsageMB;
    double cpuPercent;
    char exeFile[MAX_PATH];
    int instancias; /* >1 apenas em linhas agrupadas (aba Processos) */
    double netDownBps; /* bytes/s recebidos pelo processo (TCP EStats) */
    double netUpBps;   /* bytes/s enviados pelo processo (TCP EStats) */
    double diskReadBps;  /* bytes/s lidos em disco pelo processo */
    double diskWriteBps; /* bytes/s escritos em disco pelo processo */
    DWORD ppid;        /* PID do processo pai (Toolhelp) */
    ULONGLONG criacao; /* instante de criacao (FILETIME); 0 = desconhecido */
    int nivel;         /* profundidade na vista em arvore (0 = raiz) */
} ProcessoInfo;
typedef struct
{
    DWORD pid;
    ULONGLONG lastKernelTime;
    ULONGLONG lastUserTime;
    ULONGLONG lastReadBytes;
    ULONGLONG lastWriteBytes;
    ULONGLONG lastIoTickMs;
    int valido;
} ProcessoCpuHistorico;
#define MAX_PROCESS_SERIES 2048
typedef struct
{
    DWORD pid;
    char exeFile[MAX_PATH];
    double cpu[PROCESS_HISTORICO_PONTOS];
    double ram[PROCESS_HISTORICO_PONTOS];
    ULONGLONG ultimoVisto;
    int pos;
    int count;
    int emUso;
} ProcessoSerieHistorico;
typedef struct
{
    long inicio;
    long fim;
} IntervaloAlerta;
typedef struct
{
    double cpu[HISTORICO_PONTOS];
    double cpuFreqMHz[HISTORICO_PONTOS]; /* frequencia efetiva do CPU */
    double ram[HISTORICO_PONTOS];
    double temp[HISTORICO_PONTOS];
    double diskRead[HISTORICO_PONTOS];
    double diskWrite[HISTORICO_PONTOS];
    double netDown[HISTORICO_PONTOS];
    double netUp[HISTORICO_PONTOS];
    double gpu[HISTORICO_PONTOS]; /* 3D (usado no overlay) */
    double gpuCopy[HISTORICO_PONTOS];
    double gpuEncode[HISTORICO_PONTOS];
    double gpuDecode[HISTORICO_PONTOS];
    double ping[HISTORICO_PONTOS];      /* ms; -1 = perdido; NAN = sem dados */
    double wifiSinal[HISTORICO_PONTOS]; /* % ; NAN = sem Wi-Fi ligado */
    double core[MAX_CORES][HISTORICO_PONTOS];
    SYSTEMTIME timestamp[HISTORICO_PONTOS];
    ULONGLONG tickMs[HISTORICO_PONTOS];
    char topCpuName[HISTORICO_PONTOS][32];
    double topCpuVal[HISTORICO_PONTOS];
    char topRamName[HISTORICO_PONTOS][32];
    double topRamMB[HISTORICO_PONTOS];
    char topNetName[HISTORICO_PONTOS][32];
    double topNetBps[HISTORICO_PONTOS];

    int pos;
    int count;
} HistoricoMonitor;
typedef struct
{
    char nome[OV_NOME_MAX];
    int fontePt;
    char fonteNome[64];
    BYTE opacidade;
    int mostrarTemp;
    int mostrarDisco;
    int mostrarNet;
    int mostrarGpu;
    int mostrarPing;
    int mostrarVram; /* coluna VRAM (memoria da GPU) */
    int mostrarFreq; /* coluna FREQ (frequencia do CPU) */
    int clickThrough;
    int modoTransparente;

    COLORREF corBg;
    COLORREF corBorda;
    COLORREF corTextoLabel;
    COLORREF corTextoValor;
    COLORREF corBarraCpu;
    COLORREF corBarraRam;
    COLORREF corBarraTemp;
    COLORREF corBarraDisco;
    COLORREF corBarraNet;
    COLORREF corSeparador;
    int mostrarBarras;
    int mostrarSeparadores;
    int espessuraBorda;
} OvPerfil;
typedef struct
{
    LOGFONTA fonteEdit;
    COLORREF corFundoEdit;
    COLORREF corTextoEdit;
    COLORREF corFundoGrafico;
    COLORREF corGrelhaGrafico;
    COLORREF corEixoGrafico;
    COLORREF corTextoGrafico;
    COLORREF corGraficoCpu;
    COLORREF corGraficoRam;
    COLORREF corGraficoDiscoRead;
    COLORREF corGraficoDiscoWrite;
    COLORREF corGraficoNetDown;
    COLORREF corGraficoNetUp;
    COLORREF corGraficoProcesso;
    COLORREF corGraficoCore;
    COLORREF corGraficoGpu;
    int espessuraLinhas;
    int mostrarGrelha;
    int mostrarEixos;
} MainUiConfig;
typedef struct
{
    int mostrarCpu;
    int mostrarRam;
    int mostrarTemperatura;
    int mostrarRede;
    int mostrarDisco;
    int mostrarUptime;
    int restaurarComClique;
    int restaurarComDuploClique;
} TrayConfig;
typedef struct
{
    char serviceName[MAX_SERVICE_NAME];
    char displayName[MAX_SERVICE_DISPLAY];

    DWORD state;
    DWORD processId;
    DWORD win32ExitCode;
    DWORD startType;

    char binaryPath[MAX_SERVICE_PATH];
    char description[MAX_SERVICE_DESC];

} WinServiceInfo;
extern WinServiceInfo *g_services;
extern DWORD g_servicesCount;
extern DWORD g_servicesCapacity;
extern MainUiConfig g_mainConfig;
extern TrayConfig g_trayConfig;
extern double limiteCpuPercent;
extern double limiteRamPercent;
extern double limiteDiscoPercent;
extern FILE *hLogCSV;
extern int logAtivo;
extern ULONGLONG logUltimoTickMs;
extern char logNomeFicheiro[MAX_PATH];
extern int numZonasTemp;
extern double tempAtual[MAX_TEMP_ZONAS];
extern char tempNome[MAX_TEMP_ZONAS][64];
extern ULONGLONG ultimoBalloonTick;
extern ProcessoCpuHistorico historicoCpu[MAX_HISTORICO];
extern int totalHistorico;
extern ULONGLONG lastSystemTime;
extern HWND hMainWindow;
extern HWND hEdit;
extern HWND hTab;
extern HWND hDashboard;
extern HWND hNav[NUM_ABAS];
extern HWND hAppTitle;
extern HWND hAppSubtitle;
extern HWND hAppStatus;
extern HWND hBtnOverlay;
extern HWND hBtnInterval;
extern HWND hBtnEstiloMain;
extern HWND hGraphCPU;
extern HWND hGraphRAM;
extern HWND hGraphTemp;
extern HWND hGraphDisk;
extern HWND hGraphNet;
extern HWND hGraphGPU;
extern HWND hGraphProcesses;
extern HWND hEditEnergia;
extern HWND hEditVentoinhas;
extern HWND hEditSistema;
extern HWND hPainelProcessos;
extern HWND hListViewProc;
extern HWND hEditPesquisaProc;
extern HWND hLabelProcCount;
#define SETTINGS_SECTIONS 6
#define IDC_EDIT_PESQUISA_PROC 6001
#define IDC_LISTVIEW_PROC 6002
#define IDC_LABEL_PROC_COUNT 6003
#define IDC_SETTINGS_TITLE 8000
#define IDC_SETTINGS_HDR_ALERT 8001
#define IDC_SETTINGS_HDR_APAR 8002
#define IDC_SETTINGS_HDR_OVER 8003
#define IDC_SETTINGS_HDR_TRAY 8004
#define IDC_SETTINGS_HDR_DADOS 8005
#define IDC_SETTINGS_HELP 8021
#define IDC_SETTINGS_CREDITS 8022
#define IDC_SETTINGS_EXIT 8023
#define IDC_SETTINGS_FEATURES_TITLE 8024
#define IDC_SETTINGS_FEATURES_EDIT 8025
#define IDC_SETTINGS_ALERT 8011
#define IDC_SETTINGS_APAR 8012
#define IDC_SETTINGS_OV_CFG 8013
#define IDC_SETTINGS_OV_TOGGLE 8014
#define IDC_SETTINGS_TRAY 8015
#define IDC_SETTINGS_INTERVAL 8016
#define IDC_SETTINGS_LOG 8017
#define IDC_SETTINGS_SNAPSHOT 8018
#define IDC_SETTINGS_COMPACT 8019
#define IDC_SETTINGS_ALERT_HISTORY 8020
#define IDC_ALERT_HISTORY_CLEAR 8030
#define IDC_SERVICES_LIST 6100
#define IDC_SERVICES_SEARCH     6101
#define IDC_SERVICES_REFRESH    6102
#define IDC_SERVICES_COUNT      6103
#define IDC_SERVICES_DETAILS    6104
#define IDC_SERVICES_FILTER     6105
extern HWND hSettingsTitle;
extern HWND hBtnSettingsExit;
extern HWND hSettingsFeaturesTitle;
extern HWND hSettingsFeaturesEdit;
extern HWND hSettingsHeaders[SETTINGS_SECTIONS];
extern HWND hSettingsActions[SETTINGS_SECTIONS][4];
extern int g_settingsOpen[SETTINGS_SECTIONS];
extern HWND hPainelServicos;
extern HWND hListViewServicos;
extern HWND hEditPesquisaServicos;
extern HWND hLabelServicosCount;
extern HWND hLabelServicosDetails;
extern HWND hBtnRefreshServicos;
extern HWND hComboFiltroServicos;
extern int g_lvSortCol;
extern int g_lvSortDesc;
#define IDC_CHK_AGRUPAR 6004
#define IDC_CHK_ARVORE 6005
extern int g_lvAgrupar;
extern int g_lvAgruparUI;
extern HWND hChkAgrupar;
extern int g_lvArvore;
extern HWND hChkArvore;
extern HWND hPainelLig;
extern HWND hEditLig;
extern HWND hChkLigAtivas;
extern HWND hLabelLigCount;
extern HWND hListViewLig;
#define IDC_LAN_SCAN 6020
#define IDC_LAN_STATUS 6021
#define IDC_LAN_LIST 6022
#define IDC_LAN_ACEITAR 6023
#define IDC_REDE_MODO_LAN 6030
#define IDC_REDE_MODO_TRACE 6031
#define IDC_REDE_MODO_DNS 6032
#define IDC_TRACE_HOST 6033
#define IDC_TRACE_GO 6034
#define IDC_TRACE_STATUS 6035
#define IDC_TRACE_LIST 6036
#define IDC_TRACE_NOMES 6037
#define IDC_DNS_DOMINIO 6038
#define IDC_DNS_GO 6039
#define IDC_DNS_STATUS 6040
#define IDC_DNS_LIST 6041
#define WM_LAN_SCAN_DONE (WM_APP + 12)
#define WM_TRACE_HOP (WM_APP + 13)
#define WM_TRACE_DONE (WM_APP + 14)
#define WM_DNS_RESULT (WM_APP + 15)
#define LAN_MAX_DEVICES 512
#define LAN_MAX_SCAN_IPS 256
typedef struct
{
    DWORD ip;       /* endereço IPv4 em ordem de rede */
    BYTE mac[6];
    char ipText[16];
    char macText[24];
    char vendor[40]; /* fabricante (OUI) */
    char host[64];   /* nome (DNS inverso) */
    char estado[12]; /* "Conhecido", "NOVO" ou "Este PC" */
    int self;
} LanDevice;
extern HWND hRedeModo[3];
extern HWND hLanScan;
extern HWND hLanAceitar;
extern HWND hLanStatus;
extern HWND hLanList;
extern HWND hTraceLbl;
extern HWND hTraceHost;
extern HWND hTraceGo;
extern HWND hTraceNomes;
extern HWND hTraceStatus;
extern HWND hTraceList;
extern HWND hDnsLbl;
extern HWND hDnsDominio;
extern HWND hDnsGo;
extern HWND hDnsStatus;
extern HWND hDnsList;
extern HANDLE g_lanThread;
extern volatile LONG g_lanScanRunning;
extern LanDevice g_lanDevices[LAN_MAX_DEVICES];
extern int g_lanDeviceCount;
extern ProcessoInfo g_lvProcessos[MAX_PROCESSES];
extern int g_lvTotal;
extern int g_totalProcessosBruto;
extern int totalListaProcessos;
extern PDH_HQUERY hQuery;
extern PDH_HCOUNTER hCounterCPU;
extern PDH_HCOUNTER hCounterCoresCPU[MAX_CORES];
extern PDH_HCOUNTER hCounterDiskRead;
extern PDH_HCOUNTER hCounterDiskWrite;
extern PDH_HCOUNTER hCounterGpu[GPU_ENG_COUNT][MAX_GPU_COUNTERS];
extern int numGpuCounters[GPU_ENG_COUNT];
#define MAX_VRAM_COUNTERS 8
extern PDH_HCOUNTER hCounterCpuFreq;
extern PDH_HCOUNTER hCounterCpuPerf;
extern PDH_HCOUNTER hCounterVram[MAX_VRAM_COUNTERS];
extern int numVramCounters;
extern double g_cpuBaseMhzReg;
extern double ultimoCpuFreqMHz;
extern double ultimoCpuFreqBaseMHz;
extern double ultimoCpuPerfPct;
extern double ultimaVramUsadaMB;
extern double g_vramTotalMB;
extern int g_vramIntegrada;
extern HFONT hFontMonitor;
extern HFONT hFontUI;
extern HMODULE hRichEditLib;
extern NOTIFYICONDATAA nid;
extern int trayIconAtivo;
extern DWORDLONG lastIn;
extern DWORDLONG lastOut;
extern int firstNetworkRead;
extern int numProcessadores;
extern int numNucleosMonitorizados;
extern char ultimoSnapshot[BUFFER_SIZE];
extern double ultimoRamPercent;
extern double ultimoCpuPercent;
extern double ultimoDiskRead;
extern double ultimoDiskWrite;
extern double ultimoDiscoUsoPercent;
extern double ultimoNetDown;
extern double ultimoNetUp;
extern double ultimoGpuPercent;
extern double ultimoGpuCopy;
extern double ultimoGpuEncode;
extern double ultimoGpuDecode;
extern char g_topCpuName[32];
extern double g_topCpuVal;
extern char g_topRamName[32];
extern double g_topRamMB;
extern char g_topNetName[32];
extern double g_topNetBps;
extern IntervaloAlerta intervalosAlerta[MAX_ALERT_RANGES];
extern int totalIntervalosAlerta;
extern int alertaGlobalAtivo;
typedef struct
{
    SYSTEMTIME timestamp;
    char recurso[32];
    double valor;
    double limite;
    char culpado[128];
} AlertaHistoricoItem;
extern AlertaHistoricoItem g_alertHistory[ALERT_HISTORY_MAX];
extern int g_alertHistoryCount;
extern int g_alertCpuAnterior;
extern int g_alertRamAnterior;
extern int g_alertDiscoAnterior;
extern HWND hAlertHistory;
extern HWND hOverlay;
extern int overlayAtivo;
extern int ovPerfilActivo;
extern int ovNumPerfis;
extern OvPerfil ovPerfis[OV_MAX_PERFIS];
#define OV_FONTE_PT (ovPerfis[ovPerfilActivo].fontePt)
#define OV_FONTE_NOME (ovPerfis[ovPerfilActivo].fonteNome)
#define OV_OPACIDADE (ovPerfis[ovPerfilActivo].opacidade)
#define OV_TEMP (ovPerfis[ovPerfilActivo].mostrarTemp)
#define OV_DISCO (ovPerfis[ovPerfilActivo].mostrarDisco)
#define OV_NET (ovPerfis[ovPerfilActivo].mostrarNet)
#define OV_GPU (ovPerfis[ovPerfilActivo].mostrarGpu)
#define OV_PING (ovPerfis[ovPerfilActivo].mostrarPing)
#define OV_VRAM (ovPerfis[ovPerfilActivo].mostrarVram)
#define OV_FREQ (ovPerfis[ovPerfilActivo].mostrarFreq)
#define OV_CLICKTHRU (ovPerfis[ovPerfilActivo].clickThrough)
extern int ovColW;
extern int ovRowH;
extern int ovTotalW;
extern int ovTotalH;
extern ProcessoInfo listaProcessos[MAX_PROCESSES];
extern HistoricoMonitor historico;
#define ID_REMOTE_DASH       1022
#define WM_REMOTE_ACTION     (WM_APP + 40)
#define IDC_CX_GEO_TOGGLE    6055
#define ID_SECURITY_INSP     1023
extern HWND hOverlayToast;

/* Module interfaces (in canonical dependency order) */
#include "modules/00_ui_theme.h"
#include "modules/01_network_status.h"
#include "modules/02_utilities_and_collection.h"
#include "modules/18_disk_health.h"
#include "modules/03_graphics.h"
#include "modules/04_ui_and_tabs.h"
#include "modules/05_processes_and_connections.h"
#include "modules/06_local_network.h"
#include "modules/12_network_extras.h"
#include "modules/07_panels_and_events.h"
#include "modules/08_sessions_logging_alerts.h"
#include "modules/09_style_dialogs.h"
#include "modules/10_overlay.h"
#include "modules/11_window_and_entrypoint.h"
#include "modules/13_services.h"
#include "modules/14_hardware_extras.h"
#include "modules/15_system_info.h"
#include "modules/16_process_tools.h"
#include "modules/17_voice_tts.h"
#include "modules/19_remote_dashboard.h"
#include "modules/20_geo_radar_firewall.h"
#include "modules/21_security_inspector.h"
#include "modules/22_netpro_suite.h"
#include "modules/23_netpro_phase2.h"
#include "modules/24_netpro_phase3.h"
#include "modules/25_command_palette_and_health.h"
#include "modules/26_autopilot_rules.h"
#include "modules/27_syslab_forensics.h"
#include "modules/28_latency_and_proc_inspector.h"
#include "modules/29_timetravel_dvr.h"
#include "modules/30_control_center.h"
#include "modules/31_profiles_bottleneck.h"
#include "modules/32_filewatcher_storage.h"
#include "modules/33_gaming_power_audio.h"
#include "modules/34_forensics_pro.h"
#include "modules/35_window_manager.h"
#include "modules/36_popout_tabs.h"
#include "modules/37_pc_xray.h"
#include "modules/38_constellation.h"
#include "modules/39_local_copilot.h"
#include "modules/40_topology.h"
#include "modules/41_launcher.h"
#include "modules/42_radial_wheel.h"

#endif /* EXOCET_MAIN_H */
