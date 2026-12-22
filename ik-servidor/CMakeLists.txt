# ik-servidor: ik_llama.cpp entero (su llama-server) como motor de los modelos que el motor propio aún no sabe ejecutar.
# Es un programa aparte (cece-ik-servidor) con su propio ggml estático: no choca con el llama.cpp del programa.
# El programa lo arranca en 127.0.0.1 con un puerto libre y le habla con la API de OpenAI; si no está, sigue llama.cpp.
# Mismo commit que lector-ik (el lector del prompt).  Con CUDA si el programa se compila con CUDA.
cmake_minimum_required(VERSION 3.18)
project(cece_ik_servidor C CXX)

set(CECE_IK_COMMIT "b08153acfd660798cb90ec386212e51d27a6a2c9" CACHE STRING "commit de ik_llama.cpp")
set(CECE_IK_DIR "" CACHE PATH "carpeta con ik_llama.cpp ya descargado (opcional)")
option(CECE_IK_NATIVO "núcleos para esta CPU (-march=native); OFF: AVX2" ON)
option(CECE_IK_CUDA "con la gráfica NVIDIA (CUDA)" OFF)
set(CECE_IK_SALIDA ${CMAKE_BINARY_DIR}/bin CACHE PATH "dónde dejar el programa")

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES ON CACHE BOOL "" FORCE)  # (solo se compila lo que pide llama-server: EXCLUDE_FROM_ALL)
set(LLAMA_BUILD_SERVER ON CACHE BOOL "" FORCE)
set(LLAMA_SERVER_SSL OFF CACHE BOOL "" FORCE)
set(LLAMA_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(LLAMA_CURL OFF CACHE BOOL "" FORCE)
set(GGML_CUDA ${CECE_IK_CUDA} CACHE BOOL "" FORCE)
set(GGML_VULKAN OFF CACHE BOOL "" FORCE)
set(GGML_HIP OFF CACHE BOOL "" FORCE)
set(GGML_SYCL OFF CACHE BOOL "" FORCE)
set(GGML_IQK_FA_ALL_QUANTS OFF CACHE BOOL "" FORCE)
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

if(CECE_IK_DIR AND EXISTS ${CECE_IK_DIR}/CMakeLists.txt)
  set(_ik ${CECE_IK_DIR})
else()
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
if(APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
  add_compile_options(-march=armv8.4-a+fp16+dotprod)
endif()
# 💪 Windows on ARM with clang-cl: the same ARM features, said the clang way (every Windows-on-ARM CPU has them).
if(WIN32 AND CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
  add_compile_options(/clang:-march=armv8.2-a+fp16+dotprod)
  # (with _MSC_VER its fp16 type is a 16-bit integer, then read as __fp16: the same bits; new clang calls that an error)
  add_compile_options(/clang:-Wno-error=incompatible-pointer-types)
endif()
# (su servidor incluye «src/llama-impl.h» desde la raíz de ik_llama.cpp: aquí la raíz es otra)
include_directories(${_ik})
add_subdirectory(${_ik} ik EXCLUDE_FROM_ALL)

# llama-server → cece-ik-servidor, junto al programa.
add_custom_target(cece-ik-servidor ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CECE_IK_SALIDA}
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:llama-server> ${CECE_IK_SALIDA}/cece-ik-servidor${CMAKE_EXECUTABLE_SUFFIX}
  COMMENT "cece-ik-servidor (ik_llama.cpp ${CECE_IK_COMMIT})")
add_dependencies(cece-ik-servidor llama-server)
# Marca junto al programa: con CUDA, el programa le pasa -ngl y --fit (sin ella, va solo con la CPU).
if(CECE_IK_CUDA)
  add_custom_command(TARGET cece-ik-servidor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E echo "cuda" > ${CECE_IK_SALIDA}/cece-ik-servidor.gpu)
else()
  add_custom_command(TARGET cece-ik-servidor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -f ${CECE_IK_SALIDA}/cece-ik-servidor.gpu)
endif()
