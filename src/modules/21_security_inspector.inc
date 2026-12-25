/* 21 security inspector: Native Windows Security & Privacy Inspector
 *
 * Features (100% native Win32 C, dynamic API loading — zero extra linker flags):
 *   1. Real-Time Privacy Radar: detects apps actively using Camera or Microphone
 *      via Windows CapabilityAccessManager registry (Win32 + UWP/Packaged apps)
 *   2. Authenticode Digital Signature Verifier (wintrust.dll WinVerifyTrust +
 *      crypt32.dll CryptQueryObject/CertGetNameStringA) & CNG SHA-256 Hasher
 *      (bcrypt.dll) + 1-Click VirusTotal lookup + Bulk Unsigned Process Scanner
 *   3. "Who's Locking This File?" via Windows Restart Manager API (rstrtmgr.dll)
 */

#define ID_SECURITY_INSP     1023

#define IDC_SEC_TAB_PRIV     8701
#define IDC_SEC_TAB_TRUST    8702
#define IDC_SEC_TAB_LOCK     8703
#define IDC_SEC_LIST         8704
#define IDC_SEC_REFRESH      8705
#define IDC_SEC_SCAN_ALL     8706
#define IDC_SEC_BROWSE_FILE  8707
#define IDC_SEC_EDIT_FILE    8708
#define IDC_SEC_CHECK_LOCK   8709
#define IDC_SEC_VT_OPEN      8710
#define IDC_SEC_COPY_HASH    8711
#define IDC_SEC_KILL_SEL     8712
#define IDC_SEC_FW_SEL       8713

#define WM_SEC_SCAN_DONE     (WM_APP + 45)
#define TIMER_ID_SEC_POLL    42

/* ------------------------------------------------------------------------- */
/* Minimal WinTrust / Crypto / BCrypt / RestartManager ABI Structs           */
/* ------------------------------------------------------------------------- */
#define SEC_WTD_UI_NONE               2
#define SEC_WTD_REVOKE_NONE           0
#define SEC_WTD_CHOICE_FILE           1
#define SEC_WTD_STATEACTION_VERIFY    1
#define SEC_WTD_STATEACTION_CLOSE     2
#define SEC_WTD_REVOCATION_CHECK_NONE 0x00000010
#define SEC_WTD_CACHE_ONLY_URL_RETRIEVAL 0x00001000

typedef struct
{
    DWORD cbStruct;
    LPCWSTR pcwszFilePath;
    HANDLE hFile;
    GUID *pgKnownSubject;
} SEC_WINTRUST_FILE_INFO;

typedef struct
{
    DWORD cbStruct;
    LPVOID pPolicyCallbackData;
    LPVOID pSIPClientData;
    DWORD dwUIChoice;
    DWORD fdwRevocationChecks;
    DWORD dwUnionChoice;
    SEC_WINTRUST_FILE_INFO *pFile;
    DWORD dwStateAction;
    HANDLE hWVTStateData;
    WCHAR *pwszURLReference;
    DWORD dwProvFlags;
    DWORD dwUIContext;
    LPVOID pSignatureSettings;
} SEC_WINTRUST_DATA;

typedef LONG (WINAPI *PFN_WinVerifyTrust)(HWND, GUID *, LPVOID);

/* Crypt32 minimal declarations */
#define SEC_CERT_QUERY_OBJECT_FILE         1
#define SEC_CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED (1 << 10)
#define SEC_CERT_QUERY_FORMAT_FLAG_BINARY  (1 << 1)
#define SEC_CERT_NAME_SIMPLE_DISPLAY_TYPE  4
#define SEC_CMSG_SIGNER_INFO_PARAM         6

typedef BOOL (WINAPI *PFN_CryptQueryObject)(
    DWORD, const void *, DWORD, DWORD, DWORD,
    DWORD *, DWORD *, DWORD *, void **, void **, const void **);
typedef BOOL (WINAPI *PFN_CryptMsgGetParam)(void *, DWORD, DWORD, void *, DWORD *);
typedef const void * (WINAPI *PFN_CertFindCertificateInStore)(void *, DWORD, DWORD, DWORD, const void *, const void *);
typedef DWORD (WINAPI *PFN_CertGetNameStringA)(const void *, DWORD, DWORD, void *, LPSTR, DWORD);
typedef BOOL (WINAPI *PFN_CertFreeCertificateContext)(const void *);
typedef BOOL (WINAPI *PFN_CertCloseStore)(void *, DWORD);
typedef BOOL (WINAPI *PFN_CryptMsgClose)(void *);

/* Minimal CERT_INFO / CMSG_SIGNER_INFO for Issuer+Serial lookup */
typedef struct { DWORD cbData; BYTE *pbData; } SEC_CRYPT_BLOB;
typedef struct { LPSTR pszObjId; SEC_CRYPT_BLOB Parameters; } SEC_CRYPT_ALG_ID;
typedef struct
{
    DWORD dwVersion;
    SEC_CRYPT_BLOB Issuer;
    SEC_CRYPT_BLOB SerialNumber;
    SEC_CRYPT_ALG_ID HashAlgorithm;
    SEC_CRYPT_ALG_ID HashEncryptionAlgorithm;
    SEC_CRYPT_BLOB EncryptedHash;
    SEC_CRYPT_BLOB AuthAttrs;
    SEC_CRYPT_BLOB UnauthAttrs;
} SEC_CMSG_SIGNER_INFO;

typedef struct
{
    DWORD dwVersion;
    SEC_CRYPT_BLOB SerialNumber;
    SEC_CRYPT_ALG_ID SignatureAlgorithm;
    SEC_CRYPT_BLOB Issuer;
    FILETIME NotBefore;
    FILETIME NotAfter;
    SEC_CRYPT_BLOB Subject;
    /* remaining fields unused by CERT_FIND_SUBJECT_CERT */
    BYTE _pad[128];
} SEC_CERT_INFO;

#define SEC_CERT_FIND_SUBJECT_CERT (11 << 16)
#define SEC_X509_ASN_ENCODING      0x00000001
#define SEC_PKCS_7_ASN_ENCODING    0x00010000

/* BCrypt minimal declarations */
typedef LONG (WINAPI *PFN_BCryptOpenAlgorithmProvider)(void **, LPCWSTR, LPCWSTR, ULONG);
typedef LONG (WINAPI *PFN_BCryptCloseAlgorithmProvider)(void *, ULONG);
typedef LONG (WINAPI *PFN_BCryptGetProperty)(void *, LPCWSTR, PUCHAR, ULONG, ULONG *, ULONG);
typedef LONG (WINAPI *PFN_BCryptCreateHash)(void *, void **, PUCHAR, ULONG, PUCHAR, ULONG, ULONG);
typedef LONG (WINAPI *PFN_BCryptHashData)(void *, PUCHAR, ULONG, ULONG);
typedef LONG (WINAPI *PFN_BCryptFinishHash)(void *, PUCHAR, ULONG, ULONG);
typedef LONG (WINAPI *PFN_BCryptDestroyHash)(void *);

/* Restart Manager minimal declarations */
#define SEC_CCH_RM_SESSION_KEY 32
#define SEC_CCH_RM_MAX_APP_NAME 255
#define SEC_CCH_RM_MAX_SVC_NAME 63

typedef struct
{
    DWORD dwProcessId;
    FILETIME ProcessStartTime;
} SEC_RM_UNIQUE_PROCESS;

typedef struct
{
    SEC_RM_UNIQUE_PROCESS Process;
    WCHAR strAppName[SEC_CCH_RM_MAX_APP_NAME + 1];
    WCHAR strServiceShortName[SEC_CCH_RM_MAX_SVC_NAME + 1];
    DWORD ApplicationType;
    ULONG AppStatus;
    DWORD TSSessionId;
    BOOL bRestartable;
} SEC_RM_PROCESS_INFO;

typedef DWORD (WINAPI *PFN_RmStartSession)(DWORD *, DWORD, WCHAR *);
typedef DWORD (WINAPI *PFN_RmRegisterResources)(DWORD, UINT, LPCWSTR *, UINT, void *, UINT, LPCWSTR *);
typedef DWORD (WINAPI *PFN_RmGetList)(DWORD, UINT *, UINT *, SEC_RM_PROCESS_INFO *, LPDWORD);
typedef DWORD (WINAPI *PFN_RmEndSession)(DWORD);

/* ------------------------------------------------------------------------- */
/* Module State                                                              */
/* ------------------------------------------------------------------------- */
typedef struct
{
    char device[16];     /* "Camera" or "Microphone" */
    char appName[128];
    char fullPath[MAX_PATH];
    int activeNow;       /* 1 = actively streaming right now */
    ULONGLONG startFt;
} SecPrivacyItem;

typedef struct
{
    DWORD pid;
    char exeName[64];
    char fullPath[MAX_PATH];
    int sigStatus;       /* 0 = Unknown, 1 = Valid Signed, 2 = Unsigned, 3 = Invalid/Tampered */
    char signer[96];
    char sha256[68];
} SecTrustItem;

typedef struct
{
    DWORD pid;
    char appName[128];
    char serviceName[64];
    char appType[32];
} SecLockItem;

#define SEC_PRIV_MAX   64
#define SEC_TRUST_MAX  256
#define SEC_LOCK_MAX   64

static HWND hBtnSecurity = NULL;
static HWND hSecDlg = NULL;
static HWND hSecTabBtns[3] = {NULL, NULL, NULL};
static HWND hSecList = NULL;
static HWND hSecBtnRefresh = NULL;
static HWND hSecBtnScanAll = NULL;
static HWND hSecEditFile = NULL;
static HWND hSecBtnBrowse = NULL;
static HWND hSecBtnCheckLock = NULL;
static HWND hSecBtnVT = NULL;
static HWND hSecBtnCopyHash = NULL;
static HWND hSecBtnKill = NULL;
static HWND hSecBtnFw = NULL;

static int g_secMode = 0; /* 0 = Privacy, 1 = Process Trust, 2 = File Locks */
static SecPrivacyItem g_secPriv[SEC_PRIV_MAX];
static int g_secPrivCount = 0;
static int g_secCamActiveCount = 0;
static int g_secMicActiveCount = 0;
static int g_secPrevCamActive = 0;
static int g_secPrevMicActive = 0;
static ULONGLONG g_secLastPrivPoll = 0;

static SecTrustItem g_secTrust[SEC_TRUST_MAX];
static int g_secTrustCount = 0;
static volatile LONG g_secScanRunning = 0;
static CRITICAL_SECTION g_secLock;
static int g_secLockReady = 0;

static SecLockItem g_secLocks[SEC_LOCK_MAX];
static int g_secLockCount = 0;
static char g_secLockStatus[160] = "Select or paste a file path to check which process is locking it.";

static void SecEnsureLock(void)
{
    if (!g_secLockReady)
    {
        InitializeCriticalSection(&g_secLock);
        g_secLockReady = 1;
    }
}

/* ------------------------------------------------------------------------- */
/* 1. Camera & Microphone Privacy Scanner (CapabilityAccessManager)          */
/* ------------------------------------------------------------------------- */
static void SecExtractFriendlyAppName(const char *rawKey, int nonPackaged, char *outName, size_t outSz, char *outPath, size_t pathSz)
{
    outPath[0] = '\0';
    if (nonPackaged)
    {
        /* NonPackaged keys encode '#' instead of '\' */
        char decoded[MAX_PATH];
        size_t i = 0;
        const char *p = rawKey;
        const char *slash;
        while (*p && i + 1 < sizeof(decoded))
        {
            decoded[i++] = (*p == '#') ? '\\' : *p;
            p++;
        }
        decoded[i] = '\0';
        strncpy_s(outPath, pathSz, decoded, _TRUNCATE);
        slash = strrchr(decoded, '\\');
        strncpy_s(outName, outSz, slash ? (slash + 1) : decoded, _TRUNCATE);
    }
    else
    {
        /* Packaged UWP: e.g. "Microsoft.WindowsCamera_8wekyb3d8bbwe" -> "Microsoft.WindowsCamera" */
        const char *us = strchr(rawKey, '_');
        if (us && (size_t)(us - rawKey) < outSz)
        {
            size_t n = (size_t)(us - rawKey);
            memcpy(outName, rawKey, n);
            outName[n] = '\0';
        }
        else
        {
            strncpy_s(outName, outSz, rawKey, _TRUNCATE);
        }
    }
}

static void SecScanConsentSubtree(HKEY hRoot, const char *subPath, const char *deviceLabel, int nonPackaged)
{
    HKEY hKey = NULL;
    DWORD idx = 0;
    char nameBuf[MAX_PATH];

    if (RegOpenKeyExA(hRoot, subPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return;

    for (;;)
    {
        DWORD nameLen = (DWORD)sizeof(nameBuf);
        LONG rc = RegEnumKeyExA(hKey, idx++, nameBuf, &nameLen, NULL, NULL, NULL, NULL);
        HKEY hApp = NULL;
        ULONGLONG startFt = 0, stopFt = 0;
        DWORD szStart = sizeof(startFt), szStop = sizeof(stopFt);
        DWORD type = 0;

        if (rc != ERROR_SUCCESS)
            break;
        if (!nonPackaged && _stricmp(nameBuf, "NonPackaged") == 0)
            continue;
        if (g_secPrivCount >= SEC_PRIV_MAX)
            break;

        if (RegOpenKeyExA(hKey, nameBuf, 0, KEY_READ, &hApp) == ERROR_SUCCESS)
        {
            LONG r1 = RegQueryValueExA(hApp, "LastUsedTimeStart", NULL, &type, (BYTE *)&startFt, &szStart);
            LONG r2 = RegQueryValueExA(hApp, "LastUsedTimeStop", NULL, &type, (BYTE *)&stopFt, &szStop);
            RegCloseKey(hApp);

            if (r1 == ERROR_SUCCESS && startFt > 0)
            {
                int active = (r2 != ERROR_SUCCESS || stopFt == 0);
                SecPrivacyItem *it = &g_secPriv[g_secPrivCount++];
                ZeroMemory(it, sizeof(*it));
                strncpy_s(it->device, sizeof(it->device), deviceLabel, _TRUNCATE);
                SecExtractFriendlyAppName(nameBuf, nonPackaged, it->appName, sizeof(it->appName), it->fullPath, sizeof(it->fullPath));
                it->activeNow = active;
                it->startFt = startFt;
                if (active)
                {
                    if (deviceLabel[0] == 'C') g_secCamActiveCount++;
                    else g_secMicActiveCount++;
                }
            }
        }
    }
    RegCloseKey(hKey);
}

static int SecComparePriv(const void *a, const void *b)
{
    const SecPrivacyItem *x = (const SecPrivacyItem *)a;
    const SecPrivacyItem *y = (const SecPrivacyItem *)b;
    if (x->activeNow != y->activeNow)
        return y->activeNow - x->activeNow;
    if (x->startFt > y->startFt) return -1;
    if (x->startFt < y->startFt) return 1;
    return _stricmp(x->appName, y->appName);
}

static void SecRefreshPrivacy(int announceChanges)
{
    g_secPrivCount = 0;
    g_secCamActiveCount = 0;
    g_secMicActiveCount = 0;

    SecScanConsentSubtree(HKEY_CURRENT_USER,
        "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\webcam",
        "Camera", 0);
    SecScanConsentSubtree(HKEY_CURRENT_USER,
        "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\webcam\\NonPackaged",
        "Camera", 1);
    SecScanConsentSubtree(HKEY_CURRENT_USER,
        "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone",
        "Microphone", 0);
    SecScanConsentSubtree(HKEY_CURRENT_USER,
        "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone\\NonPackaged",
        "Microphone", 1);

    if (g_secPrivCount > 1)
        qsort(g_secPriv, (size_t)g_secPrivCount, sizeof(SecPrivacyItem), SecComparePriv);

    if (announceChanges)
    {
        if (g_secCamActiveCount > 0 && g_secPrevCamActive == 0)
            TtsAnunciarAcao("Privacy alert: Camera is now in use.");
        if (g_secMicActiveCount > 0 && g_secPrevMicActive == 0)
            TtsAnunciarAcao("Privacy alert: Microphone is now active.");
    }
    g_secPrevCamActive = g_secCamActiveCount;
    g_secPrevMicActive = g_secMicActiveCount;

    if (hBtnSecurity)
    {
        if (g_secCamActiveCount > 0 && g_secMicActiveCount > 0)
            SetWindowTextA(hBtnSecurity, "CAM+MIC!");
        else if (g_secCamActiveCount > 0)
            SetWindowTextA(hBtnSecurity, "CAM LIVE");
        else if (g_secMicActiveCount > 0)
            SetWindowTextA(hBtnSecurity, "MIC LIVE");
        else
            SetWindowTextA(hBtnSecurity, "Security");
        InvalidateRect(hBtnSecurity, NULL, FALSE);
    }
}

/* Lightweight periodic hook called from AtualizarMonitor() every ~3s */
static void SecurityInspector_Tick(void)
{
    ULONGLONG now = GetTickCount64();
    if (now - g_secLastPrivPoll < 3000ULL)
        return;
    g_secLastPrivPoll = now;
    SecRefreshPrivacy(1);
    if (hSecDlg && IsWindow(hSecDlg) && g_secMode == 0)
        InvalidateRect(hSecDlg, NULL, FALSE);
}

/* ------------------------------------------------------------------------- */
/* 2. Authenticode Signature Verifier + CNG SHA-256 Hasher                   */
/* ------------------------------------------------------------------------- */
static int SecComputeSha256(const char *filePath, char *outHex, size_t outSz)
{
    static HMODULE hBcrypt = NULL;
    static PFN_BCryptOpenAlgorithmProvider pOpen = NULL;
    static PFN_BCryptCloseAlgorithmProvider pClose = NULL;
    static PFN_BCryptGetProperty pGetProp = NULL;
    static PFN_BCryptCreateHash pCreateHash = NULL;
    static PFN_BCryptHashData pHashData = NULL;
    static PFN_BCryptFinishHash pFinishHash = NULL;
    static PFN_BCryptDestroyHash pDestroyHash = NULL;

    HANDLE hFile = INVALID_HANDLE_VALUE;
    void *hAlg = NULL;
    void *hHash = NULL;
    BYTE *hashObj = NULL;
    DWORD hashObjSz = 0, cbData = 0;
    BYTE hash[32];
    BYTE buf[16384];
    DWORD read = 0;
    int ok = 0;

    strncpy_s(outHex, outSz, "Unavailable", _TRUNCATE);
    if (!filePath || !filePath[0])
        return 0;

    if (!hBcrypt)
    {
        hBcrypt = LoadLibraryA("bcrypt.dll");
        if (hBcrypt)
        {
            pOpen = (PFN_BCryptOpenAlgorithmProvider)(void *)GetProcAddress(hBcrypt, "BCryptOpenAlgorithmProvider");
            pClose = (PFN_BCryptCloseAlgorithmProvider)(void *)GetProcAddress(hBcrypt, "BCryptCloseAlgorithmProvider");
            pGetProp = (PFN_BCryptGetProperty)(void *)GetProcAddress(hBcrypt, "BCryptGetProperty");
            pCreateHash = (PFN_BCryptCreateHash)(void *)GetProcAddress(hBcrypt, "BCryptCreateHash");
            pHashData = (PFN_BCryptHashData)(void *)GetProcAddress(hBcrypt, "BCryptHashData");
            pFinishHash = (PFN_BCryptFinishHash)(void *)GetProcAddress(hBcrypt, "BCryptFinishHash");
            pDestroyHash = (PFN_BCryptDestroyHash)(void *)GetProcAddress(hBcrypt, "BCryptDestroyHash");
        }
    }
    if (!pOpen || !pClose || !pGetProp || !pCreateHash || !pHashData || !pFinishHash || !pDestroyHash)
        return 0;

    hFile = CreateFileA(filePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return 0;

    if (pOpen(&hAlg, L"SHA256", NULL, 0) != 0)
        goto done;
    if (pGetProp(hAlg, L"ObjectLength", (PUCHAR)&hashObjSz, sizeof(hashObjSz), &cbData, 0) != 0 || hashObjSz == 0)
        goto done;
    hashObj = (BYTE *)malloc(hashObjSz);
    if (!hashObj)
        goto done;
    if (pCreateHash(hAlg, &hHash, hashObj, hashObjSz, NULL, 0, 0) != 0)
        goto done;

    while (ReadFile(hFile, buf, sizeof(buf), &read, NULL) && read > 0)
    {
        if (pHashData(hHash, buf, read, 0) != 0)
            goto done;
    }

    if (pFinishHash(hHash, hash, sizeof(hash), 0) == 0)
    {
        static const char hex[] = "0123456789abcdef";
        int i;
        if (outSz >= 65)
        {
            for (i = 0; i < 32; i++)
            {
                outHex[i * 2]     = hex[(hash[i] >> 4) & 0xF];
                outHex[i * 2 + 1] = hex[hash[i] & 0xF];
            }
            outHex[64] = '\0';
            ok = 1;
        }
    }

done:
    if (hHash) pDestroyHash(hHash);
    if (hashObj) free(hashObj);
    if (hAlg) pClose(hAlg, 0);
    if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
    return ok;
}

static void SecExtractSignerName(const wchar_t *wPath, char *outSigner, size_t outSz)
{
    static HMODULE hCrypt = NULL;
    static PFN_CryptQueryObject pQuery = NULL;
    static PFN_CryptMsgGetParam pMsgParam = NULL;
    static PFN_CertFindCertificateInStore pFindCert = NULL;
    static PFN_CertGetNameStringA pGetName = NULL;
    static PFN_CertFreeCertificateContext pFreeCert = NULL;
    static PFN_CertCloseStore pCloseStore = NULL;
    static PFN_CryptMsgClose pCloseMsg = NULL;

    void *hStore = NULL, *hMsg = NULL;
    DWORD enc = 0, ctype = 0, ftype = 0;
    DWORD cbSigner = 0;
    SEC_CMSG_SIGNER_INFO *si = NULL;

    outSigner[0] = '\0';
    if (!hCrypt)
    {
        hCrypt = LoadLibraryA("crypt32.dll");
        if (hCrypt)
        {
            pQuery = (PFN_CryptQueryObject)(void *)GetProcAddress(hCrypt, "CryptQueryObject");
            pMsgParam = (PFN_CryptMsgGetParam)(void *)GetProcAddress(hCrypt, "CryptMsgGetParam");
            pFindCert = (PFN_CertFindCertificateInStore)(void *)GetProcAddress(hCrypt, "CertFindCertificateInStore");
            pGetName = (PFN_CertGetNameStringA)(void *)GetProcAddress(hCrypt, "CertGetNameStringA");
            pFreeCert = (PFN_CertFreeCertificateContext)(void *)GetProcAddress(hCrypt, "CertFreeCertificateContext");
            pCloseStore = (PFN_CertCloseStore)(void *)GetProcAddress(hCrypt, "CertCloseStore");
            pCloseMsg = (PFN_CryptMsgClose)(void *)GetProcAddress(hCrypt, "CryptMsgClose");
        }
    }
    if (!pQuery || !pMsgParam || !pFindCert || !pGetName || !pFreeCert || !pCloseStore || !pCloseMsg)
        return;

    if (!pQuery(SEC_CERT_QUERY_OBJECT_FILE, wPath,
                SEC_CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                SEC_CERT_QUERY_FORMAT_FLAG_BINARY, 0,
                &enc, &ctype, &ftype, &hStore, &hMsg, NULL))
        return;

    if (pMsgParam(hMsg, SEC_CMSG_SIGNER_INFO_PARAM, 0, NULL, &cbSigner) && cbSigner > 0 && cbSigner < 65536)
    {
        si = (SEC_CMSG_SIGNER_INFO *)malloc(cbSigner);
        if (si && pMsgParam(hMsg, SEC_CMSG_SIGNER_INFO_PARAM, 0, si, &cbSigner))
        {
            SEC_CERT_INFO ci;
            const void *pCert;
            ZeroMemory(&ci, sizeof(ci));
            ci.Issuer = si->Issuer;
            ci.SerialNumber = si->SerialNumber;
            pCert = pFindCert(hStore, SEC_X509_ASN_ENCODING | SEC_PKCS_7_ASN_ENCODING,
                              0, SEC_CERT_FIND_SUBJECT_CERT, &ci, NULL);
            if (pCert)
            {
                pGetName(pCert, SEC_CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, outSigner, (DWORD)outSz);
                pFreeCert(pCert);
            }
        }
        free(si);
    }

    if (hStore) pCloseStore(hStore, 0);
    if (hMsg) pCloseMsg(hMsg);
}

static void SecVerifyFileTrust(const char *filePath, int *outStatus, char *outSigner, size_t signerSz)
{
    static HMODULE hWintrust = NULL;
    static PFN_WinVerifyTrust pWvt = NULL;
    /* WINTRUST_ACTION_GENERIC_VERIFY_V2 */
    GUID actionGuid = {0x00aac56b, 0xcd44, 0x11d0, {0x8c, 0xc2, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee}};
    WCHAR wPath[MAX_PATH];
    SEC_WINTRUST_FILE_INFO fi;
    SEC_WINTRUST_DATA wd;
    LONG status;

    *outStatus = 0;
    strncpy_s(outSigner, signerSz, "Unknown", _TRUNCATE);
    if (!filePath || !filePath[0])
        return;

    if (!hWintrust)
    {
        hWintrust = LoadLibraryA("wintrust.dll");
        if (hWintrust)
            pWvt = (PFN_WinVerifyTrust)(void *)GetProcAddress(hWintrust, "WinVerifyTrust");
    }
    if (!pWvt)
        return;

    if (MultiByteToWideChar(CP_ACP, 0, filePath, -1, wPath, MAX_PATH) <= 0)
        return;

    ZeroMemory(&fi, sizeof(fi));
    fi.cbStruct = sizeof(fi);
    fi.pcwszFilePath = wPath;

    ZeroMemory(&wd, sizeof(wd));
    wd.cbStruct = sizeof(wd);
    wd.dwUIChoice = SEC_WTD_UI_NONE;
    wd.fdwRevocationChecks = SEC_WTD_REVOKE_NONE;
    wd.dwUnionChoice = SEC_WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = SEC_WTD_STATEACTION_VERIFY;
    wd.dwProvFlags = SEC_WTD_REVOCATION_CHECK_NONE | SEC_WTD_CACHE_ONLY_URL_RETRIEVAL;

    status = pWvt(NULL, &actionGuid, &wd);

    /* Close state data */
    wd.dwStateAction = SEC_WTD_STATEACTION_CLOSE;
    pWvt(NULL, &actionGuid, &wd);

    if (status == ERROR_SUCCESS)
    {
        *outStatus = 1;
        SecExtractSignerName(wPath, outSigner, signerSz);
        if (!outSigner[0])
            strncpy_s(outSigner, signerSz, "Verified (Catalog/OS)", _TRUNCATE);
    }
    else if ((DWORD)status == 0x800B0100UL) /* TRUST_E_NOSIGNATURE */
    {
        *outStatus = 2;
        strncpy_s(outSigner, signerSz, "UNSIGNED", _TRUNCATE);
    }
    else
    {
        *outStatus = 3;
        SecExtractSignerName(wPath, outSigner, signerSz);
        if (!outSigner[0])
            strncpy_s(outSigner, signerSz, "INVALID / UNTRUSTED", _TRUNCATE);
    }
}

typedef struct
{
    DWORD singlePid;
    char singleExe[64];
} SecScanJob;

static DWORD WINAPI SecTrustScanThread(LPVOID param)
{
    SecScanJob *job = (SecScanJob *)param;
    SecTrustItem *results = (SecTrustItem *)calloc(SEC_TRUST_MAX, sizeof(SecTrustItem));
    int count = 0;

    if (results)
    {
        if (job && job->singlePid > 4)
        {
            char path[MAX_PATH] = "";
            if (FwGetExePath(job->singlePid, job->singleExe, path, sizeof(path)))
            {
                SecTrustItem *it = &results[count++];
                it->pid = job->singlePid;
                strncpy_s(it->exeName, sizeof(it->exeName), job->singleExe, _TRUNCATE);
                strncpy_s(it->fullPath, sizeof(it->fullPath), path, _TRUNCATE);
                SecVerifyFileTrust(path, &it->sigStatus, it->signer, sizeof(it->signer));
                SecComputeSha256(path, it->sha256, sizeof(it->sha256));
            }
        }
        else
        {
            /* Scan unique running processes */
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snap != INVALID_HANDLE_VALUE)
            {
                PROCESSENTRY32 pe;
                pe.dwSize = sizeof(pe);
                if (Process32First(snap, &pe))
                {
                    do
                    {
                        char path[MAX_PATH] = "";
                        int k, dup = 0;
                        HANDLE hp;
                        DWORD sz = sizeof(path);

                        if (pe.th32ProcessID <= 4 || count >= SEC_TRUST_MAX)
                            continue;

                        hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                        if (!hp)
                            continue;
                        if (!QueryFullProcessImageNameA(hp, 0, path, &sz) || !path[0])
                        {
                            CloseHandle(hp);
                            continue;
                        }
                        CloseHandle(hp);

                        for (k = 0; k < count; k++)
                        {
                            if (_stricmp(results[k].fullPath, path) == 0)
                            {
                                dup = 1;
                                break;
                            }
                        }
                        if (dup)
                            continue;

                        {
                            SecTrustItem *it = &results[count++];
                            it->pid = pe.th32ProcessID;
                            strncpy_s(it->exeName, sizeof(it->exeName), pe.szExeFile, _TRUNCATE);
                            strncpy_s(it->fullPath, sizeof(it->fullPath), path, _TRUNCATE);
                            SecVerifyFileTrust(path, &it->sigStatus, it->signer, sizeof(it->signer));
                            /* Compute SHA-256 for unsigned/invalid right away; on-demand or all if <= 40 */
                            if (it->sigStatus != 1 || count <= 30)
                                SecComputeSha256(path, it->sha256, sizeof(it->sha256));
                            else
                                strncpy_s(it->sha256, sizeof(it->sha256), "(verified)", _TRUNCATE);
                        }
                    } while (Process32Next(snap, &pe));
                }
                CloseHandle(snap);
            }
        }

        /* Sort: Invalid(3) & Unsigned(2) first, then Signed(1) */
        {
            int i, j;
            for (i = 0; i < count; i++)
            {
                for (j = i + 1; j < count; j++)
                {
                    if (results[j].sigStatus > results[i].sigStatus)
                    {
                        SecTrustItem tmp = results[i];
                        results[i] = results[j];
                        results[j] = tmp;
                    }
                }
            }
        }

        SecEnsureLock();
        EnterCriticalSection(&g_secLock);
        memcpy(g_secTrust, results, (size_t)count * sizeof(SecTrustItem));
        g_secTrustCount = count;
        LeaveCriticalSection(&g_secLock);
        free(results);
    }

    free(job);
    InterlockedExchange(&g_secScanRunning, 0);
    if (hSecDlg && IsWindow(hSecDlg))
        PostMessageA(hSecDlg, WM_SEC_SCAN_DONE, 0, 0);
    return 0;
}

static void SecStartTrustScan(DWORD singlePid, const char *singleExe)
{
    SecScanJob *job;
    HANDLE th;

    if (InterlockedCompareExchange(&g_secScanRunning, 1, 0) != 0)
        return;

    job = (SecScanJob *)calloc(1, sizeof(SecScanJob));
    if (!job)
    {
        InterlockedExchange(&g_secScanRunning, 0);
        return;
    }
    job->singlePid = singlePid;
    if (singleExe)
        strncpy_s(job->singleExe, sizeof(job->singleExe), singleExe, _TRUNCATE);

    th = CreateThread(NULL, 0, SecTrustScanThread, job, 0, NULL);
    if (th)
        CloseHandle(th);
    else
    {
        free(job);
        InterlockedExchange(&g_secScanRunning, 0);
    }
}

/* ------------------------------------------------------------------------- */
/* 3. "Who's Locking This File?" (Restart Manager API)                       */
/* ------------------------------------------------------------------------- */
static void SecCheckFileLocks(const char *filePath)
{
    static HMODULE hRm = NULL;
    static PFN_RmStartSession pStart = NULL;
    static PFN_RmRegisterResources pReg = NULL;
    static PFN_RmGetList pGetList = NULL;
    static PFN_RmEndSession pEnd = NULL;

    DWORD sess = 0;
    WCHAR sessKey[SEC_CCH_RM_SESSION_KEY + 2];
    WCHAR wPath[MAX_PATH];
    LPCWSTR files[1];
    UINT needed = 0, count = 0;
    DWORD reason = 0;
    DWORD err;

    g_secLockCount = 0;
    if (!filePath || !filePath[0])
    {
        strncpy_s(g_secLockStatus, sizeof(g_secLockStatus), "Enter or browse a file path first.", _TRUNCATE);
        return;
    }

    if (!hRm)
    {
        hRm = LoadLibraryA("rstrtmgr.dll");
        if (hRm)
        {
            pStart = (PFN_RmStartSession)(void *)GetProcAddress(hRm, "RmStartSession");
            pReg = (PFN_RmRegisterResources)(void *)GetProcAddress(hRm, "RmRegisterResources");
            pGetList = (PFN_RmGetList)(void *)GetProcAddress(hRm, "RmGetList");
            pEnd = (PFN_RmEndSession)(void *)GetProcAddress(hRm, "RmEndSession");
        }
    }
    if (!pStart || !pReg || !pGetList || !pEnd)
    {
        strncpy_s(g_secLockStatus, sizeof(g_secLockStatus), "Windows Restart Manager API unavailable.", _TRUNCATE);
        return;
    }

    if (MultiByteToWideChar(CP_ACP, 0, filePath, -1, wPath, MAX_PATH) <= 0)
        return;

    ZeroMemory(sessKey, sizeof(sessKey));
    if (pStart(&sess, 0, sessKey) != ERROR_SUCCESS)
    {
        strncpy_s(g_secLockStatus, sizeof(g_secLockStatus), "Could not start Restart Manager session.", _TRUNCATE);
        return;
    }

    files[0] = wPath;
    if (pReg(sess, 1, files, 0, NULL, 0, NULL) == ERROR_SUCCESS)
    {
        err = pGetList(sess, &needed, &count, NULL, &reason);
        if (err == ERROR_MORE_DATA && needed > 0)
        {
            SEC_RM_PROCESS_INFO *arr = (SEC_RM_PROCESS_INFO *)calloc(needed, sizeof(SEC_RM_PROCESS_INFO));
            if (arr)
            {
                count = needed;
                if (pGetList(sess, &needed, &count, arr, &reason) == ERROR_SUCCESS)
                {
                    UINT i;
                    for (i = 0; i < count && g_secLockCount < SEC_LOCK_MAX; i++)
                    {
                        SecLockItem *it = &g_secLocks[g_secLockCount++];
                        ZeroMemory(it, sizeof(*it));
                        it->pid = arr[i].Process.dwProcessId;
                        WideCharToMultiByte(CP_ACP, 0, arr[i].strAppName, -1, it->appName, sizeof(it->appName), NULL, NULL);
                        WideCharToMultiByte(CP_ACP, 0, arr[i].strServiceShortName, -1, it->serviceName, sizeof(it->serviceName), NULL, NULL);
                        switch (arr[i].ApplicationType)
                        {
                        case 1: strncpy_s(it->appType, sizeof(it->appType), "Main Window", _TRUNCATE); break;
                        case 2: strncpy_s(it->appType, sizeof(it->appType), "Desktop App", _TRUNCATE); break;
                        case 3: strncpy_s(it->appType, sizeof(it->appType), "Windows Service", _TRUNCATE); break;
                        case 4: strncpy_s(it->appType, sizeof(it->appType), "Explorer", _TRUNCATE); break;
                        case 5: strncpy_s(it->appType, sizeof(it->appType), "Console App", _TRUNCATE); break;
                        default: strncpy_s(it->appType, sizeof(it->appType), "Process", _TRUNCATE); break;
                        }
                    }
                    snprintf(g_secLockStatus, sizeof(g_secLockStatus),
                             "Found %d process(es) locking this file.", g_secLockCount);
                }
                free(arr);
            }
        }
        else if (err == ERROR_SUCCESS)
        {
            strncpy_s(g_secLockStatus, sizeof(g_secLockStatus), "No processes are currently locking this file.", _TRUNCATE);
        }
        else
        {
            strncpy_s(g_secLockStatus, sizeof(g_secLockStatus), "Could not query file locks (check path/permissions).", _TRUNCATE);
        }
    }
    else
    {
        strncpy_s(g_secLockStatus, sizeof(g_secLockStatus), "File not found or inaccessible.", _TRUNCATE);
    }

    pEnd(sess);
}

/* ------------------------------------------------------------------------- */
/* Security Inspector UI Window                                              */
/* ------------------------------------------------------------------------- */
static void SecSetupListColumns(void)
{
    LVCOLUMNA lvc;
    if (!hSecList)
        return;

    ListView_DeleteAllItems(hSecList);
    while (ListView_DeleteColumn(hSecList, 0)) {}

    ZeroMemory(&lvc, sizeof(lvc));
    lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    lvc.fmt = LVCFMT_LEFT;

    if (g_secMode == 0)
    {
        const char *cols[4] = {"Device", "Status", "Application", "Path / Package"};
        int w[4] = {100, 110, 200, 340};
        int i;
        for (i = 0; i < 4; i++)
        {
            lvc.pszText = (LPSTR)cols[i];
            lvc.cx = w[i];
            ListView_InsertColumn(hSecList, i, &lvc);
        }
    }
    else if (g_secMode == 1)
    {
        const char *cols[5] = {"Trust", "Process", "PID", "Signer / Publisher", "SHA-256"};
        int w[5] = {96, 150, 62, 190, 260};
        int i;
        for (i = 0; i < 5; i++)
        {
            lvc.pszText = (LPSTR)cols[i];
            lvc.cx = w[i];
            ListView_InsertColumn(hSecList, i, &lvc);
        }
    }
    else
    {
        const char *cols[4] = {"PID", "Locking Application", "Type", "Service"};
        int w[4] = {74, 300, 140, 220};
        int i;
        for (i = 0; i < 4; i++)
        {
            lvc.pszText = (LPSTR)cols[i];
            lvc.cx = w[i];
            ListView_InsertColumn(hSecList, i, &lvc);
        }
    }
}

static void SecPopulateList(void)
{
    LVITEMA lvi;
    int i;

    if (!hSecList)
        return;

    SendMessage(hSecList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(hSecList);
    ZeroMemory(&lvi, sizeof(lvi));
    lvi.mask = LVIF_TEXT;

    if (g_secMode == 0)
    {
        for (i = 0; i < g_secPrivCount; i++)
        {
            lvi.iItem = i;
            lvi.iSubItem = 0;
            lvi.pszText = g_secPriv[i].device;
            ListView_InsertItem(hSecList, &lvi);
            ListView_SetItemText(hSecList, i, 1, g_secPriv[i].activeNow ? "ACTIVE NOW" : "Recent");
            ListView_SetItemText(hSecList, i, 2, g_secPriv[i].appName);
            ListView_SetItemText(hSecList, i, 3, g_secPriv[i].fullPath[0] ? g_secPriv[i].fullPath : "(Store / UWP App)");
        }
    }
    else if (g_secMode == 1)
    {
        SecEnsureLock();
        EnterCriticalSection(&g_secLock);
        for (i = 0; i < g_secTrustCount; i++)
        {
            char pidBuf[24];
            const char *st = (g_secTrust[i].sigStatus == 1) ? "SIGNED"
                           : (g_secTrust[i].sigStatus == 2) ? "UNSIGNED!"
                           : (g_secTrust[i].sigStatus == 3) ? "INVALID!"
                                                            : "Unknown";
            snprintf(pidBuf, sizeof(pidBuf), "%lu", (unsigned long)g_secTrust[i].pid);
            lvi.iItem = i;
            lvi.iSubItem = 0;
            lvi.pszText = (LPSTR)st;
            ListView_InsertItem(hSecList, &lvi);
            ListView_SetItemText(hSecList, i, 1, g_secTrust[i].exeName);
            ListView_SetItemText(hSecList, i, 2, pidBuf);
            ListView_SetItemText(hSecList, i, 3, g_secTrust[i].signer);
            ListView_SetItemText(hSecList, i, 4, g_secTrust[i].sha256);
        }
        LeaveCriticalSection(&g_secLock);
    }
    else
    {
        for (i = 0; i < g_secLockCount; i++)
        {
            char pidBuf[24];
            snprintf(pidBuf, sizeof(pidBuf), "%lu", (unsigned long)g_secLocks[i].pid);
            lvi.iItem = i;
            lvi.iSubItem = 0;
            lvi.pszText = pidBuf;
            ListView_InsertItem(hSecList, &lvi);
            ListView_SetItemText(hSecList, i, 1, g_secLocks[i].appName);
            ListView_SetItemText(hSecList, i, 2, g_secLocks[i].appType);
            ListView_SetItemText(hSecList, i, 3, g_secLocks[i].serviceName[0] ? g_secLocks[i].serviceName : "-");
        }
    }

    SendMessage(hSecList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hSecList, NULL, FALSE);
}

static void SecUpdateModeControls(void)
{
    int m = g_secMode;
    if (hSecBtnRefresh)   ShowWindow(hSecBtnRefresh,   m == 0 ? SW_SHOW : SW_HIDE);
    if (hSecBtnScanAll)   ShowWindow(hSecBtnScanAll,   m == 1 ? SW_SHOW : SW_HIDE);
    if (hSecBtnVT)        ShowWindow(hSecBtnVT,        m == 1 ? SW_SHOW : SW_HIDE);
    if (hSecBtnCopyHash)  ShowWindow(hSecBtnCopyHash,  m == 1 ? SW_SHOW : SW_HIDE);
    if (hSecBtnFw)        ShowWindow(hSecBtnFw,        m == 1 ? SW_SHOW : SW_HIDE);
    if (hSecEditFile)     ShowWindow(hSecEditFile,     m == 2 ? SW_SHOW : SW_HIDE);
    if (hSecBtnBrowse)    ShowWindow(hSecBtnBrowse,    m == 2 ? SW_SHOW : SW_HIDE);
    if (hSecBtnCheckLock) ShowWindow(hSecBtnCheckLock, m == 2 ? SW_SHOW : SW_HIDE);
    if (hSecBtnKill)      ShowWindow(hSecBtnKill,      (m == 1 || m == 2) ? SW_SHOW : SW_HIDE);

    SecSetupListColumns();
    if (m == 0)
        SecRefreshPrivacy(0);
    SecPopulateList();

    if (hSecDlg && IsWindow(hSecDlg))
    {
        int i;
        for (i = 0; i < 3; i++)
            if (hSecTabBtns[i]) InvalidateRect(hSecTabBtns[i], NULL, FALSE);
        InvalidateRect(hSecDlg, NULL, FALSE);
    }
}

static void SecLayout(HWND hwnd)
{
    RECT rc;
    int w, h;
    GetClientRect(hwnd, &rc);
    w = rc.right;
    h = rc.bottom;

    if (hSecTabBtns[0]) MoveWindow(hSecTabBtns[0], 16, 12, 168, 30, TRUE);
    if (hSecTabBtns[1]) MoveWindow(hSecTabBtns[1], 192, 12, 192, 30, TRUE);
    if (hSecTabBtns[2]) MoveWindow(hSecTabBtns[2], 392, 12, 176, 30, TRUE);

    /* Action toolbar row (y = 104) */
    if (hSecBtnRefresh)   MoveWindow(hSecBtnRefresh, 16, 104, 124, 28, TRUE);
    if (hSecBtnScanAll)   MoveWindow(hSecBtnScanAll, 16, 104, 164, 28, TRUE);
    if (hSecBtnVT)        MoveWindow(hSecBtnVT, 188, 104, 124, 28, TRUE);
    if (hSecBtnCopyHash)  MoveWindow(hSecBtnCopyHash, 320, 104, 112, 28, TRUE);
    if (hSecBtnFw)        MoveWindow(hSecBtnFw, 440, 104, 124, 28, TRUE);
    if (hSecBtnKill)      MoveWindow(hSecBtnKill, w - 130, 104, 114, 28, TRUE);

    if (hSecEditFile)     MoveWindow(hSecEditFile, 16, 105, w - 374 > 120 ? w - 374 : 120, 26, TRUE);
    if (hSecBtnBrowse)    MoveWindow(hSecBtnBrowse, w - 350, 104, 96, 28, TRUE);
    if (hSecBtnCheckLock) MoveWindow(hSecBtnCheckLock, w - 246, 104, 108, 28, TRUE);

    if (hSecList)
        MoveWindow(hSecList, 16, 142, w - 32 > 100 ? w - 32 : 100, h - 158 > 80 ? h - 158 : 80, TRUE);
}

static LRESULT CALLBACK SecurityInspWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HINSTANCE hi = GetModuleHandle(NULL);
        hSecTabBtns[0] = CreateWindowExA(0, "BUTTON", "Privacy (Cam / Mic)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         0, 0, 100, 30, hwnd, (HMENU)(UINT_PTR)IDC_SEC_TAB_PRIV, hi, NULL);
        hSecTabBtns[1] = CreateWindowExA(0, "BUTTON", "Signatures & SHA-256", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         0, 0, 100, 30, hwnd, (HMENU)(UINT_PTR)IDC_SEC_TAB_TRUST, hi, NULL);
        hSecTabBtns[2] = CreateWindowExA(0, "BUTTON", "File Lock Finder", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_OWNERDRAW,
                                         0, 0, 100, 30, hwnd, (HMENU)(UINT_PTR)IDC_SEC_TAB_LOCK, hi, NULL);

        hSecBtnRefresh   = CreateWindowExA(0, "BUTTON", "Refresh Now", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_SEC_REFRESH, hi, NULL);
        hSecBtnScanAll   = CreateWindowExA(0, "BUTTON", "Scan All Processes", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_SEC_SCAN_ALL, hi, NULL);
        hSecBtnVT        = CreateWindowExA(0, "BUTTON", "VirusTotal...", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_SEC_VT_OPEN, hi, NULL);
        hSecBtnCopyHash  = CreateWindowExA(0, "BUTTON", "Copy SHA-256", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_SEC_COPY_HASH, hi, NULL);
        hSecBtnFw        = CreateWindowExA(0, "BUTTON", "Block Firewall", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_SEC_FW_SEL, hi, NULL);
        hSecBtnKill      = CreateWindowExA(0, "BUTTON", "Kill Process", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_SEC_KILL_SEL, hi, NULL);

        hSecEditFile     = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 200, 26, hwnd, (HMENU)(UINT_PTR)IDC_SEC_EDIT_FILE, hi, NULL);
        hSecBtnBrowse    = CreateWindowExA(0, "BUTTON", "Browse...", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 96, 28, hwnd, (HMENU)(UINT_PTR)IDC_SEC_BROWSE_FILE, hi, NULL);
        hSecBtnCheckLock = CreateWindowExA(0, "BUTTON", "Check Locks", WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW, 0, 0, 108, 28, hwnd, (HMENU)(UINT_PTR)IDC_SEC_CHECK_LOCK, hi, NULL);

        hSecList = CreateWindowExA(0, WC_LISTVIEWA, "",
                                   WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                   0, 0, 100, 100, hwnd, (HMENU)(UINT_PTR)IDC_SEC_LIST, hi, NULL);

        if (g_fontBody)
        {
            SendMessage(hSecEditFile, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
            SendMessage(hSecList, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        }
        ListView_SetExtendedListViewStyle(hSecList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        UiApplyListViewTheme(hSecList);

        UiEnableHoverButton(hSecTabBtns[0]);
        UiEnableHoverButton(hSecTabBtns[1]);
        UiEnableHoverButton(hSecTabBtns[2]);
        UiEnableHoverButton(hSecBtnRefresh);
        UiEnableHoverButton(hSecBtnScanAll);
        UiEnableHoverButton(hSecBtnVT);
        UiEnableHoverButton(hSecBtnCopyHash);
        UiEnableHoverButton(hSecBtnFw);
        UiEnableHoverButton(hSecBtnKill);
        UiEnableHoverButton(hSecBtnBrowse);
        UiEnableHoverButton(hSecBtnCheckLock);

        SecLayout(hwnd);
        SecUpdateModeControls();
        SetTimer(hwnd, TIMER_ID_SEC_POLL, 2500, NULL);
        return 0;
    }

    case WM_SIZE:
        SecLayout(hwnd);
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_ID_SEC_POLL && g_secMode == 0)
        {
            SecRefreshPrivacy(0);
            SecPopulateList();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_SEC_SCAN_DONE:
        if (g_secMode == 1)
            SecPopulateList();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_CTLCOLOREDIT:
    {
        HDC dc = (HDC)wParam;
        SetBkColor(dc, g_ui.bgInput);
        SetTextColor(dc, g_ui.textPrimary);
        return (LRESULT)(g_brInput ? g_brInput : GetStockObject(NULL_BRUSH));
    }

    case WM_DRAWITEM:
    {
        DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
        if (dis && dis->CtlType == ODT_BUTTON)
        {
            int accent = (dis->CtlID == IDC_SEC_TAB_PRIV && g_secMode == 0) ||
                         (dis->CtlID == IDC_SEC_TAB_TRUST && g_secMode == 1) ||
                         (dis->CtlID == IDC_SEC_TAB_LOCK && g_secMode == 2) ||
                         (dis->CtlID == IDC_SEC_SCAN_ALL && InterlockedCompareExchange(&g_secScanRunning, 0, 0));
            UiDrawToolbarButton(dis, accent);
            return TRUE;
        }
        break;
    }

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC paint = BeginPaint(hwnd, &ps);
        RECT rc, banner;
        HBRUSH br;
        HFONT oldF;
        char statusTxt[220];

        GetClientRect(hwnd, &rc);
        br = CreateSolidBrush(g_ui.bgWindow);
        FillRect(paint, &rc, br);
        DeleteObject(br);

        SetBkMode(paint, TRANSPARENT);
        oldF = (HFONT)SelectObject(paint, g_fontBody ? g_fontBody : (HFONT)GetStockObject(DEFAULT_GUI_FONT));

        /* Status Banner (y = 52 .. 94) */
        SetRect(&banner, 16, 52, rc.right - 16, 94);
        if (g_secMode == 0)
        {
            int live = (g_secCamActiveCount > 0 || g_secMicActiveCount > 0);
            UiDrawRoundedRect(paint, banner, 8, live ? g_ui.alertBg : g_ui.okBg,
                              live ? g_ui.alertText : g_ui.border, 1);
            SetTextColor(paint, live ? g_ui.alertText : g_ui.okText);
            if (live)
                snprintf(statusTxt, sizeof(statusTxt),
                         "PRIVACY LIVE: Camera active (%d app)  |  Microphone active (%d app)  |  Total tracked: %d",
                         g_secCamActiveCount, g_secMicActiveCount, g_secPrivCount);
            else
                snprintf(statusTxt, sizeof(statusTxt),
                         "PRIVACY CLEAR: Camera idle  |  Microphone idle  |  Recent history entries: %d",
                         g_secPrivCount);
        }
        else if (g_secMode == 1)
        {
            int unsig = 0, i;
            SecEnsureLock();
            EnterCriticalSection(&g_secLock);
            for (i = 0; i < g_secTrustCount; i++)
                if (g_secTrust[i].sigStatus == 2 || g_secTrust[i].sigStatus == 3)
                    unsig++;
            LeaveCriticalSection(&g_secLock);
            UiDrawRoundedRect(paint, banner, 8, unsig > 0 ? g_ui.alertBg : g_ui.bgCard, g_ui.border, 1);
            SetTextColor(paint, unsig > 0 ? g_ui.alertText : g_ui.textPrimary);
            if (InterlockedCompareExchange(&g_secScanRunning, 0, 0))
                snprintf(statusTxt, sizeof(statusTxt), "Verifying Authenticode digital signatures & computing SHA-256 hashes...");
            else
                snprintf(statusTxt, sizeof(statusTxt),
                         "Inspected: %d executable(s)  |  Unsigned / Untrusted: %d  |  Select a row to check VirusTotal or Block",
                         g_secTrustCount, unsig);
        }
        else
        {
            UiDrawRoundedRect(paint, banner, 8, g_ui.bgCard, g_ui.border, 1);
            SetTextColor(paint, g_ui.textPrimary);
            strncpy_s(statusTxt, sizeof(statusTxt), g_secLockStatus, _TRUNCATE);
        }

        DrawTextA(paint, statusTxt, -1, &banner, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        SelectObject(paint, oldF);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_COMMAND:
        if (HIWORD(wParam) == BN_CLICKED)
        {
            int sel = hSecList ? ListView_GetNextItem(hSecList, -1, LVNI_SELECTED) : -1;
            switch (LOWORD(wParam))
            {
            case IDC_SEC_TAB_PRIV:
                g_secMode = 0;
                SecUpdateModeControls();
                return 0;
            case IDC_SEC_TAB_TRUST:
                g_secMode = 1;
                SecUpdateModeControls();
                if (g_secTrustCount == 0)
                {
                    SecStartTrustScan(0, NULL);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            case IDC_SEC_TAB_LOCK:
                g_secMode = 2;
                SecUpdateModeControls();
                return 0;
            case IDC_SEC_REFRESH:
                SecRefreshPrivacy(0);
                SecPopulateList();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            case IDC_SEC_SCAN_ALL:
                SecStartTrustScan(0, NULL);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            case IDC_SEC_BROWSE_FILE:
            {
                OPENFILENAMEA ofn;
                char path[MAX_PATH] = "";
                ZeroMemory(&ofn, sizeof(ofn));
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFile = path;
                ofn.nMaxFile = sizeof(path);
                ofn.lpstrFilter = "All Files (*.*)\0*.*\0";
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (GetOpenFileNameA(&ofn))
                {
                    SetWindowTextA(hSecEditFile, path);
                    SecCheckFileLocks(path);
                    SecPopulateList();
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            }
            case IDC_SEC_CHECK_LOCK:
            {
                char path[MAX_PATH] = "";
                GetWindowTextA(hSecEditFile, path, (int)sizeof(path));
                SecCheckFileLocks(path);
                SecPopulateList();
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            case IDC_SEC_VT_OPEN:
            case IDC_SEC_COPY_HASH:
            {
                if (g_secMode != 1 || sel < 0 || sel >= g_secTrustCount)
                {
                    MessageBoxA(hwnd, "Select a process row first.", "WinMon Security", MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                {
                    char hash[68] = "", path[MAX_PATH] = "";
                    SecEnsureLock();
                    EnterCriticalSection(&g_secLock);
                    strncpy_s(hash, sizeof(hash), g_secTrust[sel].sha256, _TRUNCATE);
                    strncpy_s(path, sizeof(path), g_secTrust[sel].fullPath, _TRUNCATE);
                    LeaveCriticalSection(&g_secLock);

                    if (strlen(hash) != 64 && path[0])
                    {
                        SecComputeSha256(path, hash, sizeof(hash));
                        EnterCriticalSection(&g_secLock);
                        strncpy_s(g_secTrust[sel].sha256, sizeof(g_secTrust[sel].sha256), hash, _TRUNCATE);
                        LeaveCriticalSection(&g_secLock);
                        SecPopulateList();
                    }

                    if (strlen(hash) == 64)
                    {
                        if (LOWORD(wParam) == IDC_SEC_COPY_HASH)
                        {
                            CopiarTextoClipboard(hwnd, hash);
                            TtsAnunciarAcao("SHA-256 hash copied.");
                        }
                        else
                        {
                            char url[160];
                            snprintf(url, sizeof(url), "https://www.virustotal.com/gui/file/%s", hash);
                            ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
                        }
                    }
                    else
                    {
                        MessageBoxA(hwnd, "Could not compute SHA-256 for this executable.", "WinMon Security", MB_OK | MB_ICONWARNING);
                    }
                }
                return 0;
            }
            case IDC_SEC_FW_SEL:
                if (g_secMode == 1 && sel >= 0 && sel < g_secTrustCount)
                {
                    DWORD pid = g_secTrust[sel].pid;
                    char exe[64];
                    strncpy_s(exe, sizeof(exe), g_secTrust[sel].exeName, _TRUNCATE);
                    FwToggleProcessBlock(hwnd, pid, exe);
                }
                return 0;
            case IDC_SEC_KILL_SEL:
            {
                DWORD pid = 0;
                char name[128] = "";
                if (g_secMode == 1 && sel >= 0 && sel < g_secTrustCount)
                {
                    pid = g_secTrust[sel].pid;
                    strncpy_s(name, sizeof(name), g_secTrust[sel].exeName, _TRUNCATE);
                }
                else if (g_secMode == 2 && sel >= 0 && sel < g_secLockCount)
                {
                    pid = g_secLocks[sel].pid;
                    strncpy_s(name, sizeof(name), g_secLocks[sel].appName, _TRUNCATE);
                }
                if (pid > 4)
                {
                    char msg[200];
                    snprintf(msg, sizeof(msg), "Terminate %s (PID %lu)?", name, (unsigned long)pid);
                    if (MessageBoxA(hwnd, msg, "WinMon Security", MB_YESNO | MB_ICONWARNING) == IDYES)
                    {
                        HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                        if (hp && TerminateProcess(hp, 0))
                        {
                            CloseHandle(hp);
                            TtsAnunciarAcao("Process terminated.");
                        }
                        else
                        {
                            if (hp) CloseHandle(hp);
                            MessageBoxA(hwnd, "Access denied terminating process.", "WinMon Security", MB_OK | MB_ICONWARNING);
                        }
                    }
                }
                return 0;
            }
            }
        }
        break;

    case WM_CLOSE:
        KillTimer(hwnd, TIMER_ID_SEC_POLL);
        DestroyWindow(hwnd);
        hSecDlg = NULL;
        hSecList = hSecBtnRefresh = hSecBtnScanAll = hSecEditFile = NULL;
        hSecBtnBrowse = hSecBtnCheckLock = hSecBtnVT = hSecBtnCopyHash = hSecBtnKill = hSecBtnFw = NULL;
        hSecTabBtns[0] = hSecTabBtns[1] = hSecTabBtns[2] = NULL;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static void SecurityInspector_Open(HWND hwndPai, int initialMode, DWORD inspectPid, const char *inspectExe)
{
    static int clsReg = 0;
    if (!clsReg)
    {
        WNDCLASSA wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = SecurityInspWndProc;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = "WinMonSecurityInspClass";
        if (RegisterClassA(&wc))
            clsReg = 1;
    }

    g_secMode = initialMode;

    if (hSecDlg && IsWindow(hSecDlg))
    {
        ShowWindow(hSecDlg, SW_SHOW);
        SetForegroundWindow(hSecDlg);
        SecUpdateModeControls();
    }
    else
    {
        hSecDlg = CreateWindowExA(
            0,
            "WinMonSecurityInspClass",
            "WinMon — Security & Privacy Inspector",
            WS_OVERLAPPEDWINDOW | WS_VISIBLE,
            CW_USEDEFAULT, CW_USEDEFAULT, 820, 520,
            hwndPai, NULL, GetModuleHandle(NULL), NULL);
        if (hSecDlg)
            UiApplyWindowFrame(hSecDlg);
    }

    if (inspectPid > 4 && inspectExe && inspectExe[0])
    {
        SecStartTrustScan(inspectPid, inspectExe);
        if (hSecDlg) InvalidateRect(hSecDlg, NULL, FALSE);
    }
    else if (initialMode == 1 && g_secTrustCount == 0)
    {
        SecStartTrustScan(0, NULL);
        if (hSecDlg) InvalidateRect(hSecDlg, NULL, FALSE);
    }
}

static void SecurityInspector_Cleanup(void)
{
    if (hSecDlg && IsWindow(hSecDlg))
    {
        DestroyWindow(hSecDlg);
        hSecDlg = NULL;
    }
    if (g_secLockReady)
    {
        int w = 0;
        while (InterlockedCompareExchange(&g_secScanRunning, 0, 0) && w < 100)
        {
            Sleep(10);
            w++;
        }
        if (InterlockedCompareExchange(&g_secScanRunning, 0, 0) == 0)
        {
            DeleteCriticalSection(&g_secLock);
            g_secLockReady = 0;
        }
    }
}
