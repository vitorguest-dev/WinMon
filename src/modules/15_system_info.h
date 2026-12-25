#ifndef WINMON_15_SYSTEM_INFO_H
#define WINMON_15_SYSTEM_INFO_H

void SistemaInfoCriar(HWND parent);
void SistemaInfoAtualizar(void);
void SistemaInfoMostrar(int indice);
void SistemaInfoLayout(const RECT *rc);
void SistemaInfoMensagem(LPARAM lParam);

#endif /* WINMON_15_SYSTEM_INFO_H */
