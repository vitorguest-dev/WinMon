#ifndef EXOCET_42_RADIAL_WHEEL_H
#define EXOCET_42_RADIAL_WHEEL_H

int RadialWheel_IsOpen(void);
void RadialWheel_Close(int executeSelected);
void RadialWheel_Shutdown(void);
int RadialWheel_PreTranslateMessage(const MSG *msg, HWND hwndMain);

#endif /* EXOCET_42_RADIAL_WHEEL_H */
