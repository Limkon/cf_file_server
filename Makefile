CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -std=gnu11 -Iinclude

SRCS := src/platform.c \
        src/util.c \
        src/config.c \
        src/path_guard.c \
        src/http.c \
        src/audit.c \
        src/log.c \
        src/auth.c \
        src/trash.c \
        src/share.c \
        src/tls.c \
        src/search.c \
        src/render.c \
        src/handlers.c \
        src/server.c \
        src/win_service.c \
        src/zip_archive.c \
        src/win_ui.c \
        src/main.c

ifeq ($(OS),Windows_NT)
    TARGET   := cf_file_server.exe
    RES_OBJ  := app-resource.o
    WINDRES  ?= windres
    LDFLAGS  := -lws2_32 -lshell32 -lcomctl32 -ladvapi32 -lbcrypt -lcomdlg32 -s
all: $(TARGET)

$(RES_OBJ): resources/resource.rc resources/app.ico include/resource.h
	$(WINDRES) -Iinclude resources/resource.rc -O coff -o $(RES_OBJ)

$(TARGET): $(SRCS) $(RES_OBJ)
	$(CC) $(CFLAGS) -DCFFS_WIN_GUI -mwindows $(SRCS) $(RES_OBJ) -o $(TARGET) $(LDFLAGS)

clean:
	del /Q /F *.exe *.o 2>nul || exit 0
else
    TARGET  := cf_file_server
    LDFLAGS := -pthread

    # Optional OpenSSL: enables the LAN HTTPS listener. Detected via the
    # compiler so the build still works on machines without the headers.
    TLS_CFLAGS := $(shell $(CC) -E -xc /dev/null -include openssl/ssl.h >/dev/null 2>&1 && echo -DCFFS_HAVE_TLS)
    TLS_LIBS   := $(if $(TLS_CFLAGS),-lssl -lcrypto)
    CFLAGS     += $(TLS_CFLAGS)
    LDFLAGS    += $(TLS_LIBS)
all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) $(SRCS) -o $(TARGET) $(LDFLAGS)

clean:
	rm -f $(TARGET) *.o

# Self-signed certificate for the HTTPS listener (LAN use).
cert:
	@mkdir -p certs
	openssl req -x509 -newkey rsa:2048 -nodes -keyout certs/server.key \
	  -out certs/server.crt -days 825 -subj "/CN=$(shell hostname)" \
	  -addext "subjectAltName=DNS:$(shell hostname),IP:127.0.0.1"
	@echo "已生成 certs/server.crt 与 certs/server.key，请在 config.ini 中填写路径。"
endif

.PHONY: all clean cert
