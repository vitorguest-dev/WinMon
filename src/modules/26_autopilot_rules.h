#ifndef WINMON_26_AUTOPILOT_RULES_H
#define WINMON_26_AUTOPILOT_RULES_H

void   AutoPilot_Init(void);
void   AutoPilot_Tick(void);
void   AutoPilot_Open(HWND hwndParent);
void   AutoPilot_Cleanup(void);

int    AutoPilot_IsProBalanceOn(void);
void   AutoPilot_ToggleProBalance(void);
int    AutoPilot_IsSafeModeOn(void);
double AutoPilot_TrimIdleWorkingSets(void);
int    AutoPilot_SetPowerPlan(int planIndex); /* 0=Saver, 1=Balanced, 2=HighPerf */
const char *AutoPilot_GetActivePowerPlanName(void);
int    AutoPilot_GetInterventionCount(void);

#endif /* WINMON_26_AUTOPILOT_RULES_H */
