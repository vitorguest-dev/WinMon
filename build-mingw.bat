@echo off
setlocal enabledelayedexpansion
if not exist build mkdir build
if not exist build\obj mkdir build\obj
if not exist build\obj\modules mkdir build\obj\modules

windres winmon.rc -O coff -o build\winmon_res.o
if errorlevel 1 exit /b 1

set CFLAGS=-std=c11 -O2 -Wall -Wextra -Isrc
set OBJS=build\obj\main.o

gcc %CFLAGS% -c src\main.c -o build\obj\main.o
if errorlevel 1 exit /b 1

for %%f in (src\modules\*.c) do (
    set "BASE=%%~nf"
    gcc %CFLAGS% -c "%%f" -o "build\obj\modules\!BASE!.o"
    if errorlevel 1 exit /b 1
    set "OBJS=!OBJS! build\obj\modules\!BASE!.o"
)

gcc -mwindows -o build\WinMon.exe %OBJS% build\winmon_res.o -lpdh -liphlpapi -lws2_32 -luser32 -lpsapi -lgdi32 -lshell32 -lcomctl32 -lole32 -loleaut32 -lwbemuuid -ladvapi32 -lcomdlg32 -lwindowscodecs -ldnsapi -lwlanapi -lwinhttp -luuid
if errorlevel 1 exit /b 1
echo Executavel criado em build\WinMon.exe
