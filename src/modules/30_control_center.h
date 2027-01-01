#ifndef EXOCET_30_CONTROL_CENTER_H
#define EXOCET_30_CONTROL_CENTER_H

#define ID_CONTROL_CENTER 1030

void ControlCenter_Open(HWND hwndParent, int initialTab);
void ControlCenter_OnDeviceChange(WPARAM wParam, LPARAM lParam);
void ControlCenter_Cleanup(void);

#endif /* EXOCET_30_CONTROL_CENTER_H */
