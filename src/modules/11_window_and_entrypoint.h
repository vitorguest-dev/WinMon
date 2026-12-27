#ifndef WINMON_11_WINDOW_AND_ENTRYPOINT_H
#define WINMON_11_WINDOW_AND_ENTRYPOINT_H

void AplicarVisibilidadeModoNormal(void);
void ToggleCompactMode(void);
void AtualizarCompacto(void);
LRESULT CALLBACK CompactProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
void MostrarDialogoHistoricoAlertas(HWND hwndPai);
void MostrarDialogoCreditos(HWND hwndPai);

#endif /* WINMON_11_WINDOW_AND_ENTRYPOINT_H */
