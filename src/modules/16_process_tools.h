#ifndef WINMON_16_PROCESS_TOOLS_H
#define WINMON_16_PROCESS_TOOLS_H

int ProcDefinirPrioridade(DWORD pid, DWORD classe);
DWORD ProcClasseDoIndice(int i);
void ProcAnexarMenuPrioridade(HMENU sub, DWORD atual, UINT idBase);
void MenuContextoProcesso(HWND hwnd, const ProcessoInfo *src);

#endif /* WINMON_16_PROCESS_TOOLS_H */
