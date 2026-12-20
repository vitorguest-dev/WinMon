@echo off
setlocal
if not exist build mkdir build
windres winmon.rc -O coff -o build\winmon_res.o
if errorlevel 1 exit /b 1
gcc -std=c11 -O2 -Wall -Wextra -mwindows -o build\WinMon.exe src\main.c build\winmon_res.o -lpdh -liphlpapi -lws2_32 -luser32 -lpsapi -lgdi32 -lshell32 -lcomctl32 -lole32 -loleaut32 -lwbemuuid -ladvapi32 -lcomdlg32 -lwindowscodecs -ldnsapi -lwlanapi -lwinhttp -luuid
if errorlevel 1 exit /b 1
echo Executavel criado em build\WinMon.exe
