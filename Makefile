CC ?= gcc
WINDRES ?= windres
CFLAGS ?= -std=c11 -O2 -Wall -Wextra
LDFLAGS ?= -mwindows
LDLIBS = -lpdh -liphlpapi -lws2_32 -luser32 -lpsapi -lgdi32 -lshell32 -lcomctl32 -lole32 -loleaut32 -lwbemuuid -ladvapi32 -lcomdlg32 -lwindowscodecs -ldnsapi -lwlanapi -lwinhttp -luuid
TARGET = build/WinMon.exe
SOURCE = src/main.c
RESOBJ = build/winmon_res.o

.PHONY: all clean
all: $(TARGET)

$(RESOBJ): winmon.rc winmon.manifest winmon.ico
	mkdir -p build
	$(WINDRES) winmon.rc -O coff -o $@

$(TARGET): $(SOURCE) $(wildcard src/modules/*.inc) $(RESOBJ)
	mkdir -p build
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(SOURCE) $(RESOBJ) $(LDLIBS)

clean:
	rm -rf build
