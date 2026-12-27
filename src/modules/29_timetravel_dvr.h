#ifndef WINMON_29_TIMETRAVEL_DVR_H
#define WINMON_29_TIMETRAVEL_DVR_H

#define ID_TIMETRAVEL_DVR 1029

void Dvr_Tick(void);
void Dvr_AddBookmark(const char *label);
int  Dvr_IsRecording(void);
void Dvr_SetRecording(int enabled);
int  Dvr_GetFrameCount(void);
void Dvr_Open(HWND hwndParent);
void Dvr_Cleanup(void);

#endif /* WINMON_29_TIMETRAVEL_DVR_H */
