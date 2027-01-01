#ifndef EXOCET_33_GAMING_POWER_AUDIO_H
#define EXOCET_33_GAMING_POWER_AUDIO_H

#define ID_GAMING_POWER_LAB 1033

typedef struct
{
    int active;
    int elevatedOk;
    double fps;
    double fps1PctLow;
    double fps01PctLow;
    double frameTimeMs;
    unsigned long totalFrames;
    char status[96];
} GamingFpsSnapshot;

typedef struct
{
    int hasBattery;
    int charging;
    int acOnline;
    int percent;
    double watts;
    double voltageV;
    double designWh;
    double fullWh;
    double remainWh;
    double wearPct;
    DWORD cycleCount;
    char chemistry[16];
    char wakeSummary[128];
} PowerBatterySnapshot;

void GamingPower_Init(void);
void GamingPower_Tick(void);
void GamingPower_Open(HWND hwndParent, int initialTab);
void GamingPower_Cleanup(void);

void GamingPower_GetFpsSnapshot(GamingFpsSnapshot *out);
void GamingPower_GetPowerSnapshot(PowerBatterySnapshot *out);
int  GamingPower_IsFpsActive(void);
void GamingPower_ToggleFpsMonitor(void);

#endif /* EXOCET_33_GAMING_POWER_AUDIO_H */
