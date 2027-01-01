#ifndef EXOCET_11_WINDOW_AND_ENTRYPOINT_H
#define EXOCET_11_WINDOW_AND_ENTRYPOINT_H

void AplicarVisibilidadeModoNormal(void);
void ToggleCompactMode(void);
void AtualizarCompacto(void);
LRESULT CALLBACK CompactProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
void MostrarDialogoHistoricoAlertas(HWND hwndPai);
void MostrarDialogoCreditos(HWND hwndPai);

#endif /* EXOCET_11_WINDOW_AND_ENTRYPOINT_H */
