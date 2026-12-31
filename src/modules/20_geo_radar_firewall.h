#ifndef WINMON_20_GEO_RADAR_FIREWALL_H
#define WINMON_20_GEO_RADAR_FIREWALL_H

#ifndef IDC_CX_GEO_TOGGLE
#define IDC_CX_GEO_TOGGLE   6055
#endif
int FwIsProcessBlocked(const char *exeName);
int FwIsIpBlocked(const char *ip);
int FwGetExePath(DWORD pid, const char *exeName, char *outPath, size_t outSz);
void FwToggleProcessBlock(HWND hwnd, DWORD pid, const char *exeName);
void FwToggleIpBlock(HWND hwnd, const char *ip);
extern HWND hBtnGeoToggle;
extern HWND hGeoRadarPanel;
extern int g_geoMapMode;
void GeoRadar_SyncConnections(void);
void GeoRadar_SyncForRemote(void);
int GeoRadar_BuildNodesJson(char *out, size_t outSz);
const char *GeoRadar_GetMapGeoJson(size_t *outLen);
void GeoRadar_PingIp(const char *ip);
void GeoRadar_CreateControls(HWND hwndPai);
void GeoRadar_SetVisible(int tabVisible);
void GeoRadar_ReleaseGdiBuffers(void);
void GeoRadar_ToggleMode(void);
void GeoRadar_Layout(int cx, int cy, int cw, int ch, int barH, int xBtn);
void GeoRadar_PaletteAction(int action);
void GeoRadar_Cleanup(void);

#endif /* WINMON_20_GEO_RADAR_FIREWALL_H */
