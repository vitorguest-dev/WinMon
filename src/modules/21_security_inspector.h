#ifndef WINMON_21_SECURITY_INSPECTOR_H
#define WINMON_21_SECURITY_INSPECTOR_H

#define ID_SECURITY_INSP     1023
extern HWND hBtnSecurity;
extern HWND hSecDlg;
extern int g_secCamActiveCount;
extern int g_secMicActiveCount;
void SecurityInspector_Tick(void);
void SecurityInspector_Open(HWND hwndPai, int initialMode, DWORD inspectPid, const char *inspectExe);
void SecurityInspector_Cleanup(void);

#endif /* WINMON_21_SECURITY_INSPECTOR_H */
