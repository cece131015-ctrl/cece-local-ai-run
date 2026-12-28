# 🦀 Cece en Rust (rust/, ver docs/RUST.md): una biblioteca estática que se enlaza con el programa.  Deja el objetivo cece_rs_lib.
# Si no hay cargo (o -DCECE_RUST=OFF, o no puede bajar sus dos dependencias), el programa se compila igual sin lo que solo
# está en Rust (los plugins de GitHub), y los turnos del motor propio van como antes.
option(CECE_RUST "lo que ya está en Rust (si hay cargo)" ON)
find_program(CECE_CARGO cargo HINTS "$ENV{CARGO_HOME}/bin" "$ENV{HOME}/.cargo/bin" "$ENV{USERPROFILE}/.cargo/bin")
if(NOT CECE_RUST OR NOT CECE_CARGO)
  message(STATUS "cece: sin Rust (cargo): no van los plugins de GitHub")
  return()
endif()
set(_rs ${CMAKE_CURRENT_SOURCE_DIR}/rust)
set(_rs_dir ${CMAKE_CURRENT_BINARY_DIR}/rust)
set(_rs_args build --release --locked --quiet --manifest-path ${_rs}/Cargo.toml --target-dir ${_rs_dir})
set(_rs_sub release)
if(MSVC)  # con MSVC, la biblioteca tiene que ser de MSVC aunque rustup tenga otra por defecto
  if(CMAKE_GENERATOR_PLATFORM MATCHES "ARM64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
    set(_rs_triple aarch64-pc-windows-msvc)
  else()
    set(_rs_triple x86_64-pc-windows-msvc)
  endif()
  list(APPEND _rs_args --target ${_rs_triple})
  set(_rs_sub ${_rs_triple}/release)
endif()
set(_rs_lib ${_rs_dir}/${_rs_sub}/${CMAKE_STATIC_LIBRARY_PREFIX}cece_rs${CMAKE_STATIC_LIBRARY_SUFFIX})
# Se prueba ya al configurar, para saber si se cuenta con ella.
execute_process(COMMAND ${CECE_CARGO} ${_rs_args} RESULT_VARIABLE _rs_rc OUTPUT_QUIET ERROR_VARIABLE _rs_err)
if(NOT _rs_rc EQUAL 0 OR NOT EXISTS ${_rs_lib})
  message(WARNING "cece: Rust no pudo compilar rust/ (se sigue sin los plugins de GitHub): ${_rs_err}")
  return()
endif()
file(GLOB _rs_fuentes CONFIGURE_DEPENDS ${_rs}/src/*.rs ${CMAKE_CURRENT_SOURCE_DIR}/nucleo/rust/turnos/src/*.rs)
add_custom_command(OUTPUT ${_rs_lib}.hecho
  COMMAND ${CMAKE_COMMAND} -E env --unset=MAKEFLAGS --unset=MFLAGS ${CECE_CARGO} ${_rs_args}
  COMMAND ${CMAKE_COMMAND} -E touch ${_rs_lib}.hecho
  BYPRODUCTS ${_rs_lib}
  DEPENDS ${_rs}/Cargo.toml ${_rs}/Cargo.lock ${_rs_fuentes}
  COMMENT "Rust: cece_rs"
  VERBATIM)
add_custom_target(cece-rs DEPENDS ${_rs_lib}.hecho)
add_library(cece_rs_lib STATIC IMPORTED GLOBAL)
set_target_properties(cece_rs_lib PROPERTIES IMPORTED_LOCATION ${_rs_lib})
add_dependencies(cece_rs_lib cece-rs)
# Lo que pide la biblioteca estándar de Rust a cada sistema.  Cambia con su versión (la 1.100 empezó a pedir synchronization en
# Windows): se ponen las conocidas y, además, las que diga el propio Rust.
if(WIN32)
  set(_rs_sistema kernel32 ntdll userenv ws2_32 dbghelp synchronization bcrypt advapi32)
  set(_rs_pregunta ${_rs_args})
  list(REMOVE_AT _rs_pregunta 0)  # (build)
  execute_process(COMMAND ${CECE_CARGO} rustc --lib ${_rs_pregunta} -- --print native-static-libs OUTPUT_QUIET ERROR_VARIABLE _rs_dice)
  if(_rs_dice MATCHES "native-static-libs: ([^\r\n]+)")
    message(STATUS "cece: Rust pide ${CMAKE_MATCH_1}")
    separate_arguments(_rs_pide UNIX_COMMAND "${CMAKE_MATCH_1}")
    foreach(_l ${_rs_pide})
      if(_l MATCHES "^([a-z0-9_]+)\\.lib$")
        list(APPEND _rs_sistema ${CMAKE_MATCH_1})
      endif()
    endforeach()
    list(REMOVE_DUPLICATES _rs_sistema)
  endif()
  set_property(TARGET cece_rs_lib PROPERTY INTERFACE_LINK_LIBRARIES ${_rs_sistema})
elseif(NOT APPLE)
  set_property(TARGET cece_rs_lib PROPERTY INTERFACE_LINK_LIBRARIES ${CMAKE_DL_LIBS} m)
endif()
message(STATUS "cece: con Rust (${CECE_CARGO})")
