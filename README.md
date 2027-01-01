<p align="center">
  <img src="assets/exocet-banner.png" alt="EXOCET — EXtended Operational Control and Evaluation Tool" width="100%" />
</p>

<h1 align="center">EXOCET</h1>

<p align="center">
  <strong>EXtended Operational Control and Evaluation Tool</strong><br/>
  Native Windows Hardware, Network, Security, Automation, and Forensics Workstation written in C11 (Win32)
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-Windows%2010%2F11-0078D6" alt="Platform" />
  <img src="https://img.shields.io/badge/language-C11-555555" alt="Language" />
  <img src="https://img.shields.io/badge/API-Win32-blue" alt="API" />
  <img src="https://img.shields.io/badge/binary-~1.3%20MB-00E5FF" alt="Binary" />
</p>

---

## Table of Contents

- [Overview](#overview)
- [Features](#features)
- [Architecture](#architecture)
  - [Compilation and Module Model](#compilation-and-module-model)
  - [Layered System Diagram](#layered-system-diagram)
  - [Concurrency and Threading Model](#concurrency-and-threading-model)
  - [Rendering and Theme Pipeline](#rendering-and-theme-pipeline)
  - [Safety-by-Default and Explicit Consent](#safety-by-default-and-explicit-consent)
  - [Persistence and Portable Mode](#persistence-and-portable-mode)
- [Project Structure](#project-structure)
- [Module Reference](#module-reference)
- [Keyboard Shortcuts](#keyboard-shortcuts)
- [Requirements](#requirements)
- [Building](#building)
- [Usage](#usage)
- [Troubleshooting](#troubleshooting)
- [Contributing](#contributing)

---

## Overview

**EXOCET (EXtended Operational Control and Evaluation Tool)** is a zero-dependency native Win32 desktop application written in C11 that combines real-time hardware telemetry, interactive analytical charts, process and service governance, network engineering tools, security/privacy inspection, scheduling latency diagnostics, topology exploration, and system forensics in a single ~1.3 MB executable.

The main window is organized into 16 primary tabs (**Overview, CPU, Memory, Temperature, Disk, Network, GPU, Processes, Connections, Settings, Local Network, Services, Battery, Fans, System, and Topology**) complemented by dedicated workstation suites launched from the header bar, system tray, or keyboard shortcuts.

---

## Features

| Area | Capabilities |
|---|---|
| **Real-Time Telemetry** | CPU total, per-core utilization, and effective frequency (MHz/GHz); RAM usage; thermal zones; Disk I/O and NVMe/S.M.A.R.T. health (`DeviceIoControl`); Network throughput, ICMP latency, and Wi-Fi signal/PHY; GPU engines (3D, Copy, Encode, Decode) and VRAM; Battery; Fans (WMI); full System Hardware inventory |
| **Interactive Analytical Charts** | Double-buffered GDI charts with multi-band vertical gradient fills, optional Chaikin smooth curves (`Smooth`), 10-sample Moving Average trendline (`MA`), live P95 guide line and automatic Peak callout (`P95`), live pause/resume (`Freeze`), `30s / 1m / 5m / Max` time presets, zoom/pan, `Shift+Drag` range measurement band, dual vertical/horizontal crosshair with Y-axis value tag, session markers, PNG export, visible-window CSV export, and clipboard stats copy |
| **Overview Dashboard** | 6 live KPI cards with smoothed sparklines and live endpoint glow, proportional status bars, clickable jump to detailed charts, and live clickable **Health Score** pill |
| **Processes and Deep Process Inspector** | Virtualized process list with instant filtering, sorting, grouped view, parent/child tree view, real-time **TCP Network** and **Disk R/W (`GetProcessIoCounters`)** columns, priority/affinity controls, and a 4-tab read-only **Deep Process Inspector** (Identity/Memory/I/O/Exploit Mitigations `DEP/ASLR/CFG/ACG`, Loaded DLLs, Active Threads, Network Sockets, and TXT report export) |
| **Connections, 3D Geo-Radar and Firewall** | Active TCP/UDP socket monitor with async reverse DNS, unusual-port highlighting, interactive **3D Orthographic Globe & 2D Natural Earth 50m map** (day/night terminator, submarine cables, orbiting satellites, major IXP/cloud hubs, async multi-hop ICMP traceroute), **ASN/Org/VPN-Proxy/Hosting IP intelligence**, persistent disk GeoIP cache, anti-overlap node spiderfy, sortable live drawer with **Ping All**, and 1-click **Process & Remote IP Windows Firewall** block/unblock with rule persistence |
| **Command Palette and Health Engine (`Ctrl+P`)** | Spotlight-style fuzzy-search launcher covering 45+ tabs, suites, utilities, and live running processes; paired with a continuous Welford Z-score anomaly detector (0-100 Health Score, Grade A+ to F, >3.2 sigma spike attribution) and linear-regression process memory leak detector (MB/min slope) |
| **EXOCET AutoPilot (`Ctrl+G`)** | Persistent rule engine (`exocet_rules.ini`) with sustain duration and cooldown, Smart ProBalance background CPU hog tamer, RAM Working Set Optimizer (`EmptyWorkingSet`), Windows Power Plan switcher (`powrprof.dll`), and live audit log - protected by **Safe Mode ON by default** |
| **EXOCET SysLab (`Ctrl+F`)** | 5-tab forensics and benchmarking workstation: **Health and Anomalies** (GDI circular gauge + HTML diagnostic report), **Startup Manager / Autoruns** (HKCU/HKLM/Startup folders with reversible HKCU toggle and Authenticode check), **Event Log and Crash Forensics** (native `OpenEventLogA`/`ReadEventLogA` with BSOD/crash filter + CSV), **Interactive Disk Space Treemap** (async scanner + GDI treemap with drill-down), and **Hardware Benchmark Lab** (low-priority cancellable CPU 1T/MT, RAM GB/s, and Disk Seq/4K IOPS) |
| **Latency Monitor (`Ctrl+J`)** | Non-invasive real-time micro-stutter and OS scheduler jitter monitor using `QueryPerformanceCounter` (P95/P99 latency, audio/gaming readiness verdict, live color-coded bar chart, >5 ms stutter correlation log with top culprit process, and CSV export) |
| **Time-Travel DVR & Flight Recorder (`Ctrl+T`)** | Always-on 3,600-frame ring buffer (1 hour at 1s), interactive 4-lane GDI timeline scrubber with 1x–10x playback, anomaly/bookmark jump navigation, side-by-side Frame A vs. Frame B forensic delta diff, `.ecdvr.csv` export/import, and HTML Incident Bundle generator |
| **Windows Internals Control Center (`Ctrl+U`)** | 4-tab read-only system auditing suite: Kernel Drivers (`EnumDeviceDrivers`), Scheduled Tasks & Persistence XML heuristic auditor, USB/PnP & Live `WM_DEVICECHANGE` monitor, and Security Posture / `hosts` / Environment auditor (Secure Boot, VBS, UAC, Firewall, Defender) |
| **Smart Workload Profiles & Bottleneck Lab (`Ctrl+B`)** | Foreground app and fullscreen auto-detection (`Balanced`, `Game Mode`, `Creator`, `Silent / Eco`, safe opt-in), live 5-axis GDI Bottleneck Radar Chart (CPU/RAM/GPU/Disk/Net) with verdict and advice, and Per-App Session Profiler with TXT Scorecard export |
| **File Watcher & Safe Storage Cleanup Lab (`Ctrl+H`)** | Real-time overlapped `ReadDirectoryChangesW` folder activity monitor with CSV export, paired with a read-only reclaimable space scanner (Temp, Crash Dumps, Browser Caches, Recycle Bin) and explicit per-category cleanup confirmation |
| **8 Themes, Credits & Headless CLI Mode** | 8 full UI themes (**Dark, Light, OLED, System, Cyberpunk, Nord, Emerald, Solarized**), dedicated **Credits** window in Settings for contributors, family and friends, upgraded Overview Quick Suite Dock, and headless CLI automation (`--version`, `--help`, `--health`, `--audit <file.html>`) |
| **EXOCET NetPro Suite (`Ctrl+N`)** | 9-tab network engineering suite: Live MTR (ECMP + CSV), Raw Socket Packet Sniffer (`SIO_RCVALL` + dissector + `.pcap` Wireshark export), Wi-Fi Spectrum Analyzer (2.4/5 GHz GDI channel map), DNS Pro (RFC 1035 wire `dig`, propagation, DoH/Leak test), HTTP/TLS Waterfall (headers + X.509), Bufferbloat (A+-F) + Mini-iPerf LAN, ARP Guard (MITM/spoofing detection), Recon and Audit (RDAP/WHOIS + Banner Grab + Listening Ports), and VLSM / IPv6 Subnetter |
| **Security and Privacy Inspector** | Real-time camera/microphone usage radar, Authenticode signature verifier (`WinVerifyTrust`), SHA-256 (CNG) + VirusTotal lookup, and Restart Manager locked-file finder |
| **Remote Mobile Dashboard, Prometheus & Webhooks** | Embedded Winsock2 HTTP/SSE server + pure-C ISO 18004 QR Code renderer for phone monitoring, Prometheus `/metrics` exporter, versioned JSON API (`/api/v1/metrics`, `/api/v1/health`, `/api/v1/processes`), and native `WinHTTP` Webhooks (Discord, Slack, ntfy.sh, Generic JSON) |
| **Gaming, Power & Audio Lab (`Ctrl+Y`)** | Anti-cheat safe ETW DXGI/D3D FPS & Frame-Time monitor (FPS, 1% Low, 0.1% Low, waveform + HUD Overlay FPS column), Battery Wattmeter & Wear/Cycles (`IOCTL_BATTERY`) + Wake-Up/Power Requests inspector, WASAPI per-process Audio VU Radar, and HID Mouse Polling Rate (Hz) tester |
| **Security & Forensics Pro (`Ctrl+I`)** | Live Process-to-Domain DNS Logger (`ETW Microsoft-Windows-DNS-Client`), System Baseline & Drift Detector (`Drivers`/`Services`/`Autoruns`/`hosts` diff), BSOD Minidump Analyzer (Kernel `PAGEDU64` & User `MDMP` via `dbghelp.dll`), and Global Handle Inspector (`NtQuerySystemInformation`) |
| **Single-Instance Pop-Out Tabs (`Ctrl+M`)** | Detach any live tab (**Overview, CPU, Memory, Temperature, Disk, Network, GPU, Processes, Connections/Map, Topology**) into independent resizable floating windows inside the **same single EXOCET process** (zero extra process, zero duplicate polling), with per-window **Pin Top**, **Re-Dock**, and sidebar right-click menu |
| **Window Manager & Multitasking (`Ctrl+W`)** | Live Windows window switcher with real-time CPU%, RAM MB, monitor index, `[PIN]` and `[HUNG]` detection; multi-monitor **Snap** (halves, quadrants, thirds, center, next monitor) and **Auto-Tile** grid; **Always-on-Top** (`Ctrl+Shift+T` global hotkey) & transparency (`50%–100%`); **Focus Solo** mode; and 4 persistent **Workspace Layouts** |
| **PC X-Ray Hardware Blueprint (`Ctrl+X`)** | Animated live PCB cockpit displaying your detected hardware: per-core CPU die heatmap + GHz/temp, GPU card with dual load-driven spinning fans + engines/VRAM, 4-DIMM RAM array, Storage I/O & NIC activity LEDs, and glowing animated motherboard bus traces |
| **Live Process Constellation (`Ctrl+Q`)** | Real-time interactive 2D system graph linking **CPU, RAM, DISK, and NET** resource hubs to the top 24 active processes (node size = RAM, glow = CPU, animated edges, parent-child links), with resource filters, hover tooltips, and 1-click **Inspect / Lower Priority / Firewall / Kill** |
| **Local Telemetry Copilot (`Ctrl+Z`)** | 100% private local assistant connecting to **Ollama** (`127.0.0.1:11434`, with auto model detection via `/api/tags`) backed by live EXOCET telemetry context, plus a built-in **Offline Telemetry Engine** fallback when Ollama is not running |
| **Topology & Graph Explorer** | Interactive system, service, and network dependency graph with Mermaid (`.mmd`) and Graphviz (`.dot`) export and Pop-Out Tab support |
| **Overlay, Compact Mode and Voice Assistant** | Always-on-top customizable HUD overlay with multi-profile persistence, transparency, and click-through; compact floating mini-mode (`Ctrl+K`); native SAPI 5 / OneCore TTS assistant with priority queue and fullscreen quiet mode |

> Hardware metric availability (CPU/drive temperatures, GPU engines, fan RPM) depends on platform sensors, drivers, and Windows WMI/PDH providers.

---

## Architecture

### Compilation and Module Model

EXOCET is structured as **42 independent C11 translation units** (`src/main.c` plus 41 modules under `src/modules/`), each pairing a `.c` implementation file with a `.h` public interface header (plus the embedded vector map and infrastructure headers `20_world_map_data.h` and `20_geo_infra_data.h`).

- `src/exocet.h` serves as the central shared header: it imports standard Windows SDK headers, defines shared core types (`ProcessoInfo`, `HistoricoMonitor`, `MainUiConfig`, `OvPerfil`, `TrayConfig`, `WinServiceInfo`), declares `extern` global state owned by `src/main.c`, and includes every module header in canonical dependency order (`00` through `40`).
- Each module compiles independently into `build/obj/modules/<name>.o` and is linked together with `build/obj/main.o` and `build/exocet_res.o` (application icon and UAC/DPI manifest) into `build/EXOCET.exe`.
- Optional or newer Windows APIs (`powrprof.dll` power schemes, `GetProcessMitigationPolicy`, `SetDefaultDllDirectories`, `SetProcessDpiAwarenessContext`, TCP EStats) are resolved dynamically via `GetProcAddress` with `LOAD_LIBRARY_SEARCH_SYSTEM32` hardening to avoid DLL hijacking and maintain broad Windows 10/11 compatibility.

### Layered System Diagram

```text
+------------------------------------------------------------------------------+
|  Entry Point & Main Event Loop                                               |
|  src/main.c  |  11_window_and_entrypoint.c (WinMain, WindowProc, Hotkeys)    |
+--------------------------------------+---------------------------------------+
                                       |
          +----------------------------+----------------------------+
          v                            v                            v
+--------------------+     +-----------------------+     +---------------------+
| UI & Visualization |     | Telemetry & Core Data |     | Workstations/Suites |
| 00_ui_theme        |     | 01_network_status     |     | 19_remote_dashboard |
| 03_graphics        |     | 02_utilities_collect  |     | 20_geo_radar_fw     |
| 04_ui_and_tabs     |     | 05_processes_conns    |     | 21_security_insp    |
| 07_panels_events   |     | 06_local_network      |     | 22-24_netpro_suite  |
| 09_style_dialogs   |     | 08_sessions_alerts    |     | 25_cmd_pal_health   |
| 10_overlay         |     | 12_network_extras     |     | 26_autopilot_rules  |
| 36_popout_tabs     |     | 13_services           |     | 27_syslab_forensics |
| 37_pc_xray         |     | 14_hardware_extras    |     | 28_latency_procinsp |
| 38_constellation   |     | 15_system_info        |     | 29-35_labs_hubs     |
| 40_topology        |     | 16-18_tools_tts_disk  |     | 39_local_copilot    |
+--------------------+     +-----------------------+     +---------------------+
```

### Concurrency and Threading Model

EXOCET strictly separates UI rendering from blocking or long-running probes:

- **UI Thread:** owns `hMainWindow`, all child panels, timers (`TIMER_ID`), GDI painting, and Win32 message dispatch.
- **Periodic Tick (`AtualizarMonitor` in `10_overlay.c`):** runs on `TIMER_ID` (configurable 500 ms to 5 s), updates PDH counters, process snapshots (CPU, RAM, TCP EStats, Disk I/O), ring buffers (`HistoricoMonitor`, `g_sessionSamples`), `HealthEngine_Tick()`, `AutoPilot_Tick()`, `SecurityInspector_Tick()`, `RemoteDash_UpdateSnapshot()`, and invalidates active views.
- **Background Worker Threads:**
  - WMI hardware inventory (`15_system_info.c`) -> posts `WM_SYSINFO_DONE`
  - Continuous Ping & Wi-Fi polling (`01_network_status.c`) -> synchronized via critical section
  - LAN ARP scan, Traceroute, DNS lookups (`06_local_network.c`) -> post `WM_LAN_SCAN_DONE`, `WM_TRACE_HOP`, `WM_DNS_RESULT`
  - Async reverse DNS and GeoIP lookups (`05_processes_and_connections.c`, `20_geo_radar_firewall.c`)
  - Embedded HTTP/SSE server (`19_remote_dashboard.c`) -> posts `WM_REMOTE_ACTION`
  - NetPro engines (`22`-`24_netpro_*.c`) -> post `WM_NP_*` messages
  - SysLab Disk Treemap scanner and Benchmark Lab (`27_syslab_forensics.c`) -> post `WM_SL_TM_*`, `WM_SL_BM_*`, running benchmarks at `THREAD_PRIORITY_BELOW_NORMAL` with atomic cancellation flags (`g_slTmCancel`, `g_slBenchCancel`)
  - Latency Monitor QPC probe (`28_latency_and_proc_inspector.c`) -> synchronized via `CRITICAL_SECTION` without modifying global OS timer resolution

### Rendering and Theme Pipeline

- All custom-drawn surfaces (Overview Dashboard, main charts, hover buttons, navigation rail, Command Palette, Health Gauge, Disk Treemap, Benchmark Scorecard, Latency Monitor, Geo-Radar, PC X-Ray, Process Constellation, Topology, and Overlay) use **persistent double-buffered GDI back-buffers (`UiBackBuffer`)** to eliminate flicker.
- Inactive tab GDI back-buffers (`g_uiDashBB`, `g_uiGraphBB`, `g_geoBaseBB`) are automatically released when switching tabs or minimizing to the system tray (unless kept open in a floating Pop-Out window), and large ring buffers (`g_sessionSamples`, `g_dvrRing`) grow lazily on demand to keep idle RAM footprint low.
- `00_ui_theme.c` centralizes 8 complete palettes (**Dark, Light, OLED, System, Cyberpunk, Nord, Emerald, Solarized**) with DWM title-bar dark-mode frame synchronization (`UiApplyWindowFrame`) and automatic theme refresh on `WM_SETTINGCHANGE`.

### Safety-by-Default and Explicit Consent

EXOCET is engineered so that **no system state is modified without explicit user permission**:

- All diagnostics, telemetry, Health Engine, Event Log Forensics, Disk Treemap, Latency Monitor, and Deep Process Inspector are **100% read-only**.
- **AutoPilot Safe Mode** is **enabled by default** (`g_apSafeMode = 1`). While Safe Mode is active, rules operate strictly in advisory mode (logging and notifying without altering priorities, memory, power plans, or terminating processes).
- Turning off Safe Mode, enabling ProBalance, enabling any `Terminate Process` rule, trimming idle RAM, flushing DNS, switching power plans, toggling `HKCU\Run` startup entries, or starting hardware benchmarks all require explicit user confirmation dialogs.
- A built-in **critical process blocklist** (`ApIsCriticalProcess`) protects core Windows kernel, session, security, shell, audio, and driver processes (`PID <= 4` and 40+ protected executables).
- Any temporary process priority adjustment made by ProBalance is **automatically restored** when the process calms down, when ProBalance/Safe Mode is toggled, or during `AutoPilot_Cleanup()` on exit.
- Startup Manager only toggles user-scope `HKCU\Run` entries reversibly by moving them to/from `HKCU\Software\EXOCET_DisabledRun`.

### Persistence and Portable Mode

- By default, configuration and exported reports are stored in `%APPDATA%\EXOCET\` via `CaminhoDados()`:
  - `exocet.ini` - alerts, refresh interval, visual theme/colors, tray config, overlay profiles, voice config
  - `exocet_rules.ini` - AutoPilot Safe Mode state, ProBalance toggle, and user rules
  - `exocet_alertas.csv` - alert history log
  - Exported snapshots (`.txt`), telemetry logs (`.csv`), session/diagnostic reports (`.html`), packet captures (`.pcap`), and chart images (`.png`)
- **Portable Mode:** placing an empty file named `portable.txt` next to `EXOCET.exe` switches all reads and writes to the executable's directory.

---

## Project Structure

```text
EXOCET/
├── Makefile
├── build-mingw.bat
├── README.md
├── exocet.ico
├── exocet.manifest
├── exocet.rc
├── assets/
│   ├── exocet-banner.png
│   └── exocet-icon.png
├── installer/
│   └── EXOCET.iss
├── build/
│   ├── EXOCET.exe
│   ├── exocet_res.o
│   └── obj/
└── src/
    ├── main.c
    ├── exocet.h
    └── modules/
        ├── 00_ui_theme.{c,h}
        ├── 01_network_status.{c,h}
        ├── 02_utilities_and_collection.{c,h}
        ├── 03_graphics.{c,h}
        ├── 04_ui_and_tabs.{c,h}
        ├── 05_processes_and_connections.{c,h}
        ├── 06_local_network.{c,h}
        ├── 07_panels_and_events.{c,h}
        ├── 08_sessions_logging_alerts.{c,h}
        ├── 09_style_dialogs.{c,h}
        ├── 10_overlay.{c,h}
        ├── 11_window_and_entrypoint.{c,h}
        ├── 12_network_extras.{c,h}
        ├── 13_services.{c,h}
        ├── 14_hardware_extras.{c,h}
        ├── 15_system_info.{c,h}
        ├── 16_process_tools.{c,h}
        ├── 17_voice_tts.{c,h}
        ├── 18_disk_health.{c,h}
        ├── 19_remote_dashboard.{c,h}
        ├── 20_geo_infra_data.h
        ├── 20_geo_radar_firewall.{c,h}
        ├── 20_world_map_data.h
        ├── 21_security_inspector.{c,h}
        ├── 22_netpro_suite.{c,h}
        ├── 23_netpro_phase2.{c,h}
        ├── 24_netpro_phase3.{c,h}
        ├── 25_command_palette_and_health.{c,h}
        ├── 26_autopilot_rules.{c,h}
        ├── 27_syslab_forensics.{c,h}
        ├── 28_latency_and_proc_inspector.{c,h}
        ├── 29_timetravel_dvr.{c,h}
        ├── 30_control_center.{c,h}
        ├── 31_profiles_bottleneck.{c,h}
        ├── 32_filewatcher_storage.{c,h}
        ├── 33_gaming_power_audio.{c,h}
        ├── 34_forensics_pro.{c,h}
        ├── 35_window_manager.{c,h}
        ├── 36_popout_tabs.{c,h}
        ├── 37_pc_xray.{c,h}
        ├── 38_constellation.{c,h}
        ├── 39_local_copilot.{c,h}
        └── 40_topology.{c,h}
```

---

## Module Reference

| Module | Responsibility |
|---|---|
| `src/exocet.h` | Shared Win32 includes, core structs, global `extern` declarations, and canonical module header inclusion order |
| `src/main.c` | Global state definitions and default configuration initialization |
| `00_ui_theme.{c,h}` | Color palettes (Dark/Light/OLED/System/Cyberpunk/Nord/Emerald/Solarized), typography, DWM frames, owner-drawn buttons, and `UiBackBuffer` |
| `01_network_status.{c,h}` | Background ICMP Ping thread, Wi-Fi WLAN status polling, and color/font helpers |
| `02_utilities_and_collection.{c,h}` | WMI thermal sensors, PDH collection, process enumeration (CPU, RAM, TCP EStats, Disk I/O), and alert recording |
| `03_graphics.{c,h}` | Overview Dashboard, interactive analytical charts (gradients, smooth curves, MA, P95, Peak, Freeze, Shift+Drag measure, dual crosshair, CSV/clipboard), and per-process history window |
| `04_ui_and_tabs.{c,h}` | RichEdit styling, PNG chart export (WIC), tab switching, and responsive main window layout |
| `05_processes_and_connections.{c,h}` | Virtual ListView for Processes (filtering, sorting, grouping, tree view, Disk R/W) and Connections with async reverse DNS |
| `06_local_network.{c,h}` | Local Network tab: ARP discovery, OUI vendor lookup, Traceroute, and DNS resolver |
| `07_panels_and_events.{c,h}` | Creation and layout of sidebar navigation, header toolbar, Settings accordion, and sub-panels |
| `08_sessions_logging_alerts.{c,h}` | Session statistics, P95 HTML session reports, session markers, continuous CSV logging, INI persistence, and alert dialogs |
| `09_style_dialogs.{c,h}` | Main appearance customization and System Tray configuration dialogs |
| `10_overlay.{c,h}` | Multi-profile always-on-top HUD overlay, click-through, monitor snapping, and central `AtualizarMonitor()` tick |
| `11_window_and_entrypoint.{c,h}` | `WinMain`, `WindowProc`, `CompactProc`, `AlertHistoryProc`, accelerator table, global hotkeys, and tray menu |
| `12_network_extras.{c,h}` | Extended network toolbox (adapters, jitter/loss, TCP scan, Wake-on-LAN, MTU, routes, HTTP/HTTPS test, CIDR calculator, ARP/neighbor cache, continuous host monitor) |
| `13_services.{c,h}` | Windows Services monitor, search/filter, and status/description inspector |
| `14_hardware_extras.{c,h}` | Battery telemetry and WMI `Win32_Fan` monitoring |
| `15_system_info.{c,h}` | Async WMI hardware inventory (OS, Motherboard, BIOS/UEFI, CPU, RAM DIMMs, GPU) |
| `16_process_tools.{c,h}` | Process context menu: priority, CPU affinity dialog, command line (`NtQueryInformationProcess`), and links to Deep Process Inspector / Security / Firewall |
| `17_voice_tts.{c,h}` | Native SAPI 5 / OneCore voice assistant with priority queue and fullscreen quiet mode |
| `18_disk_health.{c,h}` | Native NVMe and S.M.A.R.T. health telemetry via `DeviceIoControl` |
| `19_remote_dashboard.{c,h}` | Embedded Winsock2 HTTP/SSE server, pure-C ISO 18004 QR Code generator, and responsive mobile dashboard |
| `20_geo_radar_firewall.{c,h}` | Interactive 3D Globe & 2D Natural Earth map (`20_world_map_data.h`, `20_geo_infra_data.h`), satellites/cables/servers, multi-hop traceroute, ASN/Proxy intelligence, persistent disk GeoIP cache, anti-overlap spiderfy, sortable drawer + Ping All, and persistent 1-click Process & Remote IP Windows Firewall rules |
| `21_security_inspector.{c,h}` | Camera/Mic privacy radar, Authenticode verifier (`WinVerifyTrust`), SHA-256 (CNG) + VirusTotal, and Restart Manager locked-file finder |
| `22_netpro_suite.{c,h}` | NetPro Suite unified 9-tab window and Phase 1 engines (Live MTR, Raw Packet Sniffer `.pcap`, Wi-Fi Spectrum Analyzer) |
| `23_netpro_phase2.{c,h}` | NetPro Phase 2 engines (DNS Pro wire `dig` / propagation / DoH & Leak, HTTP/TLS Waterfall + X.509, Bufferbloat + Mini-iPerf LAN) |
| `24_netpro_phase3.{c,h}` | NetPro Phase 3 engines (ARP Guard MITM detection, RDAP/WHOIS + Banner Grab + Listening Ports Audit, VLSM & IPv6 Subnetter) |
| `25_command_palette_and_health.{c,h}` | Fuzzy-search Command Palette (`Ctrl+P`), Welford Z-score System Health Engine (0-100 / A+-F), and linear-regression memory leak detector |
| `26_autopilot_rules.{c,h}` | AutoPilot rules engine (`Ctrl+G`), Safe Mode, Smart ProBalance, RAM Working Set Optimizer, Windows Power Plan switcher, and audit log |
| `27_syslab_forensics.{c,h}` | SysLab 5-tab workstation (`Ctrl+F`): Health Radar, Startup Manager, Event Log Forensics, Disk Space Treemap, and Hardware Benchmark Lab |
| `28_latency_and_proc_inspector.{c,h}` | Real-time Micro-Stutter / Scheduler Latency Monitor (`Ctrl+J`) and 4-tab Deep Process Inspector (Mitigations, DLLs, Threads, Sockets) |
| `29_timetravel_dvr.{c,h}` | Time-Travel DVR & Black-Box Flight Recorder (`Ctrl+T`): 3600-frame ring buffer, 4-lane scrubber, playback, A/B forensic diff, CSV & HTML Incident Bundle |
| `30_control_center.{c,h}` | Windows Internals Control Center (`Ctrl+U`): Kernel Drivers, Scheduled Tasks XML Auditor, USB/PnP Live Monitor, and Security Posture / Hosts / Env Audit |
| `31_profiles_bottleneck.{c,h}` | Smart Workload Profiles & Bottleneck Lab (`Ctrl+B`): Game/Creator/Silent profiles, 5-axis GDI radar chart, bottleneck verdict, and Per-App Session Profiler |
| `32_filewatcher_storage.{c,h}` | Live File Watcher (`ReadDirectoryChangesW`) & Safe Storage Cleanup Lab (`Ctrl+H`) with read-only scan and explicit confirmation |
| `33_gaming_power_audio.{c,h}` | Gaming, Power & Audio Lab (`Ctrl+Y`): ETW DXGI/D3D FPS & 1% Low (integrated into HUD Overlay), Battery Wattmeter/Wear & Wake-Up Inspector, WASAPI Audio VU Radar & HID Polling Rate (Hz) |
| `34_forensics_pro.{c,h}` | Security & Forensics Pro (`Ctrl+I`): Live ETW DNS-Client Process-to-Domain Logger, System Baseline & Drift Diff, BSOD Minidump Analyzer (`PAGEDU64`/`MDMP`), and Global Handle Inspector |
| `35_window_manager.{c,h}` | Window Manager & Multitasking (`Ctrl+W`): Live window switcher with CPU/RAM, multi-monitor snap & Auto-Tile, Always-on-Top (`Ctrl+Shift+T`), transparency, Solo Focus mode, and persistent Workspaces |
| `36_popout_tabs.{c,h}` | Single-instance detachable Pop-Out Tabs (`Ctrl+M`): reparents live tabs into independent floating windows with Pin Top & Re-Dock inside the same EXOCET process |
| `37_pc_xray.{c,h}` | PC X-Ray (`Ctrl+X`): animated live hardware blueprint (per-core CPU die heatmap, spinning GPU fans, 4-DIMM RAM array, NVMe/NIC LEDs, animated motherboard buses) |
| `38_constellation.{c,h}` | Live Process Constellation (`Ctrl+Q`): interactive 2D system graph linking CPU/RAM/Disk/Net hubs to active processes with 1-click actions |
| `39_local_copilot.{c,h}` | Local Telemetry Copilot (`Ctrl+Z`): private local Ollama AI client (`/api/tags` + `/api/chat`) with live telemetry context and built-in Offline Telemetry Engine |
| `40_topology.{c,h}` | Topology & Graph Explorer (Tab 16 + Pop-Out support): interactive system/service dependency visualization with Mermaid (`.mmd`) and Graphviz (`.dot`) export |

---

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+P` | Open Command Palette (fuzzy search commands, tools, and live processes) |
| `Ctrl+F` | Open EXOCET SysLab (Health, Startup, Events, Disk Treemap, Benchmarks) |
| `Ctrl+G` | Open EXOCET AutoPilot (Rules, Safe Mode, ProBalance, RAM Optimizer) |
| `Ctrl+J` | Open Latency Monitor (Real-time Micro-Stutter and Scheduler Jitter) |
| `Ctrl+T` | Open Time-Travel DVR & Black-Box Flight Recorder |
| `Ctrl+U` | Open Windows Internals Control Center (Drivers, Tasks, USB, Security Audit) |
| `Ctrl+B` | Open Smart Workload Profiles & Bottleneck Radar Lab |
| `Ctrl+H` | Open Live File Watcher & Safe Storage Cleanup Lab |
| `Ctrl+Y` | Open Gaming, Power & Audio Lab (ETW FPS, Battery Watts, Wake-Ups, WASAPI VU, HID Hz) |
| `Ctrl+I` | Open Security & Forensics Pro (Live DNS ETW, Baseline Diff, BSOD Minidump, Handles) |
| `Ctrl+N` | Open EXOCET NetPro Suite (9 network engineering tools) |
| `Ctrl+M` | Pop Out / Re-Dock current tab into a single-instance floating window |
| `Ctrl+W` | Open Window Manager & Multitasking (Switcher, Snap, Auto-Tile, Workspaces) |
| `Ctrl+X` | Open PC X-Ray (Animated Live Hardware Blueprint) |
| `Ctrl+Q` | Open Live Process Constellation (Interactive System Graph) |
| `Ctrl+Z` | Open Local Telemetry Copilot (Ollama AI & Offline Diagnostics) |
| `Ctrl+S` | Export system text snapshot |
| `Ctrl+L` | Start / stop continuous CSV telemetry log |
| `Ctrl+A` | Configure alert thresholds |
| `Ctrl+E` | Configure custom colors and fonts |
| `Ctrl+O` | Toggle on-screen HUD overlay |
| `Ctrl+D` | Open Settings tab |
| `Ctrl+K` | Toggle compact floating mini-mode |
| `Ctrl+R` | Speak live system summary via TTS |
| `Ctrl+Shift+O` | Global hotkey: toggle HUD overlay |
| `Ctrl+Shift+C` | Global hotkey: toggle compact mode |
| `Ctrl+Shift+M` | Global hotkey: record timestamped session marker |
| `Ctrl+Shift+V` | Global hotkey: toggle voice synthesis |
| `Ctrl+Shift+T` | Global hotkey: pin / unpin active window Always-on-Top |
| `Shift+Drag` (on charts) | Measure time span, Avg, P95, Peak, and Delta over a selected range |

---

## Requirements

- **OS:** Windows 10 or Windows 11 (x64 recommended)
- **Compiler:**
  - **MinGW-w64 / MSYS2 UCRT64** (`gcc`, `windres`), or
  - **Visual Studio Build Tools (MSVC)** (`cl`, `rc`)
- **System Libraries (Windows SDK):** `pdh`, `iphlpapi`, `ws2_32`, `user32`, `psapi`, `gdi32`, `shell32`, `comctl32`, `ole32`, `oleaut32`, `wbemuuid`, `advapi32`, `comdlg32`, `windowscodecs`, `dnsapi`, `wlanapi`, `winhttp`, `uuid`
- **Optional (Installer):** Inno Setup 6 (`iscc`) for `installer/EXOCET.iss`

---

## Building

### MinGW-w64 (Batch Script)

From the repository root with MinGW-w64 (`gcc` and `windres`) on `PATH`:

```bat
build-mingw.bat
```

This compiles `exocet.rc`, `src/main.c`, and all `src/modules/*.c` files into `build/obj/` and links `build/EXOCET.exe`.

### MinGW-w64 (Makefile / MSYS2 UCRT64)

```sh
make
```

To clean build artifacts:

```sh
make clean
```

### MSVC (x64 Native Tools Command Prompt)

```bat
rc /fo build\exocet_res.res exocet.rc
cl /nologo /std:c11 /O2 /W4 /GS /sdl /guard:cf /DYNAMICBASE /NXCOMPAT /Isrc ^
  /Fe:build\EXOCET.exe src\main.c src\modules\*.c build\exocet_res.res ^
  pdh.lib iphlpapi.lib ws2_32.lib user32.lib psapi.lib gdi32.lib shell32.lib ^
  comctl32.lib ole32.lib oleaut32.lib wbemuuid.lib advapi32.lib comdlg32.lib ^
  windowscodecs.lib dnsapi.lib wlanapi.lib winhttp.lib uuid.lib
```

### Windows Installer (Inno Setup 6)

```bat
iscc installer\EXOCET.iss
```

Generates `installer/output/EXOCET-v10.4.0-Setup.exe`.

---

## Usage

1. Build or download `build/EXOCET.exe`.
2. Run as a **standard user** first. Elevation is only needed for privileged operations such as raw packet capture (`SIO_RCVALL`), Windows Firewall rule creation, or inspecting protected/elevated system processes.
3. Pass `--overlay` on the command line to launch directly with the HUD overlay enabled.
4. Create an empty `portable.txt` next to `EXOCET.exe` to store all configuration and exported files locally instead of `%APPDATA%\EXOCET\`.

---

## Troubleshooting

| Symptom | Cause and Resolution |
|---|---|
| `gcc` or `windres` not found | Open an MSYS2 UCRT64 shell or add `C:\msys64\ucrt64\bin` to `PATH` |
| Temperature, GPU, or Fan readings unavailable | Hardware vendor/driver does not expose WMI thermal zones, `Win32_Fan`, or WDDM PDH counters |
| Packet Sniffer (`SIO_RCVALL`) or Firewall toggle fails | Requires Administrator privileges |
| Some processes show limited details or module lists | Protected Process Light (PPL) or elevated processes cannot be opened from a standard user token |
| Disk Benchmark skipped | EXOCET requires at least 512 MB of free space on the `%TEMP%` drive as a safety check |

---

## Contributing

1. Fork the repository and create a focused feature or fix branch.
2. Follow the existing C11/Win32 conventions:
   - Keep module internals `static`; expose only the minimal public API in `src/modules/<nn>_<name>.h`.
   - Include new module headers in `src/exocet.h` in dependency order.
   - Never mutate UI controls directly from worker threads; post window messages (`WM_APP + N`).
   - Preserve the **Safety-by-Default** principle: require explicit user confirmation for any system-modifying action and ensure clean resource release on `WM_DESTROY`.
3. Compile cleanly with `-std=c11 -O2 -Wall -Wextra` (GCC) or `/W4` (MSVC) and verify normal operation, error paths, and clean shutdown.
4. Update `README.md` if architecture, modules, or shortcuts change.
