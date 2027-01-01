#include "../exocet.h"

/* ========================================================================= */
/* 32_filewatcher_storage.c                                                  */
/*   EXOCET: File Watcher & Safe Storage Cleanup Lab (Ctrl+H)                */
/*   Tab 0: Real-Time Folder Activity Watcher (ReadDirectoryChangesW)        */
/*   Tab 1: Safe Storage & Cleanup Lab (Read-only scan + explicit confirm)   */
/* ========================================================================= */

#define SLAB_WND_CLASS      "ExocetStorageLabClass"
#define WM_SLAB_FILE_EV     (WM_APP + 62)

#define IDC_SLAB_TAB0       9500
#define IDC_SLAB_TAB1       9501
#define IDC_SLAB_PATH       9502
#define IDC_SLAB_PRESET_TMP 9503
#define IDC_SLAB_PRESET_DL  9504
#define IDC_SLAB_PRESET_APP 9505
#define IDC_SLAB_START_STOP 9506
#define IDC_SLAB_CLEAR      9507
#define IDC_SLAB_EXPORT     9508
#define IDC_SLAB_FW_LIST    9509
#define IDC_SLAB_STATUS     9510

#define IDC_SLAB_SCAN_BTN   9520
#define IDC_SLAB_CLEAN_BTN  9521
#define IDC_SLAB_CL_LIST    9522

typedef struct
{
    char timeStr[16];
    char action[16];
    char filePath[MAX_PATH];
} SlabFileEvent;

typedef struct
{
    const char *name;
    char dirPath[MAX_PATH];
    int isRecycleBin;
    ULONGLONG bytes;
    DWORD files;
    int scanned;
} SlabCleanupCat;

#define SLAB_CLEAN_CATS 6
static SlabCleanupCat g_slabCats[SLAB_CLEAN_CATS];

static HWND g_hSlabWnd = NULL;
static HWND g_hSlabTab[2] = {NULL};
static HWND g_hSlabPath = NULL;
static HWND g_hSlabBtnPreset[3] = {NULL};
static HWND g_hSlabBtnWatch = NULL;
static HWND g_hSlabBtnClear = NULL;
static HWND g_hSlabBtnExport = NULL;
static HWND g_hSlabFwList = NULL;
static HWND g_hSlabStatus = NULL;
static HWND g_hSlabBtnScan = NULL;
static HWND g_hSlabBtnClean = NULL;
static HWND g_hSlabClList = NULL;

static int g_slabTab = 0;
static HANDLE g_slabWatchThread = NULL;
static HANDLE g_slabStopEvent = NULL;
static volatile LONG g_slabWatching = 0;
static char g_slabWatchDir[MAX_PATH] = {0};
static int g_slabEventCount = 0;

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

static void SlabAddCol(HWND hLv, int idx, const char *title, int w, int fmt)
{
    LVCOLUMNA c;
    ZeroMemory(&c, sizeof(c));
    c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
    c.pszText = (LPSTR)title;
    c.cx = w;
    c.fmt = fmt;
    c.iSubItem = idx;
    ListView_InsertColumn(hLv, idx, &c);
}

static void SlabFormatSize(ULONGLONG bytes, char *out, size_t outSz)
{
    if (bytes >= 1073741824ULL)
        snprintf(out, outSz, "%.2f GB", (double)bytes / 1073741824.0);
    else if (bytes >= 1048576ULL)
        snprintf(out, outSz, "%.2f MB", (double)bytes / 1048576.0);
    else if (bytes >= 1024ULL)
        snprintf(out, outSz, "%.1f KB", (double)bytes / 1024.0);
    else
        snprintf(out, outSz, "%llu B", (unsigned long long)bytes);
}

/* ------------------------------------------------------------------------- */
/* Tab 0: Overlapped ReadDirectoryChangesW Watcher                           */
/* ------------------------------------------------------------------------- */

static DWORD WINAPI SlabWatcherThread(LPVOID param)
{
    HWND targetWnd = (HWND)param;
    WCHAR wDir[MAX_PATH];
    HANDLE hDir;
    BYTE buf[16384];
    OVERLAPPED ov;
    HANDLE hIoEv;

    MultiByteToWideChar(CP_ACP, 0, g_slabWatchDir, -1, wDir, MAX_PATH);
    hDir = CreateFileW(wDir, FILE_LIST_DIRECTORY,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    if (hDir == INVALID_HANDLE_VALUE)
    {
        InterlockedExchange(&g_slabWatching, 0);
        return 0;
    }

    hIoEv = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!hIoEv)
    {
        CloseHandle(hDir);
        InterlockedExchange(&g_slabWatching, 0);
        return 0;
    }

    while (InterlockedCompareExchange(&g_slabWatching, 0, 0) != 0)
    {
        DWORD bytesRet = 0;
        HANDLE waits[2];
        DWORD wr;

        ZeroMemory(&ov, sizeof(ov));
        ResetEvent(hIoEv);
        ov.hEvent = hIoEv;

        if (!ReadDirectoryChangesW(hDir, buf, sizeof(buf), TRUE,
                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                NULL, &ov, NULL))
        {
            break;
        }

        waits[0] = g_slabStopEvent;
        waits[1] = hIoEv;
        wr = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (wr == WAIT_OBJECT_0)
        {
            CancelIo(hDir);
            break;
        }
        if (wr == WAIT_OBJECT_0 + 1)
        {
            if (GetOverlappedResult(hDir, &ov, &bytesRet, FALSE) && bytesRet > 0)
            {
                DWORD offset = 0;
                for (;;)
                {
                    FILE_NOTIFY_INFORMATION *fni = (FILE_NOTIFY_INFORMATION *)(buf + offset);
                    SlabFileEvent *ev = (SlabFileEvent *)calloc(1, sizeof(SlabFileEvent));
                    if (ev)
                    {
                        SYSTEMTIME st;
                        int nchars = (int)(fni->FileNameLength / sizeof(WCHAR));
                        char relName[MAX_PATH] = {0};
                        GetLocalTime(&st);
                        snprintf(ev->timeStr, sizeof(ev->timeStr), "%02d:%02d:%02d",
                                 st.wHour, st.wMinute, st.wSecond);
                        switch (fni->Action)
                        {
                        case FILE_ACTION_ADDED:            strcpy_s(ev->action, sizeof(ev->action), "CREATED"); break;
                        case FILE_ACTION_REMOVED:          strcpy_s(ev->action, sizeof(ev->action), "DELETED"); break;
                        case FILE_ACTION_MODIFIED:         strcpy_s(ev->action, sizeof(ev->action), "MODIFIED"); break;
                        case FILE_ACTION_RENAMED_OLD_NAME: strcpy_s(ev->action, sizeof(ev->action), "RENAMED_FROM"); break;
                        case FILE_ACTION_RENAMED_NEW_NAME: strcpy_s(ev->action, sizeof(ev->action), "RENAMED_TO"); break;
                        default:                           strcpy_s(ev->action, sizeof(ev->action), "CHANGED"); break;
                        }
                        if (nchars > 0)
                        {
                            int copied = WideCharToMultiByte(CP_ACP, 0, fni->FileName, nchars,
                                                             relName, (int)sizeof(relName) - 1, NULL, NULL);
                            if (copied > 0) relName[copied] = '\0';
                        }
                        snprintf(ev->filePath, sizeof(ev->filePath), "%s\\%s", g_slabWatchDir, relName);
                        if (IsWindow(targetWnd))
                            PostMessageA(targetWnd, WM_SLAB_FILE_EV, 0, (LPARAM)ev);
                        else
                            free(ev);
                    }
                    if (fni->NextEntryOffset == 0) break;
                    offset += fni->NextEntryOffset;
                    if (offset >= bytesRet) break;
                }
            }
        }
        else
        {
            break;
        }
    }

    CloseHandle(hIoEv);
    CloseHandle(hDir);
    InterlockedExchange(&g_slabWatching, 0);
    return 0;
}

static void SlabStopWatcher(void)
{
    InterlockedExchange(&g_slabWatching, 0);
    if (g_slabStopEvent)
        SetEvent(g_slabStopEvent);
    if (g_slabWatchThread)
    {
        WaitForSingleObject(g_slabWatchThread, 1500);
        CloseHandle(g_slabWatchThread);
        g_slabWatchThread = NULL;
    }
    if (g_slabStopEvent)
    {
        CloseHandle(g_slabStopEvent);
        g_slabStopEvent = NULL;
    }
    if (g_hSlabBtnWatch && IsWindow(g_hSlabBtnWatch))
        SetWindowTextA(g_hSlabBtnWatch, "Start Watching");
}

static void SlabStartWatcher(HWND hwnd)
{
    SlabStopWatcher();
    if (g_hSlabPath)
        GetWindowTextA(g_hSlabPath, g_slabWatchDir, sizeof(g_slabWatchDir));
    if (!g_slabWatchDir[0] || GetFileAttributesA(g_slabWatchDir) == INVALID_FILE_ATTRIBUTES)
    {
        MessageBoxA(hwnd, "Please enter a valid existing folder path to watch.",
                    "File Watcher", MB_OK | MB_ICONWARNING);
        return;
    }

    g_slabStopEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!g_slabStopEvent) return;
    InterlockedExchange(&g_slabWatching, 1);
    g_slabWatchThread = CreateThread(NULL, 0, SlabWatcherThread, (LPVOID)hwnd, 0, NULL);
    if (g_slabWatchThread)
    {
        SetWindowTextA(g_hSlabBtnWatch, "Stop Watching");
        SetWindowTextA(g_hSlabStatus, "Live watching active (ReadDirectoryChangesW)...");
    }
    else
    {
        SlabStopWatcher();
    }
}

/* ------------------------------------------------------------------------- */
/* Tab 1: Safe Storage & Cleanup Lab                                         */
/* ------------------------------------------------------------------------- */

static void SlabInitCleanupCategories(void)
{
    char tmp[MAX_PATH] = {0}, winDir[MAX_PATH] = "C:\\Windows";
    char localApp[MAX_PATH] = {0};

    GetTempPathA(sizeof(tmp), tmp);
    {
        size_t l = strlen(tmp);
        if (l > 3 && tmp[l - 1] == '\\') tmp[l - 1] = '\0';
    }
    GetWindowsDirectoryA(winDir, sizeof(winDir));
    ExpandEnvironmentStringsA("%LOCALAPPDATA%", localApp, sizeof(localApp));

    ZeroMemory(g_slabCats, sizeof(g_slabCats));

    g_slabCats[0].name = "User Temp (%TEMP%)";
    strncpy_s(g_slabCats[0].dirPath, MAX_PATH, tmp, _TRUNCATE);

    g_slabCats[1].name = "Windows Temp";
    snprintf(g_slabCats[1].dirPath, MAX_PATH, "%s\\Temp", winDir);

    g_slabCats[2].name = "Windows Crash Dumps (Minidump)";
    snprintf(g_slabCats[2].dirPath, MAX_PATH, "%s\\Minidump", winDir);

    g_slabCats[3].name = "App Crash Dumps (LocalAppData)";
    snprintf(g_slabCats[3].dirPath, MAX_PATH, "%s\\CrashDumps", localApp);

    g_slabCats[4].name = "Edge Browser Cache";
    snprintf(g_slabCats[4].dirPath, MAX_PATH, "%s\\Microsoft\\Edge\\User Data\\Default\\Cache", localApp);

    g_slabCats[5].name = "Windows Recycle Bin";
    strcpy_s(g_slabCats[5].dirPath, MAX_PATH, "(System Recycle Bin)");
    g_slabCats[5].isRecycleBin = 1;
}

static void SlabScanDirRecursive(const char *dir, ULONGLONG *bytes, DWORD *files, int depth)
{
    char pat[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE hf;

    if (depth > 4) return;
    snprintf(pat, sizeof(pat), "%s\\*", dir);
    hf = FindFirstFileA(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;

    do
    {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            char sub[MAX_PATH];
            snprintf(sub, sizeof(sub), "%s\\%s", dir, fd.cFileName);
            SlabScanDirRecursive(sub, bytes, files, depth + 1);
        }
        else
        {
            (*bytes) += ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            (*files)++;
        }
    } while (FindNextFileA(hf, &fd));
    FindClose(hf);
}

static void SlabDeleteDirContents(const char *dir, ULONGLONG *freedBytes, DWORD *deletedFiles, int depth)
{
    char pat[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE hf;

    if (depth > 4) return;
    snprintf(pat, sizeof(pat), "%s\\*", dir);
    hf = FindFirstFileA(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;

    do
    {
        char full[MAX_PATH];
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        snprintf(full, sizeof(full), "%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            SlabDeleteDirContents(full, freedBytes, deletedFiles, depth + 1);
            RemoveDirectoryA(full);
        }
        else
        {
            ULONGLONG fsz = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            if (DeleteFileA(full))
            {
                (*freedBytes) += fsz;
                (*deletedFiles)++;
            }
        }
    } while (FindNextFileA(hf, &fd));
    FindClose(hf);
}

static void SlabRunCleanupScan(void)
{
    int i;
    ULONGLONG totalBytes = 0;
    DWORD totalFiles = 0;
    char totStr[32], st[160];

    SlabInitCleanupCategories();
    ListView_DeleteAllItems(g_hSlabClList);

    for (i = 0; i < SLAB_CLEAN_CATS; i++)
    {
        char szBuf[32], cntBuf[32];
        LVITEMA it;
        int idx;

        g_slabCats[i].bytes = 0;
        g_slabCats[i].files = 0;
        if (g_slabCats[i].isRecycleBin)
        {
            SHQUERYRBINFO rb;
            ZeroMemory(&rb, sizeof(rb));
            rb.cbSize = sizeof(rb);
            if (SUCCEEDED(SHQueryRecycleBinA(NULL, &rb)))
            {
                g_slabCats[i].bytes = (ULONGLONG)rb.i64Size;
                g_slabCats[i].files = (DWORD)rb.i64NumItems;
            }
        }
        else if (GetFileAttributesA(g_slabCats[i].dirPath) != INVALID_FILE_ATTRIBUTES)
        {
            SlabScanDirRecursive(g_slabCats[i].dirPath, &g_slabCats[i].bytes, &g_slabCats[i].files, 0);
        }
        g_slabCats[i].scanned = 1;
        totalBytes += g_slabCats[i].bytes;
        totalFiles += g_slabCats[i].files;

        SlabFormatSize(g_slabCats[i].bytes, szBuf, sizeof(szBuf));
        snprintf(cntBuf, sizeof(cntBuf), "%lu", (unsigned long)g_slabCats[i].files);

        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = (LPSTR)g_slabCats[i].name;
        idx = ListView_InsertItem(g_hSlabClList, &it);
        if (idx >= 0)
        {
            ListView_SetItemText(g_hSlabClList, idx, 1, cntBuf);
            ListView_SetItemText(g_hSlabClList, idx, 2, szBuf);
            ListView_SetItemText(g_hSlabClList, idx, 3, g_slabCats[i].dirPath);
            ListView_SetCheckState(g_hSlabClList, idx, (i == 0) ? TRUE : FALSE);
        }
    }

    SlabFormatSize(totalBytes, totStr, sizeof(totStr));
    snprintf(st, sizeof(st), "Read-only scan complete: %lu files totaling %s reclaimable across %d categories.",
             (unsigned long)totalFiles, totStr, SLAB_CLEAN_CATS);
    SetWindowTextA(g_hSlabStatus, st);
}

static void SlabExecuteSelectedCleanup(HWND hwnd)
{
    int i, selected = 0;
    ULONGLONG estBytes = 0;
    char szStr[32], prompt[320];

    for (i = 0; i < SLAB_CLEAN_CATS; i++)
    {
        if (ListView_GetCheckState(g_hSlabClList, i))
        {
            selected++;
            estBytes += g_slabCats[i].bytes;
        }
    }
    if (selected == 0)
    {
        MessageBoxA(hwnd, "Check one or more categories to clean first.",
                    "Storage Cleanup Lab", MB_OK | MB_ICONINFORMATION);
        return;
    }

    SlabFormatSize(estBytes, szStr, sizeof(szStr));
    snprintf(prompt, sizeof(prompt),
             "Permanently delete temporary/cache files in %d selected category(s) (~%s)?\r\n\r\n"
             "Locked files in use by running apps will be safely skipped.",
             selected, szStr);
    if (MessageBoxA(hwnd, prompt, "Confirm Safe Cleanup", MB_YESNO | MB_ICONWARNING) != IDYES)
        return;

    {
        ULONGLONG freed = 0;
        DWORD delCount = 0;
        char freedStr[32], doneMsg[200];

        for (i = 0; i < SLAB_CLEAN_CATS; i++)
        {
            if (!ListView_GetCheckState(g_hSlabClList, i)) continue;
            if (g_slabCats[i].isRecycleBin)
            {
                if (SUCCEEDED(SHEmptyRecycleBinA(hwnd, NULL, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND)))
                {
                    freed += g_slabCats[i].bytes;
                    delCount += g_slabCats[i].files;
                }
            }
            else
            {
                SlabDeleteDirContents(g_slabCats[i].dirPath, &freed, &delCount, 0);
            }
        }
        SlabFormatSize(freed, freedStr, sizeof(freedStr));
        snprintf(doneMsg, sizeof(doneMsg), "Cleanup finished: removed %lu items and freed %s.",
                 (unsigned long)delCount, freedStr);
        MessageBoxA(hwnd, doneMsg, "Storage Cleanup Lab", MB_OK | MB_ICONINFORMATION);
        SlabRunCleanupScan();
    }
}

/* ------------------------------------------------------------------------- */
/* Layout & Window Proc                                                      */
/* ------------------------------------------------------------------------- */

static void SlabUpdateTabVisibility(void)
{
    int fw = (g_slabTab == 0) ? SW_SHOW : SW_HIDE;
    int cl = (g_slabTab == 1) ? SW_SHOW : SW_HIDE;
    int i;
    ShowWindow(g_hSlabPath, fw);
    for (i = 0; i < 3; i++) ShowWindow(g_hSlabBtnPreset[i], fw);
    ShowWindow(g_hSlabBtnWatch, fw);
    ShowWindow(g_hSlabBtnClear, fw);
    ShowWindow(g_hSlabBtnExport, fw);
    ShowWindow(g_hSlabFwList, fw);

    ShowWindow(g_hSlabBtnScan, cl);
    ShowWindow(g_hSlabBtnClean, cl);
    ShowWindow(g_hSlabClList, cl);
}

static void SlabLayout(HWND hwnd)
{
    RECT rc;
    int w, h;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;

    MoveWindow(g_hSlabTab[0], 12, 10, 175, 28, TRUE);
    MoveWindow(g_hSlabTab[1], 193, 10, 185, 28, TRUE);
    MoveWindow(g_hSlabStatus, 390, 14, (w - 402 > 100) ? (w - 402) : 100, 22, TRUE);

    /* Tab 0 controls */
    MoveWindow(g_hSlabPath, 12, 46, 300, 24, TRUE);
    MoveWindow(g_hSlabBtnPreset[0], 318, 46, 60, 24, TRUE);
    MoveWindow(g_hSlabBtnPreset[1], 382, 46, 80, 24, TRUE);
    MoveWindow(g_hSlabBtnPreset[2], 466, 46, 72, 24, TRUE);
    MoveWindow(g_hSlabBtnWatch, 546, 46, 110, 24, TRUE);
    MoveWindow(g_hSlabBtnClear, 662, 46, 62, 24, TRUE);
    MoveWindow(g_hSlabBtnExport, 730, 46, 82, 24, TRUE);
    MoveWindow(g_hSlabFwList, 12, 78, (w - 24 > 100) ? (w - 24) : 100,
               (h - 90 > 100) ? (h - 90) : 100, TRUE);

    /* Tab 1 controls */
    MoveWindow(g_hSlabBtnScan, 12, 46, 150, 24, TRUE);
    MoveWindow(g_hSlabBtnClean, 170, 46, 175, 24, TRUE);
    MoveWindow(g_hSlabClList, 12, 78, (w - 24 > 100) ? (w - 24) : 100,
               (h - 90 > 100) ? (h - 90) : 100, TRUE);
}

static void SlabExportWatchCsv(HWND hwnd)
{
    OPENFILENAMEA ofn;
    char path[MAX_PATH] = "exocet_file_watcher.csv";
    FILE *fp = NULL;
    int rows, r;

    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrFilter = "CSV (*.csv)\0*.csv\0";
    ofn.lpstrDefExt = "csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameA(&ofn)) return;

    if (fopen_s(&fp, path, "wb") != 0 || !fp) return;
    fprintf(fp, "Time,Action,Path\r\n");
    rows = ListView_GetItemCount(g_hSlabFwList);
    for (r = 0; r < rows; r++)
    {
        char c0[32] = {0}, c1[32] = {0}, c2[MAX_PATH] = {0};
        ListView_GetItemText(g_hSlabFwList, r, 0, c0, sizeof(c0));
        ListView_GetItemText(g_hSlabFwList, r, 1, c1, sizeof(c1));
        ListView_GetItemText(g_hSlabFwList, r, 2, c2, sizeof(c2));
        fprintf(fp, "\"%s\",\"%s\",\"%s\"\r\n", c0, c1, c2);
    }
    fclose(fp);
    MessageBoxA(hwnd, "File watcher log exported to CSV.", "File Watcher", MB_OK | MB_ICONINFORMATION);
}

static LRESULT CALLBACK SlabWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandleA(NULL);
        char defTemp[MAX_PATH] = {0};
        GetTempPathA(sizeof(defTemp), defTemp);
        {
            size_t l = strlen(defTemp);
            if (l > 3 && defTemp[l - 1] == '\\') defTemp[l - 1] = '\0';
        }

        g_hSlabTab[0] = CreateWindowExA(0, "BUTTON", "Live File Watcher",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP,
            0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_TAB0, hi, NULL);
        g_hSlabTab[1] = CreateWindowExA(0, "BUTTON", "Safe Storage Cleanup",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | BS_PUSHLIKE,
            0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_TAB1, hi, NULL);
        g_hSlabStatus = CreateWindowExA(0, "STATIC", "Ready: read-only until you choose to clean.",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            0, 0, 200, 22, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_STATUS, hi, NULL);

        g_hSlabPath = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", defTemp,
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 200, 24,
            hwnd, (HMENU)(UINT_PTR)IDC_SLAB_PATH, hi, NULL);
        g_hSlabBtnPreset[0] = CreateWindowExA(0, "BUTTON", "%TEMP%", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 60, 24, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_PRESET_TMP, hi, NULL);
        g_hSlabBtnPreset[1] = CreateWindowExA(0, "BUTTON", "Downloads", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 80, 24, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_PRESET_DL, hi, NULL);
        g_hSlabBtnPreset[2] = CreateWindowExA(0, "BUTTON", "AppData", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 70, 24, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_PRESET_APP, hi, NULL);
        g_hSlabBtnWatch = CreateWindowExA(0, "BUTTON", "Start Watching", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 110, 24, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_START_STOP, hi, NULL);
        g_hSlabBtnClear = CreateWindowExA(0, "BUTTON", "Clear", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 60, 24, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_CLEAR, hi, NULL);
        g_hSlabBtnExport = CreateWindowExA(0, "BUTTON", "Export CSV", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 80, 24, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_EXPORT, hi, NULL);

        g_hSlabFwList = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL,
            0, 0, 400, 300, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_FW_LIST, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hSlabFwList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        UiApplyListViewTheme(g_hSlabFwList);
        SlabAddCol(g_hSlabFwList, 0, "Time", 90, LVCFMT_LEFT);
        SlabAddCol(g_hSlabFwList, 1, "Action", 120, LVCFMT_LEFT);
        SlabAddCol(g_hSlabFwList, 2, "File Path", 680, LVCFMT_LEFT);

        g_hSlabBtnScan = CreateWindowExA(0, "BUTTON", "Scan Reclaimable Space", WS_CHILD | BS_PUSHBUTTON,
            0, 0, 150, 24, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_SCAN_BTN, hi, NULL);
        g_hSlabBtnClean = CreateWindowExA(0, "BUTTON", "Clean Checked Categories...", WS_CHILD | BS_PUSHBUTTON,
            0, 0, 175, 24, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_CLEAN_BTN, hi, NULL);

        g_hSlabClList = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
            WS_CHILD | LVS_REPORT | LVS_SINGLESEL,
            0, 0, 400, 300, hwnd, (HMENU)(UINT_PTR)IDC_SLAB_CL_LIST, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hSlabClList,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_CHECKBOXES);
        UiApplyListViewTheme(g_hSlabClList);
        SlabAddCol(g_hSlabClList, 0, "Cleanup Category", 240, LVCFMT_LEFT);
        SlabAddCol(g_hSlabClList, 1, "Files", 90, LVCFMT_RIGHT);
        SlabAddCol(g_hSlabClList, 2, "Reclaimable", 110, LVCFMT_RIGHT);
        SlabAddCol(g_hSlabClList, 3, "Location", 440, LVCFMT_LEFT);

        if (g_fontSmall)
        {
            HWND ctls[] = {
                g_hSlabTab[0], g_hSlabTab[1], g_hSlabStatus, g_hSlabPath,
                g_hSlabBtnPreset[0], g_hSlabBtnPreset[1], g_hSlabBtnPreset[2],
                g_hSlabBtnWatch, g_hSlabBtnClear, g_hSlabBtnExport,
                g_hSlabBtnScan, g_hSlabBtnClean
            };
            int k;
            for (k = 0; k < (int)(sizeof(ctls) / sizeof(ctls[0])); k++)
                if (ctls[k]) SendMessageA(ctls[k], WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        }

        Button_SetCheck(g_hSlabTab[g_slabTab], BST_CHECKED);
        UiApplyWindowFrame(hwnd);
        SlabLayout(hwnd);
        SlabUpdateTabVisibility();
        if (g_slabTab == 1)
            SlabRunCleanupScan();
        return 0;
    }
    case WM_SLAB_FILE_EV:
    {
        SlabFileEvent *ev = (SlabFileEvent *)lParam;
        if (ev && g_hSlabFwList && IsWindow(g_hSlabFwList))
        {
            LVITEMA it;
            int idx;
            if (ListView_GetItemCount(g_hSlabFwList) >= 500)
                ListView_DeleteItem(g_hSlabFwList, 499);
            ZeroMemory(&it, sizeof(it));
            it.mask = LVIF_TEXT;
            it.iItem = 0;
            it.pszText = ev->timeStr;
            idx = ListView_InsertItem(g_hSlabFwList, &it);
            if (idx >= 0)
            {
                ListView_SetItemText(g_hSlabFwList, idx, 1, ev->action);
                ListView_SetItemText(g_hSlabFwList, idx, 2, ev->filePath);
            }
            g_slabEventCount++;
            {
                char st[128];
                snprintf(st, sizeof(st), "Watching %s  |  %d events captured", g_slabWatchDir, g_slabEventCount);
                SetWindowTextA(g_hSlabStatus, st);
            }
        }
        if (ev) free(ev);
        return 0;
    }
    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        char p[MAX_PATH] = {0};
        if (id == IDC_SLAB_TAB0 || id == IDC_SLAB_TAB1)
        {
            g_slabTab = (id == IDC_SLAB_TAB1) ? 1 : 0;
            SlabUpdateTabVisibility();
            if (g_slabTab == 1 && ListView_GetItemCount(g_hSlabClList) == 0)
                SlabRunCleanupScan();
            return 0;
        }
        if (id == IDC_SLAB_PRESET_TMP)
        {
            GetTempPathA(sizeof(p), p);
            if (strlen(p) > 3 && p[strlen(p) - 1] == '\\') p[strlen(p) - 1] = '\0';
            SetWindowTextA(g_hSlabPath, p);
            return 0;
        }
        if (id == IDC_SLAB_PRESET_DL)
        {
            ExpandEnvironmentStringsA("%USERPROFILE%\\Downloads", p, sizeof(p));
            SetWindowTextA(g_hSlabPath, p);
            return 0;
        }
        if (id == IDC_SLAB_PRESET_APP)
        {
            ExpandEnvironmentStringsA("%APPDATA%", p, sizeof(p));
            SetWindowTextA(g_hSlabPath, p);
            return 0;
        }
        if (id == IDC_SLAB_START_STOP)
        {
            if (InterlockedCompareExchange(&g_slabWatching, 0, 0))
            {
                SlabStopWatcher();
                SetWindowTextA(g_hSlabStatus, "Watcher stopped.");
            }
            else
            {
                SlabStartWatcher(hwnd);
            }
            return 0;
        }
        if (id == IDC_SLAB_CLEAR)
        {
            ListView_DeleteAllItems(g_hSlabFwList);
            g_slabEventCount = 0;
            return 0;
        }
        if (id == IDC_SLAB_EXPORT)
        {
            SlabExportWatchCsv(hwnd);
            return 0;
        }
        if (id == IDC_SLAB_SCAN_BTN)
        {
            SlabRunCleanupScan();
            return 0;
        }
        if (id == IDC_SLAB_CLEAN_BTN)
        {
            SlabExecuteSelectedCleanup(hwnd);
            return 0;
        }
        break;
    }
    case WM_SIZE:
        SlabLayout(hwnd);
        return 0;
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wParam, g_ui.textPrimary);
        SetBkColor((HDC)wParam, g_ui.bgWindow);
        return (LRESULT)g_brWindow;
    case WM_ERASEBKGND:
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect((HDC)wParam, &rc, g_brWindow);
        return 1;
    }
    case WM_CLOSE:
        SlabStopWatcher();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        SlabStopWatcher();
        g_hSlabWnd = NULL;
        g_hSlabFwList = NULL;
        g_hSlabClList = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void StorageLab_Open(HWND hwndParent, int initialTab)
{
    WNDCLASSA wc;
    if (initialTab == 0 || initialTab == 1)
        g_slabTab = initialTab;

    if (g_hSlabWnd && IsWindow(g_hSlabWnd))
    {
        Button_SetCheck(g_hSlabTab[0], g_slabTab == 0 ? BST_CHECKED : BST_UNCHECKED);
        Button_SetCheck(g_hSlabTab[1], g_slabTab == 1 ? BST_CHECKED : BST_UNCHECKED);
        SlabUpdateTabVisibility();
        ShowWindow(g_hSlabWnd, SW_RESTORE);
        SetForegroundWindow(g_hSlabWnd);
        return;
    }

    if (!GetClassInfoA(GetModuleHandleA(NULL), SLAB_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = SlabWndProc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = SLAB_WND_CLASS;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        RegisterClassA(&wc);
    }

    g_hSlabWnd = CreateWindowExA(0, SLAB_WND_CLASS,
                                 "EXOCET File Watcher & Safe Storage Cleanup Lab",
                                 WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 940, 580,
                                 hwndParent, NULL, GetModuleHandleA(NULL), NULL);
}

void StorageLab_Cleanup(void)
{
    SlabStopWatcher();
    if (g_hSlabWnd && IsWindow(g_hSlabWnd))
        DestroyWindow(g_hSlabWnd);
    g_hSlabWnd = NULL;
}
