# nucleo: el motor de IA propio de cece-local-ai-run (sin depender de llama.cpp ni de Strata).
#
# Partes copiadas (MIT/Apache, ver AVISOS.md): kernels de cuantización de ggml (también los "repack" de 8x4 y
# tinyBLAS de llamafile), Unicode y Jinja de llama.cpp, el reparto del prompt de Basalt, la caché de Strata,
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
    set(_avx2_cpp ${Q}/repack_x86.cpp ${Q}/llamafile/sgemm_cece.cpp ${N}/kernels/cpu/simd_avx2.cpp)
    target_sources(cece-nucleo PRIVATE ${_avx2_cpp})
    set_source_files_properties(${_avx2_cpp} PROPERTIES INCLUDE_DIRECTORIES "${Q};${Q}/llamafile"
                                COMPILE_DEFINITIONS "${_avx2_def}" COMPILE_OPTIONS "${_avx2_cxx}")
  else()
    target_compile_definitions(cece-nucleo PRIVATE CECE_SIN_AVX2)
  endif()
else()
  target_compile_definitions(cece-nucleo PRIVATE CECE_SIN_AVX2)
endif()

if(MSVC)
  target_compile_options(cece-nucleo PRIVATE /utf-8 /bigobj /EHsc)
  target_compile_definitions(cece-nucleo PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

find_package(Threads REQUIRED)
target_link_libraries(cece-nucleo PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

# Herramientas de prueba (opcionales)
option(CECE_NUCLEO_HERRAMIENTAS "compilar las herramientas de prueba del núcleo" OFF)
if(CECE_NUCLEO_HERRAMIENTAS)
  foreach(h nucleo-prueba gguf-ver tok-prueba charla-prueba gpu-prueba)
    add_executable(${h} ${CMAKE_CURRENT_SOURCE_DIR}/herramientas/${h}.cpp)
    target_include_directories(${h} PRIVATE ${N}/charla ${CMAKE_CURRENT_SOURCE_DIR}/terceros)
    target_link_libraries(${h} PRIVATE cece-nucleo)
  endforeach()
endif()
