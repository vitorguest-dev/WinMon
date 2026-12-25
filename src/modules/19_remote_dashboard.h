#ifndef WINMON_19_REMOTE_DASHBOARD_H
#define WINMON_19_REMOTE_DASHBOARD_H

#define ID_REMOTE_DASH       1022
#define WM_REMOTE_ACTION     (WM_APP + 40)
extern HWND hBtnRemote;
extern HWND hRemoteDlg;
extern volatile LONG g_remRunning;
void RemoteDash_UpdateSnapshot(void);
void RemoteDash_HandleAction(WPARAM wParam, LPARAM lParam);
void RemoteDash_Cleanup(void);
void RemoteDash_OpenDialog(HWND hwndPai);

#endif /* WINMON_19_REMOTE_DASHBOARD_H */
