# =============================================================================
#  Makefile.gnu - TroubleshootingEngine (GNU make)
#  Linux, oppure Windows con MSYS2 / MinGW-w64.
#  Per Visual Studio usare CMake (vedi README_BUILD.md).
#
#  Uso (dalla cartella che contiene questo file):
#    make -f Makefile.gnu    oppure, dopo averlo rinominato in "Makefile", semplicemente make
#  Negli esempi seguenti "make" sta per "make -f Makefile.gnu".
#    make                    build Debug   -> build/debug/TroubleshootingEngine
#    make CONFIG=release     build Release -> build/release/TroubleshootingEngine
#    make run                compila ed esegue
#    make copy-db            copia nella cartella dell'eseguibile il database esistente
#    make fluid              rigenera UiTroubleshootingEngine.cpp/.h dal file .fl
#    make clean / distclean  cancella la build corrente / tutte le build
#    make help               riepilogo
#
#  Dipendenze:
#    FLTK 1.4   trovato con fltk-config, oppure:  make FLTK_DIR=/percorso/fltk
#    SQLite 3   trovato con pkg-config,  oppure:  make SQLITE_DIR=/percorso/sqlite
#    Linux (Debian/Ubuntu):  sudo apt install g++ make libfltk1.3-dev fluid libsqlite3-dev pkg-config
#                            (il progetto usa FLTK 1.4; se la distribuzione ha solo la 1.3 puo' servire
#                             compilare FLTK 1.4 dai sorgenti e passare FLTK_CONFIG=/percorso/fltk-config)
#    MSYS2 (UCRT64):         pacman -S mingw-w64-ucrt-x86_64-{gcc,make,fltk,sqlite3,pkgconf}
# =============================================================================

CONFIG      ?= debug
TARGET      := TroubleshootingEngine

CXX         ?= g++
FLTK_CONFIG ?= fltk-config
FLUID       ?= fluid
PKG_CONFIG  ?= pkg-config

BUILD_DIR   := build/$(CONFIG)
OBJ_DIR     := $(BUILD_DIR)/obj

# Ui.c non e' compilato da solo: e' incluso in fondo a Main.cpp
SOURCES     := Main.cpp UiTroubleshootingEngine.cpp
OBJECTS     := $(SOURCES:%.cpp=$(OBJ_DIR)/%.o)
DEPS        := $(OBJECTS:.o=.d)

# database esistente da copiare accanto all'eseguibile (make copy-db)
DATABASE    ?= ../x64/Debug/database.sqlite

# ---------------------------------------------------------------- configurazione
ifeq ($(CONFIG),debug)
  OPT_FLAGS := -g -O0 -D_DEBUG
else ifeq ($(CONFIG),release)
  OPT_FLAGS := -O2 -DNDEBUG
else
  $(error CONFIG deve essere "debug" oppure "release")
endif

# ---------------------------------------------------------------- piattaforma
ifeq ($(OS),Windows_NT)
  EXE           := .exe
  PLATFORM_LIBS := -lws2_32 -lodbc32 -lcrypt32 -lbcrypt -lgdiplus -lcomctl32 -lwinmm -lole32 -luuid -lgdi32 -lcomdlg32 -lwinspool
else
  EXE           :=
  PLATFORM_LIBS := -lpthread
  # archivio credenziali ODBC su Linux: solo se unixODBC e' installato (pacchetto unixodbc-dev)
  ifneq ($(shell $(PKG_CONFIG) --exists odbc 2>/dev/null && echo yes),)
    PLATFORM_LIBS   += $(shell $(PKG_CONFIG) --libs odbc)
    EXTRA_CPPFLAGS  += -DTE_HAVE_ODBC=1 $(shell $(PKG_CONFIG) --cflags odbc)
  endif
endif

BIN := $(BUILD_DIR)/$(TARGET)$(EXE)

# ---------------------------------------------------------------- FLTK
ifneq ($(FLTK_DIR),)
  FLTK_CXXFLAGS := -I$(FLTK_DIR) -I$(FLTK_DIR)/include
  FLTK_LIBS     := -L$(FLTK_DIR)/lib -lfltk_images -lfltk_png -lfltk_jpeg -lfltk_z -lfltk
else
  FLTK_CXXFLAGS := $(shell $(FLTK_CONFIG) --cxxflags 2>/dev/null)
  FLTK_LIBS     := $(shell $(FLTK_CONFIG) --use-images --ldstaticflags 2>/dev/null)
endif

# ---------------------------------------------------------------- SQLite
ifneq ($(SQLITE_DIR),)
  SQLITE_CFLAGS := -I$(SQLITE_DIR)/include -I$(SQLITE_DIR)
  SQLITE_LIBS   := -L$(SQLITE_DIR)/lib -lsqlite3
else
  SQLITE_CFLAGS := $(shell $(PKG_CONFIG) --cflags sqlite3 2>/dev/null)
  SQLITE_LIBS   := $(shell $(PKG_CONFIG) --libs sqlite3 2>/dev/null)
  ifeq ($(strip $(SQLITE_LIBS)),)
    SQLITE_LIBS := -lsqlite3
  endif
endif

# ---------------------------------------------------------------- flag
CPPFLAGS += -I. $(FLTK_CXXFLAGS) $(SQLITE_CFLAGS) $(EXTRA_CPPFLAGS)
CXXFLAGS += -std=c++20 $(OPT_FLAGS) -Wall -Wextra -Wno-unused-parameter -Wno-unknown-pragmas -MMD -MP $(EXTRA_CXXFLAGS)
LDLIBS   += $(SQLITE_LIBS) $(FLTK_LIBS) $(PLATFORM_LIBS) $(EXTRA_LDLIBS)

.PHONY: all debug release run copy-db fluid clean distclean help check-deps

all: $(BIN)

# questo file, con qualunque nome sia stato salvato (Makefile o Makefile.gnu)
THIS_MAKEFILE := $(firstword $(MAKEFILE_LIST))

debug:
	$(MAKE) -f $(THIS_MAKEFILE) CONFIG=debug

release:
	$(MAKE) -f $(THIS_MAKEFILE) CONFIG=release

$(BIN): $(OBJECTS) | check-deps
	$(CXX) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)
	@echo "Creato $@"

$(OBJ_DIR)/%.o: %.cpp | $(OBJ_DIR) check-deps
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

# Ui.c e' incluso da Main.cpp: se cambia, Main.o va ricompilato
$(OBJ_DIR)/Main.o: Ui.c

$(OBJ_DIR):
	mkdir -p $@

check-deps:
	@if [ -z "$(strip $(FLTK_LIBS))" ]; then \
	  echo "ERRORE: FLTK non trovato. Installare FLTK 1.4 (fltk-config) oppure usare make FLTK_DIR=/percorso/fltk"; \
	  exit 1; \
	fi

run: $(BIN)
	cd $(BUILD_DIR) && ./$(TARGET)$(EXE)

# copia il database esistente solo se nella cartella di build non ce n'e' gia' uno
copy-db: | $(OBJ_DIR)
	@if [ -f "$(BUILD_DIR)/database.sqlite" ]; then \
	  echo "$(BUILD_DIR)/database.sqlite esiste gia': non sovrascritto"; \
	elif [ -f "$(DATABASE)" ]; then \
	  cp "$(DATABASE)" "$(BUILD_DIR)/database.sqlite" && echo "Copiato $(DATABASE) in $(BUILD_DIR)"; \
	else \
	  echo "Database $(DATABASE) non trovato: al primo avvio ne verra' creato uno nuovo"; \
	fi

# rigenera il codice dell'interfaccia dopo aver modificato il .fl con fluid
fluid:
	$(FLUID) -c UiTroubleshootingEngine.fl

clean:
	rm -rf $(BUILD_DIR)

distclean:
	rm -rf build

help:
	@echo "Target: all (predefinito), debug, release, run, copy-db, fluid, clean, distclean"
	@echo "Variabili: CONFIG=debug|release  FLTK_DIR=...  SQLITE_DIR=...  FLTK_CONFIG=...  CXX=..."
	@echo "Configurazione attuale: CONFIG=$(CONFIG)  eseguibile=$(BIN)"
	@echo "FLTK:   $(if $(strip $(FLTK_LIBS)),trovato,NON trovato)"
	@echo "SQLite: $(SQLITE_LIBS)"

-include $(DEPS)
