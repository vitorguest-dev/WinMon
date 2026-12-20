/* 14 hardware extras: battery and fan telemetry. */
#include <wbemidl.h>

static ULONGLONG g_fansLastRead = 0;
static char g_fansCache[4096] = "Waiting for sensor readings...";

static void HardwareExtrasCriar(HWND parent)
{
    HINSTANCE hi = GetModuleHandleA(NULL);
    hEditEnergia = CreateWindowExA(0, "EDIT", "Collecting battery data...",
        WS_CHILD | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        0, 0, 100, 100, parent, NULL, hi, NULL);
    hEditVentoinhas = CreateWindowExA(0, "EDIT", "Querying WMI sensors...",
        WS_CHILD | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        0, 0, 100, 100, parent, NULL, hi, NULL);
    if (hEditEnergia)
    {
        if (g_fontBody) SendMessageA(hEditEnergia, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        UiApplyControlTheme(hEditEnergia);
    }
    if (hEditVentoinhas)
    {
        if (g_fontBody) SendMessageA(hEditVentoinhas, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        UiApplyControlTheme(hEditVentoinhas);
    }
    ShowWindow(hEditEnergia, SW_HIDE);
    ShowWindow(hEditVentoinhas, SW_HIDE);
}

static void HardwareExtrasMostrar(int indice)
{
    if (hEditEnergia) ShowWindow(hEditEnergia, indice == 12 ? SW_SHOW : SW_HIDE);
    if (hEditVentoinhas) ShowWindow(hEditVentoinhas, indice == 13 ? SW_SHOW : SW_HIDE);
}

static void HardwareExtrasLayout(const RECT *rc)
{
    int pad = 14;
    int x, y, w, h;
    if (!rc) return;
    x = rc->left + pad; y = rc->top + pad;
    w = (rc->right - rc->left) - pad * 2;
    h = (rc->bottom - rc->top) - pad * 2;
    if (w < 40) w = 40;
    if (h < 40) h = 40;
    if (hEditEnergia) MoveWindow(hEditEnergia, x, y, w, h, TRUE);
    if (hEditVentoinhas) MoveWindow(hEditVentoinhas, x, y, w, h, TRUE);
}

static void HardwareExtrasAtualizarBateria(void)
{
    SYSTEM_POWER_STATUS s;
    char b[2048];
    const char *fonte, *estado;
    if (!hEditEnergia) return;
    if (!GetSystemPowerStatus(&s))
    {
        SetWindowTextA(hEditEnergia, "Windows could not retrieve battery status.");
        return;
    }
    fonte = s.ACLineStatus == 1 ? "AC Power / Charger" :
            s.ACLineStatus == 0 ? "Battery" : "Unknown power source";
    if (s.BatteryFlag == 128) estado = "No battery";
    else if (s.BatteryFlag == 255) estado = "Unknown battery status";
    else if (s.BatteryFlag & 8) estado = "Charging";
    else if (s.BatteryFlag & 4) estado = "Critical charge";
    else if (s.BatteryFlag & 2) estado = "Low charge";
    else if (s.ACLineStatus == 1) estado = "Plugged in";
    else if (s.ACLineStatus == 0) estado = "Discharging / on battery";
    else estado = "Unknown charge status";
    if (s.BatteryLifePercent == 255)
        snprintf(b, sizeof b, "BATTERY MONITORING\r\n\r\nStatus: %s\r\nPower source: %s\r\nCharge: unavailable\r\n",
                 estado, fonte);
    else
        snprintf(b, sizeof b, "BATTERY MONITORING\r\n\r\nCurrent charge: %u%%\r\nStatus: %s\r\nPower source: %s\r\n",
                 (unsigned)s.BatteryLifePercent, estado, fonte);
    if (s.BatteryLifeTime != (DWORD)-1)
    {
        DWORD mins = s.BatteryLifeTime / 60;
        size_t n = strlen(b);
        snprintf(b + n, sizeof(b) - n, "Estimated remaining time: %lu h %02lu min\r\n", (unsigned long)(mins / 60), (unsigned long)(mins % 60));
    }
    else
    {
        strncat_s(b, sizeof b, "Estimated remaining time: unavailable\r\n", _TRUNCATE);
    }
    if (s.BatteryFlag != 128 && s.BatteryLifePercent != 255)
        strncat_s(b, sizeof b, "\r\nNote: native API reports charge and remaining time; it does not provide reliable battery health/max capacity on all devices.\r\n", _TRUNCATE);
    SetWindowTextA(hEditEnergia, b);
}

static void HardwareExtrasAtualizarVentoinhas(void)
{
    HRESULT hr;
    IWbemLocator *loc = NULL;
    IWbemServices *svc = NULL;
    IEnumWbemClassObject *en = NULL;
    BSTR ns = NULL, lang = NULL, query = NULL;
    char out[4096];
    int count = 0;
    ULONGLONG now = GetTickCount64();
    if (!hEditVentoinhas || (g_fansLastRead && now - g_fansLastRead < 15000)) return;
    g_fansLastRead = now;
    strcpy_s(out, sizeof out, "FAN MONITORING\r\n\r\nWin32_Fan may report DesiredSpeed rather than actual RPM.\r\n\r\n");
    hr = CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IWbemLocator, (void **)&loc);
    if (FAILED(hr) || !loc) goto unavailable;
    ns = SysAllocString(L"ROOT\\CIMV2");
    if (!ns) goto unavailable;
    hr = loc->lpVtbl->ConnectServer(loc, ns, NULL, NULL, NULL, 0, NULL, NULL, &svc);
    if (FAILED(hr) || !svc) goto unavailable;
    hr = CoSetProxyBlanket((IUnknown *)svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, NULL,
                           RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE);
    if (FAILED(hr)) goto unavailable;
    lang = SysAllocString(L"WQL");
    query = SysAllocString(L"SELECT Name, DesiredSpeed FROM Win32_Fan");
    if (!lang || !query) goto unavailable;
    hr = svc->lpVtbl->ExecQuery(svc, lang, query,
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &en);
    if (FAILED(hr) || !en) goto unavailable;
    for (;;)
    {
        IWbemClassObject *obj = NULL;
        ULONG got = 0;
        VARIANT vName, vSpeed;
        char name[256] = "Fan";
        char line[512];
        LONG rpm = -1;
        VariantInit(&vName); VariantInit(&vSpeed);
        hr = en->lpVtbl->Next(en, 1000, 1, &obj, &got);
        if (FAILED(hr) || got == 0) break;
        if (SUCCEEDED(obj->lpVtbl->Get(obj, L"Name", 0, &vName, NULL, NULL)) && vName.vt == VT_BSTR)
            WideCharToMultiByte(CP_ACP, 0, vName.bstrVal, -1, name, sizeof name, NULL, NULL);
        if (SUCCEEDED(obj->lpVtbl->Get(obj, L"DesiredSpeed", 0, &vSpeed, NULL, NULL)))
        {
            if (vSpeed.vt == VT_I4) rpm = vSpeed.lVal;
            else if (vSpeed.vt == VT_UI4) rpm = (LONG)vSpeed.ulVal;
        }
        snprintf(line, sizeof line, "%d. %s\r\n   Desired speed: %s\r\n", count + 1, name,
                 rpm >= 0 ? "value shown below" : "not provided by driver");
        if (rpm >= 0) snprintf(line, sizeof line, "%d. %s\r\n   Desired speed: %ld RPM\r\n", count + 1, name, rpm);
        strncat_s(out, sizeof out, line, _TRUNCATE);
        count++;
        VariantClear(&vName); VariantClear(&vSpeed);
        obj->lpVtbl->Release(obj);
    }
    if (count == 0)
        strncat_s(out, sizeof out, "WMI provider did not publish any Win32_Fan objects.\r\n\r\nThis is common on laptops and motherboards whose controller does not expose RPM via WMI. It does not necessarily mean there are no fans.\r\n", _TRUNCATE);
    goto cleanup;
unavailable:
    strncat_s(out, sizeof out, "Could not query the Win32_Fan WMI provider on this machine.\r\n", _TRUNCATE);
cleanup:
    if (en) en->lpVtbl->Release(en);
    if (svc) svc->lpVtbl->Release(svc);
    if (loc) loc->lpVtbl->Release(loc);
    if (ns) SysFreeString(ns); if (lang) SysFreeString(lang); if (query) SysFreeString(query);
    strcpy_s(g_fansCache, sizeof g_fansCache, out);
    SetWindowTextA(hEditVentoinhas, g_fansCache);
}

static void HardwareExtrasAtualizar(void)
{
    if (abaAtual == 12) HardwareExtrasAtualizarBateria();
    else if (abaAtual == 13) HardwareExtrasAtualizarVentoinhas();
}
