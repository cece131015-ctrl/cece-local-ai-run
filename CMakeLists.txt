# cece-local-ai-run: motor de IA local.  Motor propio (nucleo/) y llama.cpp para las arquitecturas que el propio aún no sabe.
#
#   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release [-DGGML_CUDA=ON] [-DGGML_VULKAN=ON] [-DGGML_HIP=ON] [-DGGML_SYCL=ON]
#   cmake --build build --config Release -j
#
# Modo universal (por defecto en Windows y Linux): un solo programa que funciona en cualquier CPU y con cualquier
# gráfica.  Cada backend (CUDA, Vulkan, ROCm/HIP, SYCL...) y cada variante de CPU (SSE4.2, AVX2, AVX-512, Zen 4, ARM...)
# es una biblioteca aparte que se carga al arrancar si el equipo la puede usar.  Todo queda en build/bin/.
cmake_minimum_required(VERSION 3.18)
project(cece_local_ai_run VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CECE_LLAMA_TAG "b12931" CACHE STRING "versión (etiqueta) de llama.cpp que se descarga")
set(CECE_LLAMA_DIR "" CACHE PATH "carpeta con llama.cpp ya descargado (opcional)")
if(APPLE)
  set(_universal_def OFF)  # en un Mac solo hay Metal y la CPU de Apple: mejor un programa nativo
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$" OR CMAKE_GENERATOR_PLATFORM MATCHES "^(ARM64|arm64)$")
  # 💪 arm64 (Linux, Windows en ARM, Android): nativo para esta CPU.  El instalador compila en tu equipo, así que es lo
  # más rápido; las variantes de CPU de ARM piden un GCC muy nuevo (armv9.2+sme) y MSVC en ARM solo sabe compilar nativo.
  set(_universal_def OFF)
else()
  set(_universal_def ON)
endif()
option(CECE_UNIVERSAL "backends cargables y todas las variantes de CPU (cualquier equipo)" ${_universal_def})
# Windows en ARM (arm64): llama.cpp aún no tiene variantes de CPU para ARM en Windows (sí en Linux, Android y Mac).
if(WIN32 AND (CMAKE_GENERATOR_PLATFORM MATCHES "^(ARM64|arm64)$" OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$"))
  set(_variantes_def OFF)
else()
  set(_variantes_def ON)
endif()
option(CECE_CPU_VARIANTES "en modo universal, compilar todas las variantes de CPU" ${_variantes_def})

# Todo el programa (exe, bibliotecas y backends) en build/bin, para copiarlo junto.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Solo las bibliotecas de llama.cpp.  Las descargas las hace `curl`, así que no hace falta OpenSSL.
set(LLAMA_BUILD_COMMON   ON  CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER   OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_APP      OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_UI       OFF CACHE BOOL "" FORCE)
set(LLAMA_OPENSSL        OFF CACHE BOOL "" FORCE)
set(LLAMA_ALL_WARNINGS   OFF CACHE BOOL "" FORCE)

if(CECE_UNIVERSAL)
  set(BUILD_SHARED_LIBS ON  CACHE BOOL "" FORCE)
  set(GGML_BACKEND_DL   ON  CACHE BOOL "" FORCE)
  set(GGML_NATIVE       OFF CACHE BOOL "" FORCE)  # nada de -march=native: tiene que ir en otros equipos
  if(CECE_CPU_VARIANTES)
    set(GGML_CPU_ALL_VARIANTS ON CACHE BOOL "" FORCE)
  endif()
  # Las bibliotecas se buscan junto al programa ($ORIGIN / @loader_path), esté donde esté instalado.
  set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
  if(APPLE)
    set(CMAKE_INSTALL_RPATH "@loader_path")
  else()
    set(CMAKE_INSTALL_RPATH "$ORIGIN")
  endif()
  # ROCm/HIP: RDNA 1 a 4 y las integradas recientes (RX 5000-9000, 780M/890M, Radeon 8060S de Strix Halo).
  if(GGML_HIP AND NOT GPU_TARGETS AND NOT AMDGPU_TARGETS)
    set(GPU_TARGETS "gfx1010;gfx1030;gfx1031;gfx1032;gfx1100;gfx1101;gfx1102;gfx1103;gfx1150;gfx1151;gfx1200;gfx1201"
        CACHE STRING "" FORCE)
  endif()
else()
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
endif()

# 👁 La visión de llama.cpp (mtmd): con el proyector de imágenes del modelo (mmproj), el agente ve la pantalla.
set(LLAMA_BUILD_MTMD ON CACHE BOOL "" FORCE)
set(MTMD_VIDEO OFF CACHE BOOL "" FORCE)

if(CECE_LLAMA_DIR)
  add_subdirectory(${CECE_LLAMA_DIR} llama.cpp)
else()
  include(FetchContent)
  FetchContent_Declare(llama_cpp
    GIT_REPOSITORY https://github.com/ggml-org/llama.cpp.git
    GIT_TAG        ${CECE_LLAMA_TAG}
    GIT_SHALLOW    TRUE)
  FetchContent_MakeAvailable(llama_cpp)
endif()

# 🧠 El motor propio (nucleo/): GGUF, kernels de CPU y Vulkan, cocina de expertos, tokenizador y plantillas.
include(cmake/rust.cmake)  # 🦀 (antes que el núcleo: sus turnos van en la misma biblioteca)
add_subdirectory(nucleo)

# 🔌 Plugins de serie y plantillas para crear plugins, dentro del programa: se instalan solos en <datos>/plugins.
include(cmake/incrustar.cmake)
cece_incrustar("${CMAKE_CURRENT_SOURCE_DIR}/plugins" kPluginsDeSerie "${CMAKE_CURRENT_BINARY_DIR}/generado/plugins_de_serie.hpp")
cece_incrustar("${CMAKE_CURRENT_SOURCE_DIR}/plantillas" kPlantillasPlugins "${CMAKE_CURRENT_BINARY_DIR}/generado/plantillas_plugins.hpp")
# 🖥️ El panel web de «servir» (panel/index.html), dentro del programa.
cece_incrustar("${CMAKE_CURRENT_SOURCE_DIR}/panel" kPanel "${CMAKE_CURRENT_BINARY_DIR}/generado/panel.hpp")

add_executable(cece-local-ai-run src/cece-local-ai-run.cpp terceros/qrcodegen/qrcodegen.cpp)  # (QR de Nayuki, MIT: vincular el móvil)
target_include_directories(cece-local-ai-run PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generado" "${CMAKE_CURRENT_SOURCE_DIR}/terceros/qrcodegen")
# 🌐 cpp-httplib (el de llama.cpp, MIT) para «servir»: la API local y el panel web.
target_link_libraries(cece-local-ai-run PRIVATE llama llama-common cece-nucleo cpp-httplib mtmd vendor::stb)  # (stb: leer PNG)
if(TARGET cece_rs_lib)
  target_link_libraries(cece-local-ai-run PRIVATE cece_rs_lib)
  target_include_directories(cece-local-ai-run PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/rust")
  target_compile_definitions(cece-local-ai-run PRIVATE CECE_CON_RS=1)
endif()
if(WIN32)
  target_link_libraries(cece-local-ai-run PRIVATE ws2_32 user32 gdi32 shell32 ole32 oleaut32 pdh psapi setupapi cfgmgr32)  # (el modo agente; ole32 y oleaut32: UI Automation; setupapi y cfgmgr32: las gráficas que Windows ha parado)
endif()
target_compile_definitions(cece-local-ai-run PRIVATE CECE_LLAMA_TAG="${CECE_LLAMA_TAG}")
if(CECE_UNIVERSAL)
  target_compile_definitions(cece-local-ai-run PRIVATE CECE_UNIVERSAL=1)
endif()

if(MSVC)
  target_compile_options(cece-local-ai-run PRIVATE /utf-8 /bigobj /EHsc)
endif()

# 🔀 Lector ik_llama.cpp (opcional): ik_llama.cpp lee el prompt y el motor propio escribe.  Es una biblioteca aparte
# (lector-ik/), con su propio ggml escondido; los instaladores la compilan después con «--target cece-ik» y, si falla,
# el programa sigue leyendo con llama.cpp.
option(CECE_IK "lector ik_llama.cpp (objetivo cece-ik, aparte)" ON)
option(CECE_IK_NATIVO "lector ik_llama.cpp con los núcleos de esta CPU" ON)
if(CECE_IK)
  include(ExternalProject)
  cmake_host_system_information(RESULT _ik_hilos QUERY NUMBER_OF_LOGICAL_CORES)  # (su compilación no hereda el -j)
  if(NOT _ik_hilos OR _ik_hilos LESS 1)
    set(_ik_hilos 2)
  endif()
  set(_ik_arqs "")
  if(GGML_CUDA)
    # Para las mismas generaciones de NVIDIA que llama.cpp (con | en vez de ;: es un solo argumento).
    if(CMAKE_CUDA_ARCHITECTURES)
      string(REPLACE ";" "|" _ik_arqs "-DCMAKE_CUDA_ARCHITECTURES=${CMAKE_CUDA_ARCHITECTURES}")
    endif()
    # Compilar CUDA gasta más de 1 GB por archivo: según la RAM.
    cmake_host_system_information(RESULT _ik_ram QUERY TOTAL_PHYSICAL_MEMORY)  # MB
    math(EXPR _ik_tope "${_ik_ram} / 2048")
    if(_ik_tope LESS 2)
      set(_ik_tope 2)
    endif()
    if(_ik_hilos GREATER _ik_tope)
      set(_ik_hilos ${_ik_tope})
    endif()
  endif()
  if(CMAKE_CONFIGURATION_TYPES)  # Visual Studio: el programa queda en bin/Release
    set(_ik_salida ${CMAKE_BINARY_DIR}/bin/Release)
  else()
    set(_ik_salida ${CMAKE_BINARY_DIR}/bin)
  endif()
  # (Windows on ARM: ik_llama.cpp doesn't build there, with MSVC or clang-cl; the program goes on without it.)
  ExternalProject_Add(cece-ik
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lector-ik
    BINARY_DIR ${CMAKE_BINARY_DIR}/lector-ik
    CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release -DCECE_IK_SALIDA=${_ik_salida} -DCECE_IK_NATIVO=${CECE_IK_NATIVO}
               -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER} -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config Release --target cece_ik --parallel ${_ik_hilos}
    INSTALL_COMMAND ""
    BUILD_ALWAYS TRUE
    EXCLUDE_FROM_ALL TRUE)

  # ⚡ ik_llama.cpp entero (su servidor): lee y escribe los modelos que el motor propio aún no sabe ejecutar, en vez de
  # llama.cpp.  Programa aparte (cece-ik-servidor) con su ggml estático; con CUDA si el programa va con CUDA.  Los
  # instaladores lo compilan con «--target cece-ik-servidor»; si falla, esos modelos los ejecuta llama.cpp.
  set(_ik_cuda OFF)
  if(GGML_CUDA)
    set(_ik_cuda ON)
  endif()
  ExternalProject_Add(cece-ik-servidor
    LIST_SEPARATOR |
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/ik-servidor
    BINARY_DIR ${CMAKE_BINARY_DIR}/ik-servidor
    CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release -DCECE_IK_SALIDA=${_ik_salida} -DCECE_IK_NATIVO=${CECE_IK_NATIVO} -DCECE_IK_CUDA=${_ik_cuda} ${_ik_arqs}
               -DCECE_IK_DIR=${CMAKE_BINARY_DIR}/lector-ik/ik_llama.cpp
               -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER} -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config Release --target cece-ik-servidor --parallel ${_ik_hilos}
    INSTALL_COMMAND ""
    BUILD_ALWAYS TRUE
    EXCLUDE_FROM_ALL TRUE)
endif()

# 🌋 Cece Gigant Model Motor, que es Magnitude (github.com/magnitudedev/magnitude, Apache 2.0) con cambios: reparte el modelo entre la gráfica, la RAM y el SSD y deja
# la tabla Engram de Qwen4 y DeepSeek V4.1 en el SSD.  Programa aparte (cece-gigant) compilado con Rust (cargo) del
# commit fijado; los instaladores lo compilan con «--target cece-gigant» y, si falla, esos modelos los ejecuta
# ik_llama.cpp.
set(CECE_MAGNITUDE_COMMIT ca1c1d1ef9172a93983874cf508f54f064b391d8)
if(CMAKE_CONFIGURATION_TYPES)
  set(_mag_salida ${CMAKE_BINARY_DIR}/bin/Release)
else()
  set(_mag_salida ${CMAKE_BINARY_DIR}/bin)
endif()
add_custom_target(cece-gigant
  COMMAND ${CMAKE_COMMAND} -DCOMMIT=${CECE_MAGNITUDE_COMMIT} -DTRABAJO=${CMAKE_BINARY_DIR}/magnitude -DSALIDA=${_mag_salida}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/magnitude.cmake
  USES_TERMINAL VERBATIM)
add_custom_target(cece-magnitude DEPENDS cece-gigant)  # (su nombre hasta la 6.2)

# 🏁 LocalMaxxer (github.com/LocalMaxxer/LocalMaxxer, MIT): solo su motor (Rust + Vulkan), con un servidor de Cece delante.  Para
# modelos MoE que no caben enteros en una gráfica dedicada: guarda en ella los expertos que más se usan.  Programa aparte
# (cece-localmaxxer) del commit fijado, con «--target cece-localmaxxer»; sin él, esos modelos van como antes.
set(CECE_LOCALMAXXER_COMMIT 9e79fe7884d0c8d0e74fcb51e85db691d7022f88)
add_custom_target(cece-localmaxxer
  COMMAND ${CMAKE_COMMAND} -DCOMMIT=${CECE_LOCALMAXXER_COMMIT} -DTRABAJO=${CMAKE_BINARY_DIR}/localmaxxer -DSALIDA=${_mag_salida}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/localmaxxer.cmake
  USES_TERMINAL VERBATIM)

# 🪟 Cece: la app de Windows (cece-app.exe).  Una ventana con el panel, sin navegador: arranca el motor en segundo plano
# y lo enseña con WebView2 (el motor de Edge que trae Windows 10 y 11).  El SDK de WebView2 se baja de NuGet al configurar
# (solo cabeceras y el cargador estático: nada que instalar).  Si no se puede bajar, se sigue sin la app.
if(WIN32 AND MSVC)
  option(CECE_APP "Cece: la app de Windows con ventana (cece-app.exe)" ON)
else()
  set(CECE_APP OFF)
endif()
if(CECE_APP)
  set(_wv2_ver 1.0.2903.40)
  set(_wv2 ${CMAKE_BINARY_DIR}/webview2-${_wv2_ver})
  if(NOT EXISTS ${_wv2}/build/native/include/WebView2.h)
    message(STATUS "Bajando el SDK de WebView2 ${_wv2_ver} (para la app)…")
    file(DOWNLOAD https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/${_wv2_ver} ${CMAKE_BINARY_DIR}/webview2.zip
         STATUS _wv2_st TLS_VERIFY ON)
    list(GET _wv2_st 0 _wv2_rc)
    if(_wv2_rc EQUAL 0)
      file(ARCHIVE_EXTRACT INPUT ${CMAKE_BINARY_DIR}/webview2.zip DESTINATION ${_wv2})
    endif()
  endif()
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
    set(_wv2_arq arm64)
  elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(_wv2_arq x86)
  else()
    set(_wv2_arq x64)
  endif()
  if(EXISTS ${_wv2}/build/native/include/WebView2.h AND EXISTS ${_wv2}/build/native/${_wv2_arq}/WebView2LoaderStatic.lib)
    file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/src/cece-local-ai-run.cpp _v REGEX "kVersion = \"[0-9.]+\"")
    string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" _v "${_v}")
    if(NOT _v)
      set(_v "0.0.0")
    endif()
    string(REPLACE "." "," _v_rc "${_v},0")
    add_executable(cece-app WIN32 app/cece_app.cpp app/cece_app.rc app/cece_app.manifest)
    target_include_directories(cece-app PRIVATE ${_wv2}/build/native/include)
    target_compile_definitions(cece-app PRIVATE UNICODE _UNICODE CECE_VERSION="${_v}")
    file(WRITE ${CMAKE_BINARY_DIR}/app/cece_app_version.h "#define CECE_VERSION_RC ${_v_rc}\n#define CECE_VERSION_TXT \"${_v}\"\n")
    target_include_directories(cece-app PRIVATE ${CMAKE_BINARY_DIR}/app)
    target_link_libraries(cece-app PRIVATE ${_wv2}/build/native/${_wv2_arq}/WebView2LoaderStatic.lib
                          winhttp ws2_32 dwmapi ole32 oleaut32 uuid shell32 shlwapi user32 gdi32 advapi32 version)
    message(STATUS "App de Windows: cece-app.exe (WebView2 ${_wv2_ver})")
  else()
    message(WARNING "No pude bajar el SDK de WebView2: se sigue sin la app (cece-app.exe). El programa de terminal no cambia.")
  endif()
endif()

# 🐧🍎 Cece en Linux (GTK 3 + WebKitGTK) y en macOS (Cocoa + WKWebView): la misma app que la de Windows.  Aparte
# (objetivo cece-app): los instaladores la compilan después y, si no se puede, «cece app» abre el panel en el navegador.
if(NOT WIN32)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/src/cece-local-ai-run.cpp _v REGEX "kVersion = \"[0-9.]+\"")
  string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" _v "${_v}")
  if(NOT _v)
    set(_v "0.0.0")
  endif()
  if(APPLE)
    # (el .mm con el compilador de C++ de siempre, como Objective-C++: sin activar otro lenguaje en el proyecto)
    add_executable(cece-app EXCLUDE_FROM_ALL app/cece_app_mac.mm)
    set_source_files_properties(app/cece_app_mac.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    target_compile_definitions(cece-app PRIVATE CECE_VERSION="${_v}")
    target_link_libraries(cece-app PRIVATE "-framework Cocoa" "-framework WebKit")
    message(STATUS "App de macOS: cece-app (objetivo aparte)")
  else()
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
      pkg_check_modules(CECE_WEBKIT QUIET IMPORTED_TARGET gtk+-3.0 webkit2gtk-4.1)
      if(NOT CECE_WEBKIT_FOUND)
        pkg_check_modules(CECE_WEBKIT QUIET IMPORTED_TARGET gtk+-3.0 webkit2gtk-4.0)
      endif()
    endif()
    if(CECE_WEBKIT_FOUND)
      add_executable(cece-app EXCLUDE_FROM_ALL app/cece_app_gtk.cpp)
      target_compile_definitions(cece-app PRIVATE CECE_VERSION="${_v}")
      target_link_libraries(cece-app PRIVATE PkgConfig::CECE_WEBKIT)
      message(STATUS "App de Linux: cece-app (GTK + WebKitGTK, objetivo aparte)")
    else()
      message(STATUS "Sin WebKitGTK (libwebkit2gtk-4.1-dev): sin la app de Linux; «cece app» abre el panel en el navegador")
    endif()
  endif()
  if(TARGET cece-app)
    set_target_properties(cece-app PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    # (su icono, junto a ella)
    add_custom_command(TARGET cece-app POST_BUILD
                       COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/docs/cece-icono.png
                               $<TARGET_FILE_DIR:cece-app>/cece-icono.png)
  endif()
endif()

install(DIRECTORY ${CMAKE_BINARY_DIR}/bin/ DESTINATION bin USE_SOURCE_PERMISSIONS)
