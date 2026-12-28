# nucleo: el motor de IA propio de cece-local-ai-run (sin depender de llama.cpp).
#
# Partes copiadas (MIT/Apache, ver AVISOS.md): kernels de cuantización de ggml (también los "repack" de 8x4 y
# tinyBLAS de llamafile), Unicode y Jinja de llama.cpp, el reparto del prompt, la caché de expertos,
# cabeceras de Vulkan (Khronos) y nlohmann/json.  Todo con nombres propios para poder convivir con la ggml de
# llama.cpp en el mismo programa.
cmake_minimum_required(VERSION 3.18)
project(cece_nucleo LANGUAGES C CXX)

set(N ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(Q ${N}/quant/ggml)

add_library(cece-nucleo STATIC
  ${N}/quant/tipos.cpp
  ${N}/quant/decuant_ggml.c
  ${Q}/ggml_puente.c
  ${Q}/quants.c
  ${N}/core/gguf.cpp
  ${N}/kernels/cpu/ops.cpp
  ${N}/kernels/cpu/vecdot.cpp
  ${N}/kernels/vulkan/cocinero.cpp
  ${N}/modelos/modelo.cpp
  ${N}/cocina/cocina.cpp
  ${N}/cocina/turnos.cpp
  ${N}/tokenizador/tokenizador.cpp
  ${N}/tokenizador/unicode.cpp
  ${N}/tokenizador/unicode-data.cpp
  ${N}/charla/charla.cpp
  ${N}/charla/json.cpp
  ${N}/charla/jinja/caps.cpp
  ${N}/charla/jinja/lexer.cpp
  ${N}/charla/jinja/parser.cpp
  ${N}/charla/jinja/runtime.cpp
  ${N}/charla/jinja/string.cpp
  ${N}/charla/jinja/value.cpp
  ${N}/charla/jinja/unicode_comun.cpp)

target_compile_features(cece-nucleo PUBLIC cxx_std_17)
set_target_properties(cece-nucleo PROPERTIES C_STANDARD 11 POSITION_INDEPENDENT_CODE ON)
target_include_directories(cece-nucleo PRIVATE ${N}/charla ${CMAKE_CURRENT_SOURCE_DIR}/terceros)

# Los archivos C copiados de ggml: cabeceras propias y nombres cambiados (renombre_cece.h).
set(_c_ggml ${N}/quant/decuant_ggml.c ${Q}/ggml_puente.c ${Q}/quants.c)
if(MSVC)
  set(_forzar "/FI${Q}/renombre_cece.h")
else()
  set(_forzar "--include=${Q}/renombre_cece.h")
endif()
set_source_files_properties(${_c_ggml} PROPERTIES INCLUDE_DIRECTORIES ${Q} COMPILE_OPTIONS "${_forzar}")
set_source_files_properties(${Q}/quants.c PROPERTIES COMPILE_DEFINITIONS GGML_CPU_GENERIC)

# Copia AVX2 de los kernels (se elige al arrancar si el procesador la tiene).
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i[3-6]86|x86)$")
  target_sources(cece-nucleo PRIVATE ${Q}/arch/x86/quants.c)
  if(MSVC)
    set(_avx2_cxx /arch:AVX2)
    set(_avx2_def CECE_COPIA_AVX2 __FMA__ __F16C__)  # MSVC no los define con /arch:AVX2 (ggml hace lo mismo)
  else()
    set(_avx2_cxx -mavx2 -mfma -mf16c)
    set(_avx2_def CECE_COPIA_AVX2)
  endif()
  set_source_files_properties(${Q}/arch/x86/quants.c PROPERTIES INCLUDE_DIRECTORIES ${Q}
                              COMPILE_DEFINITIONS "${_avx2_def}" COMPILE_OPTIONS "${_avx2_cxx};${_forzar}")
  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    # Leer el prompt rápido: núcleos de 8 filas x 4 tokens (repack de ggml), tinyBLAS (llamafile) y las
    # operaciones en float con AVX2 (atención, softmax, Q8_K).  Solo x86-64.
    set(_avx2_cpp ${Q}/repack_x86.cpp ${Q}/llamafile/sgemm_cece.cpp ${N}/kernels/cpu/simd_avx2.cpp
        ${N}/kernels/cpu/filas_avx2.cpp)
    target_sources(cece-nucleo PRIVATE ${_avx2_cpp})
    set_source_files_properties(${_avx2_cpp} PROPERTIES INCLUDE_DIRECTORIES "${Q};${Q}/llamafile"
                                COMPILE_DEFINITIONS "${_avx2_def}" COMPILE_OPTIONS "${_avx2_cxx}")

    # Copia AVX-512 (F, BW, DQ, VL + VNNI) de los mismos núcleos: se elige al arrancar si la CPU la tiene (Intel desde
    # Cascade Lake, AMD Zen 4).  Leer el prompt va ~30 % más rápido (el gemm de Q4_K/Q4_0 hace 16 columnas a la vez).
    # CECE_SIN_AVX512=1 al ejecutar la apaga; -DCECE_NUCLEO_AVX512=OFF no la compila.
    option(CECE_NUCLEO_AVX512 "compilar la copia AVX-512 de los núcleos" ON)
    if(MSVC)
      set(_avx512_cxx /arch:AVX512)
      # MSVC no define estos con /arch:AVX512 (ggml hace lo mismo con GGML_AVX512_VNNI)
      set(_avx512_def CECE_COPIA_AVX512 __FMA__ __F16C__ __AVX512VNNI__)
      set(_avx512_vale TRUE)
    else()
      set(_avx512_cxx -mavx512f -mavx512bw -mavx512dq -mavx512vl -mavx512vnni -mavx2 -mfma -mf16c)
      set(_avx512_def CECE_COPIA_AVX512)
      include(CheckCXXCompilerFlag)
      string(REPLACE ";" " " _avx512_txt "${_avx512_cxx}")
      check_cxx_compiler_flag("${_avx512_txt}" CECE_COMPILA_AVX512)
      set(_avx512_vale ${CECE_COMPILA_AVX512})
    endif()
    if(CECE_NUCLEO_AVX512 AND _avx512_vale)
      set(_avx512_c ${Q}/avx512/quants_x86.c)
      set(_avx512_cpp ${Q}/avx512/repack_x86.cpp ${Q}/avx512/sgemm_cece.cpp ${N}/kernels/cpu/simd_avx512.cpp
                      ${N}/kernels/cpu/filas_avx512.cpp)
      target_sources(cece-nucleo PRIVATE ${_avx512_c} ${_avx512_cpp})
      set_source_files_properties(${_avx512_c} PROPERTIES INCLUDE_DIRECTORIES ${Q}
                                  COMPILE_DEFINITIONS "${_avx512_def}" COMPILE_OPTIONS "${_avx512_cxx};${_forzar}")
      set_source_files_properties(${_avx512_cpp} PROPERTIES INCLUDE_DIRECTORIES "${Q};${Q}/llamafile;${N}/kernels/cpu"
                                  COMPILE_DEFINITIONS "${_avx512_def}" COMPILE_OPTIONS "${_avx512_cxx}")
    else()
      target_compile_definitions(cece-nucleo PRIVATE CECE_SIN_AVX512)
    endif()
  else()
    target_compile_definitions(cece-nucleo PRIVATE CECE_SIN_AVX2 CECE_SIN_AVX512)
  endif()
else()
  target_compile_definitions(cece-nucleo PRIVATE CECE_SIN_AVX2 CECE_SIN_AVX512)
endif()

if(MSVC)
  target_compile_options(cece-nucleo PRIVATE /utf-8 /bigobj /EHsc)
  target_compile_definitions(cece-nucleo PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

find_package(Threads REQUIRED)
target_link_libraries(cece-nucleo PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

# 🔁 Turnos de la gráfica y la RAM en Rust (nucleo/rust/turnos, sin dependencias ni std).  Si no hay cargo (o
# -DCECE_RUST=OFF), se usa la versión de C++, que hace exactamente lo mismo (cocina/turnos.cpp).
option(CECE_RUST "turnos de la gráfica y la RAM en Rust (si hay cargo)" ON)
find_program(CECE_CARGO cargo HINTS "$ENV{CARGO_HOME}/bin" "$ENV{HOME}/.cargo/bin" "$ENV{USERPROFILE}/.cargo/bin")
set(_rust_ok FALSE)
if(TARGET cece_rs_lib)  # (con el programa entero, ya van dentro de la biblioteca de Cece en Rust: ver rust/)
  target_link_libraries(cece-nucleo PUBLIC cece_rs_lib)
  target_compile_definitions(cece-nucleo PRIVATE CECE_CON_RUST=1)
  message(STATUS "cece: turnos en Rust (en cece_rs)")
elseif(CECE_RUST AND CECE_CARGO)
  set(_rust_dir ${CMAKE_CURRENT_BINARY_DIR}/rust)
  set(_rust_src ${CMAKE_CURRENT_SOURCE_DIR}/rust/turnos)
  set(_rust_args build --release --quiet --manifest-path ${_rust_src}/Cargo.toml --target-dir ${_rust_dir})
  set(_rust_sub release)
  if(MSVC)  # con MSVC, la biblioteca tiene que ser de MSVC aunque rustup tenga otra por defecto
    if(CMAKE_GENERATOR_PLATFORM MATCHES "ARM64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
      set(_rust_triple aarch64-pc-windows-msvc)
    else()
      set(_rust_triple x86_64-pc-windows-msvc)
    endif()
    list(APPEND _rust_args --target ${_rust_triple})
    set(_rust_sub ${_rust_triple}/release)
  endif()
  set(_rust_lib ${_rust_dir}/${_rust_sub}/${CMAKE_STATIC_LIBRARY_PREFIX}cece_turnos${CMAKE_STATIC_LIBRARY_SUFFIX})
  # Se prueba ya al configurar: si cargo no puede (falta el objetivo, sin internet no hace falta: no hay dependencias),
  # se sigue con la versión de C++ en vez de fallar la compilación.
  execute_process(COMMAND ${CECE_CARGO} ${_rust_args} RESULT_VARIABLE _rust_rc OUTPUT_QUIET ERROR_VARIABLE _rust_err)
  if(_rust_rc EQUAL 0 AND EXISTS ${_rust_lib})
    set(_rust_ok TRUE)
  else()
    message(STATUS "cece: Rust no pudo compilar los turnos (${_rust_err}); van en C++")
  endif()
endif()
if(TARGET cece_rs_lib)
elseif(_rust_ok)
  add_custom_command(OUTPUT ${_rust_lib}
    COMMAND ${CECE_CARGO} ${_rust_args}
    DEPENDS ${_rust_src}/Cargo.toml ${_rust_src}/src/lib.rs ${_rust_src}/src/turnos.rs
    COMMENT "Rust: turnos de la gráfica y la RAM"
    VERBATIM)
  add_custom_target(cece-turnos-rust DEPENDS ${_rust_lib})
  add_library(cece_turnos_rust STATIC IMPORTED GLOBAL)
  set_target_properties(cece_turnos_rust PROPERTIES IMPORTED_LOCATION ${_rust_lib})
  add_dependencies(cece-nucleo cece-turnos-rust)
  target_link_libraries(cece-nucleo PUBLIC cece_turnos_rust)
  target_compile_definitions(cece-nucleo PRIVATE CECE_CON_RUST=1)
  message(STATUS "cece: turnos en Rust (${CECE_CARGO})")
else()
  message(STATUS "cece: turnos en C++")
endif()

# Herramientas de prueba (opcionales)
option(CECE_NUCLEO_HERRAMIENTAS "compilar las herramientas de prueba del núcleo" OFF)
if(CECE_NUCLEO_HERRAMIENTAS)
  foreach(h nucleo-prueba gguf-ver tok-prueba charla-prueba gpu-prueba)
    add_executable(${h} ${CMAKE_CURRENT_SOURCE_DIR}/herramientas/${h}.cpp)
    target_include_directories(${h} PRIVATE ${N}/charla ${CMAKE_CURRENT_SOURCE_DIR}/terceros)
    target_link_libraries(${h} PRIVATE cece-nucleo)
  endforeach()
endif()
