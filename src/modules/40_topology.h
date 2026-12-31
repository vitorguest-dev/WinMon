#ifndef WINMON_40_TOPOLOGY_H
#define WINMON_40_TOPOLOGY_H

#define IDC_TOPO_SEARCH 6150

enum
{
    TOPO_MODE_NETWORK  = 0,
    TOPO_MODE_PROCESS  = 1,
    TOPO_MODE_SERVICES = 2,
    TOPO_MODE_HARDWARE = 3,
    TOPO_MODE_IPC      = 4
};

void Topology_CreatePanel(HWND hwndParent);
HWND Topology_GetPanelHwnd(void);
void Topology_Show(int visible);
void Topology_Layout(const RECT *rc);
void Topology_Tick(void);
void Topology_ApplyTheme(void);
void Topology_SetMode(int mode);
void Topology_Cleanup(void);

#endif /* WINMON_40_TOPOLOGY_H */
