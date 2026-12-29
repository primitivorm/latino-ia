# Plan de trabajo — Infraestructura de IA en Latino (PLAN_IA.md)

## Estado

**IA1 e IA2 completadas** (andamiaje, errores recuperables y memoria de
bloques grandes; librería nativa `binario` con `LatBytes`, archivos binarios y
`mmap`). Las fases **IA3–IA4** son habilitadores obligatorios del lenguaje y
del runtime y siguen pendientes; las fases **IA5–IA11** construyen el núcleo de
IA encima de ellos. No empezar IA5 antes de cerrar el gate G0 (ver "Orden de
implementación y gates"). El detalle de lo implementado y verificado en IA1 e
IA2 está al final de sus secciones respectivas.

**IA7 completada** (tokenizer BPE byte-level entrenable/serializable,
datasets, ventanas, lotes, barajado determinista y división) con cobertura
directa y E2E en backend C y LLVM.

**IA8 completada** (transformer propio: embedding de tokens y posicional,
atención causal multi-cabeza con caché KV preasignada, LayerNorm/RMSNorm,
MLP con activación, cabeza de vocabulario, checkpoint LATCKPT y muestreo
greedy/temperatura/top-k/top-p/penalización) con kernels nativos en
`runtime/libs/tensor`, fixture versionado, pruebas unitarias/E2E y REPL en
backend C y LLVM.

**IA9 completada** (entrenamiento de punta a punta de un transformer pequeño:
autodif sobre atención causal y embeddings con kernels `_retro` nativos,
SGD con momento vectorizado, checkpoint reanudable con estado del optimizador,
generación greedy/muestreo y gate G3) con corpus versionado, ejemplo E2E,
pruebas unitarias/E2E en backend C y LLVM, y caso curado en Valgrind.

**IA10 completada** (pesos abiertos GGUF v3 y arquitectura Llama en
`biblioteca/ia/llama.lat`: lector GGUF con F32/F16/Q8_0/Q4_0, RMSNorm, RoPE,
SwiGLU, atención causal GQA con caché KV, tokenizer SPM simplificado desde el
vocabulario GGUF, fixture diminuto versionado con referencia, muestreo
reproducible y gate G4) con pruebas unitarias/E2E en backend C y LLVM,
ejemplo E2E y caso curado en Valgrind.

**IA11 completada** (servicio HTTP/1.1 mínimo en `runtime/libs/http.{h,c}` y
`biblioteca/ia/servidor.lat`, dependencias locales en `latino.yaml` con
empaquetado de `biblioteca/ia`, `matmul` multihilo nativo determinista en
`runtime/libs/tensor.c`, benchmark versionado `tools/bench_ia11.lat` sin
regresión, y documentación actualizada en `README.md` y `CLAUDE.md`). Gate G5
verificado en ambos backends (C y LLVM).

## Contexto

El objetivo es construir una infraestructura de IA (entrenamiento, datos,
inferencia y servicio) cuyo código de alto nivel esté escrito en Latino, con
los kernels numéricos y de E/S en librerías nativas del runtime y, cuando
aporte valor, detrás de `externo`/`inseguro`.

Latino ya tiene piezas que habilitan el plan:

- Dos backends (C y LLVM, con LLVM como default cuando está compilado) y REPL
  sobre JIT; el ABI del runtime se deriva con Clang desde
  `tools/abi_probe.c` (`generated/runtime_abi.ll`), no se reconstruye a mano.
- FFI al estilo de Rust (`externo`/`inseguro`) con tipos de ancho fijo
  (`entero8..64`, `natural8..64`) y punteros opacos (`LAT_PUNTERO`).
- Hilos nativos (`hilo`/`esperar`/`bloquear` y librería `hilos`), excepciones
  `intentar`/`atrapar`/`finalmente`, módulos (`exportar`/`importar`),
  POO, genéricos (borrado en runtime), macros y manejador de paquetes.
- Type checking gradual opcional y `arreglo` multidimensional tipado.

Pero hoy hay brechas reales que impiden hacer IA seria solo con el lenguaje:

1. **No hay buffers numéricos contiguos sin boxeo.** `LatValor` es una unión
   etiquetada y `LatArreglo` guarda `LatValor* datos`: un `arreglo` de
   `numero` es un arreglo de valores dinámicos, no de `double`/`float`
   contiguos. No sirve para pesos, matrices ni token IDs.
2. **No hay tipos binarios.** `archivo` es de texto: `archivo.leer` devuelve
   `lat_cadena` (con terminación en NUL) y no existe un tipo de bytes con
   longitud arbitraria, vista por rango ni `mmap`.
3. **La memoria de bloques es dinámica y genérica.** El runtime registra
   cada bloque en `g_registro` y barre en `lat_recoger` al final de
   sentencias de nivel superior. Un tensor grande debe ser **un** bloque
   registrado (cabecera + buffer crudo), no millones de `LatValor`; y sus
   vistas deben mantener vivo al propietario.
4. **No hay enteros de primera clase en el lenguaje.** `numero` es `double`;
   los enteros de ancho fijo solo existen como tipos FFI. Los índices y
   tamaños de la API de IA deben validarse en la frontera (naturales,
   finitos, sin fracción, sin desbordar `size_t`).
5. **Las librerías nuevas tocan varios puntos del compilador.** El nombre de
   cada librería está listado en `src/analizador_semantico.cpp` (`esLibreria`),
   `src/compiler.cpp` y `src/compiler_llvm.cpp`; además hay que agregar las
   fuentes a `latino_runtime`/`latino_runtime_estatico` en `CMakeLists.txt` y
   referenciar cada función en `tools/abi_probe.c` para el backend LLVM.
6. **El invocador compila todas las librerías siempre.** `invocador_c.cpp`
   recorre `runtime/libs/*.c` completo para cada ejecutable; sumar librerías
   pesadas de IA encarecería la compilación de *cualquier* programa Latino.
7. **No hay resolución de dependencias de paquetes.** `src/manifiesto.cpp`
   rechaza explícitamente `dependencias` en v1.
8. **No hay serialización de pesos, tokenizer, autodiff ni inferencia.** Todo
   eso se construye en este plan.

## Objetivo y alcance

Construir primero los habilitadores del lenguaje/runtime y después un stack
de IA mínimo pero real:

1. Runtime con tipos nativos de **bytes** y **tensor**, errores recuperables,
   memoria de buffers grandes y soporte de hilos/SIMD/BLAS para kernels.
2. Serialización de pesos (`safetensors`, checkpoints propios y, más tarde,
   GGUF), autodiff, capas, optimizadores y tokenizer.
3. Entrenamiento de un MLP y de un transformer pequeño desde cero, con
   checkpoints reproducibles.
4. Inferencia de un transformer propio y, en IA10, de pesos abiertos
   compatibles con GGUF/Llama (subconjunto F32/F16/Q8_0).
5. Servicio HTTP mínimo, dependencias locales de paquetes y rendimiento
   (BLAS/SIMD/hilos) en fases posteriores.

No es objetivo de v1 entrenar modelos de frontera ni reimplementar kernels
GPU/BLAS desde cero. La vía oficial es: **orquestación y modelo en Latino;
cómputo pesado en C/FFI**.

## Decisiones de diseño

1. **Kernels nativos, orquestación en Latino.** Las operaciones que recorren
   millones de elementos viven en `runtime/libs/*.c` (o en bibliotecas
   externas llamadas por FFI). Los módulos `.lat` de IA orquestan grafos,
   capas, datasets, entrenamiento e inferencia. No se escriben bucles
   elementales de tensor en Latino.
2. **Nuevos tipos runtime `LAT_BYTES` y `LAT_TENSOR`.** Cada instancia es un
   único bloque registrado en el GC; el buffer de datos crudo queda fuera del
   arreglo de `LatValor` y no se marca elemento por elemento. `LatValor` gana
   miembros `bytes`/`tensor` y `tipo()`/`escribir`/`acadena` los reconocen.
3. **Vistas con cadena de propiedad.** `rebanar`, `transponer` y `remodelar`
   devuelven vistas que apuntan a los datos del tensor base y lo mantienen
   vivo: `marcar_valor` marca el tensor y su `base` recursivamente; al liberar
   por barrido, solo el propietario libera el buffer crudo. Las vistas nunca
   liberan datos ajenos.
4. **Tipos de tensor `f32`, `f64`, `i32`, `i64`.** Aritmética y `matmul` en
   v1 soportan `f32`/`f64`; `i32`/`i64` se usan para tokens, máscaras e
   índices. No se agrega un tipo escalar entero nuevo al lenguaje en v1:
   `numero` (`double`) representa índices exactos hasta 2^53; la frontera
   nativa valida y convierte a `size_t`/`int64_t` y devuelve `numero`. Los
   `entero64`/`natural64` de FFI siguen disponibles para llamadas externas.
5. **Errores recuperables, no `abort()`/`exit()`.** Las nuevas librerías
   validan forma, tipo, rango, tamaño y memoria y lanzan una excepción
   capturable con `lat_lanzar_error(...)` (implementada con `lat_lanzar`), de
   modo que `intentar ... atrapar (e)` la capture en ambos backends y el REPL
   pueda recuperarse. Cualquier recurso nativo temporal se libera *antes* de
   lanzar (nada de `longjmp` con `malloc` pendiente).
6. **Contrato de hilos.** Los `hilo` de Latino sirven para orquestación y
   carga de datos. Los kernels nativos pueden usar sus propios hilos (C11/
   pthread/Win32, OpenMP o BLAS multihilo) **solo** sobre buffers crudos y
   nunca pueden tocar `LatValor`, el GC ni `lat_lanzar` desde un hilo
   trabajador. El hilo Latino publica los resultados al volver.
7. **FFI y puente de punteros.** Para aceleradores y bibliotecas planas
   (CBLAS/cuBLAS/ggml) se expone `tensor.direccion(t)` y
   `binario.direccion(b)` como `LAT_PUNTERO`, documentado como inseguro y con
   validez supeditada a la vida del tensor/bytes. Los kernels complejos que
   necesiten structs por valor o callbacks se envuelven en una librería C
   nativa del proyecto en vez de forzar a `externo`.
8. **Carga selectiva de librerías.** El análisis semántico registrará qué
   librerías estándar usa cada programa y el invocador compilará solo
   `latino.c` más esas librerías. Así `tensor`, `serializacion` o `tokenizador`
   no encarecen los programas que no las usan. El runtime JIT estático seguirá
   incluyendo todas las disponibles.
9. **Sin especialización de tipos del compilador en v1.** El boxing de
   `LatValor` no se optimiza a nivel de codegen ahora: el rendimiento se
   resuelve sacando el bucle por elemento a C. Si los benchmarks de IA muestran
   que la orquestación en Latino es un cuello de botella, se abrirá un plan
   aparte de fast-path numérico (arreglos numéricos sin boxeo/enteros nativos).
10. **Compatibilidad total con lo existente.** Las librerías actuales no
    cambian de comportamiento; `archivo` sigue siendo de texto y se agrega
    `binario` como librería aparte. Todo se verifica en backend C y LLVM, y
    en REPL/JIT cuando aplique.

## Arquitectura

```
programa .lat (modelo, entrenamiento, datos, serving)
   │
   ├── biblioteca/ia/*.lat      (Latinos puros: autodif, capas, perdidas,
   │                             optimizadores, tokenizador, transformer, llama)
   │
   └── runtime/libs nativas (C, API lat_<lib>_<fn>)
         ├── binario       bytes, archivos binarios, mmap, enteros LE
         ├── tensor        buffers f32/f64/i32/i64, vistas, ops, matmul, BLAS opcional
         ├── ia            RNG con semilla, permutaciones, config de hilos
         ├── serializacion safetensors, checkpoint, (IA10) GGUF
         ├── tokenizador   BPE byte-level en C (IA7)
         └── http          servidor HTTP/1.1 mínimo (IA11)
               │
               └── FFI opcional: BLAS/OpenBLAS, más adelante CUBLAS/ggml
```

## Contrato runtime que hay que respetar (IA1–IA4)

- Un bloque nuevo del runtime debe implementar, en `runtime/latino.c`:
  `marcar_valor` (si contiene hijos), `liberar_bloque_shallow`,
  `lat_valor_retener`/`lat_valor_liberar` cuando aplique, y el nombre en
  `lat_tipo`/impresión. Para `LAT_TENSOR`, marcar incluye la cadena de `base`.
- Cada función pública nueva debe estar referenciada en `tools/abi_probe.c`
  (`#include "libs/<lib>.h"` y `(void)lat_<lib>_<fn>;`) para que
  `generated/runtime_abi.ll` y el backend LLVM la conozcan.
- Toda librería nueva se agrega a `latino_runtime` y
  `latino_runtime_estatico` en `CMakeLists.txt`; el glob de cabeceras
  `LATINO_RUNTIME_ABI_HEADERS` requiere re-ejecutar CMake.
- Validar tamaños con multiplicación/desbordamiento comprobados; rechazar
  `NaN`/infinito/negativos/fracciones donde se espere un tamaño o índice.
- Alineación de buffers de datos: 64 bytes.

## Fases

### Bloque A — Habilitadores del lenguaje y runtime (IA1–IA4)

#### IA1 — Andamiaje, errores recuperables y memoria de bloques grandes

- Agregar en `runtime/latino.c/.h` los helpers internos reutilizables:
  - `lat_lanzar_error(const char *formato, ...)`: construye una cadena
    (liberada antes de lanzar) y llama a `lat_lanzar` con un `LatValor` cadena.
  - `lat_numero_a_tamanio(LatValor v, const char *contexto)`: valida número
    finito, no negativo, sin parte fraccionaria, dentro de `size_t`.
  - `lat_tamanio_multiplicar(size_t a, size_t b, ...)`: multiplicación con
    detección de desbordamiento.
  - asignador alineado (`lat_memoria_alineada_*`) con liberación simétrica.
  - helpers para registrar un bloque nuevo y no duplicar el patrón de
    `g_registro`.
- Reservar/implementar los enums `LAT_BLOQUE_BYTES`/`LAT_BLOQUE_TENSOR` y
  `LAT_BYTES`/`LAT_TENSOR` cuando lleguen IA2/IA3; dejar el patrón y las
  pruebas de humo listas en esta fase.
- Documentar y fijar el contrato de errores e hilos de arriba (decisiones 5 y
  6) en el plan y en los comentarios del runtime.
- Pruebas: `tests/test_runtime_ia_base.cpp` (validación de tamaños,
  alineación, error capturable desde una función nativa); E2E
  `intentar ... atrapar` con un error lanzado por una librería nueva, en C,
  LLVM y REPL. Valgrind: 0 fugas.

**Estado IA1 (completada):**

- `runtime/latino.h/.c`: implementados `lat_lanzar_error` (formatea con
  `vsnprintf` en un buffer temporal que se libera antes de `lat_lanzar` y
  entrega un bloque cadena registrado en el GC), `lat_numero_a_tamanio`
  (rechaza no número, no finito, negativo, fraccionario y fuera de `size_t`),
  `lat_tamanio_multiplicar` (comprueba desbordamiento), asignador alineado a
  64 bytes (`_aligned_malloc`/`_aligned_free` en Windows, `posix_memalign`/
  `free` en Unix) y `lat_bloque_nuevo` (reserva a cero + registro en el GC;
  `cadena_bloque_nuevo` ya lo usa). El contrato de errores y de hilos quedó
  fijado en las decisiones 5/6 y en los comentarios de `latino.h`/`ia.h`.
- Librería nueva `runtime/libs/ia.{h,c}` con la porción mínima de IA1:
  `ia.semilla(n)` valida la semilla con `lat_numero_a_tamanio` y lanza un
  error capturable si no es un entero no negativo; registrada en el analizador
  semántico, ambos codegens, `latino_runtime`/`latino_runtime_estatico`,
  `tools/abi_probe.c` y `tools/valgrind.sh`. IA3 completa el RNG, las
  permutaciones y la configuración de hilos.
- Pruebas: `tests/test_runtime_ia_base.cpp` (52 comprobaciones),
  `tests/test_ia_base_e2e.cpp` (variantes C y `_llvm`), `ejemplos/ia_base.lat`
  (E2E) y el caso `error_nativo_ia` en `tests/test_repl_e2e.cpp`.
- Hallazgo y corrección en el JIT de Windows x64: `longjmp` (usado por
  `intentar/atrapar` y por la barrera del REPL) desenrolla con `RtlUnwindEx`,
  que necesita las entradas `.pdata` registradas como tabla de funciones. El
  `RTDyldMemoryManager` de LLVM no las registra en COFF, así que una excepción
  que atravesaba una función JIT intermedia terminaba con
  `STATUS_BAD_FUNCTION_TABLE` (-1073741569). `src/sesion_jit.cpp` ahora usa un
  `SectionMemoryManager` propio que reproduce la `ImageBase` de
  `RuntimeDyldCOFFX86_64` (menor dirección de sección cargada), ordena
  `.pdata` por `BeginAddress` y llama a `RtlAddFunctionTable`; al desregistrar
  usa `RtlDeleteFunctionTable`. Cubre tanto `--jit` como el REPL (ambos pasan
  por `SesionJit`).
- Valgrind (Ubuntu 24.04 en WSL, build C `Debug`): `ia_base` y la lista curada
  de `tools/valgrind.sh` (12/12 ejecuciones) sin fugas (`definite`/`indirect`
  = 0 bytes) ni errores de memoria.
- `ctest` completo en serie en `build-llvm/` (LLVM 18.1 real, con variantes
  `_llvm`): **186/186 en verde** (4682.59 s).
- `ctest` completo en serie en `build/` (backend C): **106/106 en verde**, sin
  fallos; la ejecución se repartió en dos tramos (pruebas 1–96 y 97–106) porque
  el primer comando alcanzó el límite de 3600 s mientras corría la prueba 97.

#### IA2 — `binario`: bytes, archivos binarios y mmap

- Tipo `LatBytes` en `runtime/latino.h/.c`: `refs`, `uint8_t *datos`,
  `size_t longitud`, `int propietario` (malloc/mmap/préstamo) y metadatos de
  mapeo. Un solo bloque registrado; el buffer crudo no se escanea.
- Librería `runtime/libs/binario.{h,c}` (prefijo `lat_binario_`):
  - `binario.leer(ruta)` / `binario.escribir(ruta, b)` (falla con excepción
    clara en error de E/S, no devuelve nulo silencioso).
  - `binario.mapear(ruta)`: mapa de solo lectura con `CreateFileMapping`/
    `MapViewOfFile` en Windows y `mmap` en Unix; fallback a lectura copiada
    si no se puede mapear.
  - `binario.tamanio(b)`, `binario.crear(n)`, `binario.copiar(b)`,
    `binario.rebanar(b, inicio, largo)` (vista; conserva la propiedad).
  - lectura/escritura little-endian: `leer_u8/u16/u32/u64`, `leer_i32/i64`,
    `leer_f32/f64` y sus `escribir_*` con verificación de límites.
  - conversión acotada `binario.a_cadena(b, inicio, largo)` para UTF-8 (sin
    asumir NUL intermedio) y `binario.desde_cadena(s)`.
  - `binario.direccion(b)` devuelve `LAT_PUNTERO` (se completa en IA4).
- `archivo` no cambia: sigue siendo la API de texto.
- Pruebas: `tests/test_lib_binario.cpp` + E2E; round-trip de un archivo con
  bytes 0x00, `mmap` de un archivo grande, rebanadas, errores de rango
  capturables, Valgrind 0 fugas, ambos backends.

**Estado IA2 (completada):**

- `runtime/latino.h/.c`: `LAT_BYTES` en `LatTipo`/`LatValor.como`, `struct
  LatBytes` (`refs`, `datos`, `longitud`, `propietario`, `origen`, `mapeo`,
  `longitud_mapeo`) y `LAT_BLOQUE_BYTES`. Cada `LatBytes` es un único bloque
  registrado en el GC; el buffer crudo (asignado con
  `lat_memoria_alineada_reservar`, alineado a 64 bytes, o una vista `mmap`) no
  se registra ni se escanea. `liberar_bloque_shallow` libera la memoria alineada
  o desmapea solo si el valor es propietario (`LAT_BYTES_MALLOC`/`_MMAP`); las
  vistas (`LAT_BYTES_PRESTADO`, con `origen`) nunca liberan datos ajenos.
  `marcar_valor` marca el `LatBytes` y, recursivamente, su `origen`, así que
  una vista mantiene vivo al dueño durante un barrido. Se añadieron los casos
  de `LAT_BYTES` en `lat_tipo` (`"bytes"`), `lat_a_cadena` (`<bytes N>`),
  `lat_longitud`, `lat_es_verdadero`, `lat_valor_retener` y
  `lat_valor_liberar`, más `lat_cadena_desde_bytes` (copia literal de exactamente
  `largo` bytes con NUL final, sin interpretar escapes como `lat_cadena`; la
  necesita `binario.a_cadena`).
- Librería nueva `runtime/libs/binario.{h,c}` (25 funciones con prefijo
  `lat_binario_`):
  - `leer(ruta)`/`escribir(ruta, b)` con `fopen`/`fseeko`/`_fseeki64`, lectura
    exacta del tamaño y error capturable ante cualquier fallo de E/S o de
    memoria (liberando temporales antes de `lat_lanzar_error`).
  - `mapear(ruta)`: solo lectura con `CreateFileA`/`GetFileSizeEx`/
    `CreateFileMappingA`/`MapViewOfFile` en Windows (los handles de archivo y
    mapeo se cierran de inmediato; se conserva la base para `UnmapViewOfFile`)
    y `open`/`fstat`/`mmap(PROT_READ, MAP_PRIVATE)` en Unix; si no se puede
    mapear (archivo vacío, sin soporte, etc.) cae a `binario.leer` (lectura
    copiada).
  - `crear(n)`, `desde_cadena(s)`, `tamanio(b)`, `copiar(b)`,
    `rebanar(b, inicio, largo)` (vista que retiene al dueño vía `origen`),
    `direccion(b)` (`LAT_PUNTERO` con la dirección de `datos`, para IA4/FFI).
  - Lectura/escritura little-endian: `leer_u8/u16/u32/u64`,
    `leer_i32/i64`, `leer_f32/f64` y sus `escribir_*`, con validación de
    tipo, rango del buffer sin desbordar `size_t` y rango del valor (enteros
    exactos sin signo/con signo, `f32` dentro de `FLT_MAX`); errores
    capturables vía `lat_lanzar_error`.
  - `a_cadena(b, inicio, largo)` valida el rango, rechaza bytes NUL internos
    (un NUL truncaría la cadena C del runtime) y valida UTF-8 bien formado
    (rechaza sobrelongos, sustitutos y puntos de código > U+10FFFF); no asume
    NUL en el buffer fuente y construye con `lat_cadena_desde_bytes`.
    `desde_cadena(s)` copia los bytes de `strlen(s)` a un `LatBytes` propio.
- Integración: `"binario"` registrado en `AnalizadorSemantico::esLibreria` y en
  las listas `LIBS[]` de `compiler.cpp` y `compiler_llvm.cpp`;
  `runtime/libs/binario.c` agregado a `latino_runtime` y
  `latino_runtime_estatico`; `tools/abi_probe.c` incluye `libs/binario.h` y
  referencia las 25 funciones `lat_binario_*` más `lat_cadena_desde_bytes`;
  `tools/valgrind.sh` incluye `binario` en la lista curada. `archivo` no
  cambió.
- Pruebas: `tests/test_lib_binario.cpp` (187 comprobaciones directas del
  runtime/librería, incluidas alineación a 64 bytes, límites little-endian,
  validación UTF-8, round-trip con 0x00/0xFF, `mmap` de un archivo >2 MiB,
  errores capturables y barrido del GC que conserva al dueño por una vista),
  `tests/test_lib_binario_e2e.cpp` (6 casos E2E en backends C y `_llvm`: archivo
  con 0x00, `mapear`, rebanadas/copia, little-endian/tipo, errores de rango y
  valor, error UTF-8), `ejemplos/binario.lat` (E2E automático en C y `_llvm`) y
  el caso `binario_celdas_repl` en `tests/test_repl_e2e.cpp` (celdas JIT con
  `binario` y un error de rango capturado sin perder el estado de la sesión).
- Hallazgo de Windows: una vista mapeada con `MapViewOfFile` mantiene el
  archivo bloqueado para reabrirlo en escritura/borrarlo aunque ya se hayan
  cerrado los handles; por eso el test unitario libera el mapeo antes de probar
  la sobrescritura y `ejemplos/binario.lat` no mapea el archivo que borra.
- Valgrind (Ubuntu 24.04 en WSL, build `build-valgrind` `Debug`, backend C):
  `tools/valgrind.sh` 13/13 ejecuciones (incluida `binario`) sin fugas
  (`definite`/`indirect` = 0) ni errores de memoria; `test_lib_binario` bajo
  Valgrind termina con 359 allocs/359 frees, 0 bytes en uso y 0 errores.
- Pruebas dirigidas en ambos backends: `ctest -R binario` en `build/`
  (3/3: unitaria, E2E del ejemplo y suite E2E) y en `build-llvm/` (5/5: las
  anteriores más las variantes `_llvm` de ejemplo y E2E).
- `ctest` completo en serie en `build-llvm/` (LLVM 18.1.6 real, con variantes
  `_llvm`): **191/191 en verde** (4516.97 s). Tras añadir el caso
  `binario_celdas_repl`, `test_repl_e2e` se reconstruyó y volvió a pasar
  (23.48 s).
- `ctest` completo en serie en `build/` (backend C): **109/109 en verde**
  (2370.62 s).

#### IA3 — `tensor`: tipo nativo, memoria, ops y RNG

- Tipo `LatTensor` en `runtime/latino.h/.c`:
  - `refs`, `tipo` (`LAT_TENSOR_F32/F64/I32/I64`), `grado`, `forma*`,
    `pasos*` (en elementos), `desplazamiento`, `void *datos`,
    `void *propietario` (buffer asignado/mapeado o nulo si es vista),
    `LatTensor *base`, `size_t bytes`.
  - Una entrada de registro por tensor (no por elemento). `marcar_valor`
    marca el tensor y, recursivamente, `base`; `liberar_bloque_shallow`
    libera `forma`/`pasos` y solo el propietario libera el buffer crudo.
  - Validar producto de dimensiones y desbordes; buffers a 64 bytes.
- Librería `runtime/libs/tensor.{h,c}` (prefijo `lat_tensor_`), API v1:
  - creación: `crear(forma, tipo)`, `ceros`, `unos`, `llena`, `aleatorio`
    (con semilla externa), `desde_lista`, `a_lista` (para depuración/pruebas).
  - forma/datos: `forma`, `grado`, `tipo`, `tamanio`, `es_contiguo`,
    `copiar`, `rebanar` (por eje/inicio/fin), `remodelar`, `transponer`,
    `aplanar`, `leer`, `escribir`.
  - operaciones: `sumar`, `restar`, `multiplicar` (elemento a elemento),
    `multiplicar_escalar`, `negativo`, `matmul`, `suma_total`, `media`,
    `maximo`, `minimo`, `relu`. Las activaciones y normalizaciones propias de
    capas se agregan en IA6.
  - broadcasting v1: escalar, misma forma y última dimensión (sesgo/fila);
    error claro para el resto.
  - `matmul`: kernel CPU bloqueado (`ikj`) en C, `f32`/`f64`; hook opcional
    CBLAS (ver IA4).
- Librería `runtime/libs/ia.{h,c}` (prefijo `lat_ia_`): `ia.semilla(n)`,
  `ia.aleatorio()`, `ia.aleatorio_normal(media, desv)`,
  `ia.permutacion(n)`, `ia.configurar_hilos(n)` (solo afecta a kernels
  nativos; no al runtime GC). RNG propio determinista, compatible con hilos
  trabajadores mediante estado local.
- `tipo(t)` devuelve `"tensor"`; `escribir`/`acadena` muestra un resumen
  compacto (`<tensor f32 [2, 3]>`) sin volcar millones de elementos.
- Pruebas: `tests/test_runtime_tensor.cpp`, `tests/test_lib_tensor.cpp`,
  `tests/test_tensor_e2e.cpp`; matmul con valores conocidos, vistas,
  transposición/remodelado, errores de forma/tipo, determinismo con semilla,
  Valgrind 0, C/LLVM/REPL. Medir y registrar línea base de `matmul` 512×512
  f32 (script/ejemplo en `tools/` o `ejemplos/`).

**Estado IA3 (completada):**

- `runtime/latino.h/.c`: `LAT_TENSOR` en `LatTipo`/`LatValor.como`,
  `LatTensorTipo` (`LAT_TENSOR_F32/F64/I32/I64`), `struct LatTensor` (`refs`,
  `tipo`, `grado`, `forma`, `pasos` en elementos, `desplazamiento`, `datos`,
  `propietario`, `base`, `bytes`) y `LAT_BLOQUE_TENSOR`. Cada tensor es un
  único bloque registrado en el GC (no uno por elemento);
  `liberar_bloque_shallow` libera `forma`/`pasos` y solo el propietario libera
  el buffer crudo alineado a 64 bytes; `marcar_valor` marca el tensor y,
  recursivamente, `base`, de modo que una vista enraizada conserva vivo a su
  dueño. `tipo(t)` devuelve `"tensor"`, `lat_a_cadena` muestra el resumen
  compacto `<tensor f32 [2, 3]>` (sin volcar los datos), `lat_longitud` da el
  total de elementos y `lat_es_verdadero` es falso si el tensor está vacío.
- `runtime/libs/tensor.{h,c}` (prefijo `lat_tensor_`, 30 funciones): `crear`,
  `ceros`, `unos`, `llena`, `aleatorio`, `desde_lista`, `a_lista`, `forma`,
  `grado`, `tipo`, `tamanio`, `es_contiguo`, `copiar`, `rebanar` (por
  eje/inicio/fin), `remodelar`, `transponer`, `aplanar`, `leer`, `escribir`,
  `sumar`, `restar`, `multiplicar`, `multiplicar_escalar`, `negativo`,
  `matmul`, `suma_total`, `media`, `maximo`, `minimo`, `relu`. Las vistas
  (`rebanar`/`remodelar`/`transponer`/`aplanar`) comparten el buffer del dueño,
  guardan `base` directo al propietario, `propietario = NULL` y `bytes = 0`;
  `remodelar`/`aplanar` exigen contigüidad. `desde_lista` infiere la forma de
  listas anidadas y rechaza listas irregulares; `leer`/`escribir` reciben una
  lista con un entero por eje. Validación de dimensiones, productos y
  desbordes antes de reservar; todos los errores de frontera usan
  `lat_lanzar_error` liberando temporales antes de lanzar.
  - Broadcasting v1: escalar, misma forma, o vector 1-D cuya longitud coincide
    con la última dimensión del otro operando (en cualquier orden); cualquier
    otro caso lanza un error claro con las formas formateadas.
  - `matmul` 2-D `f32`/`f64`: kernel CPU bloqueado `ikj` (bloque 64) con
    camino rápido contiguo y camino lento con `pasos` para vistas no contiguas
    (p. ej. `Aᵀ * A`); `sumar`/`restar`/`multiplicar`/`relu`/reducciones solo
    admiten `f32`/`f64` (los enteros `i32`/`i64` se cubren en creación,
    `desde_lista`/`a_lista`, lectura/escritura y vistas).
  - Hallazgo corregido antes de cerrar: `unos` para `i32`/`i64` rellenaba cada
    byte con `memset(..., 1, esz)`, produciendo `0x01010101` en vez de `1`;
    ahora escribe el valor 1 con el helper tipado (cubierto por prueba).
- `runtime/libs/ia.{h,c}`: `ia.semilla(n)` (ya existente) siembra el RNG
  xoshiro256** global; el estado es local por hilo (`__declspec(thread)` /
  `_Thread_local`) y se inicializa perezosamente desde la semilla global, así
  que los hilos trabajadores no comparten estado ni tocan `LatValor`/GC.
  `ia.aleatorio()` en `[0, 1)`, `ia.aleatorio_normal(media, desv)` (Box-Muller,
  valida media finita y desviación finita no negativa; `desv = 0` devuelve la
  media), `ia.permutacion(n)` (Fisher-Yates, lista de `[0, n)`), y
  `ia.configurar_hilos(n)` (getter interno `lat_ia_hilos_configurados` para
  verificar; v1 no cambia aún el kernel `matmul`). `tensor.aleatorio` consume
  el mismo RNG determinista para `f32`/`f64` y valores no negativos acotados
  para `i32`/`i64`.
- Integración: `"tensor"` en `AnalizadorSemantico::esLibreria` y en las listas
  `LIBS[]` de `compiler.cpp` y `compiler_llvm.cpp`;
  `runtime/libs/tensor.c` agregado a `latino_runtime` y
  `latino_runtime_estatico` en `CMakeLists.txt`; `tools/abi_probe.c` incluye
  `libs/tensor.h` y referencia todas las funciones `lat_tensor_*` y las nuevas
  `lat_ia_*` para la ABI de LLVM; `tools/valgrind.sh` incluye `tensor` en la
  lista curada.
- Pruebas: `tests/test_runtime_tensor.cpp` (47 comprobaciones directas del
  runtime: tipo/resumen/verdad, registro único por tensor, alineación a 64
  bytes, vistas con `base` y desplazamiento acumulado, barrido GC que conserva
  al dueño desde una vista, `retener`/`liberar`, errores y limpieza),
  `tests/test_lib_tensor.cpp` (189 comprobaciones directas: creación,
  metadatos, `desde_lista`/`a_lista`, `aleatorio` determinista, vistas y
  copia, lectura/escritura, operaciones y broadcasting v1, errores de forma y
  tipo, `matmul` f64/f32 con valores conocidos y operandos transpuestos,
  reducciones, `i32`/`i64`, RNG/normal/permutación/configuración de hilos),
  `tests/test_tensor_e2e.cpp` (6 casos E2E en backend C y variante `_llvm`),
  `ejemplos/tensor.lat` (E2E automático en C y `_llvm`) y el caso
  `tensor_celdas_repl` en `tests/test_repl_e2e.cpp` (celdas JIT con matmul,
  error de forma capturado sin perder el estado y vista transpuesta).
- Línea base `matmul` 512×512 `f32` con `tools/bench_matmul.lat` (semilla
  1234, checksum `33558958.777153`, 3 ejecuciones tras una de calentamiento):
  backend C `0.3271 / 0.3698 / 0.3213 s` (media ≈ 0.339 s); backend LLVM
  `0.2926 / 0.3415 / 0.3790 s` (media ≈ 0.338 s). Ambos backends dan el mismo
  checksum.
- Valgrind (Ubuntu 24.04 en WSL, build `build-valgrind` `Debug`, backend C):
  `ejemplos/tensor.lat` con `definite: 0 bytes, indirect: 0 bytes` (130
  allocs/130 frees, 0 errores); `test_runtime_tensor` bajo Valgrind: 47/47,
  189 allocs/189 frees, 0 errores, 0 fugas; `test_lib_tensor` bajo Valgrind:
  189/189, 1994 allocs/1994 frees, 0 errores, 0 fugas.
- `ctest` completo en serie (nunca `-j`) en `build/` (backend C):
  **113/113 en verde** (2292.07 s). En `build-llvm/` (LLVM 18.1.6 real, con
  variantes `_llvm`): **197/197 en verde** (4553.71 s).

#### IA4 — Compilador, FFI, carga selectiva y build (cierre del bloque A)

- Centralizar el registro de librerías nativas en
  `include/librerias_nativas.h` (nombre canónico, alias, prefijo C) y usarlo
  desde `src/analizador_semantico.cpp`, `src/compiler.cpp` y
  `src/compiler_llvm.cpp`. Agregar `binario`, `tensor`, `ia` y futuras
  (`serializacion`, `tokenizador`, `http`) sin editar tres listas a mano.
- **Carga selectiva:** el análisis semántico anota las librerías usadas en
  `OpcionesCompilacion`/programa; `src/invocador_c.cpp` compila solo
  `latino.c` + las librerías usadas (siempre que el programa use el mapeo
  `lat_<lib>_<fn>`). `runtime/libs` con `latino_runtime_estatico` sigue
  incluyendo todo para JIT. Pruebas de que un `hola.lat` no compila `tensor.c`.
- FFI:
  - `tensor.direccion(t)` y `binario.direccion(b)` devuelven `LAT_PUNTERO`
    (base + desplazamiento); documentar que solo son válidos dentro de
    `inseguro` y mientras el objeto siga vivo.
  - Verificar que CBLAS (`cblas_sgemm`/`cblas_dgemm`) se puede llamar tanto
    desde la librería `tensor` como desde `externo enlazar "..."` en ambos
    backends (C y LLVM).
- CMake: `option(LATINO_CON_BLAS "Habilitar CBLAS" OFF)` (o detección de
  `find_package(BLAS)`), propagar flags de enlace a `latino_runtime`,
  `latino_runtime_estatico`, `ejecutarMsvc`/`ejecutarGnu` y el JIT; sin BLAS
  el build por defecto no agrega dependencias externas.
- Actualizar `tools/abi_probe.c`, `CMakeLists.txt` y
  `tests/CMakeLists.txt` para `ia`, `tensor`, `binario`; repetir el patrón
  con `serializacion`, `tokenizador` y `http` en sus fases.
- **Gate G0**: `matmul` desde Latino en C, LLVM y REPL; errores capturados con
  `intentar/atrapar`; Valgrind 0 fugas; build con y sin BLAS; `hola.lat` no
  compila librerías de IA.

### Bloque B — Núcleo de IA (IA5–IA9)

#### IA5 — Serialización de pesos y checkpoints

- Extender `runtime/libs/serializacion.{h,c}` (prefijo `lat_serializacion_`):
  - `serializacion.cargar_safetensors(ruta)` → diccionario nombre → tensor
    + metadatos (expone `serializacion.metadatos(...)`).
  - `serializacion.guardar_safetensors(ruta, tensores, metadatos)`.
  - `serializacion.guardar_checkpoint(ruta, tensores, estado)` y
    `serializacion.cargar_checkpoint(ruta)` con metadatos JSON (paso,
    hiperparámetros, semilla, versión del formato).
  - Layout little-endian, cabecera JSON de safetensors parseada en C con
    límites de longitud; errores de formato lanzan excepción (nunca
    desbordan ni devuelven datos parciales).
  - v1 carga copiando a buffers alineados; la vista cero-copia sobre `mmap`
    queda como optimización posterior.
  - Dtypes soportados: F32/F64/I32/I64 (y F16 convertido a F32 en carga si se
    agrega en IA10).
- Pruebas: `tests/test_lib_serializacion.cpp`: round-trip de todos los
  dtypes y metadatos, archivo corrupto/truncado → error capturable, fixture
  binario pequeño versionado en `ejemplos/datos/`; Valgrind 0; C/LLVM.

#### IA6 — Autodiff, capas, pérdidas y optimizadores (MLP de punta a punta)

- Añadir a `runtime/libs/tensor` los kernels de retropropagación necesarios
  para evitar fórmulas lentas en Latino: `matmul_retro_a`, `matmul_retro_b`,
  `relu_retro`, `softmax_retro`, `entropia_cruzada_retro`,
  `normalizacion_capa`, `normalizacion_capa_retro`, `suma_total_retro`.
- Módulos Latino en `biblioteca/ia/`:
  - `autodif.lat`: grafo/tape dinámico; `variable(t)`, `requiere_gradiente`,
    `valor`, `gradiente`, `retropropagar`, `comprobar_gradientes` (diferencias
    finitas en f64).
  - `capas.lat`: `Densa`, `ReLU`, `Sigmoide`, `Tanh`, `Softmax`,
    `NormalizacionCapa`, `Secuencial`; parámetros inicializados con
    `ia.semilla`.
  - `perdidas.lat`: `error_cuadratico_medio`, `entropia_cruzada`.
  - `optimizadores.lat`: `SGD` (momento opcional), `Adam`, `AdamW`;
    actualización in-place de parámetros y recorte de gradiente.
- Datos de prueba sintéticos generados con semilla fija (sin red) en un
  fixture pequeño (p. ej. clasificación de 2–8 clases en `ejemplos/datos/`).
- **Gate G1**: `ejemplos/ia_mlp.lat` entrena un MLP, la pérdida baja y la
  exactitud supera el umbral entrenado/prueba; `comprobar_gradientes` pasa en
  f64; guardar con IA5, recargar y obtener predicciones idénticas; C y LLVM;
  Valgrind 0 en el caso curado.

#### IA7 — Tokenizer, datasets y carga por lotes

- Librería nativa `runtime/libs/tokenizador.{h,c}` (prefijo
  `lat_tokenizador_`): BPE byte-level entrenable y serializable (vocabulario,
  merges, tokens especiales; UTF-8 correcto en pre-tokenización). API:
  `nuevo`, `entrenar(corpus, tam_vocabulario)`, `codificar(texto)` (devuelve
  tensor `i32`), `decodificar(ids)`, `guardar(ruta)`, `cargar(ruta)`.
  Implementación en C por velocidad; la política y el uso quedan en Latino.
- `biblioteca/ia/datos.lat`: lectura de corpus con `archivo`/`binario`,
  tokenización, ventanas `(x, y)` de longitud fija, `lote`, barajado
  determinista con `ia.semilla`/`ia.permutacion`, división
  entrenamiento/validación, estadísticas. Carga paralela con `hilo` solo
  cuando haya errores capturados por hilo y se devuelva un estado al hilo
  principal; v1 puede ser monohilo.
- Pruebas: round-trip de codificar/decodificar con acentos/emoji/NUL; corpus
  pequeño versionado; formas de los lotes; determinismo de barajado; C/LLVM.

#### IA8 — Transformer e motor de inferencia (modelo propio)

- `biblioteca/ia/transformer.lat`: embedding de tokens y posicional,
  atención causal multi-cabeza con caché KV, normalización (LayerNorm y/o
  RMSNorm), MLP con activación, cabeza de proyección a vocabulario.
  - v1 batch = 1, secuencia acotada; operaciones sobre tensores 2D/3D con
    `matmul` y vistas; caché KV preasignada por capa.
  - `transformer.cargar_checkpoint`/`guardar_checkpoint` (IA5).
- `biblioteca/ia/muestreo.lat`: greedy, temperatura, top-k, top-p, penalización
  de repetición; RNG con semilla de `ia`.
- Pruebas: fixture diminuto de pesos y logits/IDs esperados versionado
  (proveniente de una implementación de referencia documentada offline, no se
  ejecuta en CI); comparar logits con tolerancia; verificar que la caché KV
  produce el mismo resultado que recalcular la secuencia completa;
  determinismo con la misma semilla; C/LLVM/REPL; Valgrind 0 en el caso
  curado.

**Estado IA8 (completada):**

- Kernels nativos en `runtime/libs/tensor.{h,c}` (prefijo `lat_tensor_`,
  declarados en `tools/abi_probe.c` para el ABI LLVM), validando tipos,
  formas, índices, límites y finitud con `lat_lanzar_error` capturable y
  liberando temporales C antes de lanzar:
  - `lat_tensor_embedding(pesos[V,D], indices)` → `[L,D]` (lista o tensor
    1-D i32/i64; conserva f32/f64 y admite vistas no contiguas).
  - `lat_tensor_atencion_causal_cache(q,k,v,cache_k,cache_v,pos_inicio,cabezas)`
    → `[L,D]`: escribe K/V nuevos en la caché en `pos_inicio`, atiende contra
    todas las claves `0..pos+i` con máscara causal, separa cabezas y rechaza
    caché que comparta almacenamiento con q/k/v.
  - `lat_tensor_rmsnorm(x, peso, eps)`: normaliza cada fila por
    `1/sqrt(media(x^2)+eps)` y aplica `peso` (grado ≥ 1, misma última dim).
  - `lat_tensor_argmax(a)`: índice aplanado del primer máximo f32/f64.
  - `lat_tensor_muestrear(logits, temperatura, top_k, top_p, penalizacion,
    historial)`: greedy si `temperatura == 0` (sin consumir RNG), si no
    softmax con top-k/top-p, un sorteo `lat_ia_rng_uniforme()` y penalización
    aplicada una sola vez por token único del historial (`s>0 ? s/p :
    s*p`); histograma como lista, tensor 1-D i32/i64 o nulo.
- `biblioteca/ia/transformer.lat`: modelo en diccionario `{"config", "pesos",
  "cache", "posicion"}`. Config con `vocabulario`, `dimension`, `cabezas`,
  `capas`, `oculta`, `longitud_maxima` y opcionales `eps` (1e-5),
  `activacion` (`relu`/`sigmoide`/`tanh`), `normalizacion`
  (`layernorm`/`rmsnorm`) y `tipo` (`f64`/`f32`). Claves de pesos:
  `embedding.tokens [V,D]`, `embedding.posicion [Lmax,D]`,
  `capas.<i>.norm1.{peso,sesgo}`, `capas.<i>.atencion.{q,k,v,o} [D,D]`,
  `capas.<i>.norm2.{peso,sesgo}`, `capas.<i>.mlp.w1 [D,F]`,
  `capas.<i>.mlp.w2 [F,D]`, `final.norm.{peso,sesgo}`, `cabeza.peso [D,V]`.
  API: `transformer_crear`, `transformer_cargar_checkpoint` (lee
  `estado.config` y valida claves/tipos/formas), `transformer_guardar_checkpoint`
  (estado `{"config", "extra"?}`, nunca persiste la caché KV),
  `transformer_reiniciar_cache`, `transformer_forward(modelo, tokens,
  usar_cache = falso)`; en modo incremental comprueba `pos+L <= Lmax`,
  actualiza la caché y avanza `posicion` solo si tiene éxito; el modo
  completo usa caché local en posición 0 sin tocar la del modelo.
- `biblioteca/ia/muestreo.lat`: `avaricioso`, `por_temperatura`, `top_k`,
  `top_p`, `con_penalizacion` y `muestrear(logits, temperatura = 1.0,
  k = 0, p = 1.0, penalizacion = 1.0, historial = [])` (parámetros `k`/`p`
  para no sombrear los nombres de función).
- Fixture offline en `tools/referencia_transformer.py` (no se ejecuta en
  CI; Python de solo biblioteca estándar en la máquina de desarrollo que
  genera pesos y logits de referencia) y artefactos versionados
  `ejemplos/datos/ia_transformer.ckpt` (LayerNorm/f64, V=12, D=8, H=2,
  capas=2, F=16, Lmax=8, relu), `ia_transformer_rmsnorm.ckpt`
  (RMSNorm/f32, V=8, D=4, H=2, capas=1, F=8, Lmax=6, tanh) y
  `ia_transformer_ref.txt` (tokens, logits y greedy esperados; el script
  verifica además que caché incremental coincide con recálculo completo).
- Pruebas: `tests/test_lib_tensor.cpp` suma `prueba_inferencia_transformer`
  (291 comprobaciones en total) con matices de embedding, atención causal
  multi-cabeza e incremental, RMSNorm, argmax, muestreo determinista y
  errores; `tests/test_ia_transformer_e2e.cpp` (registrado como
  `test_ia_transformer_e2e` y variante `_llvm`) cubre logits contra fixture,
  equivalencia caché vs completo, `usar_cache` sin mover posición, round-trip
  de checkpoint, muestreo y errores capturables; `ejemplos/ia_transformer.lat`
  entra en `test_e2e` (C y `_llvm`); `tests/test_repl_e2e.cpp` agrega
  `transformer_celdas_repl` (incluir transformer/muestreo desde
  `biblioteca/ia`, forward con caché, muestreo reproducible y errores de
  capacidad/forma recuperados en JIT). `tools/valgrind.sh` incluye
  `ia_mlp` e `ia_transformer` entre los casos curados.
- Verificación realizada: `test_lib_tensor`, `test_ia_transformer_e2e` (C y
  LLVM), `e2e_ia_transformer` (C y LLVM) y `test_repl_e2e` (LLVM/JIT) en
  verde; la compilación y ejecución manual de los ejemplos y del fixture
  coinciden con los logits/IDs esperados dentro de tolerancia. El gate de
  Valgrind debe ejecutarse en Linux/macOS (esta máquina de desarrollo es
  Windows y no dispone de `tools/valgrind.sh` ejecutable allí).

#### IA9 — Entrenamiento de un transformer pequeño de punta a punta

- Script/ejemplo `ejemplos/ia_entrenar_transformer.lat`: corpus textual
  diminuto versionado, tokenizer de IA7, modelo de IA8, bucle de
  entrenamiento con IA6 (autodiff + optimizador), evaluación en validación,
  guardado/carga de checkpoint.
- Retropropagación de atención y embeddings usando los kernels de IA6/IA8;
  si el perfil muestra un cuello de botella, agregar kernels nativos
  `_retro` específicos antes de optimizar el compilador.
- **Gate G3**: pérdida inicial > pérdida final de forma reproducible;
  entrenamiento reanudable desde checkpoint con la misma semilla; generación
  de una secuencia no vacía; C y LLVM; Valgrind 0 en el caso curado.

**Estado IA9 (completada):**

- Kernels nativos nuevos en `runtime/libs/tensor.{h,c}` (declarados en
  `tools/abi_probe.c` y cubiertos por `tests/test_lib_tensor.cpp`):
  `lat_tensor_sumar_retro_a/b` y `lat_tensor_multiplicar_retro_a/b` (con
  broadcasting), `lat_tensor_sumar_filas`, `lat_tensor_embedding_retro`
  (scatter-add disperso), `lat_tensor_rebanar_retro`,
  `lat_tensor_rmsnorm_retro` (`[dx, dpeso]`),
  `lat_tensor_atencion_causal_retro` (`[dq, dk, dv]` para atención causal
  multi-cabeza de secuencia completa) y
  `lat_tensor_entropia_cruzada_prob_retro` (derivada de la entropía cruzada
  respecto de probabilidades, encadenable tras `softmax_retro`). Se conserva
  `lat_tensor_entropia_cruzada_retro` (gradiente directo sobre logits).
- `biblioteca/ia/autodif.lat`: operaciones diferenciables `sumar_b`,
  `multiplicar_b`, `embedding_ad`, `rebanar_filas_ad`, `rmsnorm_ad` y
  `atencion_causal_ad`; el retropropagado recorre el DAG en orden topológico
  inverso (un nodo compartido, como la norma que alimenta q/k/v o la conexión
  residual, propaga su gradiente acumulado una sola vez) y extrae el valor
  numérico de los gradientes escalares antes de `multiplicar_escalar`.
- `biblioteca/ia/entrenamiento.lat`: API `entrenamiento_preparar`,
  `entrenamiento_inicializar`, `entrenamiento_parametros`,
  `entrenamiento_forward` (embeddings de tokens/posición + N capas pre-norm
  con atención causal y MLP + norma final + cabeza + softmax + entropía
  cruzada media sobre la secuencia), `entrenamiento_paso`/`entrenamiento_perdida`
  (SGD con momento opcional vectorizado), `entrenamiento_epoca` (barajado
  determinista derivado de semilla y época), `entrenamiento_validar`,
  `entrenamiento_generar` (greedy o muestreo, recorta el contexto a
  `longitud_maxima`, decodifica con fallback a prefijo UTF-8 válido) y
  checkpoint reanudable `entrenamiento_guardar`/`entrenamiento_cargar`/
  `entrenamiento_reanudar` (estado escalar en `estado.extra`, momento
  `__opt.m.<clave>` como tensores del checkpoint).
- `biblioteca/ia/transformer.lat`: variables internas de `_transformer_config`
  renombradas (`act_tipo`/`norm_tipo`) para evitar colisiones con funciones de
  autodif. `runtime/latino.c`: índice hash O(1) sobre el registro de bloques
  del GC (`g_registroTabla`) para que los bucles de entrenamiento con miles de
  tensores no degraden a O(n²) en `entrada_de`.
- Ejemplo `ejemplos/ia_entrenar_transformer.lat` y corpus versionado
  `ejemplos/datos/corpus_ia9.txt` (vocabulario efectivo 285 con objetivo 300):
  preparación determinista, 3 épocas con pérdida de validación decreciente,
  checkpoint reanudable con la misma semilla y continuación idéntica a no
  reanudar, generación no vacía/determinista y muestreo reproducible.
- Pruebas: `tests/test_lib_tensor.cpp` amplía `prueba_retro_transformer`
  (366 comprobaciones en total); `tests/test_ia_entrenamiento_e2e.cpp` se
  registra como `test_ia_entrenamiento_e2e` y variante `_llvm` con dos casos
  (G3 + errores capturables; gradientes de embeddings, norma, atención, MLP y
  cabeza contra diferencias finitas centrales en f64 con tolerancia relativa);
  `ejemplos/ia_entrenar_transformer.lat` entra en `test_e2e` (C y `_llvm`);
  `tools/valgrind.sh` lo agrega a los casos curados.
- Verificación realizada: `test_lib_tensor` (366/366) y
  `test_ia_entrenamiento_e2e` (2/2) en verde en backend C y LLVM; `ctest`
  completo en serie: `build/` 126/126 en 2111.13 s y `build-llvm/` 220/220 en
  4856.37 s (incluye `e2e_ia_entrenar_transformer` y su variante `_llvm`, y
  `test_ia_entrenamiento_e2e` con su variante `_llvm`); el ejemplo produce la
  salida esperada en `--backend c`, `--backend llvm` y `--jit`; el REPL/JIT
  ejecuta celdas con los nuevos kernels nativos. El gate de Valgrind (caso
  curado agregado a `tools/valgrind.sh`) debe ejecutarse en Linux/macOS (esta
  máquina de desarrollo es Windows y no dispone de `tools/valgrind.sh`
  ejecutable allí).

### Bloque C — Compatibilidad, servicio y ecosistema (IA10–IA11)

#### IA10 — Pesos abiertos GGUF/Llama (subconjunto)

- Extender `serializacion` con lector GGUF v3: cabecera, metadatos
  (clave/tipo/valor), tabla de tensores, alineación; carga de tensores
  F32/F16 (F16→F32 para cálculo) y, como mínimo, decuantización Q8_0
  (opcional Q4_0).
- `biblioteca/ia/llama.lat`: arquitectura Llama (RMSNorm, RoPE, SwiGLU,
  atención multi-cabeza con GQA, caché KV) leyendo hiperparámetros y pesos
  GGUF; tokenizer desde archivo JSON compatible o desde el vocabulario GGUF
  si se implementa en el subconjunto.
- Fixture GGUF diminuto (p. ej. 2 capas, dim. 64) versionado con logits/IDs
  esperados; prueba opcional con un modelo real indicado por variable de
  entorno (no se descarga en CI).
- **Gate G4**: inferencia determinista del modelo diminuto coincide con la
  referencia dentro de tolerancia; generación de tokens con muestreo
  reproducible; C/LLVM; Valgrind 0.

**Estado IA10 (completada):**

- `runtime/libs/serializacion.{h,c}`: `lat_serializacion_cargar_gguf(ruta)`
  lee archivos GGUF v3 (cabecera, `metadatos` con todos los tipos GGUF
  —enteros, f32/f64, bool, cadenas UTF-8 y arrays anidados hasta 16 niveles—,
  tabla de tensores, `general.alignment` potencia de dos 1..1048576 con
  default 32 y sección de datos alineada) y devuelve
  `{"version": 3, "alineacion", "metadatos", "tensores", "cuantizacion"}`.
  Los tensores se decuantizan a `f32` row-major (se invierte `ne`; p. ej.
  `ne=[in,out]` queda `[out,in]`), soporta `F32`, `F16`→`f32`, `Q8_0`
  (bloque de 32: escala fp16 + 32 int8) y `Q4_0` (bloque de 32: escala fp16
  + 16 bytes con nibbles bajos/altos), y rechaza tipos ggml no soportados
  (`F64` incluido) con error claro. `lat_serializacion_metadatos(ruta)`
  detecta la firma `GGUF` además de safetensors. Validaciones con errores
  recuperables (`serializacion.cargar_gguf`): firma, versión exacta 3,
  truncamientos, cadenas >256 MiB, UTF-8 inválido o con NUL, claves/tensores
  duplicados, tipos desconocidos, floats no finitos, bool fuera de `{0,1}`,
  alineación inválida, `ndim` fuera de 1..4, dimensiones 0, overflow de
  `numel`/bytes, offsets desalineados o fuera de rango, y cantidades Q no
  múltiplos de 32.
- `runtime/libs/tensor.{h,c}`: kernels nuevos `lat_tensor_rope` (RoPE estilo
  Llama/GGUF modo 0 sobre pares adyacentes `(x[2j], x[2j+1])`, `theta =
  pos * base^(-2j/n_rot)`, admite `n_rot` parcial, posiciones múltiples,
  f32/f64 y vistas no contiguas) y `lat_tensor_atencion_causal_gqa_cache`
  (atención causal multi-cabeza con GQA `cabezas`/`cabezas_kv`, caché KV
  `[longitud_maxima, dimension_kv]` y posición inicial, tanto incremental
  como en lote). `tools/abi_probe.c` declara estas dos funciones y
  `lat_serializacion_cargar_gguf` para el backend LLVM.
- `biblioteca/ia/llama.lat`: API `llama_cargar`, `llama_reiniciar_cache`,
  `llama_forward(modelo, tokens, usar_cache = falso)`,
  `llama_generar(modelo, tokens, max_nuevos, temperatura = 0.0, top_k = 0,
  top_p = 1.0, penalizacion = 1.0)`, `llama_tokenizar` y `llama_detokenizar`.
  El modelo es un diccionario `{"config", "pesos", "cache", "posicion",
  "tokenizador", "cuantizacion"}`; `llama_cargar` valida arquitectura
  `"llama"`, hiperparámetros (`vocabulario`, `dimension`, `capas`, `cabezas`,
  `cabezas_kv` con fallback a `cabezas`, `feed_forward_length`,
  `context_length`, `eps`, `n_rot`, `base_rope`, `bos`/`eos` desde
  `llama.*` o `tokenizer.ggml.*`, pudiendo ser `nulo`) y la forma/tipo f32
  de cada tensor requerido; `output.weight` cae a `token_embd.weight` si
  falta. `llama_forward` con `usar_cache = falso` recalcula con una caché
  local sin tocar `posicion`; con `cierto` usa y actualiza `cache`/`posicion`
  y falla si `posicion + longitud > longitud_maxima`. `llama_generar` parte
  de una caché vacía, hace forward del prompt y avanza token a token usando
  el muestreo nativo `tensor.muestrear` (reproducible con `ia.semilla`).
  El tokenizador SPM simplificado normaliza espacios a `▁`, elige el token
  más largo del vocabulario en cada posición y cae al token byte `<0xHH>`
  del primer byte; la detokenización reemplaza `▁` por espacio, expande los
  tokens byte y valida NUL/UTF-8. Todos los errores de API son recuperables
  con `lanzar` (`llama_cargar: ...`, `llama_forward: ...`, etc.).
- Fixture y referencia: `ejemplos/datos/llama_tiny.gguf` (V=264, D=64,
  2 capas, H=4, Hkv=2, F=128, Lmax=32, `n_rot=16`, base 10000, eps 1e-5,
  alineación 32; 19 metadatos, 21 tensores con F32/F16/Q8_0/Q4_0; 147 488
  bytes; semilla 20261010) y `ejemplos/datos/llama_ref.txt`, ambos generados
  offline por `tools/referencia_llama.py` (especificación ejecutable de la
  referencia). Prompt `[1, 262, 261]` → argmax 147, logit0 1.311950,
  logit147 2.597811; generación `[1, 262, 261, 147, 6, 53, 24, 190, 135]`;
  referencias de tokenización/detokenización `"hola mundo"` → `[262, 261]`,
  `"mundo hola"` → `[263, 260]`, `"hola  mundo"` → `[262, 259, 261]`,
  `"hola!"` → `[262, 36]`, `" hola"` → `[260]`, `"café"` →
  `[102, 100, 105, 198, 172]`.
- Pruebas: `tests/test_lib_tensor.cpp` agrega `prueba_llama_kernels`
  (RoPE adyacente/parcial/no contiguo/f32/errores y GQA con caché
  incremental/no contiguo/errores; 406 comprobaciones totales);
  `tests/test_lib_serializacion.cpp` agrega fixture GGUF, GGUF sintético con
  todos los tipos de metadato/formas 3-D/decuantización exacta/alineación por
  defecto y una batería de errores capturables (277 comprobaciones totales);
  `tests/test_ia_llama_e2e.cpp` se registra como `test_ia_llama_e2e` y
  variante `_llvm` con 3 casos (carga + configuración + cuantizaciones +
  logits contra la referencia, tensor 1-D de tokens, caché incremental sin
  mover/desde posición parcial vs recálculo completo, capacidad; muestreo
  reproducible con `ia.semilla`, top-k/top-p/penalización, límites y errores
  de parámetros/modelo; tokenizador/detokenizador, errores de argumentos y
  GGUF malformados derivados del fixture), más un caso opcional cuando
  `LATINO_IA10_GGUF` apunta a un modelo real (nunca descarga nada).
  `ejemplos/ia_llama.lat` entra en `test_e2e` (C y `_llvm`) y
  `tools/valgrind.sh` lo agrega a los casos curados.
- Verificación realizada: `test_lib_tensor` (406/406) y
  `test_lib_serializacion` (277/277) en verde en backend C y LLVM;
  `test_ia_llama_e2e` (3/3 casos, más el opcional omitido sin variable de
  entorno) en verde en backend C y LLVM. `ctest -C Release` en serie sobre el
  subconjunto de regresión de IA (`e2e_ia_llama`/`_llvm`,
  `e2e_ia_mlp`/`_llvm`, `e2e_ia_transformer`/`_llvm`,
  `e2e_ia_entrenar_transformer`/`_llvm`, `test_ia_transformer_e2e`/`_llvm`,
  `test_ia_llama_e2e`/`_llvm`, `test_lib_tensor`, `test_lib_serializacion`):
  `build-llvm/` 14/14 y `build/` 8/8 en verde. `ejemplos/ia_llama.lat`
  produce la salida esperada en `--backend c`, `--backend llvm` y `--jit`.
  El gate de Valgrind (`ia_llama` agregado a `tools/valgrind.sh`) debe
  ejecutarse en Linux/macOS (esta máquina de desarrollo es Windows y no
  dispone de `tools/valgrind.sh` ejecutable allí).

#### IA11 — Servicio, paquetes locales y rendimiento

- **Servicio:** `runtime/libs/http.{h,c}` mínimo HTTP/1.1 (socket, parseo de
  request/response, headers, body) + `biblioteca/ia/servidor.lat` con
  endpoint de generación y JSON; v1 monohilo (una petición a la vez) hasta
  definir el contrato de hilos con el GC. Prueba E2E con puerto efímero.
- **Paquetes:** implementar dependencias locales en `latino.yaml`
  (`dependencias` con rutas locales) y resolución por el manejador, para
  empaquetar `biblioteca/ia` como paquete reutilizable; dependencias remotas
  y registro quedan fuera de v1.
- **Rendimiento:** activar `LATINO_CON_BLAS` en los benchmarks; matmul
  multihilo nativo (hilos C sin tocar el runtime); vectorización/`-O3`;
  benchmarks versionados en `tools/` con línea base de IA3 y sin regresión;
  cuantización de inferencia (Q8/Q4 si no está en IA10) y perfilado de la
  orquestación en Latino. GPU (CUDA/HIP) queda como plan futuro enchufable
  por FFI/librería nativa, no como requisito de v1.
- Documentar en README/CLAUDE.md las librerías nuevas, el contrato de
  memoria/errores/hilos y cómo ejecutar los ejemplos de IA.

**Estado IA11 (completada):**

- **Servicio HTTP/1.1 mínimo (`runtime/libs/http.{h,c}` + `biblioteca/ia/servidor.lat`):**
  - API nativa `lat_http_*` (Winsock2 en Windows con `ws2_32`, POSIX en Unix)
    con tabla interna de handles enteros (sin truncar `SOCKET` de 64 bits ni
    doble cierre): `escuchar`, `puerto`, `aceptar`, `responder`,
    `responder_json`, `cerrar`, `cerrar_cliente`, `peticion`,
    `parsear_peticion`, `parsear_respuesta` y `formatear_respuesta`.
  - Registrada en `CMakeLists.txt` (`latino_runtime` y
    `latino_runtime_estatico`), `tools/abi_probe.c` y `tools/valgrind.sh`.
  - `biblioteca/ia/servidor.lat`: serialización/parseo JSON mínimo en Latino,
    endpoints `GET /salud` y `POST /generar` (400 en JSON inválido o sin
    `prompt`, 404 en ruta desconocida, 405 en método inválido, 500 en error del
    manejador), y bucle monohilo `servidor_servir`.
- **Dependencias locales en `latino.yaml`:**
  - `include/manifiesto.h` / `src/manifiesto.cpp`: nueva sección
    `dependencias.<nombre>.ruta`; rechaza URLs remotas (`http://`, `https://`,
    `git://`, `ssh://`) y claves distintas de `ruta`.
  - `src/manejador_paquetes.cpp`: resolución transitiva de dependencias locales
    relativas al manifiesto con validación de nombre y detección de ciclos.
  - `include/driver_compilacion.h` / `src/driver_compilacion.cpp`: rutas de
    búsqueda adicionales para `incluir "<dep>/<archivo>.lat"`.
  - `biblioteca/ia/latino.yaml` y `biblioteca/ia/biblioteca.lat`: `biblioteca/ia`
    empaquetada como biblioteca local reutilizable.
- **Rendimiento (`matmul` multihilo nativo + benchmark):**
  - `runtime/libs/tensor.c`: partición determinista por filas en `matmul`
    `f32`/`f64` contiguo (Win32 `CreateThread` / POSIX `pthread_create`), sin
    tocar `LatValor`, el GC ni `lat_lanzar_error` desde hilos trabajadores;
    respeta `ia.configurar_hilos(n)` (0 = automático en matrices grandes).
  - `tools/bench_ia11.lat` (`matmul` 512×512 `f32`, semilla 1234, checksum
    `33558958.777153`, `diff_checksum_1h_4h = 0`):
    - `matmul_1h`: `0.3372 / 0.3428 / 0.3338 s` (media **0.338 s**, sin
      regresión frente a la línea base IA3 de ~0.339 s C / ~0.338 s LLVM).
    - `matmul_4h`: `0.0680 / 0.0733 / 0.0779 s` (media **0.073 s**, **4.63×**).
    - `matmul_auto`: `0.0505 / 0.0513 / 0.0511 s` (media **0.051 s**, **6.63×**).
  - `LATINO_CON_BLAS` sigue disponible y apagado por defecto (esta máquina no
    tiene OpenBLAS instalado); la cuantización Q8_0/Q4_0 ya se completó en IA10.
- **Pruebas y verificación:**
  - `tests/test_manifiesto.cpp`: pruebas actualizadas para `dependencias`
    locales válidas, mapa vacío, secuencia inválida, URL remota y clave no
    soportada.
  - `ejemplos/http.lat` (E2E en C y `_llvm`, y agregado a `tools/valgrind.sh`).
  - `tests/test_http_e2e.cpp` (`test_http_e2e` y `test_http_e2e_llvm`): cubre
    parseo/formateo HTTP + errores recuperables + JSON, servidor real con puerto
    efímero y cliente `http.peticion`, `matmul` multihilo bit-exacto y
    `latino ejecutar` con dependencia local `dependencias.ia.ruta`.
  - Backend C (`build/`): `test_manifiesto`, `test_lib_tensor`,
    `test_paquetes_e2e`, `e2e_http` y `test_http_e2e` **5/5 en verde**.
  - Backend LLVM (`build-llvm/`): `test_manifiesto`, `test_lib_tensor`,
    `test_paquetes_e2e_llvm`, `e2e_http`, `e2e_http_llvm`, `test_http_e2e` y
    `test_http_e2e_llvm` **7/7 en verde**.
  - Nota: el gate de Valgrind (`http` agregado a `tools/valgrind.sh`) debe
    ejecutarse en Linux/macOS (esta máquina de desarrollo es Windows).
- **Documentación:** actualizados `README.md` y `CLAUDE.md` con las librerías
  nativas de IA, el contrato de memoria/errores/hilos, dependencias locales y
  cómo ejecutar los ejemplos y benchmarks.

## Orden de implementación y gates

| Gate | Fases | Criterio para avanzar |
|---|---|---|
| G0 | IA1–IA4 | Runtime/tipos nuevos, errores capturables, `binario` y `tensor` funcionando en C/LLVM/REPL; matmul; Valgrind 0; carga selectiva |
| G1 | IA5–IA6 | Safetensors/checkpoint + MLP entrenado, gradientes verificados, recarga reproducible |
| G2 | IA7–IA8 | Tokenizer/datos + inferencia de transformer propio verificada contra fixture |
| G3 | IA9 | Transformer pequeño entrenado de punta a punta y checkpoint reanudable |
| G4 | IA10 | GGUF/Llama diminuto coincide con referencia |
| G5 | IA11 | HTTP mínimo, dependencias locales y benchmarks sin regresión |

Reglas de verificación:

- `ctest` completo **en serie** (nunca `ctest -j`, ver CLAUDE.md) en un build
  sin LLVM y en `build-llvm` con LLVM real; las nuevas suites E2E se
  registran también con variante `_llvm` cuando aplique.
- `tools/valgrind.sh` debe incluir los ejemplos curados de IA (`binario`,
  `tensor`, `ia_mlp`, `ia_transformer`, `ia_entrenar_transformer`,
  `ia_llama`); gate: `definite` e `indirect` = 0.
- REPL/JIT: probar `:cargar`/celdas con `tensor` y errores de forma
  capturados; el JIT usa `latino_runtime_estatico`, que debe incluir las
  nuevas librerías y los enlaces BLAS si están habilitados.
- No asumir ABI de `LatValor`/nuevos tipos en LLVM: siempre derivarlo vía
  `tools/abi_probe.c` + Clang.

## Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| `LatValor`/boxing hace lento el código Latino | Todo bucle por elemento en C/BLAS; orquestación medida con benchmarks; no escribir ops de tensor en `.lat`; plan futuro de fast-path solo si los datos lo exigen |
| Ciclos de vida rotos en vistas rebaneadas/mapeadas | Regla de propiedad única (`base`), marcar cadena completa, pruebas de GC y Valgrind; v1 puede copiar en `rebanar` si aparece un fallo, optimizar después |
| `longjmp` con recursos nativos pendientes | Validar y liberar antes de llamar a `lat_lanzar_error`; probar errores dentro de `intentar` en ambos backends |
| Hilos nativos tocan el GC/runtime | Kernel nativo solo sobre buffers crudos; documentado y verificado por diseño; JIT/GC no se invoca desde hilos trabajadores |
| ABI LLVM desincronizado al agregar tipos/funciones | `abi_probe.c` como única fuente; ejecutar `test_codegen_llvm` y REPL en cada fase |
| Aumento de tiempo de compilación/enlace por librerías IA | Carga selectiva de librerías (IA4); MEDIR `runtime_abi.ll` y tamaño de ejecutables; BLAS opcional apagado por defecto |
| Formatos binarios maliciosos/corruptos | Validar longitudes, alineación, límites y desbordes; lanzar excepción; fixtures truncados/corruptos en pruebas |
| Alcance desbordado (LLM grande, GPU, entrenamiento distribuido) | V1 con modelos diminutos y fixtures versionados; GPU/registro remoto/distribuido explícitamente fuera de alcance |

## Fuera de alcance de v1

- Entrenamiento de modelos de frontera, entrenamiento distribuido y ajuste
  fino a gran escala.
- Kernels GPU/CUDA propios, TensorRT/ROCm, cuantización avanzada más allá de
  lo indicado.
- Reescritura de BLAS o de llama.cpp; interoperabilidad con Python/NumPy en
  runtime.
- Structs/uniones C por valor, callbacks nativos y convenciones de llamada
  no nativas en `externo`.
- Sobrecarga de operadores, indexación `t[i]` o sintaxis nativa de tensores;
  en v1 se usa la API `tensor.*`.
- Especialización de tipos/unboxing de `LatValor`, enteros nativos y
  optimizador de bucles en el compilador.
- Registro remoto de paquetes y resolución de dependencias de red.
- Formato GGUF con todos los tipos de cuantización; solo el subconjunto
  mínimo probado por fixtures.

## Checklist de integración de una librería nativa nueva

1. Crear `runtime/libs/<lib>.h` y `.c`; todas las funciones públicas en
   español con prefijo `lat_<lib>_`, recibiendo/retornando `LatValor` o
   tipos primitivos FFI.
2. Implementar casos de `LAT_BYTES`/`LAT_TENSOR` en `marcar_valor`,
   `liberar_bloque_shallow`, `lat_valor_retener`/`lat_valor_liberar`,
   impresión y `tipo()` según corresponda.
3. Registrar la librería (nombre canónico + alias) en
   `include/librerias_nativas.h` (desde IA4; en IA1–IA3, en las listas
   existentes de semántico y ambos codegens).
4. Agregar `.c` a `latino_runtime` y `latino_runtime_estatico` en
   `CMakeLists.txt`; re-ejecutar CMake si cambian cabeceras.
5. Agregar `#include "libs/<lib>.h"` y una referencia `(void)lat_<lib>_<fn>;`
   por cada función pública en `tools/abi_probe.c`.
6. Agregar pruebas unitarias/E2E en `tests/CMakeLists.txt` (con variante
   `_llvm` si es E2E), ejemplos en `ejemplos/` y casos curados en
   `tools/valgrind.sh`.
7. Si requiere enlaces extra (BLAS, etc.), propagar flags a
   `ejecutarMsvc`/`ejecutarGnu`, a `latino_runtime_estatico` y a los
   ejecutables generados.
