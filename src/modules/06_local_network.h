#ifndef WINMON_06_LOCAL_NETWORK_H
#define WINMON_06_LOCAL_NETWORK_H

#define REDE_MODO_LAN 0
#define REDE_MODO_TRACE 1
#define REDE_MODO_DNS 2
#define TRACE_SONDAS 3
extern int g_redeModo;
extern int g_redeVisivel;
void RedeMostrarCtl(HWND h, int on);
HWND RedeCriarCtl(HWND pai, const char *cls, const char *txt, DWORD estilo, DWORD estiloEx, int id);
HWND RedeCriarLista(HWND pai, int id);
void RedeAddCol(HWND lv, int idx, const char *nome, int larg, int fmt);
void LanScanConcluido(void);
void LanAceitarNovos(void);
void LanIniciarPesquisa(HWND hwndPai);
typedef struct
{
    int hop;
    int atingido;
    int soNome; /* 1: apenas atualiza o nome de um salto ja listado */
    char ip[16];
    char nome[96];
    int ms[TRACE_SONDAS]; /* <0: sem resposta */
} TraceHopMsg;
void TraceMostrarHop(const TraceHopMsg *m);
void TraceIniciarOuParar(HWND hwnd);
void TraceConcluido(int codigo);
typedef struct
{
    int idx;
    int falhas;
    int tentativas;
    int ok;
    double primeira, media, mn, mx; /* ms; primeira/media <0: sem dados */
    char resposta[20];
} DnsResultado;
void DnsIniciar(HWND hwnd);
void DnsMostrarResultado(DnsResultado *r);

#endif /* WINMON_06_LOCAL_NETWORK_H */
