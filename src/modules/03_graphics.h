#ifndef EXOCET_03_GRAPHICS_H
#define EXOCET_03_GRAPHICS_H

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
void ObterFaixaGrafico(GraphType type, int *start, int *count);
void ResetGraphView(GraphType type);
void ZoomGraph(GraphType type, int delta, int anchorX, int graphWidth);
extern HFONT g_hValueFont;
extern int g_dashShowRawLog;
LRESULT CALLBACK DashboardProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
void PaintGraph(HWND hwnd, HDC hdc, GraphType type);
LRESULT CALLBACK GraphProc(HWND hwnd, UINT msg,
                           WPARAM wParam, LPARAM lParam);
HWND CriarGrafico(HWND parent, GraphType type);
ProcessoSerieHistorico *EncontrarSerieProcesso(DWORD pid, int criar);
void AtualizarHistoricoProcessos(void);
LRESULT CALLBACK ProcessDetailProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
void AbrirDetalheProcesso(DWORD pid, const char *nome);

#endif /* EXOCET_03_GRAPHICS_H */
