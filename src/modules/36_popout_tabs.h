#ifndef EXOCET_36_POPOUT_TABS_H
#define EXOCET_36_POPOUT_TABS_H

#define ID_POPOUT_CURRENT    1038
#define ID_POPOUT_REDOCK_ALL 1039
#define ID_POPOUT_TAB_BASE   1040 /* 1040..1048 -> tabs 0..8 */

extern HWND hBtnPopout;

int  Popout_CanDetachTab(int tabIdx);
int  Popout_IsTabDetached(int tabIdx);
int  Popout_AnyGraphDetached(void);
void Popout_DetachTab(int tabIdx);
void Popout_RedockTab(int tabIdx);
void Popout_ToggleTab(int tabIdx);
void Popout_FocusTab(int tabIdx);
void Popout_RedockAll(void);
void Popout_HandleNavContextMenu(HWND hwndMain, HWND hwndTarget, int xScreen, int yScreen);
void Popout_ApplyThemeAll(void);
void Popout_Cleanup(void);

#endif /* EXOCET_36_POPOUT_TABS_H */
