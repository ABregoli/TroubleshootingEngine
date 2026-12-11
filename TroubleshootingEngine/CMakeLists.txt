# =============================================================================
#  CMakeLists.txt - TroubleshootingEngine
#
#  Windows / Visual Studio 2022 (con i preset di CMakePresets.json):
#    cmake --preset vs2022
#    cmake --build --preset vs2022-debug        -> build/vs2022/bin/Debug/TroubleshootingEngine.exe
#    cmake --build --preset vs2022-release      -> build/vs2022/bin/Release/TroubleshootingEngine.exe
#  oppure in Visual Studio: File > Apri > Cartella... sulla cartella di questo file.
#
#  Linux (o MSYS2/MinGW):
#    cmake --preset linux-debug   &&  cmake --build --preset linux-debug
#    cmake --preset linux-release &&  cmake --build --preset linux-release
#
#  Target aggiuntivi:  copy-db (copia il database esistente accanto all'eseguibile),
#                      fluid   (rigenera UiTroubleshootingEngine.cpp/.h dal file .fl)
#  Percorsi:           -DFLTK_ROOT=...  -DSQLITE_ROOT=...  -DDATABASE_SOURCE=...
# =============================================================================

cmake_minimum_required(VERSION 3.16)

project(TroubleshootingEngine VERSION 1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Configurazione: Debug o Release" FORCE)
endif()

# ----------------------------------------------------------------- percorsi
# Con Visual Studio i valori predefiniti sono quelli del .vcxproj (C:\AB_Project\ABLib).
if(MSVC)
    set(_default_fltk_root   "C:/AB_Project/ABLib/fltk-1.4.2_VS2022_X64/fltk-1.4.2_VS2022_X64")
    set(_default_sqlite_root "C:/AB_Project/ABLib/sqlite-master/sqlite-master")
else()
    set(_default_fltk_root   "")
    set(_default_sqlite_root "")
endif()

set(FLTK_ROOT   "${_default_fltk_root}"   CACHE PATH "Cartella FLTK con FL/ e lib/ (vuota = ricerca automatica)")
set(SQLITE_ROOT "${_default_sqlite_root}" CACHE PATH "Cartella SQLite con include/ e lib/ (vuota = ricerca automatica)")
set(DATABASE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../x64/Debug/database.sqlite"
    CACHE FILEPATH "Database copiato accanto all'eseguibile dal target copy-db")

# ----------------------------------------------------------------- FLTK
add_library(fltk_deps INTERFACE)
set(_fluid_hints "")

if(FLTK_ROOT AND EXISTS "${FLTK_ROOT}")
    # cartella di FLTK compilato (come in ABLib): librerie Release in lib/Release, Debug in lib/Debug (suffisso d)
    message(STATUS "FLTK: uso ${FLTK_ROOT}")
    foreach(_dir "${FLTK_ROOT}" "${FLTK_ROOT}/include")
        if(EXISTS "${_dir}/FL")
            target_include_directories(fltk_deps INTERFACE "${_dir}")
        endif()
    endforeach()

    set(_missing_release "")
    # ordine di collegamento: fltk_images usa png/jpeg/z, la libreria fltk per ultima
    foreach(_lib fltk_images fltk_png fltk_jpeg fltk_z fltk)
        find_library(FLTK_${_lib}_RELEASE NAMES ${_lib}
                     PATHS "${FLTK_ROOT}/lib/Release" "${FLTK_ROOT}/lib" NO_DEFAULT_PATH)
        find_library(FLTK_${_lib}_DEBUG NAMES ${_lib}d ${_lib}
                     PATHS "${FLTK_ROOT}/lib/Debug" "${FLTK_ROOT}/lib" NO_DEFAULT_PATH)

        if(FLTK_${_lib}_RELEASE AND FLTK_${_lib}_DEBUG)
            target_link_libraries(fltk_deps INTERFACE optimized "${FLTK_${_lib}_RELEASE}" debug "${FLTK_${_lib}_DEBUG}")
        elseif(FLTK_${_lib}_DEBUG)
            target_link_libraries(fltk_deps INTERFACE "${FLTK_${_lib}_DEBUG}")
            list(APPEND _missing_release ${_lib})
        elseif(FLTK_${_lib}_RELEASE)
            target_link_libraries(fltk_deps INTERFACE "${FLTK_${_lib}_RELEASE}")
        elseif(_lib STREQUAL "fltk")
            message(FATAL_ERROR "Libreria FLTK non trovata in ${FLTK_ROOT}/lib. Impostare -DFLTK_ROOT=...")
        endif()
    endforeach()

    if(_missing_release AND MSVC)
        message(WARNING "FLTK: in ${FLTK_ROOT}/lib/Release mancano le librerie Release (${_missing_release}). "
                        "La configurazione Debug funziona; per Release compilare FLTK in Release.")
    endif()
    set(_fluid_hints "${FLTK_ROOT}/bin" "${FLTK_ROOT}/bin/Debug" "${FLTK_ROOT}/bin/Release")
else()
    # FLTK installato: prima il pacchetto CMake di FLTK, poi il modulo FindFLTK di CMake
    find_package(FLTK CONFIG QUIET)
    if(TARGET fltk::fltk)
        message(STATUS "FLTK: pacchetto CMake ${FLTK_VERSION}")
        if(TARGET fltk::images)
            target_link_libraries(fltk_deps INTERFACE fltk::images)
        endif()
        target_link_libraries(fltk_deps INTERFACE fltk::fltk)
    elseif(TARGET fltk)
        message(STATUS "FLTK: pacchetto CMake (1.3)")
        target_link_libraries(fltk_deps INTERFACE fltk_images fltk)
    else()
        set(FLTK_SKIP_FLUID TRUE)       # fluid non serve per compilare (solo per il target "fluid")
        set(FLTK_SKIP_FORMS TRUE)
        find_package(FLTK)
        if(NOT FLTK_FOUND)
            message(FATAL_ERROR "FLTK non trovato. Installare FLTK (pacchetto di sviluppo) oppure indicare "
                                "la cartella con -DFLTK_ROOT=/percorso/fltk")
        endif()
        message(STATUS "FLTK: ${FLTK_LIBRARIES}")
        target_include_directories(fltk_deps INTERFACE ${FLTK_INCLUDE_DIR})
        target_link_libraries(fltk_deps INTERFACE ${FLTK_LIBRARIES})
    endif()
endif()

# ----------------------------------------------------------------- SQLite
if(SQLITE_ROOT AND EXISTS "${SQLITE_ROOT}")
    message(STATUS "SQLite: uso ${SQLITE_ROOT}")
    find_path(SQLite3_INCLUDE_DIR sqlite3.h PATHS "${SQLITE_ROOT}/include" "${SQLITE_ROOT}" NO_DEFAULT_PATH)
    find_library(SQLite3_LIBRARY NAMES sqlite3 PATHS "${SQLITE_ROOT}/lib" "${SQLITE_ROOT}" NO_DEFAULT_PATH)
endif()
find_package(SQLite3 REQUIRED)

# ----------------------------------------------------------------- eseguibile
set(APP_SOURCES
    Main.cpp
    UiTroubleshootingEngine.cpp
)
set(APP_HEADERS
    Ui.c                        # incluso in fondo a Main.cpp: non va compilato da solo
    UiSettings.c                # idem (menu Impostazioni, stato della rete)
    Settings.h
    Credentials.h
    Crypto.h
    Net.h
    Sync.h
    SqlObj.h
    UiTable.h
    Auth.h
    DecisionTree.h
    DecisionTreeLayout.h
    UiTroubleshootingEngine.h
    UiTroubleshootingEngine.fl
)
set_source_files_properties(Ui.c UiSettings.c UiTroubleshootingEngine.fl PROPERTIES HEADER_FILE_ONLY ON)

add_executable(TroubleshootingEngine ${APP_SOURCES} ${APP_HEADERS})

target_include_directories(TroubleshootingEngine PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(TroubleshootingEngine PRIVATE fltk_deps SQLite::SQLite3)

if(WIN32)
    target_compile_definitions(TroubleshootingEngine PRIVATE WIN32 _CONSOLE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    # odbc32: archivio credenziali ODBC; crypt32: protezione dei segreti (DPAPI); bcrypt: numeri casuali
    target_link_libraries(TroubleshootingEngine PRIVATE
        ws2_32 wsock32 gdiplus comctl32 winmm glu32 opengl32
        user32 gdi32 ole32 oleaut32 uuid comdlg32 shell32 advapi32 winspool
        odbc32 crypt32 bcrypt)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(TroubleshootingEngine PRIVATE Threads::Threads)
    # ODBC su Linux e' facoltativo (unixODBC: pacchetto unixodbc-dev)
    find_package(ODBC QUIET)
    if(ODBC_FOUND)
        message(STATUS "ODBC: ${ODBC_LIBRARIES} (archivio credenziali ODBC disponibile)")
        target_compile_definitions(TroubleshootingEngine PRIVATE TE_HAVE_ODBC=1)
        target_link_libraries(TroubleshootingEngine PRIVATE ODBC::ODBC)
    else()
        message(STATUS "ODBC non trovato: archivio credenziali ODBC non disponibile (installare unixodbc-dev)")
    endif()
endif()

if(MSVC)
    target_compile_options(TroubleshootingEngine PRIVATE /W3 /permissive- /utf-8)
else()
    target_compile_options(TroubleshootingEngine PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-unknown-pragmas)
endif()

# eseguibile in build/<preset>/bin (con Visual Studio: bin/Debug, bin/Release)
set_target_properties(TroubleshootingEngine PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT TroubleshootingEngine)

# sqlite3.dll accanto all'eseguibile (Windows)
if(WIN32)
    foreach(_dll "${CMAKE_CURRENT_SOURCE_DIR}/sqlite3.dll" "${SQLITE_ROOT}/bin/sqlite3.dll" "${SQLITE_ROOT}/sqlite3.dll")
        if(EXISTS "${_dll}")
            add_custom_command(TARGET TroubleshootingEngine POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:TroubleshootingEngine>"
                COMMENT "Copia sqlite3.dll")
            break()
        endif()
    endforeach()
endif()

# ----------------------------------------------------------------- target di servizio
# copy-db: copia il database esistente accanto all'eseguibile, senza sovrascriverne uno gia' presente
add_custom_target(copy-db
    COMMAND ${CMAKE_COMMAND}
            -DSRC=${DATABASE_SOURCE}
            -DDST=$<TARGET_FILE_DIR:TroubleshootingEngine>/database.sqlite
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyIfMissing.cmake"
    DEPENDS TroubleshootingEngine
    COMMENT "Copia del database accanto all'eseguibile")

# fluid: rigenera il codice dell'interfaccia dopo aver modificato il .fl
if(TARGET fltk::fluid)
    set(FLUID_COMMAND $<TARGET_FILE:fltk::fluid>)
else()
    find_program(FLUID_EXECUTABLE NAMES fluid fluid-cmd HINTS ${_fluid_hints})
    set(FLUID_COMMAND ${FLUID_EXECUTABLE})
endif()
# (con FLTK 1.4 installato via CMake il nome "fluid" e' gia' un alias importato: si usa "fluid-ui")
set(_fluid_target fluid)
if(TARGET fluid)
    set(_fluid_target fluid-ui)
endif()
if(FLUID_COMMAND)
    add_custom_target(${_fluid_target}
        COMMAND ${FLUID_COMMAND} -c UiTroubleshootingEngine.fl
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Rigenerazione di UiTroubleshootingEngine.cpp/.h con fluid")
endif()
