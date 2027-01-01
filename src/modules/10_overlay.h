#ifndef EXOCET_10_OVERLAY_H
#define EXOCET_10_OVERLAY_H

void InicializarPerfisOverlay(void);
void GravarPerfisOverlay(void);
void CarregarPerfisOverlay(void);
void AtivarPerfil(int idx);
void AplicarAtributosOverlay(void);
void AplicarClickThrough(void);
BOOL ObterAreaMonitor(int monitorIndex, RECT *workArea);
int ContarMonitores(void);
void MoverOverlayParaMonitorSelecionado(void);
void SnapOverlayAoCanto(void);
void RecalcOverlaySize(void);
void MostrarDialogoConfigOverlay(HWND hwndPai);
void MostrarAlertaAbaixoOverlay(const char *titulo, const char *mensagem);
void CriarOverlay(void);
void FecharOverlay(void);
void ToggleOverlay(void);
void AtivarAlertaOverlay(void);
void AtualizarOverlay(void);
void AtualizarMonitor();

#endif /* EXOCET_10_OVERLAY_H */
