# Valores horneados para que el driver localice el compilador de C y el runtime.
if(MSVC)
  set(LATINO_CC_ESTILO "msvc")
  # CMAKE_GENERATOR_INSTANCE es la ruta de la instancia de VS (generador VS).
  set(LATINO_VSDEVCMD "${CMAKE_GENERATOR_INSTANCE}/Common7/Tools/VsDevCmd.bat")
else()
  set(LATINO_CC_ESTILO "gnu")
  set(LATINO_VSDEVCMD "")
endif()
set(LATINO_CC "${CMAKE_C_COMPILER}")
set(LATINO_RUNTIME_DIR "${CMAKE_SOURCE_DIR}/runtime")

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/config.h.in
               ${CMAKE_CURRENT_BINARY_DIR}/config.h @ONLY)

add_executable(latino
  main.cpp
  lexer.cpp
  ast.cpp
  ast_impresor.cpp
  parser.cpp
  impresor_fuente.cpp
  expandidor_macros.cpp
  analizador_semantico.cpp
  resolutor_modulos.cpp
  compiler.cpp
  fn_binaria.cpp
  recolector_variables.cpp
  invocador_c.cpp
  driver_compilacion.cpp
  ejecutor_proceso.cpp
  yaml_latino.cpp
  manifiesto.cpp
  manejador_paquetes.cpp
  manejador_paquetes_produccion.cpp
  banderas_compilacion.cpp
  cli_paquetes.cpp
  interpreter.cpp
)

target_include_directories(latino PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../include
  ${CMAKE_CURRENT_BINARY_DIR})

# PLAN_IA.md (IA4): si el build enlaza CBLAS dinámico, la DLL debe estar
# junto a latino.exe para que el cargador de Windows la resuelva.
latino_copiar_dll_blas(latino)

# Backend LLVM (ver input/PLAN_LLVM.md). Solo se agrega si el CMakeLists raíz
# encontró una instalación de LLVM 17.x compatible (LATINO_LLVM_BACKEND).
if(LATINO_LLVM_BACKEND)
  target_sources(latino PRIVATE compiler_llvm.cpp invocador_llvm.cpp
                               runtime_abi_llvm.cpp repl.cpp editor_linea.cpp
                               sesion_jit.cpp sesion_repl.cpp)
  target_compile_definitions(latino PRIVATE LATINO_CON_LLVM)
  # compiler_llvm.cpp incluye runtime/latino.h (extern "C") para reusar los
  # valores reales del enum LatTipo (LAT_NUMERO, ...) en vez de re-derivarlos
  # a mano -- ver Fase L4 de input/PLAN_LLVM.md.
  target_include_directories(latino PRIVATE ${LATINO_RUNTIME_DIR})

  # generated/runtime_abi.ll (Fase L2) debe existir antes de que latino.exe
  # lo importe en tiempo de ejecución (RuntimeAbiLLVM); no es una dependencia
  # de compilación de latino.exe, pero sí de su ejecución/pruebas.
  add_dependencies(latino latino_runtime_abi)

  # Componentes: los de la Fase L1 (construir un Module y emitir un objeto
  # nativo vía TargetMachine) + 'irreader' de la Fase L2 (importar
  # runtime_abi.ll) + 'orcjit' de la Fase L10 (modo --jit, llvm::orc::LLJIT)
  # + 'passes' de la Fase P5 (pipeline de IR del perfil produccion).
  llvm_map_components_to_libnames(LATINO_LLVM_LIBS
    core support nativecodegen native mc object target irreader orcjit passes)

  target_include_directories(latino PRIVATE ${LLVM_INCLUDE_DIRS})
  separate_arguments(LATINO_LLVM_DEFS NATIVE_COMMAND "${LLVM_DEFINITIONS}")
  target_compile_definitions(latino PRIVATE ${LATINO_LLVM_DEFS})
  target_link_libraries(latino PRIVATE ${LATINO_LLVM_LIBS})
  if(NOT WIN32)
    target_link_libraries(latino PRIVATE Threads::Threads)
  endif()

  # Fase L10 (Decisión 4): enlaza el runtime dinámico con latino. En
  # Linux/macOS ORC resuelve sus símbolos desde el proceso; en Windows lo
  # carga explícitamente desde junto al ejecutable.
  target_link_libraries(latino PRIVATE latino_runtime_estatico)

  # invocador_llvm.cpp necesita el nombre de archivo de la biblioteca para
  # cargarla explícitamente en Windows. $<TARGET_FILE_NAME:...> se resuelve
  # en tiempo de build.
  target_compile_definitions(latino PRIVATE
    LATINO_RUNTIME_ESTATICO_NOMBRE="$<TARGET_FILE_NAME:latino_runtime_estatico>")

  # Windows busca la DLL junto al .exe. Visual Studio coloca los targets en
  # árboles distintos, así que se copia junto al ejecutable para ORC.
  if(WIN32)
    add_custom_command(TARGET latino POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "$<TARGET_FILE:latino_runtime_estatico>"
              "$<TARGET_FILE_DIR:latino>"
      COMMENT "Fase L10: copiando latino_runtime_estatico junto a latino.exe (modo --jit)")
  endif()
endif()
