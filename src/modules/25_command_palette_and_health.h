#ifndef EXOCET_25_COMMAND_PALETTE_AND_HEALTH_H
#define EXOCET_25_COMMAND_PALETTE_AND_HEALTH_H

#define ID_COMMAND_PALETTE   1025
#define ID_AUTOPILOT_SUITE   1026
#define ID_SYSLAB_SUITE      1027

#define HEALTH_MAX_ANOMALIES 128
#define HEALTH_MAX_LEAKS     16

typedef struct
{
    SYSTEMTIME timestamp;
    char metric[32];
    double value;
    double baselineMean;
    double zScore;
    char severity[16]; /* "WARN" or "CRIT" */
    char culprit[96];
} HealthAnomalyEvent;

typedef struct
{
    DWORD pid;
    char exeFile[MAX_PATH];
    double currentMB;
    double slopeMBPerMin;
    int samples;
} HealthLeakSuspect;

typedef struct
{
    int overallScore;   /* 0..100 */
    char grade[4];      /* A+, A, B, C, D, F */
    int cpuScore;
    int ramScore;
    int thermalScore;
    int diskScore;
    int netScore;
    int securityScore;
    char summary[160];
    ULONGLONG samplesAnalyzed;
} SystemHealthSnapshot;

extern HWND hBtnCmdPalette;
extern HWND hBtnAutoPilot;
extern HWND hBtnSysLab;
extern HWND hBtnNetPro;

void HealthEngine_Tick(void);
void HealthEngine_GetSnapshot(SystemHealthSnapshot *out);
int  HealthEngine_GetAnomalies(HealthAnomalyEvent *out, int maxCount);
unsigned HealthEngine_GetAnomalyRev(void);
void HealthEngine_ClearAnomalies(void);
int  HealthEngine_DetectMemoryLeaks(HealthLeakSuspect *out, int maxCount);

void CommandPalette_Open(HWND hwndParent);
void CommandPalette_Cleanup(void);

#endif /* EXOCET_25_COMMAND_PALETTE_AND_HEALTH_H */
