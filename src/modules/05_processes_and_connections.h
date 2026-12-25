#ifndef WINMON_05_PROCESSES_AND_CONNECTIONS_H
#define WINMON_05_PROCESSES_AND_CONNECTIONS_H

void ParaMinusculas(char *dst, size_t n, const char *src);
void FiltrarListaProcessos(void);
void AtualizarLabelContagemProc(void);
void SincronizarUIAgrupamento(void);
void MostrarInstanciasGrupo(const char *nome);
void CopiarTextoClipboard(HWND hwnd, const char *txt);
void MenuContextoGrupo(HWND hwnd, const ProcessoInfo *grupo);
void AtualizarListViewProcessos(void);
void LvProcGetDispInfo(NMLVDISPINFOA *pdi);
void LvProcColumnClick(int col);
#define IDC_EDIT_PESQUISA_CX 6010
#define IDC_LISTVIEW_CX 6011
#define IDC_LABEL_CX_COUNT 6012
#define IDC_CHK_CX_ATIVAS 6013
#define MAX_CONEXOES 6000
typedef struct
{
    BYTE udp;          /* 0 = TCP, 1 = UDP */
    BYTE v6;           /* 1 = IPv6 */
    BYTE estabelecida; /* TCP ESTABLISHED */
    DWORD estado;      /* MIB_TCP_STATE (0 em UDP) */
    DWORD pid;
    char proc[64];
    char local[72];  /* "ip:porta" */
    char remoto[72]; /* "ip:porta" ou "*" */
    char dns[256];
    BYTE portaIncomum;
} ConexaoInfo;
extern ConexaoInfo g_conexoes[MAX_CONEXOES];
extern int g_conexoesTotal;
extern int g_cxIdx[MAX_CONEXOES];
extern int g_cxVisiveis;
extern CRITICAL_SECTION g_cxDnsLock;
extern int g_cxDnsLockReady;
extern volatile LONG g_cxDnsThreads;
int CxExtrairIP(const char *endpoint, char *ip, size_t n);
const char *CxDnsNome(const char *endpoint);
void CxVerificarNovasLigacoes(void);
void ConexoesRecolher(void);
const char *CxProtoTxt(const ConexaoInfo *c);
int CxPassaFiltro(const ConexaoInfo *c, const char *filtroLow, int soEstabelecidas);
void AtualizarLigacoes(void);
void LvLigGetDispInfo(NMLVDISPINFOA *pdi);
void LvLigColumnClick(int col);
void MostrarLigacoesDoProcesso(const char *exe);
void AbrirDetalheLigacao(int visIdx);
void MenuContextoLigacao(HWND hwnd, int visIdx);

#endif /* WINMON_05_PROCESSES_AND_CONNECTIONS_H */
