#ifndef WINMON_35_WINDOW_MANAGER_H
#define WINMON_35_WINDOW_MANAGER_H

#define ID_WINDOW_MANAGER    1035
#define ID_WM_AUTOTILE_CMD   1036
#define ID_WM_SOLO_CMD       1037
#define HOTKEY_ID_PIN_WIN    6
#define HOTKEY_MOD_PIN_WIN   (MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT)
#define HOTKEY_VK_PIN_WIN    'T'

void WindowManager_Open(HWND hwndParent);
void WindowManager_TogglePinForeground(void);
void WindowManager_AutoTileCurrentMonitor(void);
void WindowManager_FocusModeSolo(HWND keepHwnd);
void WindowManager_Cleanup(void);

#endif /* WINMON_35_WINDOW_MANAGER_H */
