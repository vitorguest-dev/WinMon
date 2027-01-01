#ifndef EXOCET_19_REMOTE_DASHBOARD_H
#define EXOCET_19_REMOTE_DASHBOARD_H

#define ID_REMOTE_DASH       1022
#define ID_WEBHOOK_CONFIG    1035
#define WM_REMOTE_ACTION     (WM_APP + 40)
extern HWND hBtnRemote;
extern HWND hRemoteDlg;
extern volatile LONG g_remRunning;
void RemoteDash_UpdateSnapshot(void);
void RemoteDash_HandleAction(WPARAM wParam, LPARAM lParam);
void RemoteDash_Cleanup(void);
void RemoteDash_OpenDialog(HWND hwndPai);

/* Native Webhooks Engine (Discord / Slack / Telegram / ntfy / Generic JSON) */
void Webhook_LoadConfig(void);
void Webhook_SaveConfig(void);
void Webhook_SendAsync(const char *category, const char *title, const char *message, int forceBypassCooldown);
void Webhook_OpenConfigDialog(HWND hwndParent);

#endif /* EXOCET_19_REMOTE_DASHBOARD_H */
