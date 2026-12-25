#ifndef WINMON_18_DISK_HEALTH_H
#define WINMON_18_DISK_HEALTH_H

#define MAX_DISK_HEALTH 8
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
extern DiskHealthInfo g_diskHealth[MAX_DISK_HEALTH];
extern int g_diskHealthCount;
void DiskHealthAtualizar(int force);

#endif /* WINMON_18_DISK_HEALTH_H */
