---
title: "IA6 - Autodiff, capas, perdidas y optimizadores para MLP"
type: "feature"
created: "2026-12-22"
status: "done"
review_loop_iteration: 0
baseline_commit: "a859154afc83f504d40ff1c08ce40b8fc80ad980"
context:
  - "{project-root}/input/PLAN_IA.md"
  - "{project-root}/runtime/libs/tensor.h"
  - "{project-root}/runtime/libs/tensor.c"
---

<frozen-after-approval reason="human-owned intent — do not modify unless human renegotiates">

## Intent

**Problema:** IA5 añadió formatos de serializacion y IA3/IA4 ya ofrecen tensores y operaciones básicas, pero falta una API de entrenamiento que pueda retropropagar gradientes y optimizar un MLP en Latino.

**Approach:** Implementar kernels nativos mínimos de gradiente en `tensor`, construir sobre ellos un grafo/tape Latino, añadir capas, pérdidas y optimizadores, y demostrar el gate G1 mediante un MLP sintético entrenado en C y LLVM.

## Boundaries & Constraints

**Always:**
- Extender `runtime/libs/tensor.{h,c}` con los nombres de retropropagacion exigidos por PLAN_IA.md.
- Mantener validacion de tipos, formas y memoria con excepciones capturables.
- Los modulos Latino viven en `biblioteca/ia/`.
- Usar inicializacion determinista con `ia.semilla`.
- Soportar serializacion/checkpoint de IA5 sin cambios incompatibles.
- Verificar C y LLVM; preservar el comportamiento de Tensor/IA existentes.

**Ask First:**
- Ninguna decision adicional: la especificacion completa el alcance definido por IA6.

**Never:**
- No añadir frameworks externos, CUDA, redes Python o dependencias de paquete.
- No ampliar IA6 a Transformer, datos externos, HTTP, GGUF o optimizadores no definidos.
- No reemplazar el kernel de tensor por formulas lentas implementadas solo en Latino.

## I/O & Edge-Case Matrix

| Scenario | Input / State | Expected Output / Behavior | Error Handling |
|----------|--------------|---------------------------|----------------|
| Gradiente MLP | Tensor f32/f64 y datos sintéticos | Retropropagacion numericamente estable y gradientes finitos | Lanzar excepcion ante forma/tipo incompatible |
| Verificacion de gradientes | Variable f64 con operaciones simples | Diferencia finita dentro de tolerancia | Reportar la diferencia maxima y fallo claro |
| Entrenamiento | MLP fijo, clasificacion 2–8 clases | Perdida disminuye y exactitud supera umbral train/test | Cancelar ante NaN, Inf o forma inesperada |
| SGD/Adam/AdamW | Parametros y gradientes | Actualizacion in-place, estado de momento valido | Recorte configurable y parametros invalidos capturables |
| Round-trip | Modelo entrenado, checkpoint IA5 | Recarga produce predicciones identicas | Cargar solo checkpoints compatibles |

</frozen-after-approval>

## Code Map

- `runtime/libs/tensor.h` / `runtime/libs/tensor.c` -- API y kernels nativos de Tensor; punto central de retropropagacion.
- `runtime/libs/ia.h` / `runtime/libs/ia.c` -- semilla/RNG determinista usada por las capas.
- `runtime/libs/serializacion.{h,c}` -- guardado/carga de pesos y checkpoints para el gate G1.
- `biblioteca/ia/autodif.lat` -- Variable, tape, gradiente, retropropagar y comprobacion finita.
- `biblioteca/ia/capas.lat` -- Densa, ReLU, Sigmoide, Tanh, Softmax, NormalizacionCapa y Secuencial.
- `biblioteca/ia/perdidas.lat` -- MSE y entropia cruzada.
- `biblioteca/ia/optimizadores.lat` -- SGD, Adam, AdamW y recorte de gradiente.
- `ejemplos/ia_mlp.lat` -- programa E2E que demuestra el gate G1.
- `ejemplos/datos/` -- fixture sintetico pequeno y archivos generados por la prueba.
- `tests/test_lib_tensor.cpp` -- pruebas unitarias C++ de los nuevos kernels.
- `tests/test_ia_mlp_e2e.cpp` / `tests/CMakeLists.txt` -- cobertura E2E C/LLVM del MLP y REPL si aplica.

## Tasks & Acceptance

**Execution:**
- [x] `runtime/libs/tensor.h`, `runtime/libs/tensor.c` -- añadir `matmul_retro_a/b`, `relu_retro`, `softmax_retro`, `entropia_cruzada_retro`, `normalizacion_capa`, `normalizacion_capa_retro` y `suma_total_retro` con soporte f32/f64 y vistas; validar errores.
- [x] `tools/abi_probe.c` -- referenciar los nuevos símbolos para que el backend LLVM conserve la ABI.
- [x] `biblioteca/ia/autodif.lat` -- implementar variables/tape, gradientes, retropropagacion y chequeo por diferencias finitas f64.
- [x] `biblioteca/ia/capas.lat` -- implementar constructores y forward de Densa/ReLU/Sigmoide/Tanh/Softmax/NormalizacionCapa/Secuencial.
- [x] `biblioteca/ia/perdidas.lat` -- implementar MSE y entropia cruzada con gradiente.
- [x] `biblioteca/ia/optimizadores.lat` -- implementar SGD con momento, Adam, AdamW y recorte de gradiente in-place.
- [x] `ejemplos/datos/` y `ejemplos/ia_mlp.lat` -- fixture semilla fija y entrenamiento MLP reproducible con umbrales documentados.
- [x] `tests/test_lib_tensor.cpp`, `ejemplos/ia_mlp.lat`, `tests/CMakeLists.txt` -- probar kernels, gradientes conocidos, entrenamiento, round-trip IA5 y E2E C/LLVM.

**Acceptance Criteria:**
- Given operaciones conocidas de matmul/ReLU/softmax/loss/normalizacion, when se consulta el gradiente analitico, then coincide con la referencia tolerada.
- Given un tensor f32/f64 mal formado o dtype incompatible, when se ejecuta un kernel de IA6, then se lanza una excepcion capturable sin datos parciales.
- Given el fixture sintético con semilla fija, when se entrena `ejemplos/ia_mlp.lat`, then la perdida baja y la exactitud supera los umbrales train/test.
- Given un modelo entrenado, when se guarda con IA5 y se recarga, then las predicciones son idénticas en C y LLVM.
- Given gradientes finitos f64, when se ejecuta `comprobar_gradientes`, then pasa dentro de la tolerancia definida por el test.

## Design Notes

Los kernels nativos reciben tensores crudos y devuelven tensores gradiente o contenedores compatibles con el runtime; el grafo/tape permanece en Latino. Las capas deben exponer `forward` y `retropropagar` de forma uniforme para permitir `Secuencial`. Los optimizadores actualizan los mismos tensores de parametros para conservar el modelo serializable por IA5.

## Spec Change Log

- Review finding (2026-12-22): sesgo omitido, gradientes MSE/CE sin escala entrante, normalizacion eps cero y formas invalidas.
  - Amendment: integrar sesgo en Densa, escalar backprops por gradiente entrante, exigir eps positivo y filas/columnas no vacias.
  - Known-bad state avoided: densas sin sesgo, NaN/Inf en normalizacion y gradientes de pérdidas incorrectos.
  - KEEP: kernels nativos, API Latino en diccionarios y gate MLP C/LLVM.

## Verification

**Commands:**
- `cmake --build build --config Release` -- expected: backend C y nuevas pruebas compilan.
- `cmake --build build-llvm --config Release` -- expected: backend LLVM y ABI compilan.
- `ctest --test-dir build -C Release --output-on-failure -R "test_lib_tensor|test_ia_mlp_e2e"` -- expected: suites IA6 verdes.
- `ctest --test-dir build-llvm -C Release --output-on-failure -R "test_lib_tensor|test_ia_mlp_e2e"` -- expected: suites IA6 y variantes `_llvm` verdes.

**Manual checks (if no CLI):**
- Ejecutar `latino ejemplos/ia_mlp.lat` con C y LLVM y confirmar perdida decreciente, exactitud y salida reproducible.

**Resultado observado:**
- `test_lib_tensor` verde en C y LLVM.
- `ejemplos/ia_mlp.lat` ejecutado con C y LLVM produjo `cierto`, `cierto`, `cierto` en el gate final.

## Suggested Review Order

**Retropropagación nativa**

- Valida formas, tipos y gradientes de matmul antes de calcular derivadas.
  [`tensor.c:1134`](../../runtime/libs/tensor.c#L1134)

- Evita eps cero/vacíos y conserva estabilidad en normalización y softmax.
  [`tensor.c:1301`](../../runtime/libs/tensor.c#L1301)

**API Latino de autodiff y capas**

- Escala pérdidas por gradiente entrante y conserva el tape dinámico.
  [`autodif.lat:24`](../../biblioteca/ia/autodif.lat#L24)

- Aplica sesgo a Densa y rechaza tipos de capa desconocidos.
  [`capas.lat:13`](../../biblioteca/ia/capas.lat#L13)

- Implementa SGD/Adam/AdamW sobre parámetros tensoriales.
  [`optimizadores.lat:1`](../../biblioteca/ia/optimizadores.lat#L1)

**Gate y ABI**

- Verifica kernels de retropropagación y edge cases en C++.
  [`test_lib_tensor.cpp:620`](../../tests/test_lib_tensor.cpp#L620)

- Demuestra pérdida, exactitud y round-trip en C y LLVM.
  [`ia_mlp.lat:1`](../../ejemplos/ia_mlp.lat#L1)
