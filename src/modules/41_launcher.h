#ifndef EXOCET_41_LAUNCHER_H
#define EXOCET_41_LAUNCHER_H

#define EXOCET_APP_VERSION "10.8.0"

typedef enum
{
    LAUNCH_MODE_NORMAL = 0,
    LAUNCH_MODE_OVERLAY = 1,
    LAUNCH_MODE_COMPACT = 2,
    LAUNCH_MODE_TRAY = 3,
    LAUNCH_MODE_CSV_LOG = 4,
    LAUNCH_MODE_OVERLAY_CSV = 5,
    LAUNCH_MODE_TAB_PROCESSES = 6,
    LAUNCH_MODE_TAB_CONNECTIONS = 7,
    LAUNCH_MODE_COUNT = 8
} ExocetLaunchMode;

typedef struct
{
    int shouldStart;       /* 1 = launch main window, 0 = exit */
    int elevatedRestart;   /* 1 = restarted elevated via UAC */
    ExocetLaunchMode mode; /* selected startup option */
} ExocetLaunchResult;

int ExocetIsRunningAsAdmin(void);
ExocetLaunchResult ExocetShowLauncher(HINSTANCE hInstance,
                                      const char *lpCmdLine,
                                      int defaultOverlay,
                                      HANDLE *pInstanceMutex);

#endif /* EXOCET_41_LAUNCHER_H */
