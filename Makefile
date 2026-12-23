# WinDock build. Use ./build.sh in MSYS2 UCRT64 (see BUILD.md in WinToolboxLite).
CC      ?= gcc
WINDRES ?= windres

BUILD   := build
TARGET  := $(BUILD)/WinDock.exe
RES_OBJ := $(BUILD)/app.res.o

# Everything except winmain.c is the library; winmain.c is the standalone entry point.
LIB_SRCS := \
	src/dock.c \
	src/launchpad.c \
	src/spotlight.c \
	src/index.c \
	src/hotkey.c \
	src/icons.c \
	src/organizer.c \
	src/config.c \
	src/util.c \
	src/text.c \
	src/theme.c \
	src/appmenu.c
SRCS := src/winmain.c $(LIB_SRCS)

HEADERS := $(shell find src -name '*.h')

CFLAGS  := -std=gnu11 -O2 -Wall -Wextra -Isrc -DUNICODE -D_UNICODE \
           -finput-charset=UTF-8 -fexec-charset=UTF-8
LDFLAGS := -municode -mwindows -static -s
LIBS    := -lgdiplus -lshell32 -lole32 -luuid -luser32 -lgdi32 -lshlwapi -lcomctl32 -ladvapi32 -lversion -ldwmapi -lxmllite

.PHONY: all clean

all: $(TARGET)

$(BUILD):
	mkdir -p $(BUILD)

$(RES_OBJ): res/app.rc res/app.manifest res/icon.ico src/resource.h src/version.h | $(BUILD)
	$(WINDRES) -I src -O coff res/app.rc -o $@

$(TARGET): $(SRCS) $(HEADERS) $(RES_OBJ) | $(BUILD)
	$(CC) $(CFLAGS) $(SRCS) $(RES_OBJ) $(LDFLAGS) $(LIBS) -o $@

clean:
	rm -rf $(BUILD)
