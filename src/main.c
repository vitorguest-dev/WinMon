#include "exocet.h"


const CLSID LOCAL_CLSID_WbemLocator =
    {0x4590f811, 0x1d3a, 0x11d0, {0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};
const IID LOCAL_IID_IWbemLocator =
    {0xdc12a687, 0x737f, 0x11cf, {0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};


WinServiceInfo *g_services = NULL;
DWORD g_servicesCount = 0;
DWORD g_servicesCapacity = 0;

MainUiConfig g_mainConfig = {
    .fonteEdit = {
        .lfHeight = -14,
        .lfWeight = FW_NORMAL,
        .lfCharSet = ANSI_CHARSET,
        .lfOutPrecision = OUT_DEFAULT_PRECIS,
        .lfClipPrecision = CLIP_DEFAULT_PRECIS,
        .lfQuality = CLEARTYPE_QUALITY,
        .lfPitchAndFamily = FIXED_PITCH | FF_MODERN,
        .lfFaceName = "Consolas"},
    .corFundoEdit = RGB(25, 29, 36),
    .corTextoEdit = RGB(226, 232, 240),
    .corFundoGrafico = RGB(27, 31, 39),
    .corGrelhaGrafico = RGB(44, 51, 64),
    .corEixoGrafico = RGB(66, 76, 94),
    .corTextoGrafico = RGB(236, 240, 246),
    .corGraficoCpu = RGB(59, 130, 246),
    .corGraficoRam = RGB(167, 139, 250),
    .corGraficoDiscoRead = RGB(56, 189, 248),
    .corGraficoDiscoWrite = RGB(251, 146, 60),
    .corGraficoNetDown = RGB(52, 211, 153),
    .corGraficoNetUp = RGB(248, 113, 113),
    .corGraficoProcesso = RGB(248, 113, 113),
    .corGraficoCore = RGB(96, 165, 250),
    .corGraficoGpu = RGB(192, 132, 252),
    .espessuraLinhas = 2,
    .mostrarGrelha = 1,
    .mostrarEixos = 1};

TrayConfig g_trayConfig = {
    1, 1, 0, 0, 0, 0, 1, 0};

double limiteCpuPercent = LIMITE_CPU_PERCENT_DEFAULT;
double limiteRamPercent = LIMITE_RAM_PERCENT_DEFAULT;
double limiteDiscoPercent = LIMITE_DISCO_PERCENT_DEFAULT;

FILE *hLogCSV = NULL;
int logAtivo = 0;
ULONGLONG logUltimoTickMs = 0; /* instante da ultima linha gravada */
char logNomeFicheiro[MAX_PATH] = {0};

int numZonasTemp = 0;
double tempAtual[MAX_TEMP_ZONAS];
char tempNome[MAX_TEMP_ZONAS][64];

ULONGLONG ultimoBalloonTick = 0;

ProcessoCpuHistorico historicoCpu[MAX_HISTORICO];
int totalHistorico = 0;
ULONGLONG lastSystemTime = 0;

HWND hMainWindow = NULL;
HWND hEdit = NULL;
HWND hTab = NULL;
HWND hDashboard = NULL;
HWND hNav[NUM_ABAS] = {NULL};
HWND hAppTitle = NULL;
HWND hAppSubtitle = NULL;
HWND hAppStatus = NULL;
HWND hBtnOverlay = NULL;
HWND hBtnInterval = NULL;
HWND hBtnEstiloMain = NULL;
HWND hGraphCPU = NULL;
HWND hGraphRAM = NULL;
HWND hGraphTemp = NULL;
HWND hGraphDisk = NULL;
HWND hGraphNet = NULL;
HWND hGraphGPU = NULL;
HWND hGraphProcesses = NULL;
HWND hEditEnergia = NULL;
HWND hEditVentoinhas = NULL;
HWND hEditSistema = NULL;

/* --- Painel de processos full (aba Processos) --- */
HWND hPainelProcessos = NULL;  /* container panel */
HWND hListViewProc = NULL;     /* ListView com todos os processos */
HWND hEditPesquisaProc = NULL; /* caixa de pesquisa */
HWND hLabelProcCount = NULL;


HWND hSettingsTitle = NULL;
HWND hBtnSettingsCredits = NULL;
HWND hBtnSettingsExit = NULL;
HWND hSettingsFeaturesTitle = NULL;
HWND hSettingsFeaturesEdit = NULL;
HWND hSettingsHeaders[SETTINGS_SECTIONS] = {NULL};
HWND hSettingsActions[SETTINGS_SECTIONS][4] = {{NULL}};
int g_settingsOpen[SETTINGS_SECTIONS] = {1, 1, 1, 1, 1, 1};

HWND hPainelServicos = NULL;
HWND hListViewServicos = NULL;
HWND hEditPesquisaServicos = NULL;
HWND hLabelServicosCount = NULL;
HWND hLabelServicosDetails = NULL;
HWND hBtnRefreshServicos = NULL;
HWND hComboFiltroServicos = NULL;

/* estado de ordenação do ListView */
int g_lvSortCol = 1;  /* 0=Nome,1=PID,2=CPU,3=RAM,4=Download,5=Upload */
int g_lvSortDesc = 1;

int g_lvAgrupar = 0;    /* 1 = vista agrupada */
int g_lvAgruparUI = -1; /* ultimo estado refletido na UI */
HWND hChkAgrupar = NULL;
int g_lvArvore = 0; /* 1 = vista em arvore pai/filho (exclusiva do agrupamento) */
HWND hChkArvore = NULL;

/* aba Ligacoes */
HWND hPainelLig = NULL;     /* label "Filtrar" */
HWND hEditLig = NULL;       /* caixa de filtro */
HWND hChkLigAtivas = NULL;  /* "Apenas estabelecidas" */
HWND hLabelLigCount = NULL; /* "N de M ligacoes" */
HWND hListViewLig = NULL;


HWND hRedeModo[3] = {NULL, NULL, NULL};
HWND hLanScan = NULL;
HWND hLanAceitar = NULL;
HWND hLanStatus = NULL;
HWND hLanList = NULL;
HWND hTraceLbl = NULL;
HWND hTraceHost = NULL;
HWND hTraceGo = NULL;
HWND hTraceNomes = NULL;
HWND hTraceStatus = NULL;
HWND hTraceList = NULL;
HWND hDnsLbl = NULL;
HWND hDnsDominio = NULL;
HWND hDnsGo = NULL;
HWND hDnsStatus = NULL;
HWND hDnsList = NULL;
HANDLE g_lanThread = NULL;
volatile LONG g_lanScanRunning = 0;
LanDevice g_lanDevices[LAN_MAX_DEVICES];
int g_lanDeviceCount = 0;


/* snapshot filtrado para o ListView */
ProcessoInfo g_lvProcessos[MAX_PROCESSES];
int g_lvTotal = 0;

/* total bruto antes de filtrar (para o label) */
int g_totalProcessosBruto = 0;
int totalListaProcessos = 0;

PDH_HQUERY hQuery = NULL;
PDH_HCOUNTER hCounterCPU = NULL;
PDH_HCOUNTER hCounterCoresCPU[MAX_CORES];
PDH_HCOUNTER hCounterDiskRead = NULL;
PDH_HCOUNTER hCounterDiskWrite = NULL;
/* Contadores PDH separados por tipo de engine GPU */
PDH_HCOUNTER hCounterGpu[GPU_ENG_COUNT][MAX_GPU_COUNTERS];
int numGpuCounters[GPU_ENG_COUNT] = {0, 0, 0, 0};
PDH_HCOUNTER hCounterCpuFreq = NULL; /* \Processor Information(_Total)\Processor Frequency */
PDH_HCOUNTER hCounterCpuPerf = NULL; /* \Processor Information(_Total)\% Processor Performance */
PDH_HCOUNTER hCounterVram[MAX_VRAM_COUNTERS];
int numVramCounters = 0;
double g_cpuBaseMhzReg = 0.0;     /* ~MHz do registry (fallback da frequencia base) */
double ultimoCpuFreqMHz = 0.0;    /* 0 = indisponivel */
double ultimoCpuFreqBaseMHz = 0.0;
double ultimoCpuPerfPct = 0.0;    /* % Processor Performance (100 = frequencia base) */
double ultimaVramUsadaMB = -1.0;  /* < 0 = indisponivel */
double g_vramTotalMB = 0.0;       /* 0 = desconhecido */
int g_vramIntegrada = 0;          /* 1 = GPU integrada (memoria dedicada + partilhada) */

HFONT hFontMonitor = NULL;
HFONT hFontUI = NULL;
HMODULE hRichEditLib = NULL;

NOTIFYICONDATAA nid;
int trayIconAtivo = 0;

DWORDLONG lastIn = 0;
DWORDLONG lastOut = 0;
int firstNetworkRead = 1;

int numProcessadores = 1;
int numNucleosMonitorizados = 0;

char ultimoSnapshot[BUFFER_SIZE];
double ultimoRamPercent = 0.0;
double ultimoCpuPercent = 0.0;
double ultimoDiskRead = 0.0;
double ultimoDiskWrite = 0.0;
double ultimoDiscoUsoPercent = 0.0;
double ultimoNetDown = 0.0;
double ultimoNetUp = 0.0;
double ultimoGpuPercent = 0.0; /* 3D - usado no overlay */
double ultimoGpuCopy = 0.0;
double ultimoGpuEncode = 0.0;
double ultimoGpuDecode = 0.0;

char g_topCpuName[32] = {0};
double g_topCpuVal = 0.0;
char g_topRamName[32] = {0};
double g_topRamMB = 0.0;
char g_topNetName[32] = {0};
double g_topNetBps = 0.0;

IntervaloAlerta intervalosAlerta[MAX_ALERT_RANGES];
int totalIntervalosAlerta = 0;
int alertaGlobalAtivo = 0;


AlertaHistoricoItem g_alertHistory[ALERT_HISTORY_MAX];
int g_alertHistoryCount = 0;
int g_alertCpuAnterior = 0;
int g_alertRamAnterior = 0;
int g_alertDiscoAnterior = 0;
HWND hAlertHistory = NULL;

HWND hOverlay = NULL;
int overlayAtivo = 0;

int ovPerfilActivo = 0;
int ovNumPerfis = 0;
OvPerfil ovPerfis[OV_MAX_PERFIS];


int ovColW = 120;
int ovRowH = 0;
int ovTotalW = 0;
int ovTotalH = 0;

ProcessoInfo listaProcessos[MAX_PROCESSES];
HistoricoMonitor historico;


HWND hOverlayToast = NULL;
