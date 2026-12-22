# incrustar.cmake - mete dentro del programa los archivos de una carpeta (plugins de serie y plantillas de plugins).
#   cece_incrustar(<carpeta> <variable C++> <cabecera de salida>)
# Cada archivo queda como un arreglo de bytes (sin problemas de comillas ni del límite de longitud de cadenas de MSVC) y
# una tabla {ruta relativa, datos, tamaño} terminada en {nullptr, nullptr, 0}.  Cambiar un archivo vuelve a generar la
# cabecera (la carpeta queda como dependencia de la configuración).
function(cece_incrustar carpeta nombre salida)
  file(GLOB_RECURSE _archivos CONFIGURE_DEPENDS LIST_DIRECTORIES false RELATIVE "${carpeta}" "${carpeta}/*")
  list(FILTER _archivos EXCLUDE REGEX "(^|/)(__pycache__|\\.git|node_modules|target)(/|$)|\\.(pyc|o|obj|exe)$|(^|/)\\.DS_Store$")
  list(SORT _archivos)
  set(_cpp "// Generado por cmake/incrustar.cmake a partir de ${carpeta}: no lo edites a mano.\n#pragma once\n#include <cstddef>\n\nnamespace cece {\n")
  set(_tabla "")
  set(_i 0)
  foreach(_rel IN LISTS _archivos)
    # (si cambia el contenido de un archivo, se vuelve a configurar y el programa lleva el nuevo: panel siempre al día)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${carpeta}/${_rel}")
    file(READ "${carpeta}/${_rel}" _hex HEX)
    string(LENGTH "${_hex}" _n)
    math(EXPR _bytes "${_n} / 2")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _hex "${_hex}")
    string(APPEND _cpp "static const unsigned char ${nombre}_${_i}[] = {${_hex}0x00};\n")
    string(APPEND _tabla "    {\"${_rel}\", ${nombre}_${_i}, ${_bytes}},\n")
    math(EXPR _i "${_i} + 1")
  endforeach()
  string(APPEND _cpp "\n#ifndef CECE_ARCHIVO_INCRUSTADO\n#define CECE_ARCHIVO_INCRUSTADO\n"
                    "struct ArchivoIncrustado { const char * ruta; const unsigned char * datos; std::size_t bytes; };\n#endif\n")
  string(APPEND _cpp "\nstatic const ArchivoIncrustado ${nombre}[] = {\n${_tabla}    {nullptr, nullptr, 0}};\n\n}  // namespace cece\n")
  # Solo se reescribe si cambia (así no se recompila el programa en cada configuración).
  file(WRITE "${salida}.tmp" "${_cpp}")
  configure_file("${salida}.tmp" "${salida}" COPYONLY)
endfunction()
