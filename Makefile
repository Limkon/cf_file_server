CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -std=gnu11 -Iinclude

SRCS := src/platform.c \
        src/util.c \
        src/config.c \
        src/path_guard.c \
        src/http.c \
        src/auth.c \
        src/render.c \
        src/handlers.c \
        src/server.c \
        src/win_ui.c \
        src/main.c

ifeq ($(OS),Windows_NT)
    TARGET  := cf_file_server.exe
    LDFLAGS := -lws2_32 -lshell32 -lcomctl32 -s
all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) -DCFFS_WIN_GUI -mwindows $(SRCS) -o $(TARGET) $(LDFLAGS)

clean:
	del /Q /F *.exe *.o 2>nul || exit 0
else
    TARGET  := cf_file_server
    LDFLAGS := -pthread
all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) $(SRCS) -o $(TARGET) $(LDFLAGS)

clean:
	rm -f $(TARGET) *.o
endif

.PHONY: all clean
