# lector-ik: la biblioteca cece_ik (ik_llama.cpp lee el prompt; el motor propio escribe).  Ver cece_ik.h.
#
#   cmake -S lector-ik -B build-ik -DCMAKE_BUILD_TYPE=Release && cmake --build build-ik --config Release --target cece_ik
#
# La compila el CMake principal (objetivo cece-ik) y los instaladores; si falla, el programa sigue con llama.cpp.
# ik_llama.cpp va fijado a un commit concreto: el formato de su caché se interpreta en cece_ik.cpp.
cmake_minimum_required(VERSION 3.18)
project(cece_ik C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CECE_IK_COMMIT "b08153acfd660798cb90ec386212e51d27a6a2c9" CACHE STRING "commit de ik_llama.cpp")
set(CECE_IK_DIR "" CACHE PATH "carpeta con ik_llama.cpp ya descargado (opcional)")
option(CECE_IK_NATIVO "núcleos para esta CPU (-march=native); OFF: AVX2, vale en casi cualquier PC" ON)

# Todo dentro de la biblioteca: estático, sin ejemplos ni pruebas, solo la CPU (la gráfica es del motor propio).
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(LLAMA_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(LLAMA_CURL OFF CACHE BOOL "" FORCE)
set(GGML_CUDA OFF CACHE BOOL "" FORCE)
set(GGML_VULKAN OFF CACHE BOOL "" FORCE)
set(GGML_METAL OFF CACHE BOOL "" FORCE)
set(GGML_HIP OFF CACHE BOOL "" FORCE)
set(GGML_SYCL OFF CACHE BOOL "" FORCE)
set(GGML_IQK_FA_ALL_QUANTS OFF CACHE BOOL "" FORCE)  # la caché va en F16: no hacen falta las demás (compila mucho menos)
if(CECE_IK_NATIVO)
  set(GGML_NATIVE ON CACHE BOOL "" FORCE)
else()
  set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86|AMD64|amd64")
    set(GGML_AVX2 ON CACHE BOOL "" FORCE)
    set(GGML_FMA ON CACHE BOOL "" FORCE)
    set(GGML_F16C ON CACHE BOOL "" FORCE)
  endif()
endif()
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

if(CECE_IK_DIR)
  set(_ik ${CECE_IK_DIR})
else()
  # Solo ese commit (sin la historia): git comprueba que es exactamente ese código.
  set(_ik ${CMAKE_BINARY_DIR}/ik_llama.cpp)
  find_package(Git REQUIRED)
  set(_hecho "")
  if(EXISTS ${_ik}/.git)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse HEAD WORKING_DIRECTORY ${_ik} OUTPUT_VARIABLE _hecho
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  endif()
  if(NOT _hecho STREQUAL CECE_IK_COMMIT)
    file(REMOVE_RECURSE ${_ik})
    file(MAKE_DIRECTORY ${_ik})
    foreach(_orden "init;-q" "remote;add;origin;https://github.com/ikawrakow/ik_llama.cpp.git"
                   "fetch;-q;--depth;1;origin;${CECE_IK_COMMIT}" "-c;advice.detachedHead=false;checkout;-q;FETCH_HEAD")
      execute_process(COMMAND ${GIT_EXECUTABLE} ${_orden} WORKING_DIRECTORY ${_ik} RESULT_VARIABLE _rc)
      if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "no se pudo bajar ik_llama.cpp (${_orden})")
      endif()
    endforeach()
  endif()
endif()
# 🍎 Apple Silicon (M1 y siguientes) tiene dotprod y fp16, pero el clang de Apple no lo anuncia si no se le dice: sin
# esto ik_llama.cpp no activa sus núcleos ARM y no compila.  (En Linux ARM lo dice -mcpu=native; si la CPU no tiene
# dotprod, como la Raspberry Pi 4, no compila y el programa lee con llama.cpp.)
if(APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
  add_compile_options(-march=armv8.4-a+fp16+dotprod)
endif()
# 💪 Windows on ARM with clang-cl: the same ARM features, said the clang way (every Windows-on-ARM CPU has them).
if(WIN32 AND CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
  add_compile_options(/clang:-march=armv8.2-a+fp16+dotprod)
endif()
add_subdirectory(${_ik} ik EXCLUDE_FROM_ALL)

# La biblioteca va junto al programa (CECE_IK_SALIDA: su carpeta bin).
set(CECE_IK_SALIDA ${CMAKE_BINARY_DIR}/bin CACHE PATH "dónde dejar la biblioteca")
add_library(cece_ik SHARED cece_ik.cpp)
set_target_properties(cece_ik PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CECE_IK_SALIDA} LIBRARY_OUTPUT_DIRECTORY ${CECE_IK_SALIDA})
foreach(_c RELEASE DEBUG RELWITHDEBINFO MINSIZEREL)
  set_target_properties(cece_ik PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${_c} ${CECE_IK_SALIDA} LIBRARY_OUTPUT_DIRECTORY_${_c} ${CECE_IK_SALIDA})
endforeach()
target_link_libraries(cece_ik PRIVATE llama ggml)
target_compile_definitions(cece_ik PRIVATE CECE_IK_COMMIT="${CECE_IK_COMMIT}")
if(MSVC)
  target_compile_options(cece_ik PRIVATE /utf-8 /EHsc)
elseif(APPLE)
  target_link_options(cece_ik PRIVATE -Wl,-dead_strip)
else()
  # Lo de ik_llama.cpp (ggml_*, llama_*) se queda dentro y no choca con el llama.cpp del programa.
  target_link_options(cece_ik PRIVATE -Wl,--exclude-libs,ALL -Wl,-Bsymbolic -Wl,--no-undefined)
endif()

# Lo que necesita de la CPU (para no abrirla en otra que no lo tenga): las macros que pone el compilador con estas opciones.
if(NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86|AMD64|amd64")
  set(_marcas "")
  if(CECE_IK_NATIVO)
    set(_arch -march=native)
  else()
    set(_arch -mavx2 -mfma -mf16c)
  endif()
  execute_process(COMMAND ${CMAKE_CXX_COMPILER} ${_arch} -dM -E -x c++ -
                  INPUT_FILE /dev/null OUTPUT_VARIABLE _macros ERROR_QUIET)
  foreach(m AVX2 FMA F16C AVX512F AVX512BW AVX512DQ AVX512VL AVX512VNNI AVX512BF16 AVXVNNI)
    if(_macros MATCHES "#define __${m}__ 1")
      string(APPEND _marcas "${m}\n")
    endif()
  endforeach()
  file(WRITE ${CECE_IK_SALIDA}/cece_ik.cpu "${_marcas}")
else()
  file(WRITE ${CECE_IK_SALIDA}/cece_ik.cpu "")
endif()
