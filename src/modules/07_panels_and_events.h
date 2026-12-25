#ifndef WINMON_07_PANELS_AND_EVENTS_H
#define WINMON_07_PANELS_AND_EVENTS_H

void RedeLocalMostrar(int visivel);
void RedeLocalRedimensionar(int x, int y, int w, int h);
void CriarPainelRedeLocal(HWND pai);
int RedeLocalComando(HWND hwnd, UINT id, UINT codigo);
void RedeLocalMensagem(UINT msg, WPARAM wParam, LPARAM lParam);
void CriarPainelLigacoes(HWND hwndPai);
void CriarPainelProcessos(HWND hwndPai);
void RedimensionarPainelProcessos(HWND hwndPai);
extern HWND hSettingsThemeBtns[4];
void AtualizarDefinicoesVisibilidade(void);
void RedimensionarDefinicoes(const RECT *content);
void CriarPainelDefinicoes(HWND hwndPai);
void CriarAbas(HWND hwnd);

#endif /* WINMON_07_PANELS_AND_EVENTS_H */
