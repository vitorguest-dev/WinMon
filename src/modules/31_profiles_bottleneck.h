#ifndef WINMON_31_PROFILES_BOTTLENECK_H
#define WINMON_31_PROFILES_BOTTLENECK_H

#define ID_PROFILES_LAB 1031

void ProfilesLab_Tick(void);
void ProfilesLab_GetActiveProfileName(char *out, size_t outSz);
void ProfilesLab_GetBottleneckSummary(char *out, size_t outSz, int *outSeverity);
void ProfilesLab_Open(HWND hwndParent);
void ProfilesLab_Cleanup(void);

#endif /* WINMON_31_PROFILES_BOTTLENECK_H */
