# Compilazione di TroubleshootingEngine

Il progetto si compila in tre modi, tutti dalla cartella `TroubleshootingEngine` (quella con i sorgenti).
I sorgenti compilati sono `Main.cpp` e `UiTroubleshootingEngine.cpp`; `Ui.c` è incluso in fondo a `Main.cpp`
e non va compilato da solo.

| Modo | Piattaforma | Comando |
| --- | --- | --- |
| **CMake** (consigliato) | Windows (Visual Studio 2022), Linux | `cmake --preset vs2022` poi `cmake --build --preset vs2022-debug` |
| Visual Studio 2022 (.sln) | Windows | aprire `TroubleshootingEngine.sln`, configurazione Debug x64 |
| GNU make (Makefile.gnu) | Linux, Windows con MSYS2/MinGW-w64 | `make -f Makefile.gnu` |

## 1. CMake

Serve CMake 3.21 o successivo per i preset (CMake 3.16 basta usandolo senza preset).
Il file `CMakePresets.json` contiene le configurazioni pronte.

### Windows con Visual Studio 2022

Da un prompt nella cartella dei sorgenti (CMake è incluso in Visual Studio):

```
cmake --preset vs2022                           :: configura -> build\vs2022\TroubleshootingEngine.sln
cmake --build --preset vs2022-debug             :: -> build\vs2022\bin\Debug\TroubleshootingEngine.exe
cmake --build --preset vs2022-release           :: -> build\vs2022\bin\Release\TroubleshootingEngine.exe
cmake --build --preset vs2022-debug --target copy-db   :: copia il database accanto all'exe
```

In alternativa: in Visual Studio **File > Apri > Cartella** sulla cartella dei sorgenti; Visual Studio
legge `CMakePresets.json` e propone le configurazioni nella barra in alto.

Con Visual Studio le librerie vengono cercate in `C:\AB_Project\ABLib\fltk-1.4.2_VS2022_X64\fltk-1.4.2_VS2022_X64` e
`C:\AB_Project\ABLib\sqlite-master\sqlite-master` (le stesse del `.vcxproj`): FLTK Debug in `lib\Debug` (`fltkd.lib` ...),
FLTK Release in `lib\Release`. Percorsi diversi:

```
cmake --preset vs2022 -DFLTK_ROOT=D:/lib/fltk -DSQLITE_ROOT=D:/lib/sqlite
```

`sqlite3.dll` viene copiata accanto all'eseguibile dopo ogni compilazione.

### Linux

```
sudo apt install g++ cmake libsqlite3-dev      # più FLTK (pacchetto di sviluppo o FLTK 1.4 dai sorgenti)
cmake --preset linux-debug
cmake --build --preset linux-debug             # -> build/linux-debug/bin/TroubleshootingEngine
cmake --preset linux-release && cmake --build --preset linux-release
cmake --build --preset linux-debug --target copy-db
```

FLTK viene trovato come pacchetto CMake (FLTK compilato e installato con CMake) o con il modulo
standard di CMake; se è in una cartella non standard: `-DFLTK_ROOT=/percorso/fltk`.
Se FLTK o SQLite non vengono trovati la configurazione si ferma con un messaggio che indica cosa installare.

### Opzioni

| Variabile | Significato |
| --- | --- |
| `FLTK_ROOT` | cartella FLTK con `FL/` e `lib/` (vuota = ricerca automatica) |
| `SQLITE_ROOT` | cartella SQLite con `include/` e `lib/` (vuota = ricerca automatica) |
| `DATABASE_SOURCE` | database copiato da `copy-db` (predefinito `../x64/Debug/database.sqlite`) |

Target aggiuntivi: `copy-db` (non sovrascrive un database già presente) e `fluid`
(rigenera `UiTroubleshootingEngine.cpp/.h` dal file `.fl`, se fluid è installato).
Le build stanno in `build/`, esclusa da git.

## 2. Visual Studio (.sln)

Il file `.vcxproj` usa le stesse librerie in `C:\AB_Project\ABLib` (FLTK 1.4.2 e SQLite).
Per la configurazione Release servono le librerie FLTK compilate in `lib\Release`.

## 3. GNU make (Linux, MSYS2/MinGW-w64)

Il file si chiama `Makefile.gnu`: usarlo con `make -f Makefile.gnu`, oppure rinominarlo in `Makefile`
per poter scrivere solo `make`. Negli esempi `make` sta per `make -f Makefile.gnu`.

```
make                    # Debug   -> build/debug/TroubleshootingEngine
make CONFIG=release     # Release -> build/release/TroubleshootingEngine
make copy-db            # copia ../x64/Debug/database.sqlite accanto all'eseguibile
make run                # compila ed esegue
make help               # riepilogo e verifica delle dipendenze trovate
make clean              # oppure distclean per cancellare tutte le build
```

Dipendenze:

- **FLTK**: trovato con `fltk-config`; altrimenti `make FLTK_CONFIG=/percorso/fltk-config`
  oppure `make FLTK_DIR=/percorso/fltk`. Il progetto è sviluppato con FLTK 1.4.
- **SQLite 3**: trovato con `pkg-config`; altrimenti `make SQLITE_DIR=/percorso/sqlite`.
- Linux (Debian/Ubuntu): `sudo apt install g++ make pkg-config libsqlite3-dev` più FLTK
  (pacchetto di sviluppo FLTK della distribuzione, oppure FLTK 1.4 compilato dai sorgenti).
- MSYS2 (terminale UCRT64): `pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-fltk mingw-w64-ucrt-x86_64-sqlite3 mingw-w64-ucrt-x86_64-pkgconf make`

Variabili utili: `CXX`, `EXTRA_CXXFLAGS`, `EXTRA_LDLIBS`, `DATABASE` (database da copiare con `copy-db`).

## Database

Il programma usa `database.sqlite` nella **stessa cartella dell'eseguibile**; se manca ne crea uno nuovo
vuoto e al primo avvio chiede di creare l'account addestratore. Per usare i dati esistenti eseguire
`copy-db` (non sovrascrive un database già presente). Lo schema viene aggiornato automaticamente
(PRAGMA user_version).

## Interfaccia grafica (fluid)

L'interfaccia è definita in `UiTroubleshootingEngine.fl`. Dopo averla modificata con fluid,
rigenerare il codice con `cmake --build --preset vs2022-debug --target fluid`, `make -f Makefile.gnu fluid`
oppure direttamente `fluid -c UiTroubleshootingEngine.fl`.

## Impostazioni, archivio credenziali esterno e client/server

Le impostazioni stanno in `TroubleshootingEngine.ini`, accanto all'eseguibile, e si modificano dal pulsante
**Impostazioni** nella barra in alto (visibile solo agli addestratori). Le password e la chiave di rete sono
salvate protette con DPAPI di Windows (legate all'utente Windows: se il programma gira con un altro utente vanno
reinserite).

- **Archivio credenziali**: database locale (predefinito), file SQLite esterno (anche su percorso di rete) oppure
  database ODBC (SQL Server, MySQL/MariaDB, PostgreSQL, Access...). Le tabelle `<prefisso>users` e
  `<prefisso>access_log` vengono create automaticamente. Su Windows ODBC e' sempre disponibile (`odbc32`); su Linux
  serve `unixodbc-dev` (CMake e Makefile lo rilevano da soli).
- **Modalita' di rete**: `Solo locale`, `Server` (condivide `database.sqlite` sulla porta TCP indicata, predefinita
  8765) o `Client` (lavora su `replica.sqlite`, copia locale sincronizzata, e funziona anche senza rete).
  La modalita' di rete si applica al riavvio.

Librerie di sistema aggiuntive su Windows: `ws2_32`, `odbc32`, `crypt32`, `bcrypt` (collegate con `#pragma comment`
con MSVC, elencate in CMake e nel Makefile per MinGW).

I vecchi file `ServerHttp.*`, `ClientHttp.cpp` e `WinTrib*Server.*` restano fuori dalla build: la nuova
sincronizzazione e' in `Net.h` e `Sync.h`.
