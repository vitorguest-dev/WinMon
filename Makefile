CC ?= gcc
WINDRES ?= windres
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Isrc
LDFLAGS ?= -mwindows
LDLIBS = -lpdh -liphlpapi -lws2_32 -luser32 -lpsapi -lgdi32 -lshell32 -lcomctl32 -lole32 -loleaut32 -lwbemuuid -ladvapi32 -lcomdlg32 -lwindowscodecs -ldnsapi -lwlanapi -lwinhttp -luuid

TARGET = build/WinMon.exe
OBJDIR = build/obj
RESOBJ = build/winmon_res.o

HEADERS = src/winmon.h $(wildcard src/modules/*.h)
SOURCES = src/main.c $(wildcard src/modules/*.c)
OBJECTS = $(patsubst src/%.c,$(OBJDIR)/%.o,$(SOURCES))

.PHONY: all clean
all: $(TARGET)

$(RESOBJ): winmon.rc winmon.manifest winmon.ico
	mkdir -p build
	$(WINDRES) winmon.rc -O coff -o $@

$(OBJDIR)/%.o: src/%.c $(HEADERS)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET): $(OBJECTS) $(RESOBJ)
	mkdir -p build
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(RESOBJ) $(LDLIBS)

clean:
	rm -rf build
