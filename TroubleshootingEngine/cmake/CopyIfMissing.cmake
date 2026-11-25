# Copia SRC in DST solo se DST non esiste (usato dal target copy-db).
# Uso: cmake -DSRC=origine -DDST=destinazione -P CopyIfMissing.cmake
if(EXISTS "${DST}")
    message(STATUS "${DST} esiste gia': non sovrascritto")
elseif(EXISTS "${SRC}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy "${SRC}" "${DST}" RESULT_VARIABLE _res)
    if(NOT _res EQUAL 0)
        message(FATAL_ERROR "Copia non riuscita (${_res})")
    endif()
    message(STATUS "Copiato ${SRC} in ${DST}")
else()
    message(STATUS "Database ${SRC} non trovato: al primo avvio ne verra' creato uno nuovo")
endif()
