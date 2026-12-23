/* 18 disk health: native Windows S.M.A.R.T. & NVMe telemetry via DeviceIoControl */
#include <winioctl.h>

#define MAX_DISK_HEALTH 8
#define DISK_HEALTH_POLL_MS 15000ULL

typedef struct
{
    int driveIndex;
    char model[64];
    char busName[16];
    double capacityGB;
    int hasTemp;
    int tempC;
    int warnTempC;
    int critTempC;
    int hasHealth;
    int healthPct;
    int hasTbw;
    double tbwTB;
    int hasHours;
    unsigned long powerOnHours;
    int predictFailure;
    int status; /* 0 = Healthy, 1 = Warning, 2 = Critical */
    char statusNote[48];
} DiskHealthInfo;

static DiskHealthInfo g_diskHealth[MAX_DISK_HEALTH];
static int g_diskHealthCount = 0;
static ULONGLONG g_diskHealthLastTick = 0;
static int g_diskHealthAlertSent[MAX_DISK_HEALTH] = {0};

/* Exact binary-compatible Windows SDK storage structures (MinGW-safe) */
#define WM_PROP_DEVICE_TEMP        54
#define WM_PROP_DEVICE_PROTOCOL    50
#define WM_PROTOCOL_TYPE_NVME      3
#define WM_NVME_DATA_LOG_PAGE      2
#define WM_NVME_LOG_HEALTH_INFO    2

#pragma pack(push, 1)
typedef struct
{
    WORD Index;
    SHORT Temperature;
    SHORT OverThreshold;
    SHORT UnderThreshold;
    BOOLEAN OverThresholdChangable;
    BOOLEAN UnderThresholdChangable;
    BOOLEAN EventGenerated;
    BYTE Reserved0;
    DWORD Reserved1;
} WM_STORAGE_TEMP_INFO;

typedef struct
{
    DWORD Version;
    DWORD Size;
    SHORT CriticalTemperature;
    SHORT WarningTemperature;
    WORD InfoCount;
    BYTE Reserved0[2];
    DWORD Reserved1[2];
    WM_STORAGE_TEMP_INFO TemperatureInfo[4];
} WM_STORAGE_TEMP_DESC;

typedef struct
{
    DWORD ProtocolType;
    DWORD DataType;
    DWORD ProtocolDataRequestValue;
    DWORD ProtocolDataRequestSubValue;
    DWORD ProtocolDataOffset;
    DWORD ProtocolDataLength;
    DWORD FixedProtocolReturnData;
    DWORD ProtocolDataRequestSubValue2;
    DWORD ProtocolDataRequestSubValue3;
    DWORD Reserved0;
} WM_STORAGE_PROTO_DATA;

typedef struct
{
    DWORD PropertyId;
    DWORD QueryType;
    WM_STORAGE_PROTO_DATA Proto;
    BYTE OutputPad[512];
} WM_NVME_HEALTH_QUERY;

typedef struct
{
    DWORD Version;
    DWORD Size;
    WM_STORAGE_PROTO_DATA Proto;
    BYTE Data[512];
} WM_NVME_HEALTH_DESC;
#pragma pack(pop)

static const char *DiskBusTypeName(STORAGE_BUS_TYPE bt)
{
    switch ((int)bt)
    {
    case 17: return "NVMe";
    case 11: return "SATA";
    case 7:  return "USB";
    case 1:  return "SCSI";
    case 3:  return "ATA";
    case 8:  return "RAID";
    case 10: return "SAS";
    case 14: return "Virtual";
    case 15: return "File";
    case 16: return "Spaces";
    default: return "Disk";
    }
}

static void DiskTrimSpaces(char *dst, size_t dstSize, const char *src)
{
    size_t len, s = 0, e, i, out = 0;
    int prevSpace = 0;

    if (!dst || dstSize == 0)
        return;
    dst[0] = '\0';
    if (!src)
        return;

    len = strlen(src);
    while (s < len && (src[s] == ' ' || src[s] == '\t' || src[s] == '\r' || src[s] == '\n'))
        s++;
    e = len;
    while (e > s && (src[e - 1] == ' ' || src[e - 1] == '\t' || src[e - 1] == '\r' || src[e - 1] == '\n'))
        e--;

    for (i = s; i < e && out + 1 < dstSize; i++)
    {
        unsigned char c = (unsigned char)src[i];
        if (c < 32 || c > 126)
            continue;
        if (c == ' ')
        {
            if (prevSpace)
                continue;
            prevSpace = 1;
        }
        else
        {
            prevSpace = 0;
        }
        dst[out++] = (char)c;
    }
    dst[out] = '\0';
}

static ULONGLONG DiskReadLE64(const BYTE *p)
{
    ULONGLONG v = 0;
    int i;
    for (i = 7; i >= 0; i--)
        v = (v << 8) | (ULONGLONG)p[i];
    return v;
}

static int DiskQueryOneDrive(int idx, DiskHealthInfo *out)
{
    char path[32];
    HANDLE h;
    DWORD br = 0;
    int isNvme = 0;

    ZeroMemory(out, sizeof(*out));
    out->driveIndex = idx;
    out->warnTempC = 55;
    out->critTempC = 70;
    strcpy_s(out->busName, sizeof(out->busName), "Disk");
    snprintf(out->model, sizeof(out->model), "PhysicalDrive%d", idx);
    strcpy_s(out->statusNote, sizeof(out->statusNote), "Healthy");

    snprintf(path, sizeof(path), "\\\\.\\PhysicalDrive%d", idx);
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        h = CreateFileA(path, GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_EXISTING, 0, NULL);
    }
    if (h == INVALID_HANDLE_VALUE)
    {
        h = CreateFileA(path, 0,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_EXISTING, 0, NULL);
    }
    if (h == INVALID_HANDLE_VALUE)
        return 0;

    /* 1. Model & Bus Type (StorageDeviceProperty) */
    {
        STORAGE_PROPERTY_QUERY q;
        BYTE buf[1024];
        ZeroMemory(&q, sizeof(q));
        ZeroMemory(buf, sizeof(buf));
        q.PropertyId = StorageDeviceProperty;
        q.QueryType = PropertyStandardQuery;
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY,
                            &q, sizeof(q), buf, sizeof(buf), &br, NULL) &&
            br >= sizeof(STORAGE_DEVICE_DESCRIPTOR))
        {
            STORAGE_DEVICE_DESCRIPTOR *desc = (STORAGE_DEVICE_DESCRIPTOR *)buf;
            const char *vend = (desc->VendorIdOffset > 0 && desc->VendorIdOffset < br)
                                   ? (const char *)(buf + desc->VendorIdOffset)
                                   : "";
            const char *prod = (desc->ProductIdOffset > 0 && desc->ProductIdOffset < br)
                                   ? (const char *)(buf + desc->ProductIdOffset)
                                   : "";
            char vClean[32], pClean[64];
            DiskTrimSpaces(vClean, sizeof(vClean), vend);
            DiskTrimSpaces(pClean, sizeof(pClean), prod);

            if (pClean[0])
            {
                if (vClean[0] && _strnicmp(pClean, vClean, strlen(vClean)) != 0)
                    snprintf(out->model, sizeof(out->model), "%s %s", vClean, pClean);
                else
                    strncpy_s(out->model, sizeof(out->model), pClean, _TRUNCATE);
            }
            strncpy_s(out->busName, sizeof(out->busName),
                      DiskBusTypeName(desc->BusType), _TRUNCATE);
            if ((int)desc->BusType == 17)
                isNvme = 1;
        }
    }

    /* 2. Capacity */
    {
        GET_LENGTH_INFORMATION li;
        ZeroMemory(&li, sizeof(li));
        if (DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO,
                            NULL, 0, &li, sizeof(li), &br, NULL) &&
            li.Length.QuadPart > 0)
        {
            out->capacityGB = (double)li.Length.QuadPart / (1024.0 * 1024.0 * 1024.0);
        }
    }

    /* 3. Native StorageDeviceTemperatureProperty (NVMe + SATA + SCSI) */
    {
        STORAGE_PROPERTY_QUERY q;
        WM_STORAGE_TEMP_DESC td;
        ZeroMemory(&q, sizeof(q));
        ZeroMemory(&td, sizeof(td));
        q.PropertyId = (STORAGE_PROPERTY_ID)WM_PROP_DEVICE_TEMP;
        q.QueryType = PropertyStandardQuery;
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY,
                            &q, sizeof(q), &td, sizeof(td), &br, NULL) &&
            td.InfoCount > 0)
        {
            int t = (int)td.TemperatureInfo[0].Temperature;
            if (t >= 0 && t <= 125)
            {
                out->hasTemp = 1;
                out->tempC = t;
            }
            if (td.WarningTemperature >= 40 && td.WarningTemperature <= 110)
                out->warnTempC = (int)td.WarningTemperature;
            if (td.CriticalTemperature >= 50 && td.CriticalTemperature <= 120)
                out->critTempC = (int)td.CriticalTemperature;
        }
    }

    /* 4. NVMe SMART / Health Log Page (0x02) */
    if (isNvme)
    {
        WM_NVME_HEALTH_QUERY q;
        WM_NVME_HEALTH_DESC d;
        ZeroMemory(&q, sizeof(q));
        ZeroMemory(&d, sizeof(d));
        q.PropertyId = WM_PROP_DEVICE_PROTOCOL;
        q.QueryType = 0; /* PropertyStandardQuery */
        q.Proto.ProtocolType = WM_PROTOCOL_TYPE_NVME;
        q.Proto.DataType = WM_NVME_DATA_LOG_PAGE;
        q.Proto.ProtocolDataRequestValue = WM_NVME_LOG_HEALTH_INFO;
        q.Proto.ProtocolDataOffset = sizeof(WM_STORAGE_PROTO_DATA);
        q.Proto.ProtocolDataLength = 512;

        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY,
                            &q, sizeof(q), &d, sizeof(d), &br, NULL) &&
            d.Proto.ProtocolDataLength >= 160)
        {
            const BYTE *log = d.Data;
            BYTE critWarn = log[0];
            unsigned int tempK = (unsigned int)log[1] | ((unsigned int)log[2] << 8);
            BYTE pctUsed = log[5];
            ULONGLONG dataWrittenUnits = DiskReadLE64(log + 48);
            ULONGLONG poh = DiskReadLE64(log + 128);

            if (!out->hasTemp && tempK >= 273 && tempK <= 400)
            {
                out->hasTemp = 1;
                out->tempC = (int)tempK - 273;
            }
            out->hasHealth = 1;
            out->healthPct = (pctUsed >= 100) ? 0 : (100 - (int)pctUsed);

            if (dataWrittenUnits > 0)
            {
                out->hasTbw = 1;
                /* 1 NVMe data unit = 1000 * 512 bytes = 512,000 bytes */
                out->tbwTB = ((double)dataWrittenUnits * 512000.0) / 1000000000000.0;
            }
            if (poh > 0)
            {
                out->hasHours = 1;
                out->powerOnHours = (unsigned long)poh;
            }
            if (critWarn != 0)
            {
                out->predictFailure = 1;
                out->status = 2;
                strcpy_s(out->statusNote, sizeof(out->statusNote), "NVMe Critical");
            }
        }
    }

    /* 5. SATA / Generic SMART Predict Failure + Attributes fallback */
    {
        STORAGE_PREDICT_FAILURE pf;
        ZeroMemory(&pf, sizeof(pf));
        if (DeviceIoControl(h, IOCTL_STORAGE_PREDICT_FAILURE,
                            NULL, 0, &pf, sizeof(pf), &br, NULL) &&
            br >= sizeof(DWORD))
        {
            if (pf.PredictFailure != 0)
            {
                out->predictFailure = 1;
                out->status = 2;
                strcpy_s(out->statusNote, sizeof(out->statusNote), "SMART Failure");
            }

            if (!isNvme && br >= sizeof(STORAGE_PREDICT_FAILURE))
            {
                int k;
                for (k = 0; k < 30; k++)
                {
                    const BYTE *a = &pf.VendorSpecific[2 + k * 12];
                    BYTE id = a[0];
                    BYTE curVal = a[3];
                    DWORD raw32 = (DWORD)a[5] | ((DWORD)a[6] << 8) |
                                  ((DWORD)a[7] << 16) | ((DWORD)a[8] << 24);
                    if (id == 0)
                        continue;

                    if (!out->hasTemp && (id == 194 || id == 190))
                    {
                        int tc = (int)a[5];
                        if (tc >= 5 && tc <= 110)
                        {
                            out->hasTemp = 1;
                            out->tempC = tc;
                        }
                    }
                    else if (!out->hasHours && id == 9 && raw32 > 0 && raw32 < 2000000UL)
                    {
                        out->hasHours = 1;
                        out->powerOnHours = (unsigned long)raw32;
                    }
                    else if (!out->hasHealth && (id == 231 || id == 202 || id == 173))
                    {
                        if (curVal <= 100)
                        {
                            out->hasHealth = 1;
                            out->healthPct = (int)curVal;
                        }
                    }
                    else if ((id == 5 || id == 197 || id == 198) && raw32 > 0 && out->status < 1)
                    {
                        out->status = 1;
                        strcpy_s(out->statusNote, sizeof(out->statusNote), "Bad Sectors");
                    }
                }
            }
        }
    }

    CloseHandle(h);

    /* Final health & temperature status evaluation */
    if (out->status < 2)
    {
        if (out->hasTemp && out->tempC >= out->critTempC)
        {
            out->status = 2;
            strcpy_s(out->statusNote, sizeof(out->statusNote), "Overheat");
        }
        else if (out->hasHealth && out->healthPct <= 10)
        {
            out->status = 2;
            strcpy_s(out->statusNote, sizeof(out->statusNote), "Low Health");
        }
        else if (out->hasTemp && out->tempC >= out->warnTempC)
        {
            if (out->status < 1)
            {
                out->status = 1;
                strcpy_s(out->statusNote, sizeof(out->statusNote), "Warm");
            }
        }
        else if (out->hasHealth && out->healthPct <= 30)
        {
            if (out->status < 1)
            {
                out->status = 1;
                strcpy_s(out->statusNote, sizeof(out->statusNote), "Wear Notice");
            }
        }
    }

    return 1;
}

static void DiskHealthAtualizar(int force)
{
    ULONGLONG now = GetTickCount64();
    int i, count = 0;

    if (!force && g_diskHealthLastTick != 0 &&
        (now - g_diskHealthLastTick) < DISK_HEALTH_POLL_MS)
        return;

    g_diskHealthLastTick = now;

    for (i = 0; i < MAX_DISK_HEALTH; i++)
    {
        DiskHealthInfo info;
        if (DiskQueryOneDrive(i, &info))
        {
            g_diskHealth[count] = info;
            if (info.status == 2 && !g_diskHealthAlertSent[count])
            {
                g_diskHealthAlertSent[count] = 1;
                RegistarEventoAlerta("Storage",
                                     info.hasTemp ? (double)info.tempC : (double)info.healthPct,
                                     info.hasTemp ? (double)info.critTempC : 10.0,
                                     info.model);
            }
            else if (info.status < 2)
            {
                g_diskHealthAlertSent[count] = 0;
            }
            count++;
        }
    }
    g_diskHealthCount = count;
}
