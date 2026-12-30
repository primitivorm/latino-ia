# Pruebas unitarias.
#
# El lexer se compila junto con cada prueba (todavía no hay una biblioteca
# separada; eso llegará cuando el compilador crezca).

add_executable(test_lexer
  test_lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
)
target_include_directories(test_lexer PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_lexer COMMAND test_lexer)

# Pruebas del AST (Fase 2).
add_executable(test_ast
  test_ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
)
target_include_directories(test_ast PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_ast COMMAND test_ast)

# Pruebas del parser (Fase 3).
add_executable(test_parser
  test_parser.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
)
target_include_directories(test_parser PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_parser COMMAND test_parser)

# Pruebas del análisis semántico (Fase 4).
add_executable(test_semantico
  test_semantico.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
  ${CMAKE_SOURCE_DIR}/src/analizador_semantico.cpp
)
target_include_directories(test_semantico PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_semantico COMMAND test_semantico)

# Pruebas de generación de código C (Fase 5).
add_executable(test_codegen
  test_codegen.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/compiler.cpp
  ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
  ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
)
target_include_directories(test_codegen PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_codegen COMMAND test_codegen)

# Pruebas de excepciones (input/PLAN_EXCEPCIONES.md).
add_executable(test_excepciones
  test_excepciones.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
  ${CMAKE_SOURCE_DIR}/src/compiler.cpp
  ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
  ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
)
target_include_directories(test_excepciones PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_excepciones COMMAND test_excepciones)

# Pruebas de tipado gradual opcional (Fase 27).
add_executable(test_tipado
  test_tipado.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
  ${CMAKE_SOURCE_DIR}/src/analizador_semantico.cpp
  ${CMAKE_SOURCE_DIR}/src/compiler.cpp
  ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
  ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
)
target_include_directories(test_tipado PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_tipado COMMAND test_tipado)

# Pruebas del pase por referencia al estilo C++ en parámetros de función
# (parser, análisis semántico y generación de código C). No depende de LLVM.
add_executable(test_referencias
  test_referencias.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
  ${CMAKE_SOURCE_DIR}/src/analizador_semantico.cpp
  ${CMAKE_SOURCE_DIR}/src/compiler.cpp
  ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
  ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
)
target_include_directories(test_referencias PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_referencias COMMAND test_referencias)

# Pruebas de Programación Orientada a Objetos: clases, estructuras,
# interfaces, herencia, `nuevo`, `este`, `base` y el operador `es`.
add_executable(test_poo
  test_poo.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
  ${CMAKE_SOURCE_DIR}/src/analizador_semantico.cpp
  ${CMAKE_SOURCE_DIR}/src/compiler.cpp
  ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
  ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
)
target_include_directories(test_poo PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_poo COMMAND test_poo)

# Pruebas de genéricos al estilo de Rust (PLAN_GENERICOS.md).
add_executable(test_genericos
  test_genericos.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
  ${CMAKE_SOURCE_DIR}/src/analizador_semantico.cpp
  ${CMAKE_SOURCE_DIR}/src/compiler.cpp
  ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
  ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
)
target_include_directories(test_genericos PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_genericos COMMAND test_genericos)

# Pruebas de resolución de módulos exportar/importar (PLAN_MODULOS.md, M3).
add_executable(test_modulos
  test_modulos.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
  ${CMAKE_SOURCE_DIR}/src/analizador_semantico.cpp
  ${CMAKE_SOURCE_DIR}/src/resolutor_modulos.cpp
)
target_include_directories(test_modulos PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_modulos COMMAND test_modulos)

# Macros al estilo de Julia (PLAN_MACROS.md): parser, impresor de fuente,
# expandedor/intérprete compile-time y generación de código C tras la expansión.
add_executable(test_macros
  test_macros.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
  ${CMAKE_SOURCE_DIR}/src/impresor_fuente.cpp
  ${CMAKE_SOURCE_DIR}/src/expandidor_macros.cpp
  ${CMAKE_SOURCE_DIR}/src/compiler.cpp
  ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
  ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
)
target_include_directories(test_macros PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_macros COMMAND test_macros)

# Pruebas de generacion de codigo C para "externo"/"inseguro" (PLAN_FFI.md,
# F5/F7): marshalling de argumentos/retorno y preambulo (extern/#pragma
# comment/#include <stdint.h>). Mismo patron que test_codegen (Fase 5).
add_executable(test_ffi
  test_ffi.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
  ${CMAKE_SOURCE_DIR}/src/parser.cpp
  ${CMAKE_SOURCE_DIR}/src/ast.cpp
  ${CMAKE_SOURCE_DIR}/src/compiler.cpp
  ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
  ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
)
target_include_directories(test_ffi PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_ffi COMMAND test_ffi)

# Parser del subconjunto YAML de `latino.yaml` (PLAN_MANEJADOR_PAQUETES.md, P2).
add_executable(test_yaml_latino
  test_yaml_latino.cpp
  ${CMAKE_SOURCE_DIR}/src/yaml_latino.cpp
)
target_include_directories(test_yaml_latino PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_yaml_latino COMMAND test_yaml_latino)

# Esquema, valores predeterminados, validación y descubrimiento de
# `latino.yaml` (PLAN_MANEJADOR_PAQUETES.md, P3).
add_executable(test_manifiesto
  test_manifiesto.cpp
  ${CMAKE_SOURCE_DIR}/src/manifiesto.cpp
  ${CMAKE_SOURCE_DIR}/src/yaml_latino.cpp
)
target_include_directories(test_manifiesto PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_manifiesto COMMAND test_manifiesto)

# Subcomando `latino nuevo` del manejador de paquetes
# (PLAN_MANEJADOR_PAQUETES.md, P4): plantillas, nombres invalidos y
# compatibilidad del manifiesto generado con el esquema de P3.
add_executable(test_manejador_paquetes
  test_manejador_paquetes.cpp
  ${CMAKE_SOURCE_DIR}/src/manejador_paquetes.cpp
  ${CMAKE_SOURCE_DIR}/src/manifiesto.cpp
  ${CMAKE_SOURCE_DIR}/src/yaml_latino.cpp
)
target_include_directories(test_manejador_paquetes PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_manejador_paquetes COMMAND test_manejador_paquetes)

# Tabla perfil -> banderas de compilación (PLAN_MANEJADOR_PAQUETES.md, P5):
# GNU/Clang (-O*/-g), MSVC (/O*/Zi/DEBUG/Fd), LLVM (CodeGenOpt y pases de IR)
# y preservación del modo legado.
add_executable(test_banderas_compilacion
  test_banderas_compilacion.cpp
  ${CMAKE_SOURCE_DIR}/src/banderas_compilacion.cpp
)
target_include_directories(test_banderas_compilacion PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_test(NAME test_banderas_compilacion COMMAND test_banderas_compilacion)

# Pruebas del runtime de FFI con C (PLAN_FFI.md, F3): LAT_PUNTERO y
# lat_ffi_verificar_tipo. A diferencia de los tests anteriores (que
# compilan el compilador de Latino), este compila directamente contra el
# runtime en C -- todavía no hay integración con el compilador (llega en
# F4/F5/F6), así que no hay nada de Latino que parsear. No se usa el target
# "latino_runtime" (solo compila runtime/latino.c para verificar que sigue
# siendo válido -- ver su comentario en el CMakeLists.txt raíz): la propia
# runtime/latino.c ya requiere lat_paquete_llamar_args de
# runtime/libs/paquete.c (lat_obj_llamar_metodo, despacho dinámico), así que
# hace falta compilar ambos .c, igual que un programa Latino real enlaza el
# runtime completo.
add_executable(test_runtime_ffi
  test_runtime_ffi.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
)
target_include_directories(test_runtime_ffi PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)

add_test(NAME test_runtime_ffi COMMAND test_runtime_ffi)

# PLAN_PERF: contrato de memoria del runtime (registro, raices, temporales,
# ciclos y lat_liberar_todo). Misma lista de fuentes que test_runtime_ffi: el
# runtime completo, no solo runtime/latino.c.
add_executable(test_runtime_memoria
  test_runtime_memoria.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
)
target_include_directories(test_runtime_memoria PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)
add_test(NAME test_runtime_memoria COMMAND test_runtime_memoria)

# PLAN_IA.md (IA1): helpers de la base de IA del runtime (validacion de
# tamanios, multiplicacion con desbordamiento, memoria alineada a 64 bytes,
# registro de bloques nuevos y errores capturables de una libreria nativa).
add_executable(test_runtime_ia_base
  test_runtime_ia_base.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/ia.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
)
target_include_directories(test_runtime_ia_base PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)
add_test(NAME test_runtime_ia_base COMMAND test_runtime_ia_base)

# PLAN_IA.md (IA2): librería nativa `binario` (LatBytes, little-endian,
# archivos binarios, mmap, rebanadas/vistas y errores capturables).
add_executable(test_lib_binario
  test_lib_binario.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/binario.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
)
target_include_directories(test_lib_binario PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)
add_test(NAME test_lib_binario COMMAND test_lib_binario)

# PLAN_IA.md (IA3): tipo nativo LatTensor en el runtime (GC, vistas, tipo,
# acadena compacto) y librería nativa `tensor` + RNG de `ia`.
add_executable(test_runtime_tensor
  test_runtime_tensor.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/ia.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/tensor.c
)
target_include_directories(test_runtime_tensor PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)
add_test(NAME test_runtime_tensor COMMAND test_runtime_tensor)

add_executable(test_lib_tensor
  test_lib_tensor.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/ia.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/tensor.c
)
target_include_directories(test_lib_tensor PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)
add_test(NAME test_lib_tensor COMMAND test_lib_tensor)

# PLAN_IA.md (IA4): si el build enlaza CBLAS, las suites que compilan
# tensor.c directamente deben heredar el define/include/enlace, y la DLL de
# BLAS debe quedar junto al ejecutable de prueba (Windows).
if(TARGET latino_blas)
  target_link_libraries(test_runtime_tensor PRIVATE latino_blas)
  target_link_libraries(test_lib_tensor PRIVATE latino_blas)
  latino_copiar_dll_blas(test_runtime_tensor)
  latino_copiar_dll_blas(test_lib_tensor)
endif()

# PLAN_IA.md (IA5): librería nativa `serializacion` (safetensors, metadatos,
# checkpoints JSON+binario, fixture versionado y errores capturables).
add_executable(test_lib_serializacion
  test_lib_serializacion.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/ia.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/serializacion.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/tensor.c
)
target_include_directories(test_lib_serializacion PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)
if(TARGET latino_blas)
  target_link_libraries(test_lib_serializacion PRIVATE latino_blas)
  latino_copiar_dll_blas(test_lib_serializacion)
endif()
add_test(NAME test_lib_serializacion
         COMMAND test_lib_serializacion "${CMAKE_SOURCE_DIR}/ejemplos/datos")

# PLAN_IA.md (IA7): librería nativa `tokenizador` (BPE byte-level entrenable,
# serialización LTOK versionada, tokens especiales, round-trip con NUL).
add_executable(test_lib_tokenizador
  test_lib_tokenizador.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/binario.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/ia.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/tensor.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/tokenizador.c
)
target_include_directories(test_lib_tokenizador PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)
if(TARGET latino_blas)
  target_link_libraries(test_lib_tokenizador PRIVATE latino_blas)
  latino_copiar_dll_blas(test_lib_tokenizador)
endif()
add_test(NAME test_lib_tokenizador
         COMMAND test_lib_tokenizador
                 "${CMAKE_SOURCE_DIR}/ejemplos/datos"
                 "${CMAKE_CURRENT_BINARY_DIR}")

# PLAN_IA.md (IA4): registro centralizado de librerías nativas y carga
# selectiva de runtime/libs/*.c (seleccionarFuentesRuntime).
add_executable(test_librerias_nativas
  test_librerias_nativas.cpp
  ${CMAKE_SOURCE_DIR}/src/invocador_c.cpp
  ${CMAKE_SOURCE_DIR}/src/banderas_compilacion.cpp
)
target_include_directories(test_librerias_nativas PRIVATE
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_BINARY_DIR}/src
)
add_test(NAME test_librerias_nativas COMMAND test_librerias_nativas
         "${CMAKE_SOURCE_DIR}/runtime")

# PLAN_IA.md (IA4): E2E de carga selectiva con el binario real (sabotea
# tensor.c y comprueba que hola.lat no lo compila). Variantes C y LLVM.
add_executable(test_carga_selectiva_e2e test_carga_selectiva_e2e.cpp)
target_include_directories(test_carga_selectiva_e2e PRIVATE
  ${CMAKE_SOURCE_DIR}/tests)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/carga_selectiva_c")
add_test(
  NAME test_carga_selectiva_e2e
  COMMAND test_carga_selectiva_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}/carga_selectiva_c"
          c
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/carga_selectiva_llvm")
  add_test(
    NAME test_carga_selectiva_e2e_llvm
    COMMAND test_carga_selectiva_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/carga_selectiva_llvm"
            llvm
  )
endif()

# Barrera de recuperacion de errores fatales (PLAN_REPL.md, R0).
add_executable(test_runtime_repl
  test_runtime_repl.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
)
target_include_directories(test_runtime_repl PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)
add_test(NAME test_runtime_repl COMMAND test_runtime_repl)

# Pruebas del runtime de rango y de su materialización en lista.
add_executable(test_runtime_rango
  test_runtime_rango.cpp
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/cadena.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/mate.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/sis.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/archivo.c
)
target_include_directories(test_runtime_rango PRIVATE
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/runtime/libs)
add_test(NAME test_runtime_rango COMMAND test_runtime_rango)
foreach(CASO aridad_cero aridad_cuatro no_numero fraccionario no_finito paso_cero
             lista_tipo materializacion_overflow)
  add_test(NAME test_runtime_rango_error_${CASO}
           COMMAND test_runtime_rango ${CASO})
  set_tests_properties(test_runtime_rango_error_${CASO} PROPERTIES WILL_FAIL TRUE)
endforeach()

# Ejecución E2E de entradas inválidas: exige mensaje explícito y código de
# salida distinto de cero en cada backend, no solo una prueba directa del runtime.
add_executable(test_rango_errores_e2e test_rango_errores_e2e.cpp)
target_include_directories(test_rango_errores_e2e PRIVATE ${CMAKE_SOURCE_DIR}/tests)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/rango_errores_c")
add_test(
  NAME test_rango_errores_e2e
  COMMAND test_rango_errores_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}/rango_errores_c"
          c
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/rango_errores_llvm")
  add_test(
    NAME test_rango_errores_e2e_llvm
    COMMAND test_rango_errores_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/rango_errores_llvm"
            llvm
  )
endif()

# Pruebas del mecanismo de ABI del backend LLVM (Fase L2 de
# input/PLAN_LLVM.md). Solo se registran si el build tiene LLVM habilitado;
# las máquinas sin LLVM instalado siguen corriendo el resto de la suite sin
# fallos por ausencia de LLVM (ver Decisión 1 del plan).
if(LATINO_LLVM_BACKEND)
  add_executable(test_codegen_llvm
    test_codegen_llvm.cpp
    ${CMAKE_SOURCE_DIR}/src/ast.cpp
    ${CMAKE_SOURCE_DIR}/src/compiler_llvm.cpp
    ${CMAKE_SOURCE_DIR}/src/runtime_abi_llvm.cpp
    ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
    ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
  )
  target_include_directories(test_codegen_llvm PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/runtime
    ${CMAKE_BINARY_DIR}/src
    ${LLVM_INCLUDE_DIRS})
  separate_arguments(LATINO_LLVM_DEFS NATIVE_COMMAND "${LLVM_DEFINITIONS}")
  target_compile_definitions(test_codegen_llvm PRIVATE ${LATINO_LLVM_DEFS})
  llvm_map_components_to_libnames(LATINO_LLVM_TEST_LIBS core support irreader)
  target_link_libraries(test_codegen_llvm PRIVATE ${LATINO_LLVM_TEST_LIBS})
  add_dependencies(test_codegen_llvm latino_runtime_abi)

  add_test(NAME test_codegen_llvm COMMAND test_codegen_llvm)

  # Sesion JIT persistente reutilizable (PLAN_REPL.md, R2).
  add_executable(test_sesion_jit
    test_sesion_jit.cpp
    ${CMAKE_SOURCE_DIR}/src/sesion_jit.cpp
  )
  target_include_directories(test_sesion_jit PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/runtime
    ${LLVM_INCLUDE_DIRS})
  target_compile_definitions(test_sesion_jit PRIVATE
    ${LATINO_LLVM_DEFS}
    LATINO_RUNTIME_ESTATICO_NOMBRE="$<TARGET_FILE_NAME:latino_runtime_estatico>")
  llvm_map_components_to_libnames(LATINO_LLVM_JIT_TEST_LIBS
    core support nativecodegen native mc object target orcjit)
  target_link_libraries(test_sesion_jit PRIVATE
    ${LATINO_LLVM_JIT_TEST_LIBS}
    latino_runtime_estatico)
  if(NOT WIN32)
    target_link_libraries(test_sesion_jit PRIVATE Threads::Threads)
  endif()
  if(WIN32)
    add_custom_command(TARGET test_sesion_jit POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "$<TARGET_FILE:latino_runtime_estatico>"
              "$<TARGET_FILE_DIR:test_sesion_jit>"
      COMMENT "R2: copiando latino_runtime_estatico junto a test_sesion_jit.exe")
  endif()
  latino_copiar_dll_blas(test_sesion_jit)
  add_test(NAME test_sesion_jit COMMAND test_sesion_jit)

  # Orquestador de sesion REPL (PLAN_REPL.md, R4).
  add_executable(test_repl
    test_repl.cpp
    ${CMAKE_SOURCE_DIR}/src/sesion_repl.cpp
    ${CMAKE_SOURCE_DIR}/src/sesion_jit.cpp
    ${CMAKE_SOURCE_DIR}/src/compiler_llvm.cpp
    ${CMAKE_SOURCE_DIR}/src/runtime_abi_llvm.cpp
    ${CMAKE_SOURCE_DIR}/src/lexer.cpp
    ${CMAKE_SOURCE_DIR}/src/parser.cpp
    ${CMAKE_SOURCE_DIR}/src/ast.cpp
    ${CMAKE_SOURCE_DIR}/src/ast_impresor.cpp
    ${CMAKE_SOURCE_DIR}/src/impresor_fuente.cpp
    ${CMAKE_SOURCE_DIR}/src/analizador_semantico.cpp
    ${CMAKE_SOURCE_DIR}/src/expandidor_macros.cpp
    ${CMAKE_SOURCE_DIR}/src/resolutor_modulos.cpp
    ${CMAKE_SOURCE_DIR}/src/recolector_variables.cpp
    ${CMAKE_SOURCE_DIR}/src/fn_binaria.cpp
    ${CMAKE_SOURCE_DIR}/src/driver_compilacion.cpp
    ${CMAKE_SOURCE_DIR}/src/compiler.cpp
    ${CMAKE_SOURCE_DIR}/src/invocador_c.cpp
    ${CMAKE_SOURCE_DIR}/src/invocador_llvm.cpp
    ${CMAKE_SOURCE_DIR}/src/ejecutor_proceso.cpp
    ${CMAKE_SOURCE_DIR}/src/banderas_compilacion.cpp
    ${CMAKE_SOURCE_DIR}/src/yaml_latino.cpp
    ${CMAKE_SOURCE_DIR}/src/manifiesto.cpp
    ${CMAKE_SOURCE_DIR}/src/manejador_paquetes.cpp
    ${CMAKE_SOURCE_DIR}/src/manejador_paquetes_produccion.cpp
  )
  target_include_directories(test_repl PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/runtime
    ${CMAKE_BINARY_DIR}/src
    ${LLVM_INCLUDE_DIRS})
  target_compile_definitions(test_repl PRIVATE
    ${LATINO_LLVM_DEFS}
    LATINO_CON_LLVM
    LATINO_RUNTIME_ESTATICO_NOMBRE="$<TARGET_FILE_NAME:latino_runtime_estatico>")
  llvm_map_components_to_libnames(LATINO_LLVM_REPL_TEST_LIBS
    core support nativecodegen native mc object target irreader orcjit passes)
  target_link_libraries(test_repl PRIVATE
    ${LATINO_LLVM_REPL_TEST_LIBS}
    latino_runtime_estatico)
  if(NOT WIN32)
    target_link_libraries(test_repl PRIVATE Threads::Threads)
  endif()
  if(WIN32)
    add_custom_command(TARGET test_repl POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "$<TARGET_FILE:latino_runtime_estatico>"
              "$<TARGET_FILE_DIR:test_repl>"
      COMMENT "R4: copiando latino_runtime_estatico junto a test_repl.exe")
  endif()
  latino_copiar_dll_blas(test_repl)
  add_test(NAME test_repl COMMAND test_repl)

  # Front-end interactivo y no interactivo del REPL (PLAN_REPL.md, R5):
  # invoca el binario real con stdin redirigido (modo no interactivo, sin
  # prompts ni colores) y compara stdout, stderr y el codigo de salida.
  add_executable(test_repl_e2e test_repl_e2e.cpp)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/repl_e2e")
  add_test(
    NAME test_repl_e2e
    COMMAND test_repl_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_CURRENT_BINARY_DIR}/repl_e2e"
            "${CMAKE_SOURCE_DIR}"
  )
endif()

# Editor de linea del REPL (PLAN_REPL.md, R6). No depende de LLVM: se prueba
# el camino de tuberia (std::getline) y las reglas del historial en memoria.
add_executable(test_editor_linea
  test_editor_linea.cpp
  ${CMAKE_SOURCE_DIR}/src/editor_linea.cpp
)
target_include_directories(test_editor_linea PRIVATE
  ${CMAKE_SOURCE_DIR}/include)
add_test(NAME test_editor_linea COMMAND test_editor_linea)

# Utilidad de depuración (no es una prueba): vuelca los tokens de un .lat.
add_executable(lexer_dump
  lexer_dump.cpp
  ${CMAKE_SOURCE_DIR}/src/lexer.cpp
)
target_include_directories(lexer_dump PRIVATE ${CMAKE_SOURCE_DIR}/include)

# Pruebas extremo a extremo (E2E) (Fase 8)
add_executable(test_e2e test_e2e.cpp)
target_include_directories(test_e2e PRIVATE ${CMAKE_SOURCE_DIR}/include)

add_executable(test_principal_e2e test_principal_e2e.cpp)
add_test(
  NAME test_principal_e2e
  COMMAND test_principal_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}"
          c
)
if(LATINO_LLVM_BACKEND)
  add_test(
    NAME test_principal_e2e_llvm
    COMMAND test_principal_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}"
            llvm
  )
endif()

# Manejador de paquetes: `latino nuevo` + compilacion del proyecto generado
# (PLAN_MANEJADOR_PAQUETES.md, P4). P6/P7 amplian la suite con
# `construir`/`ejecutar`. Directorio propio por backend.
add_executable(test_paquetes_e2e test_paquetes_e2e.cpp)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/paquetes_c")
add_test(
  NAME test_paquetes_e2e
  COMMAND test_paquetes_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}/paquetes_c"
          c
          $<IF:$<BOOL:${LATINO_LLVM_BACKEND}>,ON,OFF>
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/paquetes_llvm")
  add_test(
    NAME test_paquetes_e2e_llvm
    COMMAND test_paquetes_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/paquetes_llvm"
            llvm
            ON
  )
endif()

# Obtener todos los ejemplos .lat
file(GLOB EJEMPLOS_LAT "${CMAKE_SOURCE_DIR}/ejemplos/*.lat")

foreach(EJEMPLO ${EJEMPLOS_LAT})
  get_filename_component(EJEMPLO_NOMBRE ${EJEMPLO} NAME_WE)

  # Directorio para alojar los ejecutables generados
  set(SALIDA_EXE "${CMAKE_CURRENT_BINARY_DIR}/e2e_${EJEMPLO_NOMBRE}")
  if(WIN32)
    set(SALIDA_EXE "${SALIDA_EXE}.exe")
  endif()

  add_test(
    NAME "e2e_${EJEMPLO_NOMBRE}"
    COMMAND test_e2e
            $<TARGET_FILE:latino>
            "${EJEMPLO}"
            "${SALIDA_EXE}"
            "${CMAKE_SOURCE_DIR}/runtime"
  )

  # Fase L11 (input/PLAN_LLVM.md): el mismo ejemplo, compilado y ejecutado
  # con --backend=llvm -- test_e2e compara ambos contra la misma anotación
  # '#salida:' del .lat, así que una coincidencia de las dos pruebas ya
  # implica paridad de salida entre los dos backends (no hace falta un
  # segundo binario "test_e2e_llvm" que los diffee directamente). Ruta de
  # salida distinta a la del backend C para que ambas puedan ejecutarse sin
  # pisarse el mismo .exe. Solo se registra si el build tiene LLVM
  # habilitado (Decisión 1 del plan: sin LLVM, la suite del backend C debe
  # seguir corriendo completa).
  if(LATINO_LLVM_BACKEND)
    set(SALIDA_EXE_LLVM "${CMAKE_CURRENT_BINARY_DIR}/e2e_${EJEMPLO_NOMBRE}_llvm")
    if(WIN32)
      set(SALIDA_EXE_LLVM "${SALIDA_EXE_LLVM}.exe")
    endif()

    add_test(
      NAME "e2e_${EJEMPLO_NOMBRE}_llvm"
      COMMAND test_e2e
              $<TARGET_FILE:latino>
              "${EJEMPLO}"
              "${SALIDA_EXE_LLVM}"
              "${CMAKE_SOURCE_DIR}/runtime"
              llvm
    )

    if(EJEMPLO_NOMBRE STREQUAL "excepciones")
      add_test(
        NAME "e2e_excepciones_llvm_jit"
        COMMAND test_e2e
                $<TARGET_FILE:latino>
                "${EJEMPLO}"
                "${CMAKE_CURRENT_BINARY_DIR}/e2e_excepciones_llvm_jit"
                "${CMAKE_SOURCE_DIR}/runtime"
                llvm-jit
      )
    endif()
  endif()
endforeach()

# -----------------------------------------------------------------------
# Fase 20 — Suites de prueba de cobertura completa por librería
#
# Cada suite compila fragmentos .lat en tiempo de prueba, ejecuta el
# binario generado y compara la salida con los valores esperados.
# Argumentos: <compilador> <runtime_dir> <directorio_temporal>
# -----------------------------------------------------------------------

macro(add_suite20 TARGET)
  add_executable(${TARGET} ${TARGET}.cpp)
  add_test(
    NAME ${TARGET}
    COMMAND ${TARGET}
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}"
  )

  # Fase L11 (input/PLAN_LLVM.md): la misma suite (mismo ejecutable, ya
  # compilado arriba) contra --backend=llvm, vía el parámetro de backend
  # que test_harness.h acepta desde esa fase. Directorio temporal propio
  # (subcarpeta "llvm") para que los .lat/.exe que cada variante escribe con
  # el mismo nombre de caso no se pisen entre sí. Solo si LATINO_LLVM_BACKEND
  # está habilitado (Decisión 1 del plan).
  if(LATINO_LLVM_BACKEND)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/llvm")
    add_test(
      NAME ${TARGET}_llvm
      COMMAND ${TARGET}
              $<TARGET_FILE:latino>
              "${CMAKE_SOURCE_DIR}/runtime"
              "${CMAKE_CURRENT_BINARY_DIR}/llvm"
              llvm
    )
  endif()
endmacro()

add_suite20(test_funciones_base)
add_suite20(test_argumentos_opcionales_e2e)
add_suite20(test_funciones_anonimas_e2e)
add_suite20(test_macros_e2e)
add_suite20(test_hilos_e2e)
add_suite20(test_lib_cadena)
add_suite20(test_lib_lista)
add_suite20(test_lib_dic)
add_suite20(test_lib_mate)
add_suite20(test_lib_sis)
add_suite20(test_lib_archivo)

# Hallazgo de la auditoría de input/PLAN_LIBS.md: "paquete" (carga dinámica
# de bibliotecas nativas, Fase 16) no tenía ninguna prueba funcional --
# ejemplos/paquete_ejemplo.lat existe pero a propósito no llama
# paquete.cargar de verdad (no había ninguna .dll/.so real en el repo).
# Se agrega una biblioteca de prueba real (tests/fixtures/paquete_fixture.c)
# para cargar/llamar de punta a punta. No puede usar add_suite20 tal cual:
# necesita un argumento extra, la ruta de esa biblioteca ya compilada (ver
# tests/test_lib_paquete.cpp).
add_library(test_paquete_fixture SHARED
  fixtures/paquete_fixture.c
  ${CMAKE_SOURCE_DIR}/runtime/latino.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/paquete.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/dic.c
  ${CMAKE_SOURCE_DIR}/runtime/libs/lista.c
)
target_include_directories(test_paquete_fixture PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
set_target_properties(test_paquete_fixture PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)

add_executable(test_lib_paquete test_lib_paquete.cpp)
add_test(
  NAME test_lib_paquete
  COMMAND test_lib_paquete
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}"
          $<TARGET_FILE:test_paquete_fixture>
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/llvm")
  add_test(
    NAME test_lib_paquete_llvm
    COMMAND test_lib_paquete
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/llvm"
            $<TARGET_FILE:test_paquete_fixture>
            llvm
  )
endif()

add_suite20(test_incluir)
add_suite20(test_modulos_e2e)
add_suite20(test_modulos_multi)
add_suite20(test_poo_e2e)
add_suite20(test_genericos_e2e)
add_suite20(test_ffi_e2e)
add_suite20(test_ia_base_e2e)
add_suite20(test_lib_binario_e2e)
add_suite20(test_tensor_e2e)
# PLAN_IA.md (IA5): E2E de `serializacion` contra el fixture versionado en
# ejemplos/datos/ y casos de round-trip/corrupción en ambos backends.
add_executable(test_serializacion_e2e test_serializacion_e2e.cpp)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/serializacion_c")
add_test(
  NAME test_serializacion_e2e
  COMMAND test_serializacion_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}/serializacion_c"
          "${CMAKE_SOURCE_DIR}/ejemplos/datos"
          c
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/serializacion_llvm")
  add_test(
    NAME test_serializacion_e2e_llvm
    COMMAND test_serializacion_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/serializacion_llvm"
            "${CMAKE_SOURCE_DIR}/ejemplos/datos"
            llvm
  )
endif()
# PLAN_IA.md (IA7): E2E del tokenizer nativo y datasets Latina con el corpus
# versionado, lotes, barajado, división y errores capturables.
add_executable(test_ia_datos_e2e test_ia_datos_e2e.cpp)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ia_datos_c")
add_test(
  NAME test_ia_datos_e2e
  COMMAND test_ia_datos_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}/ia_datos_c"
          "${CMAKE_SOURCE_DIR}/ejemplos/datos"
          c
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ia_datos_llvm")
  add_test(
    NAME test_ia_datos_e2e_llvm
    COMMAND test_ia_datos_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/ia_datos_llvm"
            "${CMAKE_SOURCE_DIR}/ejemplos/datos"
            llvm
  )
endif()
# PLAN_IA.md (IA8): E2E del transformer propio y el muestreo contra el
# fixture versionado (logits/IDs de referencia offline), cache KV vs
# recalculo completo, round-trip de checkpoint y errores capturables.
add_executable(test_ia_transformer_e2e test_ia_transformer_e2e.cpp)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ia_transformer_c")
add_test(
  NAME test_ia_transformer_e2e
  COMMAND test_ia_transformer_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}/ia_transformer_c"
          "${CMAKE_SOURCE_DIR}/ejemplos/datos"
          c
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ia_transformer_llvm")
  add_test(
    NAME test_ia_transformer_e2e_llvm
    COMMAND test_ia_transformer_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/ia_transformer_llvm"
            "${CMAKE_SOURCE_DIR}/ejemplos/datos"
            llvm
  )
endif()
# PLAN_IA.md (IA9): E2E del entrenamiento de un transformer pequeno (Gate
# G3): perdida reproducible > final, checkpoint reanudable con estado del
# optimizador, generacion no vacia/determinista y gradientes por diferencias
# finitas.
add_executable(test_ia_entrenamiento_e2e test_ia_entrenamiento_e2e.cpp)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ia_entrenamiento_c")
add_test(
  NAME test_ia_entrenamiento_e2e
  COMMAND test_ia_entrenamiento_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}/ia_entrenamiento_c"
          "${CMAKE_SOURCE_DIR}/ejemplos/datos"
          c
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ia_entrenamiento_llvm")
  add_test(
    NAME test_ia_entrenamiento_e2e_llvm
    COMMAND test_ia_entrenamiento_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/ia_entrenamiento_llvm"
            "${CMAKE_SOURCE_DIR}/ejemplos/datos"
            llvm
  )
endif()
# PLAN_IA.md (IA10): inferencia Llama desde GGUF v3 (Gate G4): fixture
# diminuto versionado (llama_tiny.gguf), logits/generacion contra
# llama_ref.txt, cache KV incremental, tokenizador SPM simplificado,
# muestreo reproducible con ia.semilla y errores capturables.
add_executable(test_ia_llama_e2e test_ia_llama_e2e.cpp)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ia_llama_c")
add_test(
  NAME test_ia_llama_e2e
  COMMAND test_ia_llama_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}/ia_llama_c"
          "${CMAKE_SOURCE_DIR}/ejemplos/datos"
          c
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ia_llama_llvm")
  add_test(
    NAME test_ia_llama_e2e_llvm
    COMMAND test_ia_llama_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/ia_llama_llvm"
            "${CMAKE_SOURCE_DIR}/ejemplos/datos"
            llvm
  )
endif()
# PLAN_IA.md (IA4): con CBLAS activo, FFI directa a cblas_sgemm/dgemm/sdot
# con "externo enlazar" en ambos backends (los símbolos existen solo si el
# build se configuró con LATINO_CON_BLAS=ON).
if(LATINO_BLAS_ACTIVA)
  add_suite20(test_blas_e2e)
endif()
# PLAN_IA.md (IA11): E2E de librería nativa `http`, servidor JSON en
# biblioteca/ia/servidor.lat (puerto efímero) y matmul multihilo bit-exacto.
add_executable(test_http_e2e test_http_e2e.cpp)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/http_c")
add_test(
  NAME test_http_e2e
  COMMAND test_http_e2e
          $<TARGET_FILE:latino>
          "${CMAKE_SOURCE_DIR}/runtime"
          "${CMAKE_CURRENT_BINARY_DIR}/http_c"
          "${CMAKE_SOURCE_DIR}"
          c
)
if(LATINO_LLVM_BACKEND)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/http_llvm")
  add_test(
    NAME test_http_e2e_llvm
    COMMAND test_http_e2e
            $<TARGET_FILE:latino>
            "${CMAKE_SOURCE_DIR}/runtime"
            "${CMAKE_CURRENT_BINARY_DIR}/http_llvm"
            "${CMAKE_SOURCE_DIR}"
            llvm
  )
endif()
