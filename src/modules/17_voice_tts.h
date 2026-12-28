#ifndef WINMON_17_VOICE_TTS_H
#define WINMON_17_VOICE_TTS_H

#define ID_VOICE_COMMS 1036

void TtsIniciar(void);
void TtsTerminar(void);
int TtsEstaAtivo(void);
void TtsAtualizarBotaoUI(void);
void TtsCarregarConfig(void);
void TtsLerResumoAgora(void);
void TtsAnunciarNovoDispositivoLan(int count);
int TtsRegistrarProcessoRede(const char *proc);
void TtsAnunciarNovasConexoes(const char *proc, DWORD pid, const char *remoto,
                                     int portaIncomum, int novoApp, int extraCount);
void TtsAgendarPesquisa(const char *area, const char *keyword, int count);
void TtsExecutarPesquisaPendente(void);
void TtsAnunciarServico(const char *serviceName, const char *action);
void TtsAnunciarDrive(char letter, int connected);
void TtsAnunciarAcao(const char *text);
void TtsProximaVoz(void);
void TtsMostrarMenuVozes(HWND hwndPai);
void TtsToggle(void);
const char *UiNomeAbaLocalizado(int indice);
void TtsAnunciarAba(int indice);
void TtsTickMonitor(void);
void MostrarDialogoConfigVoz(HWND hwndPai);
void TtsAbrirCommsConsole(HWND hwndPai);
void TtsCommsCleanup(void);
void TtsTriggerPtt(void);
void TtsOnPttResult(void);
int TtsIsPttListening(void);
int TtsHasActiveHudCaption(void);
int TtsGetHudCaption(char *outBuf, size_t outSize, int *isListeningOut, int *isAlertOut);

#endif /* WINMON_17_VOICE_TTS_H */
