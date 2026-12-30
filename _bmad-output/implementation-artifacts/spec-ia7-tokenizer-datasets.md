---
title: "IA7 - Tokenizer, datasets y carga por lotes"
type: "feature"
created: "2026-12-23"
status: "done"
baseline_commit: "fef6d07a7bb33755c61dcc74b115a4e6ddadfe6a"
review_loop_iteration: 0
context:
  - "{project-root}/input/PLAN_IA.md"
  - "{project-root}/runtime/libs/tokenizador.h"
  - "{project-root}/runtime/libs/tokenizador.c"
  - "{project-root}/biblioteca/ia/datos.lat"
  - "{project-root}/tests/test_lib_tokenizador.cpp"
  - "{project-root}/tests/test_ia_datos_e2e.cpp"
---

<frozen-after-approval reason="human-owned intent — do not modify unless human renegotiates">

## Intent

**Problem:** IA7 debe entregar el tokenizer BPE byte-level y la API Latina de datasets sobre el tensor/i32 existente, pero la implementación parcial aún no está completamente integrada ni probada de punta a punta.

**Approach:** Completar y cerrar la integración nativa y Latina, registrar el tokenizer en carga selectiva/ABI/E2E, corregir cualquier falla de C/LLVM/GC y verificar el corpus, datasets, lotes y errores de forma determinista.

## Boundaries & Constraints

**Always:**
- Mantener BPE byte-level UTF-8 seguro, round-trip exacto con acentos, emoji y bytes crudos.
- Validar tipos, formas, rangos y tamaños con errores lanzables/capturables.
- Serializar el estado LTOK en little-endian con carga validada y sin datos parciales.
- Mantener datos.lat monohilo y determinista usando ia.semilla/ia.permutacion.
- Registrar cada API nueva en los mecanismos existentes de librerías nativas, ABI LLVM y carga selectiva.
- Verificar C y LLVM; ejecutar la prueba directa sin fuga de memoria con Valgrind cuando esté disponible.

**Ask First:**
- Ninguna decisión adicional: el alcance está definido por IA7 en PLAN_IA.md.

**Never:**
- No añadir modelos, entrenamiento, HTTP, GGUF, dependencias de red o paquetes.
- No sustituir los kernels por bucles lentos en Latino.
- No ampliar la carga paralela a hilos en v1.
- No romper binario/tensor/serializacion/IA existentes.

## I/O & Edge-Case Matrix

| Scenario | Input / State | Expected Output / Behavior | Error Handling |
|----------|--------------|------------------------------|----------------|
| Tokenizer nuevo | Estado vacío | Vocabulario 256 y codificación byte-level | Vocabulario inválido/capturable |
| Entrenamiento | Corpus cadena/LAT_BYTES y vocabulario objetivo | Estado LTOK reproducible hasta el objetivo o agotamiento | Objetivo/UTF-8/tamaño/memoria inválidos |
| Codificación | Texto UTF-8 o bytes con NUL/no UTF-8 | Tensor i32 [n]; especiales coincidentes literalmente | Tipo/rango/estado corrupto lanzan excepción |
| Decodificación | Tensor i32/i64 o lista de ids | Texto o LAT_BYTES exactos | NUL, id fuera de rango y forma inválida son capturables |
| Guardar/cargar | Ruta LTOK válida/corrupta | Round-trip idéntico y archivo validado | Ausencia, truncado, firma/versión/corrupto lanzan excepción |
| Ventanas/lote | IDs y longitud/índices válidos | Tensor i32 [n,L] con x desplazado de y | Forma corta, índice fraccionario/fuera de rango |
| División/barajado | Conjunto con semilla y proporción | Orden reproducible y conjuntos no vacíos | n < 2/proporción inválida capturable |

</frozen-after-approval>

## Code Map

- `runtime/libs/tokenizador.h` / `runtime/libs/tokenizador.c` -- API, BPE, LTOK y validación nativa.
- `biblioteca/ia/datos.lat` -- corpus, ventanas, lotes, barajado, división y estadísticas.
- `include/librerias_nativas.h` -- registro/prefijo/dependencias de `tokenizador`.
- `src/analizador_semantico.cpp`, `src/compiler.cpp`, `src/compiler_llvm.cpp` -- reconocimiento/transpilación de llamadas.
- `src/invocador_c.cpp` -- carga selectiva y cierre de dependencias.
- `tools/abi_probe.c` -- símbolos visibles al backend LLVM.
- `CMakeLists.txt`, `tests/CMakeLists.txt` -- targets runtime y pruebas C/LLVM.
- `tests/test_lib_tokenizador.cpp`, `tests/test_ia_datos_e2e.cpp`, `ejemplos/ia_datos.lat` -- cobertura directa y E2E.

## Tasks & Acceptance

**Execution:**
- [x] Completar la integración de `tokenizador` en registro, semántico, generadores, carga selectiva, CMake, ABI y variantes E2E.
- [x] Registrar `test_ia_datos_e2e` y ejecutar el ejemplo `ejemplos/ia_datos.lat` en ambos backends.
- [x] Revisar y corregir el código de `runtime/libs/tokenizador.c` y `biblioteca/ia/datos.lat` ante fallos reales de GC, rangos, UTF-8 y formas.
- [x] Añadir o ajustar pruebas versionadas para corpus, round-trip, especiales, corrupción LTOK, lotes, barajado y división.
- [x] Actualizar el estado/estado documentado de IA7 en `input/PLAN_IA.md` solo después de obtener pruebas verdes.

**Acceptance Criteria:**
- Given un corpus UTF-8 con acentos/emoji, when se entrena y se guarda/carga, then codificar/decodificar produce el mismo texto y ids deterministas.
- Given bytes con NUL o no UTF-8, when se usa la API de bytes, then el round-trip es bit a bit y los errores de cadena son capturables.
- Given datasets válidos, when se generan ventanas, lotes, barajado y división, then las formas, desplazamientos y conteos coinciden con la semilla.
- Given entradas corruptas o fuera de rango, when se ejecuta IA7, then se lanza una excepción capturable sin crash ni dato parcial.
- Given C y LLVM habilitados, when corren las suites IA7 y el ejemplo E2E, then ambas variantes pasan.

## Spec Change Log

## Design Notes

La implementación parcial usa `LAT_BYTES` como estado opaco LTOK, conservado por el GC, y `LatTensor` i32 para ids. No existe carga paralela en esta fase: la política de lotes vive en Latino y el trabajo pesado en C.

## Verification

**Commands:**
- `cmake -S . -B build -G "Visual Studio 17 2022" -A x64`
- `cmake --build build --config Release`
- `ctest --test-dir build -C Release --output-on-failure -R "test_lib_tokenizador|test_ia_datos_e2e|test_librerias_nativas|e2e_ia_datos"`
- `cmake -S . -B build-llvm -G "Visual Studio 17 2022" -A x64 -DLATINO_LLVM_BACKEND=ON`
- `cmake --build build-llvm --config Release`
- `ctest --test-dir build-llvm -C Release --output-on-failure -R "test_lib_tokenizador|test_ia_datos_e2e|test_librerias_nativas|e2e_ia_datos"`

**Resultado observado:**
- Build C verde y 144 comprobaciones directas del tokenizer.
- `ctest` C: 4/4 tests IA7 seleccionados verdes.
- Build LLVM 18.1.6 verde y ABI/runtime regenerados.
- `ctest` LLVM: 6/6 tests IA7 seleccionados verdes, incluyendo ambas variantes de `test_ia_datos_e2e`.

## Suggested Review Order

**Validación y estado nativo**

- Valida UTF-8 real y rechaza NUL/bytes inválidos al decodificar texto.
  [`tokenizador.c:389`](../../runtime/libs/tokenizador.c#L389)

- Mantiene el estado LTOK serializable y visible a ambas variantes de backend.
  [`tokenizador.h:36`](../../runtime/libs/tokenizador.h#L36)

**Datos Latina**

- Rechaza proporciones NaN/infinitas antes de dividir datasets.
  [`datos.lat:175`](../../biblioteca/ia/datos.lat#L175)

- Expone ventanas, lotes, barajado determinista y estadísticas.
  [`datos.lat:69`](../../biblioteca/ia/datos.lat#L69)

**Pruebas y registro**

- Verifica 144 casos directos del tokenizer, incluidos errores y GC.
  [`test_lib_tokenizador.cpp:135`](../../tests/test_lib_tokenizador.cpp#L135)

- Registra y ejerce el flujo completo E2E en C y LLVM.
  [`test_ia_datos_e2e.cpp:50`](../../tests/test_ia_datos_e2e.cpp#L50)
