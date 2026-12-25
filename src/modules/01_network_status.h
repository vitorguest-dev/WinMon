#ifndef WINMON_01_NETWORK_STATUS_H
#define WINMON_01_NETWORK_STATUS_H

#define PING_ALVOS 3
#define PING_PAINEL_ALTURA_MIN 480
typedef struct
{
    int ativo;
    int alvo;
    int semGateway;
    char alvoNome[48];
    double ultimoMs; /* NAN = sem dados, -1 = pacote perdido */
    double minMs;
    double maxMs;
    double mediaMs;
    double jitterMs;
    unsigned long enviados;
    unsigned long recebidos;
    double perdaJanela; /* % nos ultimos PING_JANELA pacotes */
} PingEstado;
typedef struct
{
    int adaptador;
    int ligado;
    char ssid[64];
    char adaptadorNome[96];
    int qualidade; /* 0..100 */
    double dbm;    /* estimativa a partir da qualidade */
    ULONG rxKbps;
    ULONG txKbps;
    int phy;
    int auth;
} WifiEstado;
extern volatile LONG g_pingAlvoIdx;
extern RECT g_pingTitleRect;
extern const char *const g_pingAlvoNome[PING_ALVOS];
void PingCiclarAlvo(void);
const char *WifiPhyNome(int phy);
const char *WifiAuthNome(int auth);
void PingWifiIniciar(void);
void PingWifiParar(void);
void PingWifiObter(PingEstado *p, WifiEstado *w);
extern int abaAtual;
extern const UINT intervalosAtualizacao[4];
extern UINT intervaloAtualizacaoMs;
extern double processoCpuAtual;
extern double processoRamAtual;
extern double coresCpuAtuais[MAX_CORES];
extern double processoCpuTop[HISTORICO_PONTOS];
extern double processoRamTop[HISTORICO_PONTOS];
extern ProcessoSerieHistorico g_processSeries[MAX_PROCESS_SERIES];
extern int g_processSeriesCount;
extern DWORD g_processDetailPid;
extern char g_processDetailName[MAX_PATH];
extern HWND hProcessDetail;
extern HWND hBtnGraphPNG;
extern HWND hCompact;
#define COMPACT_WIDTH 360
#define COMPACT_HEIGHT 160
extern int g_compactMode;
extern LONG_PTR g_normalStyle;
extern LONG_PTR g_normalExStyle;
extern RECT g_normalRect;
typedef struct
{
    ULONGLONG tickMs;
    SYSTEMTIME timestamp;
    double cpu, ram, temp;
} WinMonSample;
typedef struct
{
    ULONGLONG tickMs;
    SYSTEMTIME timestamp;
    char texto[128];
} WinMonMarker;
typedef struct
{
    ULONGLONG inicioTickMs;
    unsigned long amostras;
    double somaCpu, somaRam, somaTemp;
    double maxCpu, maxRam, maxTemp;
    double minCpu, minRam, minTemp;
    unsigned long alertas;
} WinMonSessionStats;
extern WinMonSessionStats g_session;
extern WinMonSample *g_sessionSamples;
extern size_t g_sessionSampleCount;
extern WinMonMarker g_sessionMarkers[SESSION_MAX_MARKERS];
extern size_t g_sessionMarkerCount;
extern CRITICAL_SECTION g_sessionLock;
extern int g_sessionLockReady;
extern int g_processHistoryPos;
extern int g_processHistoryCount;
typedef struct
{
    int visible;
    int endOffset;
    int dragging;
    int dragX;
    int dragStartEnd;
    int hoverX;
    int isHovering;
} GraphViewState;
extern GraphViewState g_graphViews[7];
extern int ovMonitorIndex;
#define OVERLAY_ALERT_TIMER 9001
#define OVERLAY_ALERT_MS 5000
extern ULONGLONG overlayAlertaAteTick;
extern int overlayAlertaVisivel;
extern int alertaGlobalAnterior;
BOOL SelecionarCor(HWND hwndPai, COLORREF *corAtual);
BOOL SelecionarFonte(HWND hwndPai, LOGFONTA *lf);
int AppendFormat(char *buffer, size_t capacity, size_t *offset,
                        const char *format, ...);
void InicializarBuffer(char *buffer, size_t capacity, size_t *offset);
void FormatarBytes(double bytes, char *buffer, size_t size);
ULONGLONG FileTimeToU64(FILETIME ft);
ProcessoCpuHistorico *EncontrarHistorico(DWORD pid);
void RegistarAlerta(long inicio, long fim);
int CompararProcessosPorRAM(const void *a, const void *b);
int CompararProcessosPorCPU(const void *a, const void *b);
int HistoricoIndex(int offset);
double ObterTemperaturaMaxima(void);
#define ALERTAS_FICHEIRO "winmon_alertas.csv"
extern unsigned g_alertHistoryRev;
void CaminhoDados(const char *nome, char *out, size_t n);
const char *WinMonIniPath(void);
void AlertaAdicionarMemoria(const AlertaHistoricoItem *novo);
void AlertaGuardarNoFicheiro(const AlertaHistoricoItem *it);

#endif /* WINMON_01_NETWORK_STATUS_H */
