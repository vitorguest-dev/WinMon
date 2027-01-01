#ifndef EXOCET_13_SERVICES_H
#define EXOCET_13_SERVICES_H

void WM_ServicesCreatePanel(HWND hwndPai);
void WM_ServicesShow(int visible);
void WM_ServicesLayout(const RECT *rc);
BOOL WM_ServicesRefreshPanel(void);
int WM_ServicesCommand(
    HWND hwnd,
    UINT id,
    UINT codigo);
void WM_ServicesCleanup(void);

#endif /* EXOCET_13_SERVICES_H */
