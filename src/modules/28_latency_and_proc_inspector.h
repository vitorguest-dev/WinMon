#ifndef EXOCET_28_LATENCY_AND_PROC_INSPECTOR_H
#define EXOCET_28_LATENCY_AND_PROC_INSPECTOR_H

#define ID_LATENCY_MONITOR   1028

void LatencyMonitor_Open(HWND hwndParent);
void LatencyMonitor_Cleanup(void);

void DeepProcInspector_Open(HWND hwndParent, DWORD pid, const char *exeName);
void DeepProcInspector_Cleanup(void);

#endif /* EXOCET_28_LATENCY_AND_PROC_INSPECTOR_H */
