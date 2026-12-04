# Supervision et assistance à distance - compilation
#
#   make            serveur + agent
#   make server     serveur seul   -> bin/server
#   make agent      agent seul     -> bin/agent
#   make test       tests unitaires
#   make certs      génère la CA et le certificat serveur (certs/)
#   make windows    agent pour Windows (compilation croisée MinGW) -> bin/windows/agent.exe
#   make clean
#
# L'agent détecte automatiquement X11/XTest/TurboJPEG (assistance à distance)
# et GTK 3 (fenêtre de consentement). Sans eux, il fonctionne en mode
# supervision + diagnostic, avec une invite de consentement en terminal.

CC      ?= gcc
PKG     ?= pkg-config
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Icommon -Icommon/third_party -MMD -MP
LDFLAGS ?=
BUILD   := build
BIN     := bin

# ---- Bibliothèques -------------------------------------------------------
SSL_CFLAGS    := $(shell $(PKG) --cflags openssl 2>/dev/null)
SSL_LIBS      := $(or $(shell $(PKG) --libs openssl 2>/dev/null),-lssl -lcrypto)
SQLITE_CFLAGS := $(shell $(PKG) --cflags sqlite3 2>/dev/null)
SQLITE_LIBS   := $(or $(shell $(PKG) --libs sqlite3 2>/dev/null),-lsqlite3)

HAVE_X11 := $(shell $(PKG) --exists x11 xext xtst libturbojpeg 2>/dev/null && echo 1)
HAVE_GTK := $(shell $(PKG) --exists gtk+-3.0 2>/dev/null && echo 1)

ifeq ($(HAVE_X11),1)
  X11_CFLAGS := -DHAVE_X11 $(shell $(PKG) --cflags x11 xext xtst libturbojpeg)
  X11_LIBS   := $(shell $(PKG) --libs x11 xext xtst libturbojpeg)
endif
ifeq ($(HAVE_GTK),1)
  GTK_CFLAGS := -DHAVE_GTK $(shell $(PKG) --cflags gtk+-3.0)
  GTK_LIBS   := $(shell $(PKG) --libs gtk+-3.0)
endif

# ---- Sources -------------------------------------------------------------
COMMON_SRC := common/log.c common/protocol.c common/conn.c common/net_tls.c \
              common/security.c common/kvconf.c common/discovery.c
CJSON_SRC  := common/third_party/cJSON.c

SERVER_SRC := server/main.c server/config.c server/db.c server/bus.c server/registry.c \
              server/remote_session.c server/agent_gateway.c server/auth.c server/web.c
MONGOOSE_SRC := server/third_party/mongoose.c

AGENT_SRC  := agent/main.c agent/config.c agent/connection.c agent/sysinfo.c agent/remote.c \
              agent/capture.c agent/input.c agent/ui.c agent/ui_tty.c agent/ui_gtk.c

obj = $(patsubst %.c,$(BUILD)/%.o,$(1))

COMMON_OBJ   := $(call obj,$(COMMON_SRC)) $(call obj,$(CJSON_SRC))
SERVER_OBJ   := $(call obj,$(SERVER_SRC)) $(call obj,$(MONGOOSE_SRC))
AGENT_OBJ    := $(call obj,$(AGENT_SRC))

SERVER_CFLAGS := -Iserver -Iserver/third_party -DMG_TLS=MG_TLS_OPENSSL $(SSL_CFLAGS) $(SQLITE_CFLAGS)
AGENT_CFLAGS  := -Iagent $(SSL_CFLAGS) $(X11_CFLAGS) $(GTK_CFLAGS)

# ---- Cibles --------------------------------------------------------------
.PHONY: all server agent test certs clean info windows

all: server agent

server: $(BIN)/server
agent: info $(BIN)/agent

info:
	@echo "agent : X11/TurboJPEG=$(if $(HAVE_X11),oui,non)  GTK3=$(if $(HAVE_GTK),oui,non)"

$(BIN)/server: $(SERVER_OBJ) $(COMMON_OBJ) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(SSL_LIBS) $(SQLITE_LIBS) -lpthread -lm

$(BIN)/agent: $(AGENT_OBJ) $(COMMON_OBJ) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(SSL_LIBS) $(X11_LIBS) $(GTK_LIBS) -lpthread -lm

# Code du projet
$(BUILD)/common/%.o: common/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SSL_CFLAGS) -c $< -o $@
$(BUILD)/server/%.o: server/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SERVER_CFLAGS) -c $< -o $@
$(BUILD)/agent/%.o: agent/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(AGENT_CFLAGS) -c $< -o $@

# Bibliothèques tierces embarquées (compilées sans avertissements)
$(BUILD)/common/third_party/%.o: common/third_party/%.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -g -w -c $< -o $@
$(BUILD)/server/third_party/%.o: server/third_party/%.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -g -w -DMG_TLS=MG_TLS_OPENSSL $(SSL_CFLAGS) -c $< -o $@

$(BIN):
	@mkdir -p $(BIN)

# ---- Tests ---------------------------------------------------------------
TESTS := $(BIN)/test_protocol $(BIN)/test_security

$(BIN)/test_%: tests/test_%.c $(COMMON_OBJ) | $(BIN)
	$(CC) $(CFLAGS) $(SSL_CFLAGS) -o $@ $^ $(SSL_LIBS) -lpthread

test: $(TESTS)
	@for t in $(TESTS); do echo "== $$t"; ./$$t || exit 1; done
	@echo "Tous les tests unitaires sont passés."

certs:
	./scripts/gen_certs.sh

# ---- Agent Windows (compilation croisée depuis Linux) ----------------------
#   Fedora : sudo dnf install mingw64-gcc mingw64-openssl mingw64-libjpeg-turbo mingw64-winpthreads
#   Le serveur reste sous Linux ; seul l'agent existe en version Windows.
WIN_CC      ?= x86_64-w64-mingw32-gcc
WIN_WINDRES ?= x86_64-w64-mingw32-windres
WIN_BUILD   := build-win
WIN_BIN     := $(BIN)/windows
WIN_CFLAGS  := -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type \
               -Icommon -Icommon/third_party -Iagent -D_WIN32_WINNT=0x0601 -MMD -MP
WIN_LIBS    := -lssl -lcrypto -ljpeg -lws2_32 -liphlpapi -lwtsapi32 -lpsapi -lgdi32 -luser32 \
               -ladvapi32 -lcomctl32 -lcrypt32 -lpthread

WIN_SRC := common/log.c common/protocol.c common/conn.c common/net_tls.c common/kvconf.c common/discovery.c \
           agent/main.c agent/config.c agent/connection.c agent/remote.c agent/ui.c \
           agent/sysinfo_win.c agent/capture_win.c agent/input_win.c agent/ui_win.c
WIN_OBJ := $(patsubst %.c,$(WIN_BUILD)/%.o,$(WIN_SRC)) $(WIN_BUILD)/common/third_party/cJSON.o \
           $(WIN_BUILD)/agent/win/agent_res.o

windows: $(WIN_BIN)/agent.exe

$(WIN_BIN)/agent.exe: $(WIN_OBJ)
	@mkdir -p $(dir $@)
	$(WIN_CC) -static-libgcc -o $@ $^ $(WIN_LIBS)
	@echo "Agent Windows : $@  (dossier complet à copier : ./scripts/package_windows.sh)"

$(WIN_BUILD)/common/third_party/%.o: common/third_party/%.c
	@mkdir -p $(dir $@)
	$(WIN_CC) -O2 -g -w -c $< -o $@
$(WIN_BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(WIN_CC) $(WIN_CFLAGS) -c $< -o $@
$(WIN_BUILD)/agent/win/agent_res.o: agent/win/agent.rc agent/win/agent.manifest
	@mkdir -p $(dir $@)
	$(WIN_WINDRES) -I agent/win $< -O coff -o $@

clean:
	rm -rf $(BUILD) $(BIN) $(WIN_BUILD)

-include $(shell find $(BUILD) $(WIN_BUILD) -name '*.d' 2>/dev/null)
