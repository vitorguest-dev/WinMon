#ifndef WINMON_09_STYLE_DIALOGS_H
#define WINMON_09_STYLE_DIALOGS_H

void MostrarDialogoEstiloPrincipal(HWND hwndPai);
void MostrarDialogoConfigTray(HWND hwndPai);
void VerificarAlertasBalloon(void);
void InicializarTemperaturaCPU(void);
void LerTemperaturaCPU(char *buffer, size_t size, size_t *offset);
void TerminarWMI(void);

#endif /* WINMON_09_STYLE_DIALOGS_H */
