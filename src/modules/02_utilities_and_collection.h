#ifndef WINMON_02_UTILITIES_AND_COLLECTION_H
#define WINMON_02_UTILITIES_AND_COLLECTION_H

void EnviarBalloon(const char *titulo, const char *msg);
void AlertaLimparFicheiro(void);
void CarregarHistoricoAlertas(void);
void RegistarEventoAlerta(const char *recurso, double valor, double limite, const char *culpado);
void AtualizarHistoricoAlertas(void);
void AdicionarHistorico(double cpu, double ram, double temp,
                               double diskRead, double diskWrite,
                               double netDown, double netUp, double gpu,
                               double gpuCopy, double gpuEncode, double gpuDecode);
void MonitorarSistema(char *buffer, size_t size, size_t *offset);
void CpuFreqInicializar(void);
void GpuMemInicializar(void);
void FormatarMemMB(double mb, char *out, size_t n);
void TextoVramCurto(char *out, size_t n);
void MonitorarCPU(char *buffer, size_t size, size_t *offset);
void MonitorarDiscoIO(char *buffer, size_t size, size_t *offset);
void MonitorarRAM(char *buffer, size_t size, size_t *offset);
void MonitorarDiscos(char *buffer, size_t size, size_t *offset);
void MonitorarRede(char *buffer, size_t size, size_t *offset);
void MonitorarLatenciaWifi(char *buffer, size_t size, size_t *offset);
void MonitorarGPU(char *buffer, size_t size, size_t *offset);
void MonitorarProcessos(char *buffer, size_t size, size_t *offset);
typedef enum GraphType GraphType;
void DesenharBotaoNavegacao(const DRAWITEMSTRUCT *dis);

#endif /* WINMON_02_UTILITIES_AND_COLLECTION_H */
