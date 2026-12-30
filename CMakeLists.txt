cmake_minimum_required(VERSION 3.12)
project(latino)

# PLAN_HILOS: pthreads en Unix (en Windows se usa la API Win32 directamente).
if(NOT WIN32)
  set(THREADS_PREFER_PTHREAD_FLAG ON)
  find_package(Threads REQUIRED)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Backend de generación de código basado en LLVM (ver input/PLAN_LLVM.md).
# Convive con el backend de C (--backend=c, sigue siendo el predeterminado).
# Se habilita solo si se encuentra una instalación de LLVM 18.1.x compatible;
# si no, el proyecto compila igual, solo sin la opción --backend=llvm.
# (El plan original fijaba 17.x; se subió a 18.1.x porque es la versión que
# provee el registro de vcpkg al momento de instalar — ver Fase L1 del plan.
# Nota: find_package(LLVM 18 CONFIG), con solo el major, FALLA — el archivo
# de compatibilidad de versión de LLVM exige coincidencia de major.minor, no
# solo major; hay que pedir "18.1" explícitamente.)
option(LATINO_LLVM_BACKEND "Habilitar el backend de codegen basado en LLVM" ON)
if(LATINO_LLVM_BACKEND)
  # LLVMExports.cmake publica LLVMSupport con la dependencia ZLIB::ZLIB.
  # Hay que crear ese target antes de cargar la configuración de LLVM.
  # Solo hace falta en Linux: ahí el paquete de LLVM (p.ej. llvm-18-dev)
  # enlaza contra la zlib del sistema; en Windows (vcpkg) y macOS (brew) el
  # LLVMExports.cmake correspondiente no depende de ZLIB::ZLIB.
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(ZLIB REQUIRED)
  endif()
  find_package(LLVM 18.1 CONFIG QUIET)
  if(NOT LLVM_FOUND)
    message(WARNING
      "LATINO_LLVM_BACKEND=ON pero no se encontró LLVM 18.1.x "
      "(find_package(LLVM 18.1 CONFIG) falló). Se compilará sin el backend "
      "LLVM (--backend=llvm no estará disponible). Ver input/PLAN_LLVM.md "
      "para instrucciones de instalación por plataforma.")
    set(LATINO_LLVM_BACKEND OFF)
  else()
    message(STATUS "LLVM ${LLVM_PACKAGE_VERSION} encontrado en ${LLVM_DIR} — backend LLVM habilitado.")

    # Fase L2 (ver input/PLAN_LLVM.md, Decisión 2): el mecanismo de ABI de
    # LatValor necesita Clang -- el mismo compilador que compila
    # runtime/latino.c -- para derivar generated/runtime_abi.ll. Sin Clang,
    # GeneradorLLVM no tiene forma segura de conocer la clasificación ABI
    # real de LatValor (struct de 16 bytes pasado/devuelto por valor).
    find_program(LATINO_CLANG_EXECUTABLE
      NAMES clang clang.exe
      HINTS ${LLVM_TOOLS_BINARY_DIR}
      DOC "Clang usado para derivar el ABI real de LatValor (Fase L2 de input/PLAN_LLVM.md)")
    if(NOT LATINO_CLANG_EXECUTABLE)
      message(WARNING
        "LATINO_LLVM_BACKEND=ON pero no se encontró clang (buscado en "
        "${LLVM_TOOLS_BINARY_DIR}), necesario para el mecanismo de ABI de la "
        "Fase L2 de input/PLAN_LLVM.md. Se compilará sin el backend LLVM. "
        "Instalar con la feature 'clang' del puerto de vcpkg (ver install_llvm.ps1).")
      set(LATINO_LLVM_BACKEND OFF)
    else()
      message(STATUS "Clang encontrado en ${LATINO_CLANG_EXECUTABLE} (Fase L2: derivación de ABI).")
    endif()
  endif()
endif()

# Ruta al IR de LLVM con el ABI real de LatValor derivado por Clang (Fase L2
# de input/PLAN_LLVM.md). Cadena vacía si el backend LLVM no está habilitado
# (ver src/config.h.in).
set(LATINO_RUNTIME_ABI_LL "")
if(LATINO_LLVM_BACKEND)
  set(LATINO_RUNTIME_ABI_LL "${CMAKE_BINARY_DIR}/generated/runtime_abi.ll")

  if(MSVC)
    # Triple real del toolchain de destino (Decisión 2 del plan): no el
    # triple genérico de MinGW.
    set(LATINO_ABI_CLANG_ARGS -target x86_64-pc-windows-msvc)
  else()
    # Mismo Clang/GCC de sistema que compilará runtime/latino.c: se usa su
    # triple por defecto.
    set(LATINO_ABI_CLANG_ARGS "")
  endif()

  file(GLOB LATINO_RUNTIME_ABI_HEADERS
    "${CMAKE_SOURCE_DIR}/runtime/*.h"
    "${CMAKE_SOURCE_DIR}/runtime/libs/*.h")

  add_custom_command(
    OUTPUT "${LATINO_RUNTIME_ABI_LL}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/generated"
    COMMAND "${LATINO_CLANG_EXECUTABLE}" -S -emit-llvm ${LATINO_ABI_CLANG_ARGS}
            "-I${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_SOURCE_DIR}/tools/abi_probe.c"
            -o "${LATINO_RUNTIME_ABI_LL}"
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/abi_probe.c" ${LATINO_RUNTIME_ABI_HEADERS}
    COMMENT "Fase L2 (PLAN_LLVM.md): derivando el ABI de LatValor con Clang -> generated/runtime_abi.ll"
    VERBATIM)
  add_custom_target(latino_runtime_abi DEPENDS "${LATINO_RUNTIME_ABI_LL}")
endif()

# PLAN_IA.md (IA4): CBLAS opcional para `tensor.matmul` (OpenBLAS/BLAS).
# Apagado por defecto: sin esta opción el build no busca ni enlaza ninguna
# biblioteca externa y `tensor.c` usa su kernel C propio. Con ON se exige
# `cblas.h` + biblioteca (openblas/cblas/blas) y se propaga el define
# LATINO_CON_BLAS, el include y el enlace a:
#   - latino_runtime / latino_runtime_estatico (JIT/REPL),
#   - los ejecutables generados por invocador_c.cpp (MSVC y GNU/Clang),
#   - las suites que compilan tensor.c directamente.
option(LATINO_CON_BLAS "Habilitar CBLAS (OpenBLAS/BLAS) en la librería tensor" OFF)
set(LATINO_BLAS_ACTIVA 0)
set(LATINO_BLAS_INCLUDE_DIR "")
set(LATINO_BLAS_LIBRARY "")
set(LATINO_BLAS_LIB_DIR "")
set(LATINO_BLAS_NOMBRE_ENLACE "")
set(LATINO_BLAS_DLL "")
if(LATINO_CON_BLAS)
  find_path(LATINO_CBLAS_INCLUDE_DIR
    NAMES cblas.h
    PATH_SUFFIXES openblas include/openblas)
  find_library(LATINO_CBLAS_LIBRARY
    NAMES openblas cblas blas
    PATH_SUFFIXES lib lib64)
  if(NOT LATINO_CBLAS_INCLUDE_DIR OR NOT LATINO_CBLAS_LIBRARY)
    message(FATAL_ERROR
      "LATINO_CON_BLAS=ON pero no se encontró CBLAS (cblas.h: "
      "${LATINO_CBLAS_INCLUDE_DIR}; biblioteca: ${LATINO_CBLAS_LIBRARY}). "
      "Instale OpenBLAS (p. ej. vcpkg install openblas) o configure con "
      "-DLATINO_CON_BLAS=OFF.")
  endif()
  set(LATINO_BLAS_ACTIVA 1)
  set(LATINO_BLAS_INCLUDE_DIR "${LATINO_CBLAS_INCLUDE_DIR}")
  set(LATINO_BLAS_LIBRARY "${LATINO_CBLAS_LIBRARY}")
  get_filename_component(LATINO_BLAS_LIB_DIR "${LATINO_CBLAS_LIBRARY}" DIRECTORY)
  get_filename_component(_latino_blas_archivo "${LATINO_CBLAS_LIBRARY}" NAME)
  string(REGEX REPLACE "^lib" "" LATINO_BLAS_NOMBRE_ENLACE "${_latino_blas_archivo}")
  string(REGEX REPLACE "\\.(lib|a|so(\\..*)?|dylib)$" "" LATINO_BLAS_NOMBRE_ENLACE
         "${LATINO_BLAS_NOMBRE_ENLACE}")
  if(WIN32)
    get_filename_component(_latino_blas_prefijo "${LATINO_BLAS_LIB_DIR}/.." ABSOLUTE)
    find_file(LATINO_BLAS_DLL
      NAMES ${LATINO_BLAS_NOMBRE_ENLACE}.dll lib${LATINO_BLAS_NOMBRE_ENLACE}.dll
      PATHS "${_latino_blas_prefijo}/bin"
      NO_DEFAULT_PATH)
    if(NOT LATINO_BLAS_DLL)
      file(GLOB _latino_blas_dlls
        "${_latino_blas_prefijo}/bin/*${LATINO_BLAS_NOMBRE_ENLACE}*.dll")
      if(_latino_blas_dlls)
        list(GET _latino_blas_dlls 0 LATINO_BLAS_DLL)
      endif()
    endif()
    if(LATINO_BLAS_DLL MATCHES "-NOTFOUND$")
      set(LATINO_BLAS_DLL "")
    endif()
  endif()
  add_library(latino_blas INTERFACE)
  target_compile_definitions(latino_blas INTERFACE LATINO_CON_BLAS=1)
  target_include_directories(latino_blas INTERFACE "${LATINO_BLAS_INCLUDE_DIR}")
  target_link_libraries(latino_blas INTERFACE "${LATINO_BLAS_LIBRARY}")
  message(STATUS "CBLAS habilitado: include=${LATINO_BLAS_INCLUDE_DIR}; "
                 "lib=${LATINO_BLAS_LIBRARY}; dll=${LATINO_BLAS_DLL}")
endif()

# Copia la DLL de BLAS junto a un ejecutable de este build (solo Windows y
# solo si LATINO_CON_BLAS está activo), para que el cargador la encuentre.
function(latino_copiar_dll_blas target)
  if(WIN32 AND LATINO_BLAS_ACTIVA AND LATINO_BLAS_DLL)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${LATINO_BLAS_DLL}" "$<TARGET_FILE_DIR:${target}>"
      COMMENT "Copiando DLL de BLAS junto a ${target}")
  endif()
endfunction()

# Fase L10 (ver input/PLAN_LLVM.md, Decisión 4): modo --jit. El runtime +
# las 7 bibliotecas se compilan como biblioteca dinámica y se enlazan con
# latino.exe (ver src/CMakeLists.txt) -- distinto del uso normal, donde
# invocador_c.cpp los recompila desde cero en cada invocación para el
# ejecutable del USUARIO. En Linux/macOS, ORC resuelve los símbolos desde
# esta dependencia ya cargada; en Windows, la copia junto al ejecutable se
# carga explícitamente por ruta. Solo se agrega si LLVM está habilitado.
#
# Hallazgo real (no anticipado en el texto original de la Decisión 4): en
# Windows, GetForCurrentProcess() resuelve símbolos vía GetProcAddress()
# sobre los módulos cargados del proceso -- y GetProcAddress() SOLO ve
# símbolos que un módulo EXPORTA explícitamente. Un símbolo enlazado
# ESTÁTICAMENTE dentro de latino.exe (STATIC, la lectura literal de
# "estático" en el nombre del target) nunca aparece en la tabla de
# exportación de latino.exe (MSVC no exporta nada de un .exe sin un .def o
# __declspec(dllexport) explícitos) y por tanto es invisible para ORC en
# Windows, aunque perfectamente enlazado y llamable desde C++ normal --
# confirmado en la práctica: el runtime estaba enlazado y el programa AOT
# equivalente funcionaba, pero el JIT fallaba con "Symbols not found:
# [lat_abi_verificar, lat_cadena, lat_escribir, lat_set_args]" seguido de un
# segfault al intentar ejecutar un `main` nunca materializado. La solución
# que sí resuelve esto en la práctica (y que la propia Decisión 4 ya preveía
# como alternativa): compilar el runtime como biblioteca DINÁMICA en vez de
# estática, con CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS (exporta automáticamente
# todo símbolo de función del target en Windows, sin necesitar un .def a
# mano para las ~185 funciones del runtime; no-op en Linux/macOS, donde los
# símbolos de una biblioteca dinámica ya son visibles por defecto). Cargada
# implícitamente al iniciar latino.exe (enlace dinámico normal); ORC carga
# explícitamente esa DLL por ruta para acceder a sus símbolos exportados.
# En Linux/macOS, la dependencia dinámica ya cargada se obtiene mediante
# GetForCurrentProcess(). El nombre del target se conserva
# (`latino_runtime_estatico`) porque es el que fija la Decisión 4 del plan;
# lo que cambió es CÓMO se enlaza dentro de latino.exe, no su propósito.
if(LATINO_LLVM_BACKEND)
  add_library(latino_runtime_estatico SHARED
    runtime/latino.c
    runtime/libs/archivo.c
    runtime/libs/binario.c
    runtime/libs/cadena.c
    runtime/libs/dic.c
    runtime/libs/hilos.c
    runtime/libs/http.c
    runtime/libs/ia.c
    runtime/libs/lista.c
    runtime/libs/mate.c
    runtime/libs/paquete.c
    runtime/libs/serializacion.c
    runtime/libs/sis.c
    runtime/libs/tensor.c
    runtime/libs/tokenizador.c)
  target_include_directories(latino_runtime_estatico PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/runtime)
  if(TARGET latino_blas)
    target_link_libraries(latino_runtime_estatico PUBLIC latino_blas)
  endif()
  if(NOT WIN32)
    target_link_libraries(latino_runtime_estatico PUBLIC Threads::Threads)
  else()
    target_link_libraries(latino_runtime_estatico PUBLIC ws2_32)
  endif()
  set_target_properties(latino_runtime_estatico PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()

add_subdirectory(src)

# Runtime en C que usan los programas Latino generados. Se compila aquí para
# verificar que sigue siendo válido; los programas generados se enlazan con él.
# Incluye todas las bibliotecas del runtime, no solo latino.c, porque
# funciones como lat_lista_longitud/lat_dic_longitud y el resto de la API de
# runtime son referenciadas desde lat_obj_llamar_metodo_args y desde los
# programas generados.
add_library(latino_runtime STATIC
  runtime/latino.c
  runtime/libs/archivo.c
  runtime/libs/binario.c
  runtime/libs/cadena.c
  runtime/libs/dic.c
  runtime/libs/hilos.c
  runtime/libs/http.c
  runtime/libs/ia.c
  runtime/libs/lista.c
  runtime/libs/mate.c
  runtime/libs/paquete.c
  runtime/libs/serializacion.c
  runtime/libs/sis.c
  runtime/libs/tensor.c
  runtime/libs/tokenizador.c)
target_include_directories(latino_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/runtime)
if(TARGET latino_blas)
  target_link_libraries(latino_runtime PUBLIC latino_blas)
endif()
if(NOT WIN32)
  target_link_libraries(latino_runtime PUBLIC Threads::Threads)
else()
  target_link_libraries(latino_runtime PUBLIC ws2_32)
endif()

enable_testing()
add_subdirectory(tests)