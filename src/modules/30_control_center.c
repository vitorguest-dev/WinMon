#include "../exocet.h"

/* ========================================================================= */
/* 30_control_center.c                                                       */
/*   EXOCET: Windows Internals Control Center (Ctrl+U)                       */
/*   4-tab read-only deep system auditing workstation:                       */
/*     Tab 0: Kernel Drivers & Loaded Modules (EnumDeviceDrivers)            */
/*     Tab 1: Scheduled Tasks & Persistence Auditor (XML heuristic scanner)  */
/*     Tab 2: USB, PnP Hardware & Live Device Change Monitor                 */
/*     Tab 3: System Posture, Hosts File & Environment Auditor               */
/* ========================================================================= */

#define CC_WND_CLASS        "ExocetControlCenterClass"
#define CC_TAB_COUNT        4
#define CC_MAX_USB_LOG      128

#define IDC_CC_TAB0         9300
#define IDC_CC_TAB1         9301
#define IDC_CC_TAB2         9302
#define IDC_CC_TAB3         9303
#define IDC_CC_SEARCH       9310
#define IDC_CC_REFRESH      9311
#define IDC_CC_EXPORT       9312
#define IDC_CC_STATUS       9313
#define IDC_CC_LIST         9314
#define IDC_CC_AUDIT_EDIT   9315

typedef struct
{
    SYSTEMTIME ts;
    char action[24];
    char detail[128];
} CcUsbEvent;

static CcUsbEvent g_ccUsbLog[CC_MAX_USB_LOG];
static int g_ccUsbCount = 0;

static HWND g_hCcWnd = NULL;
static HWND g_hCcTabBtn[CC_TAB_COUNT] = {NULL};
static HWND g_hCcSearch = NULL;
static HWND g_hCcRefresh = NULL;
static HWND g_hCcExport = NULL;
static HWND g_hCcStatus = NULL;
static HWND g_hCcList = NULL;
static HWND g_hCcAuditEdit = NULL;
static int  g_ccTab = 0;

/* ------------------------------------------------------------------------- */
/* String helpers                                                            */
/* ------------------------------------------------------------------------- */

static int CcContainsCI(const char *hay, const char *needle)
{
    size_t nlen;
    const char *p;
    if (!needle || !needle[0]) return 1;
    if (!hay || !hay[0]) return 0;
    nlen = strlen(needle);
    for (p = hay; *p; p++)
    {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == nlen) return 1;
    }
    return 0;
}

static void CcAddCol(HWND hLv, int idx, const char *title, int width, int fmt)
{
    LVCOLUMNA c;
    ZeroMemory(&c, sizeof(c));
    c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
    c.pszText = (LPSTR)title;
    c.cx = width;
    c.fmt = fmt;
    c.iSubItem = idx;
    ListView_InsertColumn(hLv, idx, &c);
}

static void CcClearList(HWND hLv)
{
    int colCount;
    HWND hHdr;
    if (!hLv) return;
    ListView_DeleteAllItems(hLv);
    hHdr = ListView_GetHeader(hLv);
    colCount = hHdr ? Header_GetItemCount(hHdr) : 0;
    while (colCount > 0)
    {
        ListView_DeleteColumn(hLv, colCount - 1);
        colCount--;
    }
}

static void CcAddRow(HWND hLv, const char *c0, const char *c1,
                     const char *c2, const char *c3, const char *c4)
{
    LVITEMA it;
    int idx;
    ZeroMemory(&it, sizeof(it));
    it.mask = LVIF_TEXT;
    it.iItem = ListView_GetItemCount(hLv);
    it.pszText = (LPSTR)(c0 ? c0 : "");
    idx = ListView_InsertItem(hLv, &it);
    if (idx < 0) return;
    if (c1) ListView_SetItemText(hLv, idx, 1, (LPSTR)c1);
    if (c2) ListView_SetItemText(hLv, idx, 2, (LPSTR)c2);
    if (c3) ListView_SetItemText(hLv, idx, 3, (LPSTR)c3);
    if (c4) ListView_SetItemText(hLv, idx, 4, (LPSTR)c4);
}

/* ------------------------------------------------------------------------- */
/* Live WM_DEVICECHANGE tracker                                              */
/* ------------------------------------------------------------------------- */

void ControlCenter_OnDeviceChange(WPARAM wParam, LPARAM lParam)
{
    CcUsbEvent ev;
    if (wParam != DBT_DEVICEARRIVAL && wParam != DBT_DEVICEREMOVECOMPLETE &&
        wParam != DBT_DEVNODES_CHANGED)
        return;

    ZeroMemory(&ev, sizeof(ev));
    GetLocalTime(&ev.ts);
    if (wParam == DBT_DEVICEARRIVAL)
        strcpy_s(ev.action, sizeof(ev.action), "ARRIVED");
    else if (wParam == DBT_DEVICEREMOVECOMPLETE)
        strcpy_s(ev.action, sizeof(ev.action), "REMOVED");
    else
        strcpy_s(ev.action, sizeof(ev.action), "DEVNODES");

    if (lParam != 0)
    {
        PDEV_BROADCAST_HDR hdr = (PDEV_BROADCAST_HDR)lParam;
        if (hdr->dbch_devicetype == DBT_DEVTYP_VOLUME)
        {
            PDEV_BROADCAST_VOLUME vol = (PDEV_BROADCAST_VOLUME)lParam;
            DWORD mask = vol->dbcv_unitmask;
            int bit;
            char letter = '?';
            for (bit = 0; bit < 26; bit++)
                if (mask & (1u << bit)) { letter = (char)('A' + bit); break; }
            snprintf(ev.detail, sizeof(ev.detail), "Storage Volume %c:\\ (flags=0x%X)",
                     letter, (unsigned)vol->dbcv_flags);
        }
        else if (hdr->dbch_devicetype == DBT_DEVTYP_PORT)
        {
            snprintf(ev.detail, sizeof(ev.detail), "Serial/Parallel Port event");
        }
        else
        {
            snprintf(ev.detail, sizeof(ev.detail), "Device broadcast type %lu",
                     (unsigned long)hdr->dbch_devicetype);
        }
    }
    else
    {
        strcpy_s(ev.detail, sizeof(ev.detail), "PnP device tree refreshed");
    }

    if (g_ccUsbCount < CC_MAX_USB_LOG)
        g_ccUsbLog[g_ccUsbCount++] = ev;
    else
    {
        memmove(&g_ccUsbLog[0], &g_ccUsbLog[1], (CC_MAX_USB_LOG - 1) * sizeof(CcUsbEvent));
        g_ccUsbLog[CC_MAX_USB_LOG - 1] = ev;
    }
}

/* ------------------------------------------------------------------------- */
/* Tab 0: Kernel Drivers & Loaded Modules                                    */
/* ------------------------------------------------------------------------- */

static void CcNormalizeDriverPath(const char *raw, char *out, size_t outSz)
{
    char winDir[MAX_PATH] = "C:\\Windows";
    GetWindowsDirectoryA(winDir, sizeof(winDir));
    if (_strnicmp(raw, "\\SystemRoot\\", 12) == 0)
        snprintf(out, outSz, "%s\\%s", winDir, raw + 12);
    else if (_strnicmp(raw, "\\??\\", 4) == 0)
        strncpy_s(out, outSz, raw + 4, _TRUNCATE);
    else if (_strnicmp(raw, "System32\\", 9) == 0)
        snprintf(out, outSz, "%s\\%s", winDir, raw);
    else
        strncpy_s(out, outSz, raw, _TRUNCATE);
}

static void CcPopulateDrivers(const char *filter)
{
    LPVOID drivers[1024];
    DWORD needed = 0;
    DWORD count = 0, i;
    int shown = 0, thirdParty = 0;

    CcClearList(g_hCcList);
    CcAddCol(g_hCcList, 0, "Driver Module", 170, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 1, "Base Address", 140, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 2, "Size (KB)", 80, LVCFMT_RIGHT);
    CcAddCol(g_hCcList, 3, "Origin / Risk", 120, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 4, "Image Path", 420, LVCFMT_LEFT);

    if (EnumDeviceDrivers(drivers, sizeof(drivers), &needed))
    {
        count = needed / sizeof(LPVOID);
        if (count > 1024) count = 1024;
    }

    for (i = 0; i < count; i++)
    {
        char baseName[MAX_PATH] = {0};
        char rawPath[MAX_PATH] = {0};
        char normPath[MAX_PATH] = {0};
        char addrBuf[32], sizeBuf[32];
        const char *origin = "System";
        WIN32_FILE_ATTRIBUTE_DATA fad;

        GetDeviceDriverBaseNameA(drivers[i], baseName, sizeof(baseName));
        GetDeviceDriverFileNameA(drivers[i], rawPath, sizeof(rawPath));
        CcNormalizeDriverPath(rawPath, normPath, sizeof(normPath));

        if (!CcContainsCI(baseName, filter) && !CcContainsCI(normPath, filter))
            continue;

        snprintf(addrBuf, sizeof(addrBuf), "0x%p", drivers[i]);
        if (GetFileAttributesExA(normPath, GetFileExInfoStandard, &fad))
        {
            ULONGLONG sz = ((ULONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
            snprintf(sizeBuf, sizeof(sizeBuf), "%.1f", (double)sz / 1024.0);
        }
        else
        {
            strcpy_s(sizeBuf, sizeof(sizeBuf), "-");
        }

        if (!CcContainsCI(normPath, "\\Windows\\System32\\drivers\\") &&
            !CcContainsCI(normPath, "\\Windows\\System32\\"))
        {
            origin = "3rd-Party Path";
            thirdParty++;
        }
        else if (CcContainsCI(baseName, "nv") || CcContainsCI(baseName, "amd") ||
                 CcContainsCI(baseName, "igdkmd") || CcContainsCI(baseName, "rtk") ||
                 CcContainsCI(baseName, "vbox") || CcContainsCI(baseName, "vm"))
        {
            origin = "Vendor Driver";
            thirdParty++;
        }

        CcAddRow(g_hCcList, baseName, addrBuf, sizeBuf, origin, normPath);
        shown++;
    }

    {
        char st[160];
        snprintf(st, sizeof(st), "Kernel Drivers: %d shown (%lu total loaded, %d vendor/3rd-party)",
                 shown, (unsigned long)count, thirdParty);
        SetWindowTextA(g_hCcStatus, st);
    }
}

/* ------------------------------------------------------------------------- */
/* Tab 1: Scheduled Tasks & Persistence Auditor (Pure C11 XML Scanner)       */
/* ------------------------------------------------------------------------- */

static int CcExtractXmlTag(const char *xml, const char *openTag, const char *closeTag,
                           char *out, size_t outSz)
{
    const char *s = strstr(xml, openTag);
    const char *e;
    size_t len;
    if (!s) return 0;
    s += strlen(openTag);
    e = strstr(s, closeTag);
    if (!e || e <= s) return 0;
    len = (size_t)(e - s);
    if (len >= outSz) len = outSz - 1;
    memcpy(out, s, len);
    out[len] = '\0';
    return 1;
}

static void CcScanTasksDir(const char *dirPath, const char *relPrefix, const char *filter,
                           int *totalScanned, int *shown, int *flagged, int depth)
{
    char pattern[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE hFind;

    if (depth > 5 || *shown >= 400)
        return;

    snprintf(pattern, sizeof(pattern), "%s\\*", dirPath);
    hFind = FindFirstFileA(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return;

    do
    {
        char full[MAX_PATH];
        char rel[MAX_PATH];
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        snprintf(full, sizeof(full), "%s\\%s", dirPath, fd.cFileName);
        snprintf(rel, sizeof(rel), "%s\\%s", relPrefix, fd.cFileName);

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            CcScanTasksDir(full, rel, filter, totalScanned, shown, flagged, depth + 1);
        }
        else
        {
            FILE *fp = NULL;
            char *raw = NULL;
            char *utf8 = NULL;
            long fsize;
            char cmd[256] = {0}, args[256] = {0}, author[128] = {0}, enabled[16] = "true";
            char combined[520];
            const char *risk = "Normal";

            (*totalScanned)++;
            if (fopen_s(&fp, full, "rb") != 0 || !fp)
                continue;
            fseek(fp, 0, SEEK_END);
            fsize = ftell(fp);
            fseek(fp, 0, SEEK_SET);
            if (fsize <= 0 || fsize > 131072) { fclose(fp); continue; }

            raw = (char *)malloc((size_t)fsize + 2);
            if (!raw) { fclose(fp); continue; }
            fread(raw, 1, (size_t)fsize, fp);
            raw[fsize] = '\0';
            raw[fsize + 1] = '\0';
            fclose(fp);

            /* Windows Task XML files are usually UTF-16LE with BOM 0xFF 0xFE */
            if (fsize >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE)
            {
                int wchars = (int)((fsize - 2) / 2);
                int need = WideCharToMultiByte(CP_UTF8, 0, (LPCWCH)(raw + 2), wchars, NULL, 0, NULL, NULL);
                if (need > 0 && need < 262144)
                {
                    utf8 = (char *)malloc((size_t)need + 1);
                    if (utf8)
                    {
                        WideCharToMultiByte(CP_UTF8, 0, (LPCWCH)(raw + 2), wchars, utf8, need, NULL, NULL);
                        utf8[need] = '\0';
                    }
                }
            }
            else
            {
                utf8 = raw;
            }

            if (utf8)
            {
                CcExtractXmlTag(utf8, "<Command>", "</Command>", cmd, sizeof(cmd));
                CcExtractXmlTag(utf8, "<Arguments>", "</Arguments>", args, sizeof(args));
                CcExtractXmlTag(utf8, "<Author>", "</Author>", author, sizeof(author));
                CcExtractXmlTag(utf8, "<Enabled>", "</Enabled>", enabled, sizeof(enabled));

                snprintf(combined, sizeof(combined), "%s %s", cmd, args);

                /* Heuristic persistence risk checks */
                if (CcContainsCI(combined, "-enc") || CcContainsCI(combined, "EncodedCommand") ||
                    CcContainsCI(combined, "mshta") || CcContainsCI(combined, "wscript") ||
                    CcContainsCI(combined, "regsvr32") || CcContainsCI(combined, "rundll32") ||
                    CcContainsCI(combined, "\\Temp\\") || CcContainsCI(combined, "\\AppData\\"))
                {
                    risk = "REVIEW";
                    (*flagged)++;
                }
                else if (CcContainsCI(combined, "powershell") || CcContainsCI(combined, "cmd.exe"))
                {
                    risk = "Script";
                }
                else if (!cmd[0])
                {
                    strcpy_s(combined, sizeof(combined), "(COM Handler / Built-in)");
                }

                if (CcContainsCI(rel, filter) || CcContainsCI(combined, filter) ||
                    CcContainsCI(author, filter) || CcContainsCI(risk, filter))
                {
                    CcAddRow(g_hCcList, rel,
                             _stricmp(enabled, "false") == 0 ? "Disabled" : "Enabled",
                             risk, author[0] ? author : "-", combined);
                    (*shown)++;
                }
            }

            if (utf8 && utf8 != raw) free(utf8);
            free(raw);
        }
    } while (FindNextFileA(hFind, &fd) && *shown < 400);

    FindClose(hFind);
}

static void CcPopulateTasks(const char *filter)
{
    char taskDir[MAX_PATH];
    int total = 0, shown = 0, flagged = 0;

    CcClearList(g_hCcList);
    CcAddCol(g_hCcList, 0, "Task Path", 240, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 1, "State", 75, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 2, "Risk", 75, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 3, "Author", 150, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 4, "Action / Command", 390, LVCFMT_LEFT);

    GetWindowsDirectoryA(taskDir, sizeof(taskDir));
    strncat_s(taskDir, sizeof(taskDir), "\\System32\\Tasks", _TRUNCATE);

    CcScanTasksDir(taskDir, "", filter, &total, &shown, &flagged, 0);

    {
        char st[160];
        snprintf(st, sizeof(st), "Scheduled Tasks: %d shown (%d XML tasks scanned, %d flagged for REVIEW)",
                 shown, total, flagged);
        SetWindowTextA(g_hCcStatus, st);
    }
}

/* ------------------------------------------------------------------------- */
/* Tab 2: USB, PnP Hardware & Live Device Monitor                            */
/* ------------------------------------------------------------------------- */

static void CcEnumBusDevices(const char *bus, const char *filter, int *shown)
{
    char keyPath[128];
    HKEY hBus = NULL;
    DWORD idx1 = 0;
    char devId[128];

    snprintf(keyPath, sizeof(keyPath), "SYSTEM\\CurrentControlSet\\Enum\\%s", bus);
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, keyPath, 0, KEY_READ, &hBus) != ERROR_SUCCESS)
        return;

    while (*shown < 350)
    {
        DWORD len1 = sizeof(devId);
        HKEY hDev = NULL;
        DWORD idx2 = 0;
        char instId[128];

        if (RegEnumKeyExA(hBus, idx1++, devId, &len1, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        if (RegOpenKeyExA(hBus, devId, 0, KEY_READ, &hDev) != ERROR_SUCCESS)
            continue;

        while (*shown < 350)
        {
            DWORD len2 = sizeof(instId);
            HKEY hInst = NULL;
            char name[160] = {0}, mfg[128] = {0}, cls[64] = {0}, svc[64] = {0};
            DWORD cb;

            if (RegEnumKeyExA(hDev, idx2++, instId, &len2, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;

            if (RegOpenKeyExA(hDev, instId, 0, KEY_READ, &hInst) != ERROR_SUCCESS)
                continue;

            cb = sizeof(name);
            if (RegQueryValueExA(hInst, "FriendlyName", NULL, NULL, (LPBYTE)name, &cb) != ERROR_SUCCESS)
            {
                cb = sizeof(name);
                RegQueryValueExA(hInst, "DeviceDesc", NULL, NULL, (LPBYTE)name, &cb);
            }
            cb = sizeof(mfg);
            RegQueryValueExA(hInst, "Mfg", NULL, NULL, (LPBYTE)mfg, &cb);
            cb = sizeof(cls);
            RegQueryValueExA(hInst, "Class", NULL, NULL, (LPBYTE)cls, &cb);
            cb = sizeof(svc);
            RegQueryValueExA(hInst, "Service", NULL, NULL, (LPBYTE)svc, &cb);
            RegCloseKey(hInst);

            /* Strip @inf,...; prefix if present */
            {
                char *semi = strrchr(name, ';');
                if (semi && semi[1]) memmove(name, semi + 1, strlen(semi + 1) + 1);
                semi = strrchr(mfg, ';');
                if (semi && semi[1]) memmove(mfg, semi + 1, strlen(semi + 1) + 1);
            }

            if (name[0] && (CcContainsCI(name, filter) || CcContainsCI(bus, filter) ||
                            CcContainsCI(cls, filter) || CcContainsCI(mfg, filter) ||
                            CcContainsCI(svc, filter)))
            {
                CcAddRow(g_hCcList, bus, cls[0] ? cls : "-", name,
                         svc[0] ? svc : "-", mfg[0] ? mfg : "-");
                (*shown)++;
            }
        }
        RegCloseKey(hDev);
    }
    RegCloseKey(hBus);
}

static void CcPopulateHardware(const char *filter)
{
    int shown = 0, i;
    CcClearList(g_hCcList);
    CcAddCol(g_hCcList, 0, "Bus / Event", 100, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 1, "Class / Time", 110, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 2, "Device Name / Event Detail", 340, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 3, "Driver Service", 140, LVCFMT_LEFT);
    CcAddCol(g_hCcList, 4, "Manufacturer", 230, LVCFMT_LEFT);

    /* Live WM_DEVICECHANGE events first */
    for (i = g_ccUsbCount - 1; i >= 0; i--)
    {
        char tbuf[32];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d:%02d",
                 g_ccUsbLog[i].ts.wHour, g_ccUsbLog[i].ts.wMinute, g_ccUsbLog[i].ts.wSecond);
        if (CcContainsCI(g_ccUsbLog[i].action, filter) || CcContainsCI(g_ccUsbLog[i].detail, filter))
        {
            CcAddRow(g_hCcList, g_ccUsbLog[i].action, tbuf, g_ccUsbLog[i].detail, "LIVE", "Hotplug Event");
            shown++;
        }
    }

    CcEnumBusDevices("USB", filter, &shown);
    CcEnumBusDevices("PCI", filter, &shown);
    CcEnumBusDevices("DISPLAY", filter, &shown);
    CcEnumBusDevices("SCSI", filter, &shown);

    {
        char st[160];
        snprintf(st, sizeof(st), "Hardware & USB Monitor: %d items shown (%d live hotplug events logged)",
                 shown, g_ccUsbCount);
        SetWindowTextA(g_hCcStatus, st);
    }
}

/* ------------------------------------------------------------------------- */
/* Tab 3: System Posture, Hosts File & Environment Auditor                   */
/* ------------------------------------------------------------------------- */

static int CcReadRegDword(HKEY root, const char *subkey, const char *valName, DWORD *out)
{
    HKEY hk = NULL;
    DWORD cb = sizeof(DWORD);
    if (RegOpenKeyExA(root, subkey, 0, KEY_READ, &hk) != ERROR_SUCCESS)
        return 0;
    if (RegQueryValueExA(hk, valName, NULL, NULL, (LPBYTE)out, &cb) == ERROR_SUCCESS)
    {
        RegCloseKey(hk);
        return 1;
    }
    RegCloseKey(hk);
    return 0;
}

static void CcAppendStr(char *buf, size_t sz, size_t *off, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (*off >= sz - 1) return;
    va_start(ap, fmt);
    n = vsnprintf(buf + *off, sz - *off, fmt, ap);
    va_end(ap);
    if (n > 0)
    {
        size_t u = (size_t)n;
        if (*off + u >= sz) *off = sz - 1;
        else *off += u;
    }
}

static void CcPopulateAuditText(const char *filter)
{
    char *buf = (char *)malloc(65536);
    size_t off = 0;
    DWORD v = 0;
    char hostsPath[MAX_PATH];
    FILE *fp = NULL;

    if (!buf) return;
    buf[0] = '\0';

    CcAppendStr(buf, 65536, &off, "=== WINDOWS SECURITY & PLATFORM POSTURE AUDIT ===\r\n\r\n");

    if (CcReadRegDword(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State", "UEFISecureBootEnabled", &v))
        CcAppendStr(buf, 65536, &off, "  Secure Boot (UEFI) : %s\r\n", v ? "ENABLED" : "DISABLED");
    else
        CcAppendStr(buf, 65536, &off, "  Secure Boot (UEFI) : Unavailable / Legacy BIOS\r\n");

    if (CcReadRegDword(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\DeviceGuard", "EnableVirtualizationBasedSecurity", &v))
        CcAppendStr(buf, 65536, &off, "  VBS (Device Guard) : %s\r\n", v ? "ENABLED" : "Disabled");
    else
        CcAppendStr(buf, 65536, &off, "  VBS (Device Guard) : Not configured\r\n");

    if (CcReadRegDword(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System", "EnableLUA", &v))
        CcAppendStr(buf, 65536, &off, "  UAC Protection     : %s\r\n", v ? "ENABLED" : "DISABLED (Risk)");

    if (CcReadRegDword(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\StandardProfile", "EnableFirewall", &v))
        CcAppendStr(buf, 65536, &off, "  Firewall (Private) : %s\r\n", v ? "ENABLED" : "DISABLED");

    if (CcReadRegDword(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\PublicProfile", "EnableFirewall", &v))
        CcAppendStr(buf, 65536, &off, "  Firewall (Public)  : %s\r\n", v ? "ENABLED" : "DISABLED");

    if (CcReadRegDword(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows Defender\\Real-Time Protection", "DisableRealtimeMonitoring", &v))
        CcAppendStr(buf, 65536, &off, "  Defender Real-Time : %s\r\n", v ? "DISABLED" : "ACTIVE");
    else
        CcAppendStr(buf, 65536, &off, "  Defender Real-Time : Active (default policy)\r\n");

    /* Hosts file parser */
    CcAppendStr(buf, 65536, &off, "\r\n=== HOSTS FILE CUSTOM ENTRIES ===\r\n");
    GetWindowsDirectoryA(hostsPath, sizeof(hostsPath));
    strncat_s(hostsPath, sizeof(hostsPath), "\\System32\\drivers\\etc\\hosts", _TRUNCATE);
    if (fopen_s(&fp, hostsPath, "rb") == 0 && fp)
    {
        char line[512];
        int customCount = 0;
        while (fgets(line, sizeof(line), fp))
        {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\0' || *p == '#' || *p == '\r' || *p == '\n') continue;
            /* trim newline */
            {
                size_t l = strlen(p);
                while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == '\n')) p[--l] = '\0';
            }
            if (CcContainsCI(p, filter))
            {
                CcAppendStr(buf, 65536, &off, "  [CUSTOM] %s\r\n", p);
                customCount++;
            }
        }
        fclose(fp);
        if (customCount == 0)
            CcAppendStr(buf, 65536, &off, "  (Clean: no custom host redirects found)\r\n");
    }
    else
    {
        CcAppendStr(buf, 65536, &off, "  Could not read hosts file.\r\n");
    }

    /* Environment Variables */
    CcAppendStr(buf, 65536, &off, "\r\n=== PROCESS ENVIRONMENT VARIABLES ===\r\n");
    {
        LPCH env = GetEnvironmentStringsA();
        if (env)
        {
            const char *p = env;
            while (*p)
            {
                if (*p != '=' && CcContainsCI(p, filter))
                    CcAppendStr(buf, 65536, &off, "  %s\r\n", p);
                p += strlen(p) + 1;
            }
            FreeEnvironmentStringsA(env);
        }
    }

    SetWindowTextA(g_hCcAuditEdit, buf);
    SetWindowTextA(g_hCcStatus, "System Security Posture, Hosts & Environment Audit complete (read-only).");
    free(buf);
}

/* ------------------------------------------------------------------------- */
/* Refresh & Export                                                          */
/* ------------------------------------------------------------------------- */

static void CcRefreshActiveTab(void)
{
    char filter[128] = {0};
    if (g_hCcSearch)
        GetWindowTextA(g_hCcSearch, filter, sizeof(filter));

    if (g_ccTab == 3)
    {
        ShowWindow(g_hCcList, SW_HIDE);
        ShowWindow(g_hCcAuditEdit, SW_SHOW);
        CcPopulateAuditText(filter);
    }
    else
    {
        ShowWindow(g_hCcAuditEdit, SW_HIDE);
        ShowWindow(g_hCcList, SW_SHOW);
        if (g_ccTab == 0) CcPopulateDrivers(filter);
        else if (g_ccTab == 1) CcPopulateTasks(filter);
        else CcPopulateHardware(filter);
    }
}

static void CcExportCurrent(HWND hwnd)
{
    OPENFILENAMEA ofn;
    char path[MAX_PATH] = "exocet_control_center.csv";
    FILE *fp = NULL;

    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrFilter = (g_ccTab == 3) ? "Text (*.txt)\0*.txt\0" : "CSV (*.csv)\0*.csv\0";
    ofn.lpstrDefExt = (g_ccTab == 3) ? "txt" : "csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameA(&ofn)) return;

    if (fopen_s(&fp, path, "wb") != 0 || !fp) return;

    if (g_ccTab == 3)
    {
        int len = GetWindowTextLengthA(g_hCcAuditEdit);
        char *txt = (char *)malloc((size_t)len + 2);
        if (txt)
        {
            GetWindowTextA(g_hCcAuditEdit, txt, len + 1);
            fwrite(txt, 1, strlen(txt), fp);
            free(txt);
        }
    }
    else
    {
        int rows = ListView_GetItemCount(g_hCcList);
        int r, c;
        for (r = 0; r < rows; r++)
        {
            for (c = 0; c < 5; c++)
            {
                char cell[256] = {0};
                ListView_GetItemText(g_hCcList, r, c, cell, sizeof(cell));
                fprintf(fp, "%s\"%s\"", c > 0 ? "," : "", cell);
            }
            fprintf(fp, "\r\n");
        }
    }
    fclose(fp);
    MessageBoxA(hwnd, "Control Center report exported.", "EXOCET Control Center", MB_OK | MB_ICONINFORMATION);
}

static void CcLayout(HWND hwnd)
{
    RECT rc;
    int w, h;
    GetClientRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;

    if (g_hCcTabBtn[0]) MoveWindow(g_hCcTabBtn[0], 12, 10, 145, 28, TRUE);
    if (g_hCcTabBtn[1]) MoveWindow(g_hCcTabBtn[1], 163, 10, 165, 28, TRUE);
    if (g_hCcTabBtn[2]) MoveWindow(g_hCcTabBtn[2], 334, 10, 155, 28, TRUE);
    if (g_hCcTabBtn[3]) MoveWindow(g_hCcTabBtn[3], 495, 10, 175, 28, TRUE);

    if (g_hCcSearch)  MoveWindow(g_hCcSearch, 12, 46, 260, 24, TRUE);
    if (g_hCcRefresh) MoveWindow(g_hCcRefresh, 280, 46, 86, 24, TRUE);
    if (g_hCcExport)  MoveWindow(g_hCcExport, 372, 46, 92, 24, TRUE);
    if (g_hCcStatus)  MoveWindow(g_hCcStatus, 474, 48, (w - 486 > 80) ? (w - 486) : 80, 22, TRUE);

    if (g_hCcList)
        MoveWindow(g_hCcList, 12, 78, (w - 24 > 100) ? (w - 24) : 100,
                   (h - 90 > 100) ? (h - 90) : 100, TRUE);
    if (g_hCcAuditEdit)
        MoveWindow(g_hCcAuditEdit, 12, 78, (w - 24 > 100) ? (w - 24) : 100,
                   (h - 90 > 100) ? (h - 90) : 100, TRUE);
}

static LRESULT CALLBACK CcWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        static const char *labels[CC_TAB_COUNT] = {
            "Kernel Drivers", "Scheduled Tasks", "USB & Hardware", "Security & Hosts Audit"
        };
        int i;
        HINSTANCE hi = GetModuleHandleA(NULL);
        for (i = 0; i < CC_TAB_COUNT; i++)
        {
            g_hCcTabBtn[i] = CreateWindowExA(0, "BUTTON", labels[i],
                WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | BS_PUSHLIKE | (i == 0 ? WS_GROUP : 0),
                0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)(IDC_CC_TAB0 + i), hi, NULL);
            if (g_fontBody) SendMessageA(g_hCcTabBtn[i], WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        }
        g_hCcSearch = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 200, 24,
            hwnd, (HMENU)(UINT_PTR)IDC_CC_SEARCH, hi, NULL);
        g_hCcRefresh = CreateWindowExA(0, "BUTTON", "Refresh",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 80, 24,
            hwnd, (HMENU)(UINT_PTR)IDC_CC_REFRESH, hi, NULL);
        g_hCcExport = CreateWindowExA(0, "BUTTON", "Export...",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 80, 24,
            hwnd, (HMENU)(UINT_PTR)IDC_CC_EXPORT, hi, NULL);
        g_hCcStatus = CreateWindowExA(0, "STATIC", "Ready",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE, 0, 0, 200, 22,
            hwnd, (HMENU)(UINT_PTR)IDC_CC_STATUS, hi, NULL);

        g_hCcList = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
            0, 0, 400, 300, hwnd, (HMENU)(UINT_PTR)IDC_CC_LIST, hi, NULL);
        ListView_SetExtendedListViewStyle(g_hCcList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        UiApplyListViewTheme(g_hCcList);

        g_hCcAuditEdit = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
            WS_CHILD | ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_HSCROLL,
            0, 0, 400, 300, hwnd, (HMENU)(UINT_PTR)IDC_CC_AUDIT_EDIT, hi, NULL);

        if (g_fontBody)
        {
            SendMessageA(g_hCcSearch, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
            SendMessageA(g_hCcRefresh, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
            SendMessageA(g_hCcExport, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
            SendMessageA(g_hCcStatus, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        }
        if (hFontMonitor)
            SendMessageA(g_hCcAuditEdit, WM_SETFONT, (WPARAM)hFontMonitor, TRUE);

        Button_SetCheck(g_hCcTabBtn[g_ccTab], BST_CHECKED);
        UiApplyWindowFrame(hwnd);
        CcLayout(hwnd);
        CcRefreshActiveTab();
        return 0;
    }
    case WM_SIZE:
        CcLayout(hwnd);
        return 0;
    case WM_COMMAND:
    {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (id >= IDC_CC_TAB0 && id < IDC_CC_TAB0 + CC_TAB_COUNT && code == BN_CLICKED)
        {
            g_ccTab = id - IDC_CC_TAB0;
            CcRefreshActiveTab();
            return 0;
        }
        if (id == IDC_CC_REFRESH && code == BN_CLICKED)
        {
            CcRefreshActiveTab();
            return 0;
        }
        if (id == IDC_CC_EXPORT && code == BN_CLICKED)
        {
            CcExportCurrent(hwnd);
            return 0;
        }
        if (id == IDC_CC_SEARCH && code == EN_CHANGE)
        {
            CcRefreshActiveTab();
            return 0;
        }
        break;
    }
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
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_hCcWnd = NULL;
        g_hCcList = NULL;
        g_hCcAuditEdit = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void ControlCenter_Open(HWND hwndParent, int initialTab)
{
    WNDCLASSA wc;
    if (initialTab >= 0 && initialTab < CC_TAB_COUNT)
        g_ccTab = initialTab;

    if (g_hCcWnd && IsWindow(g_hCcWnd))
    {
        int i;
        for (i = 0; i < CC_TAB_COUNT; i++)
            if (g_hCcTabBtn[i])
                Button_SetCheck(g_hCcTabBtn[i], i == g_ccTab ? BST_CHECKED : BST_UNCHECKED);
        CcRefreshActiveTab();
        ShowWindow(g_hCcWnd, SW_RESTORE);
        SetForegroundWindow(g_hCcWnd);
        return;
    }

    if (!GetClassInfoA(GetModuleHandleA(NULL), CC_WND_CLASS, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = CcWndProc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = CC_WND_CLASS;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        RegisterClassA(&wc);
    }

    g_hCcWnd = CreateWindowExA(0, CC_WND_CLASS,
                               "EXOCET Windows Internals Control Center",
                               WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
                               CW_USEDEFAULT, CW_USEDEFAULT, 980, 620,
                               hwndParent, NULL, GetModuleHandleA(NULL), NULL);
}

void ControlCenter_Cleanup(void)
{
    if (g_hCcWnd && IsWindow(g_hCcWnd))
        DestroyWindow(g_hCcWnd);
    g_hCcWnd = NULL;
}
