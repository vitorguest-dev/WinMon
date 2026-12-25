#ifndef WINMON_08_SESSIONS_LOGGING_ALERTS_H
#define WINMON_08_SESSIONS_LOGGING_ALERTS_H

void SessaoIniciar(void);
void SessaoAdicionarAmostra(double cpu, double ram, double temp);
void SessaoAdicionarMarcador(const char *texto);
void SessaoExportarRelatorio(void);
void SessaoResetar(void);
void MostrarAjudaAtalhos(HWND hwndPai);
void IniciarLogCSV(void);
void FecharLogCSV(void);
void EscreverLinhaLog(void);
#define INI_FICHEIRO WinMonIniPath()
void AtualizarTextoIntervalo(void);
void CiclarIntervaloAtualizacao(void);
void CarregarConfigVisual(void);
void GravarConfigVisual(void);
void CarregarConfigTray(void);
void GravarConfigTray(void);
void CarregarConfigIni(void);
void GravarConfigIni(void);
void DefinirAgrupamentoProcessos(int ligado, int persistir);
void DefinirArvoreProcessos(int ligado, int persistir);
void MostrarDialogoAlertas(HWND hwndPai);

#endif /* WINMON_08_SESSIONS_LOGGING_ALERTS_H */
