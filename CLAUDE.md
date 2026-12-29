# CLAUDE.md — Guía para Claude Code en latino-ia

## Qué es este proyecto

Compilador para el lenguaje de programación **Latino**, escrito en C++17.
Latino es un lenguaje en español que transpila `.lat → C → ejecutable nativo`.

La especificación completa del lenguaje vive en [SINTAXIS.md](SINTAXIS.md).

## Pipeline de compilación

```
archivo.lat → Lexer → Parser (AST) → resolución de módulos/inclusiones → expansión de macros → Análisis semántico → Generación C/LLVM → ejecutable
```

El código C generado enlaza con `runtime/latino.c` y las librerías de `runtime/libs/`.

## Estructura del proyecto

| Carpeta / archivo | Contenido |
|---|---|
| `src/` | Compilador: `lexer.cpp`, `parser.cpp`, `ast.cpp`, `expandidor_macros.cpp`, `impresor_fuente.cpp`, `analizador_semantico.cpp`, `compiler.cpp`, `compiler_llvm.cpp`, `runtime_abi_llvm.cpp`, `driver_compilacion.cpp`, `ejecutor_proceso.cpp`, `banderas_compilacion.cpp`, `yaml_latino.cpp`, `manifiesto.cpp`, `manejador_paquetes.cpp`, `manejador_paquetes_produccion.cpp`, `cli_paquetes.cpp`, `repl.cpp`, `sesion_repl.cpp`, `sesion_jit.cpp`, `editor_linea.cpp`, `main.cpp` |
| `include/` | Cabeceras del compilador (incluye `perfil.h`, `driver_compilacion.h`, `ejecutor_proceso.h`, `banderas_compilacion.h`, `yaml_latino.h`, `manifiesto.h`, `manejador_paquetes.h`, `cli_paquetes.h`, `repl.h`, `sesion_repl.h`, `sesion_jit.h` y `editor_linea.h`) |
| `runtime/latino.c/.h` | Runtime base: tipos dinámicos, aritmética, IO, memoria ref-contada |
| `runtime/libs/` | Librerías estándar en C: `cadena`, `lista`, `dic`, `mate`, `sis`, `archivo`, `paquete` |
| `ejemplos/` | Programas `.lat` con anotación `#salida:` para pruebas E2E, más `ejemplos/proyecto_hola/` (proyecto de muestra del manejador de paquetes) |
| `tests/` | Suites de prueba unitarias y E2E (CTest) |
| `input/` | Planes de trabajo (`PLAN_BASE.md`, `PLAN_LIBS.md`, `PLAN_POO.md`, `PLAN_LLVM.md`, `PLAN_MACROS.md`, `PLAN_HILOS.md`, `PLAN_EXCEPCIONES.md`, `PLAN_MANEJADOR_PAQUETES.md`, `PLAN_REPL.md`) |

## Cómo construir

Requisitos: CMake 3.12+ y Visual Studio 2022 (Windows) o GCC/Clang (Linux/macOS).

En Windows, `compilar_latino.ps1` automatiza todo el proceso: pregunta si se
quiere soporte para el backend LLVM y, si la respuesta es sí, instala LLVM
con `install_llvm.ps1` (ver sección "Backend LLVM") antes de configurar y
compilar.

```powershell
.\compilar_latino.ps1
# ¿Deseas soporte para el backend LLVM (--backend=llvm)? (s/N)
#   N -> genera y compila en build/     (--backend=llvm no disponible)
#   s -> instala LLVM si hace falta, genera y compila en build-llvm/
```

También se puede configurar y compilar a mano:

```powershell
# Genera la solución de Visual Studio 2022
cmake -B build -G "Visual Studio 17 2022" -A x64

# Compila en modo Release
cmake --build build --config Release
```

El ejecutable resultante (`latino.exe`) queda en `<directorio de
build>\src\Release\`.

## Cómo ejecutar pruebas

```powershell
cd build
ctest --output-on-failure
```

**No usar `ctest -j` (paralelo):** `invocador_c.cpp`/`invocador_llvm.cpp`
escriben el objeto/`.c` temporal de cada compilación en una ruta fija
(no única por proceso), así que varios `latino.exe` concurrentes se pisan
el mismo archivo temporal entre sí y producen fallos aleatorios (hallazgo
real de la Fase L11 de `PLAN_LLVM.md`).

### Gate de memoria (Valgrind)

`tools/valgrind.sh` compila ejemplos con los backends disponibles del build
indicado y ejecuta cada binario bajo Valgrind con
`--errors-for-leak-kinds=definite,indirect --error-exitcode=99`:

```bash
cmake -S . -B build-valgrind -DCMAKE_BUILD_TYPE=Debug -DLATINO_LLVM_BACKEND=OFF
cmake --build build-valgrind -j 4
tools/valgrind.sh                                   # ejemplos curados, backend C
BUILD=build-llvm tools/valgrind.sh                  # C + LLVM (si está habilitado)
BACKEND=llvm BUILD=build-llvm tools/valgrind.sh     # solo LLVM
tools/valgrind.sh ejemplos/hola.lat --estres 10000  # caso concreto + estrés
tools/valgrind.sh --build                           # configura/compila antes
```

El script no usa `--trace-children` (no instrumenta a `gcc`/`clang`) y carga
las supresiones de `tests/valgrind.supp`, que cubren solo *still reachable* de
LLVM/glibc, nunca fugas del runtime. Ver `input/PLAN_PERF.md`.

Suites de prueba disponibles:

| Suite | Qué cubre |
|---|---|
| `test_runtime_rango` | Valor runtime lazy `rango`, conversión `lista.alista` y errores de entrada/materialización |
| `test_runtime_memoria` | Contrato de memoria del runtime (PLAN_PERF): registro de bloques, raíces, temporales, ciclos y `lat_liberar_todo` |
| `test_lexer` | Tokenización |
| `test_parser` | Árbol AST |
| `test_ast` | Nodos del AST |
| `test_semantico` | Análisis semántico |
| `test_codegen` | Generación de código C |
| `test_funciones_anonimas_e2e` | Funciones anónimas en los backends C y LLVM, incluidas llamadas desde variables/listas/diccionarios, funciones almacenadas en diccionarios (callables/triggers) y acceso `.longitud()` a listas y diccionarios |
| `test_codegen` / `test_codegen_llvm` | Codegen de `retornar v1, v2` (empaque en `lat_lista_de_args`), asignación múltiple `a, b = f()` (desempaque con `lat_desempaquetar_elem`) y retorno sin valor (`lat_nulo`) |
| `test_tipado` | Tipado gradual opcional (Fase 27) |
| `test_poo` | Parser/semántico/codegen de POO: clases, herencia, interfaces (Fase 28) |
| `test_poo_e2e` | Programas POO completos (Fase 28) |
| `test_genericos` | Parser/semántico/codegen de genéricos: `<T>`, bounds, `donde`, turbofish (Fase 31) |
| `test_genericos_e2e` | Programas completos con genéricos, incluida interacción con módulos (Fase 31) |
| `test_e2e` | Programas completos en `ejemplos/` |
| `test_principal_e2e` | Invocación de `principal(argc, argv)` y el alias `inicio` en C y LLVM |
| `test_funciones_base` | Funciones built-in (`tipo`, `acadena`, etc.) |
| `test_incluir` | Sistema de inclusión textual (`incluir "archivo.lat"`) |
| `test_modulos` | Resolución unitaria de `exportar`/`importar` (Fase 30) |
| `test_modulos_e2e` | Programas completos de un solo módulo con `exportar` (Fase 30) |
| `test_modulos_multi` | Programas multi-archivo con `importar` (Fase 30) |
| `test_lib_cadena` | Librería `cadena` |
| `test_lib_lista` | Librería `lista` |
| `test_lib_dic` | Librería `dic` |
| `test_lib_mate` | Librería `mate` |
| `test_lib_sis` | Librería `sis` |
| `test_lib_archivo` | Librería `archivo` |
| `test_lib_paquete` | Librería `paquete`: carga dinámica real contra `tests/fixtures/paquete_fixture.c` (agregada en la auditoría de `input/`, ver `PLAN_LIBS.md`) |
| `test_codegen_llvm` | ABI del backend LLVM (Fase L2 de `PLAN_LLVM.md`) y, desde la Fase F6, codegen de FFI (`PLAN_FFI.md`); solo se registra si `LATINO_LLVM_BACKEND` está habilitado |
| `test_runtime_ffi` | Runtime de FFI con C: `LAT_PUNTERO`/`lat_ffi_verificar_tipo` (Fase F3 de `PLAN_FFI.md`) |
| `test_ffi` | Parser/semántico/codegen (backend C) de `externo`/`inseguro` (`PLAN_FFI.md`) |
| `test_ffi_e2e` | Programas completos con `externo`/`inseguro` llamando símbolos ya enlazados por defecto (Fase F7 de `PLAN_FFI.md`) |
| `test_macros` | Parser, impresor de fuente, expandedor/intérprete compile-time y generación C tras expansión (`PLAN_MACROS.md`) |
| `test_macros_e2e` | Programas completos con macros (incluidas `@mostrar`/`@afirmar`/`@tiempo`/`@expandir_macro`), en C y LLVM |
| `test_hilos_e2e` | Programas completos con `hilo`/`esperar`/`bloquear` y la API `hilos.*`, en C y LLVM |
| `test_yaml_latino` | Parser del subconjunto YAML de `latino.yaml` (mapas, secuencias, comillas, comentarios, BOM/CRLF, errores con línea/columna) |
| `test_manifiesto` | Esquema, valores predeterminados, validación y descubrimiento de `latino.yaml` |
| `test_manejador_paquetes` | `latino nuevo`/`construir`/`ejecutar` con dependencias inyectadas (sin compilar): plantillas, perfiles, rutas y errores |
| `test_banderas_compilacion` | Tabla perfil → flags GNU/MSVC/LLVM y preservación del modo legado |
| `test_paquetes_e2e` | Manejador de punta a punta con el binario real (variantes `test_paquetes_e2e` y `test_paquetes_e2e_llvm`) |
| `test_runtime_repl` | Barrera de recuperación de errores fatales del runtime (`PLAN_REPL.md`, R0): `lat_repl_*`, `lat_fatal`, desenrollado de raíces/temporales y `LAT_PUNTERO`; depende solo del runtime |
| `test_sesion_jit` | `LLJIT` persistente reutilizable (`PLAN_REPL.md`, R2): varios módulos, resolución de símbolos entre módulos y llamada a una función de celda (solo con LLVM) |
| `test_repl` | Orquestador `SesionRepl` (`PLAN_REPL.md`, R4/R7): persistencia de variables/funciones/clases/enums/macros, rollback, raíces GC, reinicio y guardar/cargar (solo con LLVM) |
| `test_repl_e2e` | REPL de punta a punta con el binario real y `stdin` redirigido: expresión, estado, multilínea, errores, `ans`, comandos, `]` y `:guardar`/`:cargar` (solo con LLVM) |
| `test_editor_linea` | `EditorLinea` en el camino de tubería y reglas del historial (CRLF, duplicados, tope); no depende de LLVM |
| `test_parser` (ampliación) | `parseParaRepl` y detección de celda incompleta (`si` sin `fin`, cadena sin cerrar, firma cortada) |

## Convenciones del código

### Nomenclatura de funciones de librería

El compilador mapea `lib.funcion(args)` → `lat_lib_funcion(args)` en C.

- Prefijo: `lat_` seguido del nombre de la librería y la función, todo en minúsculas y separado por `_`.
- Ejemplo: `dic.elementos(d)` → `lat_dic_elementos(LatValor d)`
- **Todos los nombres de funciones de librería deben estar en español.**

### Sistema de tipos en runtime

El tipo central es `LatValor` (unión tagueada):

```c
typedef struct { LatTipo tipo; union { ... } v; } LatValor;
```

Tipos: `LAT_NULO`, `LAT_LOGICO`, `LAT_NUMERO`, `LAT_CADENA`, `LAT_LISTA`, `LAT_DIC`.

### Agregar una función a una librería

1. Declarar en `runtime/libs/<lib>.h` como `LatValor lat_<lib>_<fn>(LatValor ...);`
2. Implementar en `runtime/libs/<lib>.c`
3. El compilador (`src/compiler.cpp`) ya mapea automáticamente `lib.fn` → `lat_lib_fn`
4. Agregar casos de prueba en `tests/test_lib_<lib>.cpp`

### Pruebas E2E en `ejemplos/`

Cada archivo `.lat` puede tener una anotación al final:

```latino
# salida: texto esperado
```

El runner de pruebas compila, ejecuta y compara la salida con ese valor.

## Uso del CLI

```powershell
# Punto de entrada: una función de nivel superior llamada `principal` se ejecuta
# tras las sentencias de nivel superior al compilar y ejecutar el programa.
# `inicio` es su alias; si se declaran ambos, `principal` tiene prioridad.
# Puede declararse sin parámetros o con (argc, argv); en este último caso,
# argc es la cantidad de argumentos del usuario y argv es una lista de cadenas
# (sin incluir el nombre del ejecutable).

# Compilar a ejecutable
latino ejemplos/hola.lat -o hola.exe --runtime runtime

# Compilar a un ejecutable con nombre concreto y, luego, invocarlo con argumentos
latino principal.lat -o principal.exe --runtime runtime
principal.exe "parametros" "aqui"
#salida:
#["parametros", "aqui"]

# Ejecutar argumentos pasados a principal(argc, argv) o su alias inicio
# (compila y ejecuta en un solo paso)
latino principal.lat "parametros" "aqui"
#salida:
#["parametros", "aqui"]

# `--` termina las opciones; permite pasar valores que comienzan con '-'
latino principal.lat -- -opcion valor

# Ejecutar directamente en memoria con el backend LLVM, pasando argumentos
# directamente (sin generar .obj/.exe intermedio en disco)
latino --jit principal.lat "parametros" "aqui"
#salida:
#["parametros", "aqui"]

# Emitir solo el código C generado
latino ejemplos/hola.lat --solo-c

# Volcar el AST para depuración
latino ejemplos/hola.lat --ast

# Abrir el REPL interactivo (requiere el backend LLVM; también `--repl`).
# Con stdin redirigido funciona en modo no interactivo, sin prompts ni colores.
latino
echo "1 + 2" | latino
#salida:
#3
```

### Manejador de paquetes

```powershell
# Crear un paquete (--bin predeterminado; --lib para biblioteca)
latino nuevo hola_mundo
cd hola_mundo

# Compilar con el perfil depuracion (destino/depuracion/)
latino construir
# Compilar con el perfil produccion (destino/produccion/)
latino construir --release
# Compilar y ejecutar; los argumentos del programa van tras `--`
latino ejecutar -- uno dos
# Apuntar a otro proyecto (todas las rutas relativas al manifiesto)
latino construir --manifiesto ejemplos/proyecto_hola
# Ayuda completa (también --ayuda y -h)
latino ayuda
```

El manifiesto es `latino.yaml` (subconjunto estricto de YAML, claves en
español); `construir`/`ejecutar` lo buscan en el directorio actual y sus
padres. Los diagnósticos van a `stderr` y `stdout` queda para el programa.
Códigos: `0` éxito, `1` compilación/E/S/ejecución, `2` uso o manifiesto
inválido. La CLI legada no cambia; los perfiles son una capa del manejador
(depuración por defecto, `--release` = producción).

## Referencia rápida del lenguaje

```latino
# Tipos
n = 42          # número (double)
s = "hola"      # cadena
b = cierto      # lógico
x = nulo
lst = [1, 2, 3]
d = {"clave": "valor"}

# Control de flujo
si / osi / sino / fin
desde i = 1 hasta 5 / fin
para i en rango(5) / fin
mientras cond / fin
repetir / hasta cond
elegir x / caso N: / defecto: / fin

# Funciones
funcion nombre(a, b = 2, c?)
    retornar a + b      # c? se enlaza a nulo si se omite
fin

# Parámetros opcionales: los requeridos van antes que los opcionales/default
# también funcionan en funciones anónimas, métodos, constructores y estáticos
# el default no puede referirse a los parámetros de su propia firma

# Múltiples valores de retorno (estilo Go): retornar varios y desempaquetar
funcion dividir(a, b)
    retornar a / b, a % b
fin

cociente, residuo = dividir(10, 3)   # cociente=3.33..., residuo=1
resultado = solo_valor(21)           # un destino: valor directo o lista si varios
u, v = uno()                         # un solo retorno: u=valor, v=nulo

# Librerías
incluir "cadena"
cadena.mayusculas("hola")   # "HOLA"
lista.alista(rango(5))     # [0, 1, 2, 3, 4]

l = [1, 2, 3]
l.longitud()                # 3  (acceso miembro a la longitud)
d = {"a": 1, "b": 2}
d.longitud()                # 2  (acceso miembro a la longitud)

# Funciones como valores en diccionarios (callables / triggers)
acciones = {}
acciones["sumar"] = fun(a, b) ret a + b fin
acciones["sumar"](10, 4)    # 14

# Operadores especiales
".."   # concatenación de cadenas
"~="   # coincidencia con RegEx
"?"    # ternario: cond ? a : b
```

## Backend LLVM (en desarrollo)

Plan completo en [input/PLAN_LLVM.md](input/PLAN_LLVM.md). Agrega un segundo
backend (`--backend=llvm`) que convive con el actual de C (`--backend=c`,
sigue siendo el predeterminado). Versión objetivo: **LLVM 18.x**, obtenido
con el mismo toolchain que compila `latino.exe` para evitar problemas de ABI
de C++ (API C++ nativa de LLVM, no la API-C):

| Plataforma | Cómo obtener LLVM 18.x |
|---|---|
| Windows | `.\compilar_latino.ps1` (pregunta e instala automáticamente) o `.\install_llvm.ps1` manualmente (ver aviso de espacio en disco en README.md) |
| Linux | `apt install llvm-18-dev` (o el paquete equivalente de la distro) |
| macOS | `brew install llvm@18` (apuntar `CMAKE_PREFIX_PATH`) |

**Estado (fases de `PLAN_LLVM.md`):** L0-L1 completas (plumbing de build +
enlace end-to-end, verificado con LLVM real). L2 completa (mecanismo de
ABI): `tools/abi_probe.c` fuerza a Clang a emitir `declare` de todo el
runtime; el `add_custom_command` de `CMakeLists.txt` genera
`generated/runtime_abi.ll` en cada build; `RuntimeAbiLLVM`
(`include/runtime_abi_llvm.h` / `src/runtime_abi_llvm.cpp`) lo importa y
expone `%struct.LatValor` y las firmas reales del runtime a
`GeneradorLLVM`, en vez de reconstruirlas a mano. Hallazgo clave: en
Windows x64/MSVC, `LatValor` se pasa/retorna **por puntero** (`sret` +
`ptr`), nunca por valor — cualquier codegen futuro (L3+) debe modelar cada
valor Latino como un puntero a una celda `alloca %LatValor`, nunca como un
struct LLVM por registro. L3 completa (tipos/literales/expresión), L4
completa (variables locales, asignación, expresiones compuestas), L5
completa (control de flujo: si/desde/mientras/repetir/elegir/romper), L6
completa (funciones de usuario y variádica: prototipo adelantado para
recursión, `retornar`, llamadas a funciones de usuario), L7 completa
(llamadas a builtins/las 7 bibliotecas/despacho dinámico
`lat_obj_llamar_metodo`) y L8 completa (POO: `nuevo`/`es`/`este`/`base`,
métodos de instancia y estáticos con la firma empaquetada `(sret, nargs,
args)` — distinta de la de una función de usuario porque el número de
argumentos de una llamada dinámica solo se conoce en tiempo de ejecución) —
todas verificadas con LLVM real vía pruebas de codegen unitarias
(`tests/test_codegen_llvm.cpp`, subcadena de IR + `verifyModule`, 206
comprobaciones). L9 completa (driver AOT): `GeneradorLLVM::generar()` ya
recorre el `Programa` real (ya no el módulo "hola mundo" de L1) y arma un
`main` que llama a `lat_set_args`/`lat_abi_verificar` antes de traducir el
resto del programa; nueva bandera `--solo-ir`. Verificado con LLVM real: los
27 ejemplos de `ejemplos/*.lat` con anotación `#salida:` compilan y ejecutan
con `--backend llvm` produciendo salida **idéntica byte a byte** a
`--backend c` (adelanta el gate de paridad de salida de la Fase L12 para
estos ejemplos; la paridad exhaustiva de todas las construcciones del
lenguaje sigue siendo el gate formal de L12), y las 44 suites de CTest
existentes siguen pasando. L10 completa (modo `--jit` vía `llvm::orc::LLJIT`,
ver `ejecutarJit` en `src/invocador_llvm.cpp`): ejecuta el mismo
`llvm::Module` en memoria, sin `.obj`/`.exe` intermedio. Tres hallazgos
reales de Windows documentados en el plan: (1) `DynamicLibrarySearchGenerator
::GetForCurrentProcess()` no resuelve símbolos enlazados STATIC dentro de
`latino.exe` (MSVC no exporta nada de un `.exe`) — el runtime para el modo
JIT (`latino_runtime_estatico`, target CMake) es una biblioteca DINÁMICA con
`WINDOWS_EXPORT_ALL_SYMBOLS`, cargada explícitamente por ruta con `Load()`,
copiada junto a `latino.exe` en cada build; (2) el `argv` sintético que
recibe el `main` JIT-eado debe ser `static` (no de pila), porque
`lat_set_args` guarda el puntero tal cual en una global del runtime; (3) el
proceso podía crashear DESPUÉS de que el programa ya ejecutó y retornó
correctamente, durante el desenrollado normal de C++ al salir (probable
orden de descarga de la DLL) — mitigado con `fflush(nullptr)` +
`std::_Exit()` inmediatamente después de `ejecutarJit`. Verificado con los
27 ejemplos con `#salida:`: salida y código de salida idénticos a
`--backend c`, sin archivos intermedios, sin crashes; 44 suites de CTest
siguen pasando. L11 completa: la suite de CTest pasó de 44 a 80 pruebas en el build sin LLVM
(140 con LLVM habilitado, que agrega las variantes `_llvm`) —
`tests/test_e2e.cpp`/`tests/test_harness.h` aceptan un backend opcional
(`c`/`llvm`) y `tests/CMakeLists.txt` registra una variante `_llvm` de cada
prueba E2E y de cada suite de librería/POO/funciones base/módulos,
reutilizando los mismos binarios ya compilados. Las 80 pasan al 100%
corriendo en serie (ver nota de `ctest -j` arriba, hallazgo de esta fase).
L12 completa (paridad y decisión de default): corrida completa de las 80
pruebas de CTest en serie (100% verde, 2680.82 s reales) más una medición
dedicada de tiempo de compilación y tamaño de binario sobre los 27 ejemplos
con ambos backends (`build/medir_paridad_l12.ps1`, script ad-hoc de esta
fase) — backend C: 127.3 s totales / ~360.5 KB promedio por ejecutable;
backend LLVM: 120.8 s totales (~5% más rápido) / ~360.1 KB promedio. Los
tres criterios de paridad del plan (salida idéntica, suites de librería en
verde, sin regresión de tiempo) se cumplieron, así que `--backend llvm` pasó
a ser el default en `src/main.cpp`, condicionado a `#ifdef LATINO_CON_LLVM`
(sin ese backend en el build, el único disponible sigue siendo `c`). Hallazgo
de esta fase: `--solo-c` (emite el C intermedio, solo tiene sentido para ese
backend) dependía implícitamente del viejo default `c`; se agregó una
bandera `backendExplicito` para que `--solo-c` sin `--backend` explícito siga
usando `c` en vez del nuevo default `llvm`, preservando el uso documentado en
README/CLAUDE.md sin romper la simetría de errores cuando el usuario sí pide
`--backend llvm --solo-c`. L13 (retiro futuro de `GeneradorC`) sigue fuera de
alcance temporal, sin cambios.

## Módulos: `exportar` / `importar` (en desarrollo)

Plan completo en [input/PLAN_MODULOS.md](input/PLAN_MODULOS.md). Agrega un
segundo mecanismo de organización de código, además de `incluir` (que no
cambia y sigue siendo el indicado para librerías estándar y scripts sin
necesidad de aislamiento): un archivo `.lat` que usa `exportar`/`importar`
se comporta como un módulo con ámbito propio, al estilo ES Modules/
TypeScript (ver sección X de [SINTAXIS.md](SINTAXIS.md)). La resolución
ocurre en tiempo de compilación, antes del análisis semántico
(`ResolutorModulos`, `include/resolutor_modulos.h` /
`src/resolutor_modulos.cpp`): reescribe el AST a un único `Programa` plano
con nombres de nivel superior manglados (`__mod_<slug>__<nombre>`), así que
ni `AnalizadorSemantico` ni `GeneradorC` ni `GeneradorLLVM` necesitan saber
que existieron módulos — la misma estrategia de "transformar el AST una
sola vez antes de la bifurcación de backend" que ya usó `PLAN_LLVM.md`.

**Estado (fases de `PLAN_MODULOS.md`):** M1-M6 completas. M1 (lexer/AST):
tres palabras reservadas nuevas (`exportar`, `importar`, `como`); nodos
`ImportarDecl`/`ExportarDesde` y campos `exportado`/`esDefecto`. M2
(parser): las tres formas de `importar` (nombrado con alias, `* como ns`,
por defecto) y `exportar` como prefijo de declaración o `exportar por
defecto`. M3 (resolución de un solo módulo, sin `importar`): mangling de
declaraciones de nivel superior y reescritura de referencias internas
(llamadas, `nuevo`, `es`, `base`, tipos por nombre de clase) respetando
sombreado de parámetros/locales. M4 (import nombrado + alias entre
archivos): DFS con memoización por ruta canónica, tabla de exportación por
módulo, detección de import circular. M5 (import de namespace y por
defecto): `importar * como ns` reescribe cada `ns.X` a su nombre interno
(o error si `X` no está exportado o `ns` no es un import de namespace);
`importar Nombre desde "ruta"` resuelve contra la clave especial
`"__defecto__"`. M6 (interacción con POO): herencia/interfaces/tipos
anotados que referencian un nombre importado ya funcionaban desde M4 sin
cambios; se agregó soporte para nombre de tipo calificado por namespace
(`nuevo ns.Clase(...)`, `es ns.Clase`, `extiende ns.Clase`, `implementa
ns.Iface`, tipo de campo/parámetro/retorno) vía
`Parser::parseNombreTipoCalificado()`. `runtime/latino.c`,
`runtime/libs/*`, `GeneradorC`, `GeneradorLLVM` y `AnalizadorSemantico` no
cambiaron en ninguna fase — solo reciben un `Programa` ya con nombres
únicos. M7 (re-export/barril, `exportar { X } desde "otro.lat"`) queda
diferida indefinidamente: la sintaxis se parsea desde M2 pero su
resolución no está implementada (sin efecto útil si se usa hoy más allá de
lo que M4 ya reporta explícitamente). Suites de prueba:
`tests/test_modulos.cpp` (unitarias sobre el AST resuelto),
`tests/test_modulos_e2e.cpp` y `tests/test_modulos_multi.cpp` (E2E vía
`latino` real, backends `c` y `llvm`).

## Genéricos al estilo de Rust (en desarrollo)

Plan completo en [input/PLAN_GENERICOS.md](input/PLAN_GENERICOS.md). Agrega
parámetros de tipo entre `<>` a `funcion`/`clase`/`estructura`/`interfaz`
(`clase Pila<T>`, `funcion identidad<T>(x: T): T`), restricciones ("bounds")
de interfaz con `:`/`+` y cláusula `donde`, y el operador turbofish
`::<...>` para instanciación explícita en posición de expresión (ver
sección XI de [SINTAXIS.md](SINTAXIS.md)). A diferencia de Rust, no hay
monomorphización: como `LatValor` ya es una unión tagueada dinámica, un
parámetro `T` se compila exactamente igual que uno sin anotar (erasure) —
`GeneradorC`/`GeneradorLLVM` no tienen ningún concepto nuevo de "tipo
genérico", solo evitan emitir el chequeo de runtime (`lat_verificar_tipo`)
para un parámetro cuyo nombre de tipo coincide con un `<T>` del
`FuncionDef`/`MetodoDef` (o de la `ClaseDef`/`EstructuraDef` envolvente,
para un método). Los bounds son estáticos únicamente: se verifican en el
analizador semántico contra el registro de tipos de POO (`implementa`)
solo cuando el tipo concreto se conoce en compilación (literal,
`nuevo Clase(...)`, variable anotada, o turbofish); no existe ni se agregó
un verificador de "implementa interfaz X" en runtime.

**Estado:** fases G1-G7 completas (sin PR/merge todavía). G1 (lexer):
palabra reservada `donde`, operador `::`. G2 (AST): `ParametroGenerico`
(`nombre` + `bounds`); campo `genericos` en `ClaseDef`/`EstructuraDef`/
`InterfazDef`/`FuncionDef`/`MetodoDef`; campo `tipoArgs` junto a cada
`tipoClase` existente; `tipoArgs` en `NuevoExpr`; `tipoArgsExplicitos`
(turbofish) en `Llamada`. G3/G4 (parser): `<...>` solo se intenta leer
como lista de tipos en cinco posiciones gramaticales fijas (nunca en
posición de expresión) — tras el nombre en declaraciones, en posición de
anotación de tipo, tras `nuevo Clase`, y tras `::` en una llamada — por lo
que no hay ambigüedad con el operador de comparación `<`/`>` sin
backtracking; `cerrarAngulo()` además separa `>=` en `>` + `=` cuando el
lexer los junta sin espacio (`Pila<numero>=...`). `extiende`/`implementa`/
`es` aceptan y descartan `<...>` tras el nombre (sustitución de tipo en la
base/interfaz queda para una fase futura). G5 (semántico): pila
`genericosActivos` (nombre → `ParametroGenerico`) empujada al entrar a una
declaración genérica, consultada por `validarTipoObjeto` antes que el
registro real de tipos; inferencia de parámetros genéricos en un sitio de
llamada por unificación simple contra el tipo del literal del argumento o
la anotación de una variable ya declarada (sin leer el AST más allá de
eso — no hay flow analysis); turbofish cuando la inferencia no alcanza
(p.ej. `T` solo aparece en el retorno); chequeo de bounds vía
`tipoImplementaInterfaz` (recorre la cadena `padre`). G6 (codegen):
hallazgo real de esta fase — la erasure NO era automática como asumía el
plan original: `GeneradorC`/`GeneradorLLVM` emitían igual
`lat_verificar_tipo(..., LAT_OBJETO, ...)` para cualquier parámetro
`TipoAnotado::Objeto`, generic o no, rompiendo en runtime cualquier
función genérica (`identidad(5)` fallaba el chequeo de tipo porque `5` no
es `LAT_OBJETO`); se corrigió construyendo, en `genFuncion`/`genMetodo` de
ambos backends, el conjunto de nombres genéricos activos (propios más los
de la clase/estructura envolvente) y saltando la emisión del chequeo para
esos nombres. G7 (módulos): verificado empíricamente sin cambios en
`resolutor_modulos.cpp` — `exportar clase Pila<T>` + `importar { Pila }
desde "..."` + `nuevo Pila<numero>()` compila y ejecuta correctamente.
Verificado solo con el backend `c` en esta máquina de desarrollo (LLVM
18.1 no está instalado aquí — `LATINO_LLVM_BACKEND` cae a `OFF` en
configuración pese al valor cacheado; el fix de G6 en
`compiler_llvm.cpp` replica el mismo patrón ya probado en `compiler.cpp`
pero queda pendiente de verificación con LLVM real). G8 completa: suite de
pruebas `tests/test_genericos.cpp` (parser + semántico + codegen, 59
comprobaciones), `tests/test_genericos_e2e.cpp` (6 `CasoTest` de un solo
archivo — inferencia, turbofish, bounds satisfechos, cláusula `donde`,
`Pila<T>`, `Par<A, B>` — más 1 `CasoTestMulti` que confirma
`exportar clase Pila<T>` + `importar { Pila } desde "..."` de punta a
punta vía el binario `latino` real, mismo patrón de
`test_modulos_multi.cpp`) y `ejemplos/genericos.lat` (E2E vía `test_e2e`).
Todo verificado solo con backend `c` (ver nota de LLVM arriba). Con esto
el plan v1 (fases G1-G8) queda completo; `nuevo Pila<Pila<numero>>()`
(anidado) e `implementa Contenedor<T>` con sustitución de tipo real siguen
fuera de alcance de v1 (ver "Fuera de alcance" del plan).

**Corrección posterior (2026-09-22):** la nota de arriba sobre "LLVM 18.1
no está instalado aquí" era incorrecta — se basaba solo en que `build/`
(el directorio en uso) no tiene LLVM configurado, sin revisar si existía
un directorio de build alternativo. Esta máquina sí tiene una instalación
real de LLVM 18.1.x vía vcpkg, accesible desde `build-llvm/` (ya
configurado con `LATINO_LLVM_BACKEND=ON`). Reconstruyendo ahí
(`cmake --build build-llvm --config Release`) y corriendo `ctest -C
Release`, tanto el fix de erasure de G6 como la interacción con módulos de
G7 quedan verificados con LLVM real: `test_genericos_e2e_llvm` y
`ejemplos/genericos_llvm` (vía `test_e2e`) pasan.

**Segunda corrección posterior (2026-09-22):** G7 se dio por verificado
solo con el caso "clase genérica exportada/importada sin bounds"
(`Pila<T>`), pero el propio G7 ya había anticipado el riesgo que faltaba
probar: "si `tipoArgs` almacenara nombres de tipo que también deban
manglearse cuando refieren a una clase importada — `Pila<OtraClaseDelModulo>`,
corregir en esta fase, no en G5". Ese caso (y su análogo con `bounds`,
`T: Comparable` importada de otro archivo) nunca se probó y de hecho
estaba roto: `ResolutorModulos` no reescribía `ParametroGenerico::bounds`
ni `tipoArgs`/`tipoArgsExplicitos`/`tipoRetornoArgs`. Corregido junto con
un hallazgo idéntico en `PLAN_MODULOS.md` (ver su propia sección de
Estado) — detalle completo en `PLAN_MODULOS.md`, "Corrección posterior".

## FFI con C al estilo de Rust (en desarrollo)

Plan completo en [input/PLAN_FFI.md](input/PLAN_FFI.md). Agrega `externo`,
un segundo mecanismo para consumir código C nativo, distinto de
`incluir "paquete"` (`runtime/libs/paquete.c`: carga dinámica en runtime
con una firma ya empaquetada a Latino): un bloque `externo` declara la
firma **real** de una función C (tipos con ancho fijo, punteros opacos,
ver sección XII de [SINTAXIS.md](SINTAXIS.md)) y se resuelve en tiempo de
**compilación**, al estilo de `extern "C"` de Rust. Toda llamada a una
función `externo` debe ocurrir dentro de un bloque `inseguro ... fin` (o
una función `funcion inseguro nombre(...)`) — análogo a `unsafe`: un
chequeo puramente estático, sin ningún efecto en runtime. `paquete` y
`externo` conviven indefinidamente, cada uno resuelve un problema
distinto.

**Estado:** fases F1-F7 completas; F8 (esta entrada) cierra el plan v1.
F1 (lexer/AST): palabras reservadas `externo`/`enlazar`/`inseguro`; enum
`TipoFFI` (`numero`/`cadena`/`logico`/`nulo` reutilizados del tipado
gradual + `entero8..64`/`natural8..64`/`puntero` nuevos); nodos
`ExternoBloque`/`InseguroBloque`; campo `inseguro` en `FuncionDef`. F2
(parser): `parseExterno()`/`parseFuncionExterna()`/`parseInseguro()`, con
`enlazar` opcional y tipo de retorno opcional (`TipoFFI::Nulo` por
defecto, equivalente a omitir `: void` en C — un `: nulo` explícito no se
puede escribir, porque `nulo` lexa como palabra reservada, no
identificador, la misma restricción sistémica que ya afecta a cualquier
anotación de tipo con nombre reservado, sin relación con FFI). F3
(runtime): `LAT_PUNTERO` nuevo en `LatTipo`/`LatValor` (`void*` sin
ref-conteo); constructor `lat_puntero`; `lat_ffi_verificar_tipo` (chequeo
dinámico, mismo patrón que `lat_verificar_tipo`); `p == nulo`/`p != nulo`
funcionan vía `son_iguales` — `p es nulo` no, porque `es` exige un
`Identificador` a su derecha y `nulo` es palabra reservada. F4
(semántico): tabla `funcionesExternas` separada de `funciones`; pila/
contador `inseguroActivo` que valida cada `Llamada` a un nombre externo;
chequeo de aridad exacta (sin variádicas) y de tipo estático cuando el
argumento es un literal o una variable ya anotada, degradado a runtime en
el resto de los casos; excepción explícita para el literal `nulo` hacia
un parámetro `puntero`. F5 (codegen backend C): declaraciones
`extern <firma C real>` + `#pragma comment(lib,...)` bajo `#ifdef
_MSC_VER` en el preámbulo; marshalling real de cada argumento
(`lat_ffi_verificar_tipo(...).como.X`, con un temporal + ternario para el
caso `nulo -> NULL` de un `puntero`) y del retorno (constructor de
runtime correspondiente); `invocador_c.cpp` agrega `-l<lib>` para GNU/
Clang. Hallazgo de esta fase: `InseguroBloque` no tenía caso en
`GeneradorC::genSentencia`/`recolectarVariables` — se agregó. F6 (codegen
backend LLVM): mismo marshalling, pero con GEP+load reales sobre
`%struct.LatValor` (nunca `.como.X`, eso es sintaxis de C) y, para el caso
`nulo -> puntero NULL`, una bifurcación real de basic blocks + `PHINode`
(nunca un `select`, que evaluaría ambos lados incondicionalmente);
`declararExterno` declara el símbolo nativo con su firma LLVM primitiva
real, nunca la firma empaquetada `(sret, ptr...)` de una función de
usuario/runtime. `tools/abi_probe.c` tuvo que agregar
`lat_puntero`/`lat_ffi_verificar_tipo` (F3 los dejó fuera, así que
`RuntimeAbiLLVM` no podía resolverlos); `ejecutarMsvc` (`invocador_c.cpp`)
ganó un parámetro `bibliotecasEnlazar` para agregar `<lib>.lib`
explícitamente, porque un objeto emitido por LLVM no tiene ningún
`#pragma comment` textual que embeber como el backend C. F7 (pruebas):
`tests/test_ffi.cpp` (codegen backend C, 17 comprobaciones), una sección
nueva en `tests/test_codegen_llvm.cpp` (codegen backend LLVM, 6 pruebas —
requirió hacer público `GeneradorLLVM::recolectarExterno`, igual que ya lo
son `recolectarTipos`/`declararFuncion`) y `tests/test_ffi_e2e.cpp` (4
`CasoTest` reales contra el binario `latino`: `abs`/`strlen`, `malloc`/
`free` con verificación de puntero nulo, chequeo dinámico de tipo sin
anotación estática, retorno `logico`) — todos sin `enlazar` (el caso con
`enlazar`/`MessageBoxA` abriría un diálogo real que bloquearía la
ejecución automática; su cobertura vive en `test_ffi.cpp`, verificando
solo el C generado). Verificado solo con el backend `c` en esta máquina de
desarrollo (LLVM 18.1 no está instalado aquí, mismo motivo que en
`PLAN_LLVM.md`/`PLAN_GENERICOS.md`); el código de `GeneradorLLVM` de F6/F7
replica patrones ya probados con LLVM real de fases anteriores, pero
queda pendiente de esa verificación. Con esto el plan v1 (fases F1-F8)
queda completo; bindgen automático, structs/uniones C por valor,
callbacks nativos, convenciones de llamada no nativas, unificar `externo`
con `paquete`, un `LAT_ENTERO64` sin pérdida de precisión y `link_name`
quedan fuera de alcance de v1 (ver "Fuera de alcance" del plan).

**Corrección posterior (2026-09-22):** igual que la nota de Genéricos más
arriba, "LLVM 18.1 no está instalado aquí" era incorrecto —
`build-llvm/` (segundo directorio de build, `LATINO_LLVM_BACKEND=ON`) ya
tiene una instalación real de LLVM 18.1.x vía vcpkg. Reconstruyendo ahí,
`test_codegen_llvm` (con la sección de F6/F7) pasa sus 233 comprobaciones
y `test_ffi_e2e` con `--backend llvm` pasa sus 4 casos de punta a punta —
el código de `GeneradorLLVM` de F6/F7 queda verificado con LLVM real, sin
cambios de código.

## Macros al estilo de Julia (en desarrollo)

Plan completo en [input/PLAN_MACROS.md](input/PLAN_MACROS.md). Agrega
`macro nombre(params) ... fin`, invocación con `@`, cuasi-cita `quote`/`$`,
símbolos `:nombre`, higiene con `esc()`, construcción programática del AST con
`Expr(...)` y las macros integradas `@mostrar`/`@afirmar`/`@tiempo`/`@expandir_macro`
(ver sección XIII de [SINTAXIS.md](SINTAXIS.md)).

**Estado:** fases M1-M7 completas y verificadas: 85/85 pruebas en el build C y
149/149 con LLVM habilitado (macros: 3/3 en C y 5/5 en LLVM, incluidas las
variantes `_llvm`). Las macros **no existen en runtime**: se ejecutan en tiempo de
compilación mediante un intérprete C++ (`ExpandidorMacros`) sobre valores
`ValorMacro`, y el AST resultante sustituye a `MacroDef`/`MacroInvocacion`
antes del análisis semántico y de ambos backends — por eso ni
`AnalizadorSemantico` ni `GeneradorC`/`GeneradorLLVM` conocen nodos de macro.
La expansión ocurre en `src/main.cpp` después de resolver módulos e
`incluir`, e imprime en stdout el texto que produce `@expandir_macro`.

Hallazgos de la implementación que conviene recordar:

- `construirExpr()` recibe los argumentos **sin** el símbolo de tipo;
  `Expr()` separa el primer argumento (`:llamada`, `:binaria`, ...) antes de
  delegar. Las macros incluidas construyen nodos directamente con el mismo
  convenio.
- `lat_negar()` del runtime es negación **numérica**: la negación lógica que
  genera `@afirmar` se baja a `cond == falso`, no a `Expr(:unaria, :!, ...)`.
- La expansión recorre todo el AST, así que `copiarSent()` debe conocer **todos**
  los tipos de `Sentencia` (incluidos `ClaseDef`/`EstructuraDef`/`InterfazDef`,
  `Elegir` y las declaraciones de módulos). Olvidar uno provoca errores de
  "sentencia no soportada dentro de una macro" en programas que no usan macros.
  (Este fallo apareció en la primera corrida completa y ya está corregido.)
- `@tiempo` necesita `tiempo_ns()` en el runtime core (`lat_tiempo_ns()`, reloj
  monotónico) y su referencia en `tools/abi_probe.c` para la ABI del backend
  LLVM. Solo se usa como sentencia en v1.
- `@expandir_macro` imprime durante la compilación, no en el ejecutable generado.
- Los nombres canónicos de las macros integradas y de `generar_simbolo` están en
  español; se conservan `show`/`assert`/`time`/`macroexpand`/`gensym` (y los
  alias `asegurar`/`gensimb`) por compatibilidad.

Fuera de alcance de v1: macros exportadas/importadas entre módulos, macros
variádicas, bloques multi-sentencia como valor de expresión y sustitución de
tipos en genéricos.

## Hilos estilo C# (en desarrollo)

Plan completo en [input/PLAN_HILOS.md](input/PLAN_HILOS.md). Palabras
reservadas nuevas: `hilo`, `esperar`, `bloquear`. Sintaxis:
`hilo t(x: expr, ...) ... fin`, `esperar t`, `bloquear(cerrojo) ... fin`,
más la API explícita `hilos.crear/esperar/dormir/rendir/cerrojo/entrar/salir/
cerrojo_liberar`.

Hallazgos importantes de la implementación:

- Los argumentos de un `hilo` se capturan por valor; `Parser::parseHilo`
  guarda la expresión en `ParamFuncion::valorInicial` (un `shared_ptr` para
  que el struct siga siendo copiable). El `:` de la captura es un
  **operador**, no un delimitador — usar `esperarOperador(":")`.
- Solo los cuerpos de `hilo` generan un trampolín con firma nativa
  (`void*(void*)` en C, `ptr(ptr)` en LLVM); las anónimas normales siguen
  siendo `LatFnModulo`. Un `retornar` dentro del hilo se baja a `goto` (C) o
  a un branch al bloque de salida (LLVM).
- El trampolín debe excluir los nombres `global` al recolectar locales, o
  una variable global compartida queda sombreada por una local y cada hilo
  incrementa su propia copia.
- `lat_hilo_iniciar` incrementa `g_marcosActivos` **antes** de crear el hilo
  nativo y `lat_hilo_esperar` lo decrementa tras el join. Sin eso, el creador
  puede barrer los argumentos capturados en la ventana entre
  `pthread_create` y la publicación del marco de raíces del hilo (una cadena
  capturada llegaba corrupta).
- `g_raices`/`g_temporales` son TLS; `g_registro` y `g_marcosActivos` son
  globales protegidos por `g_gcMutex`. `lat_recoger` solo barre si
  `g_marcosActivos == 1`.
- CMake usa `find_package(Threads)` y los invocadores GNU/Clang agregan
  `-pthread`; Windows usa `CRITICAL_SECTION`/`CreateThread` directamente.
- `tools/abi_probe.c` debe referenciar `lat_hilo_*`/`lat_hilos_*` para que
  `RuntimeAbiLLVM` pueda declararlos en el backend LLVM.
- `bloquear` se baja a un bloque simple en C (no a `do { } while (0)`, o un
  `romper` rompería el bloque en vez del bucle contenedor). `romper` libera
  solo los cerrojos tomados dentro del bucle que abandona; `retornar` libera
  todos los de la función.

- El arreglo TLS de temporales se realloca por hilo: cada trampolín debe
  llamar `lat_hilo_liberar_recursos()` al terminar (incluido el de
  `hilos.crear`), o el bloque escapa al morir el hilo.
- `tools/valgrind.sh` incluye `ejemplos/hilos.lat` en su gate curado. Verificado
  con Valgrind en 10 programas × 2 backends: 20/20 sin fugas (`definite` e
  `indirect` = 0); los cerrojos no liberados explícitamente son *still
  reachable*, no fuga.

Verificado con LLVM 18 real: `ctest` completo en serie, 153/153 en verde, con
`test_hilos_e2e` y sus variantes C/LLVM, `e2e_hilos` y modo `--jit`.

## Excepciones estilo TypeScript (input/PLAN_EXCEPCIONES.md)

Latino tiene excepciones **unchecked** (no verificadas): el compilador no
exige envolver llamadas en `intentar/atrapar`. El error solo ocurre en
runtime si se ejecuta `lanzar`. La anotación `@lanzar` es solo documentación
para IDEs/linters y no afecta a la compilación.

Sintaxis:

```latino
lanzar expresion                    // lanza una excepción
intentar { ... }                    // bloque de intento
atrapar (ident : TipoClase?) { ... }  // captura opcionalmente tipada
atrapar (ident) { ... }              // captura cualquier tipo
finalmente { ... }                  // bloque opcional, siempre se ejecuta
fin
```

Ejemplo:

```latino
clase Error
    fun Error(mensaje: cadena)
        este.mensaje = mensaje
    fin
fin

intentar
    lanzar nuevo Error("Algo salió mal")
atrapar (e: Error)
    escribir("Capturado: " .. e.mensaje)
fin

escribir("Continuando")
# salida: Capturado: Algo salió mal
#         Continuando
```

Hallazgos importantes de la implementación:

- `setjmp` se emite **directamente** en el código C generado (no vía función
  auxiliar), para que `longjmp` desde `lat_lanzar()` restaure el marco correcto.
- `fflush(stdout)` se llama antes de `longjmp` para no perder output
  bufferizado.
- `#pragma optimize("", off)` en `lat_lanzar()` para evitar problemas de
  `setjmp`/`longjmp` con optimizaciones en MSVC.
- `g_excepcion_valor` se resetea a `lat_nulo()` en `lat_intentar_pop()` para
  evitar referencias colgantes.
- `lat_intentar_push()` retorna el índice del contexto de salto; el código
  generado llama a `setjmp(g_excepcion_buf[idx])` directamente.
- Las variables de captura (`atrapar (e: Error)`) se declaran como `LatValor`
  antes del `if/else` de `setjmp` para estar en scope en ambas ramas.
- `parseMacro()` y la invocación `@macro` aceptan palabras reservadas como
  nombres de macro (p. ej. `macro lanzar(x)` y `@lanzar 7`).
- La aridad de `setjmp` la dicta el CRT, no el generador: en el UCRT de MSVC
  19.44 Clang emite `_setjmp(jmp_buf, frame_info)` (con
  `llvm.frameaddress.p0(0)`) y en glibc `__sigsetjmp(jmp_buf, savemask)`.
  `RuntimeAbiLLVM::emitirSetjmp` reproduce los argumentos desde el sitio de
  llamada del probe en `generated/runtime_abi.ll`; asumir un solo argumento
  produce un módulo inválido (corregido el 2026-12-08, ver
  `input/PLAN_EXCEPCIONES.md`).

Verificado en backend C, LLVM AOT y LLVM JIT: `test_excepciones` (26
comprobaciones, 0 fallos) y `ejemplos/excepciones.lat` (E2E con `#salida:`),
incluyendo propagación desde una función, captura tipada y `finalmente`. LLVM importa
desde `generated/runtime_abi.ll` el símbolo nativo `setjmp` y el buffer de
saltos según el ABI del target. Antes de `longjmp`, el runtime desenrolla los
marcos de raíces de las funciones abandonadas para que el recolector no
conserve punteros a celdas de pila ya inválidas.

## Parámetros por referencia (estilo C++)

`Tipo&` declara un parámetro por referencia (alias de la variable del
llamador) y `const Tipo&` una referencia de solo lectura. Un parámetro por
referencia se compila como `LatValor*` en la firma directa del backend C y
como el puntero de celda entrante en el backend LLVM; lecturas y escrituras
atraviesan el alias, así que las modificaciones se reflejan en el llamador.
El argumento debe ser una variable (lvalue), no un literal ni una expresión.
Solo se admiten en funciones nombradas de nivel superior: en métodos y
funciones anónimas son un error semántico, porque su convención de llamada
pasa los argumentos por valor y no pueden aliasar la celda original. `const`
sin `&` es un error de sintaxis. Ejemplo: `ejemplos/referencias.lat`; pruebas:
`tests/test_referencias.cpp` y las variantes E2E `e2e_referencias` /
`e2e_referencias_llvm`.

## Manejador de paquetes (input/PLAN_MANEJADOR_PAQUETES.md)

Plan completo en [input/PLAN_MANEJADOR_PAQUETES.md](input/PLAN_MANEJADOR_PAQUETES.md).
Agrega tres subcomandos inspirados en Cargo (`nuevo`, `construir`,
`ejecutar`), despachados sobre `argv[1]`: si el primer argumento es
exactamente uno de esos nombres (o `ayuda`), se ejecuta el manejador; en
cualquier otro caso se usa la CLI legada (`latino archivo.lat`), que no cambia
de comportamiento. El manifiesto es `latino.yaml`, un subconjunto estricto de
YAML con claves y valores en español (no se usa TOML ni ninguna biblioteca
YAML de terceros).

**Estado:** P1-P8 completas (v1 cerrada). Estructura de un proyecto:

```
hola_mundo/
├── latino.yaml
├── fuente/
│   └── principal.lat        # fuente/biblioteca.lat con --lib
├── destino/                 # artefactos por perfil, ignorado en Git
│   ├── depuracion/
│   └── produccion/
└── .gitignore               # `destino/`
```

Archivos nuevos (P1-P7):

| Archivo | Responsabilidad |
|---|---|
| `include/perfil.h` | `enum class Perfil` y `AjustesPerfil`; `ajustesLegado()` y `ajustesDePerfil()`. |
| `include/driver_compilacion.h` / `src/driver_compilacion.cpp` | Pipeline de compilación extraído de `main.cpp` (`compilarArchivo(OpcionesCompilacion)`). |
| `include/ejecutor_proceso.h` / `src/ejecutor_proceso.cpp` | `ejecutarPrograma()` (antes en `main.cpp`); en Windows usa `CreateProcessA` con la línea de comandos armada según `CommandLineToArgvW` (rutas con espacios), en Unix `fork` + `execv`. |
| `include/banderas_compilacion.h` / `src/banderas_compilacion.cpp` | Funciones puras perfil → flags GNU/MSVC/LLVM y `rutaPdb`. |
| `include/yaml_latino.h` / `src/yaml_latino.cpp` | Parser sintáctico del subconjunto YAML, con línea/columna. |
| `include/manifiesto.h` / `src/manifiesto.cpp` | Esquema, defaults, validación, `cargarManifiesto`, `buscarManifiesto`, `nombrePaqueteValido`. |
| `include/manejador_paquetes.h` / `src/manejador_paquetes.cpp` | `crearPaqueteNuevo`, `construirPaquete`, `ejecutarPaquete` e `imprimirAyuda`, con `DependenciasPaquete` inyectable. |
| `src/manejador_paquetes_produccion.cpp` | `dependenciasReales()` (solo la compila el target `latino`, para que la suite unitaria enlace el manejador sin LLVM). |

Decisiones que conviene recordar:

- **Compilación en proceso**, no autoinvocación: `construir`/`ejecutar` llaman
  al mismo driver que la CLI legada, con salida explícita. Como siempre se
  indica salida, el driver nunca auto-ejecuta; `ejecutar` lanza el artefacto
  explícitamente.
- **Perfiles**: `depuracion` (por defecto, `{0, símbolos}`) y `produccion`
  (`--release`, `{2, sin símbolos}`), sobrescribibles por
  `perfiles.<perfil>` del manifiesto. `aplicarPerfil` distingue ambos modos del
  perfil legado `{2, false, false}`, que conserva exactamente los flags
  históricos (CLI legada: `-O2` en GNU/Clang, sin flags en MSVC, `Default` sin
  pases IR en LLVM). Los pases de IR solo se activan en `produccion` del
  manejador; `simbolos` no aplica al backend LLVM en v1.
- **Bibliotecas** (`--lib`): recorren todo el pipeline con `soloC`/`soloIr` y
  dejan `destino/<perfil>/<salida>.c` o `.ll`, sin enlazar. `ejecutar` las
  rechaza con `rc=2` antes de compilar.
- **Rutas**: el artefacto y `entrada` se resuelven contra el directorio del
  manifiesto, no contra el `cwd`. `destino/<perfil>/` se crea antes de
  compilar; si la compilación falla se elimina el artefacto y su `.pdb`
  best-effort.
- **Diagnóstico**: todo va a `stderr` (stdout reservado al programa). Códigos
  `0`/`1`/`2`; `ejecutar` propaga el código del programa tal cual.
- **Sin red ni scripts**: el manifiesto es declarativo; `dependencias` falla
  con un error explícito en v1.

`ejemplos/proyecto_hola/` es el proyecto de muestra versionado (no lo toca el
glob `ejemplos/*.lat` de CTest porque está en un subdirectorio). Se compila y
ejecuta con `latino construir --manifiesto ejemplos/proyecto_hola` y
`latino ejecutar --manifiesto ejemplos/proyecto_hola`.

Verificación de P8: `ctest` completo en serie (sin `ctest -j`) en los builds
`build` (backend C) y `build-llvm` (LLVM 18.1, con las variantes `_llvm`),
más la compilación y ejecución del proyecto de muestra en ambos backends.

## REPL interactivo (input/PLAN_REPL.md)

Plan completo en [input/PLAN_REPL.md](input/PLAN_REPL.md). Ejecutar `latino`
sin argumentos (o `latino --repl`) abre un REPL que evalúa cada entrada como
una **celda** y conserva el estado de la sesión. Usa exclusivamente el backend
LLVM en modo JIT; en un build sin LLVM imprime un diagnóstico y termina con
`rc=2`. `latino archivo.lat`, `--jit`, AOT, el backend C y el manejador de
paquetes no cambian (D12).

Arquitectura y archivos nuevos:

| Archivo | Responsabilidad |
|---|---|
| `include/repl.h` / `src/repl.cpp` | Punto de entrada, bucle de celdas, comandos `:`/`?`/`]`, modo no interactivo y salida segura (D11) |
| `include/sesion_repl.h` / `src/sesion_repl.cpp` | AST acumulado, rollback, raíces GC, `:guardar`/`:cargar`/`:reiniciar` |
| `include/sesion_jit.h` / `src/sesion_jit.cpp` | `LLJIT` persistente, carga del runtime, `lookup` y llamada de símbolos |
| `include/editor_linea.h` / `src/editor_linea.cpp` | Editor raw, historial y colores (solo TTY) |
| `include/cli_paquetes.h` / `src/cli_paquetes.cpp` | Parseo de `nuevo`/`construir`/`ejecutar` compartido entre la CLI y `]` |

Decisiones clave (detalle en el plan, D1-D12):

- **Celdas incrementales:** se parsea solo la celda nueva, se resuelven sus
  `incluir`/`importar`, se expanden sus macros y se agrega al AST acumulado; el
  análisis semántico se rehace sobre todo el AST (puro, sin contexto de
  sesión aparte) y `GeneradorLLVM::generarCelda` produce un módulo nuevo sin
  `main` que define solo lo nuevo y declara `external` lo ya materializado.
  Las sentencias de celdas anteriores no se reejecutan ni sus macros se
  reexpanden.
- **Globales JIT con `ExternalLinkage`:** la primera celda que introduce una
  variable la define cero-inicializada; las siguientes la declaran externa.
  Mismo criterio para funciones y métodos. Los símbolos internos (anónimas,
  wrappers, trampolines de hilo) llevan prefijo `__latino_celda_<N>_`.
- **Eco y `ans`:** solo la última `ExprSentencia` de la celda copia su valor a
  `__repl_resultado` y `ans`; una celda de definiciones no cambia `ans`.
- **Raíces GC:** la sesión resuelve cada global JIT con `lookup` y la registra
  con `lat_raices_empujar`, sacando y volviendo a empujar el marco al crecer
  (el arreglo nunca se muta mientras está registrado).
- **Barrera de errores:** `lat_repl_entrar`/`lat_repl_restaurar` guardan y
  restauran raíces, temporales y la pila de `intentar`; `lat_fatal` y
  `lat_repl_recuperar` sustituyen los `exit(1)` del runtime y de las librerías.
  En Windows cada celda corre en una fibra porque el `longjmp` del CRT no
  puede atravesar marcos JIT; en Unix se usa `setjmp`/`longjmp` directo.
- **Modo no interactivo:** sin TTY no hay prompts, colores ni historial
  persistido; la misma semántica permite `echo "1 + 2" | latino` y las
  pruebas E2E. EOF con buffer vacío sale con 0; con una celda a medias avisa y
  sale con 1.

Hallazgos de la implementación que conviene recordar:

- `parseParaRepl` marca `incompleto` cuando el error cae sobre EOF o sobre el
  último `FinDeLinea`, y `Lexer::entradaIncompleta()` cubre cadenas/comentarios
  multilínea sin cerrar. La heurística de operador en espera del front-end
  **empalma** líneas con un espacio (unir con `\n` rompía `1 +` seguido de `2`,
  porque el parser no salta `FinDeLinea` dentro de una expresión).
- `:guardar`/`:cargar` aceptan rutas con espacios y comillas y reportan el
  `errno` real; `:cargar` avisa si el archivo termina en celda incompleta.
- `EditorLinea` activa el modo raw solo mientras se edita una línea y lo
  restaura antes de ejecutar la celda; en Windows usa `ReadConsoleInputW` y
  `WriteConsoleW` (UTF-16), y se degrada a `getline` sin VT/raw.
- `repl.cpp` no mantiene su propio historial: `:historial` lee
  `editor.historial()`. La salida usa `lat_liberar_todo()` + `fflush(nullptr)`
  + `_Exit(0)` (como `--jit`) tras restaurar el terminal y guardar el
  historial, porque `_Exit` no ejecuta destructores.
- `tools/abi_probe.c` no necesitó cambios: el código generado no llama a
  `lat_repl_*` (las llama el host) y `lat_fatal` es interno.

Limitaciones de v1 (documentadas en el plan): sin redefinición/hot-reload, sin
`Ctrl-C` durante la ejecución, sin autocompletado/`Ctrl-R`, sin caché de
módulos importados (reimportar el mismo módulo se rechaza como redefinición),
un error fatal en un hilo de usuario sigue terminando el proceso, y el coste
de reanalizar todo el AST es O(n²).

Medición (Windows, `build-llvm/`, Release): arranque + `:salir` ~47 ms de
mediana; arranque + celda `1 + 1` ~44 ms (el JIT de la primera celda no añade
un coste apreciable); 100 celdas ~1,1 s, 300 celdas ~8,4 s y 1000 celdas
~118 s (crecimiento cuadrático por reanálisis/codegen del AST acumulado).
Memoria: ~6,4 MB solo con el arranque, ~20 MB con 100 celdas y ~28 MB con 300;
cada celda retiene su módulo LLVM en el `JITDylib` hasta `:reiniciar`, que
jubila el JIT anterior en Windows (D11) y vuelve a empezar.

Verificación de R8: `ctest` completo en serie (nunca `ctest -j`) en
`build-llvm/` (LLVM 18.1 real, 172/172 en verde en 4518.83 s) y en `build/`
(sin LLVM, 98/98 en verde en 1852.56 s). `test_runtime_repl` y `test_editor_linea` corren
en ambos builds; `test_sesion_jit`, `test_repl`, `test_repl_e2e` y las
ampliaciones de `test_codegen_llvm` solo en el build con LLVM.

## Infraestructura de IA (input/PLAN_IA.md)

Fases IA1–IA11 completadas. Librerías nativas nuevas en `runtime/libs/`
(registradas de forma centralizada en `include/librerias_nativas.h` y con carga
selectiva en `src/invocador_c.cpp`):

| Librería | Propósito |
|---|---|
| `ia` | RNG determinista `xoshiro256**` por hilo, `aleatorio_normal`, `permutacion`, `configurar_hilos` |
| `binario` | Tipo nativo `LAT_BYTES`, lectura/escritura binaria, `mmap`, vistas y enteros little-endian |
| `tensor` | Tipo nativo `LAT_TENSOR` (`f32`/`f64`/`i32`/`i64`), vistas con cadena de propiedad, ops, `matmul` bloqueado/multihilo (y CBLAS opcional con `-DLATINO_CON_BLAS=ON`), kernels `_retro`, atención causal/GQA y RoPE |
| `serializacion` | `safetensors`, checkpoints `LATCKPT` y lector GGUF v3 (`F32`/`F16`/`Q8_0`/`Q4_0`) |
| `tokenizador` | BPE byte-level entrenable y serializable en C |
| `http` | Servidor/cliente HTTP/1.1 mínimo (monohilo, puertos efímeros, tabla de handles de sockets) |

Módulos de alto nivel en Latino: `biblioteca/ia/` (`autodif.lat`, `capas.lat`,
`perdidas.lat`, `optimizadores.lat`, `datos.lat`, `muestreo.lat`,
`transformer.lat`, `entrenamiento.lat`, `llama.lat`, `servidor.lat`),
empaquetado como dependencia local mediante `biblioteca/ia/latino.yaml`.

### Contrato de memoria, errores e hilos

- **Memoria:** `LAT_BYTES` y `LAT_TENSOR` son bloques únicos registrados en el
  GC; los buffers crudos están alineados a 64 bytes y las vistas mantienen vivo
  al dueño mediante `origen`/`base`.
- **Errores:** las librerías nativas validan tipos, formas, rangos y memoria y
  lanzan excepciones recuperables con `lat_lanzar_error(...)` (capturables con
  `intentar/atrapar` en C, LLVM y REPL), liberando temporales antes de lanzar.
- **Hilos:** los hilos trabajadores nativos (p. ej. `matmul` multihilo) solo
  operan sobre buffers crudos y nunca tocan `LatValor`, el GC ni
  `lat_lanzar_error`. El servidor HTTP v1 es monohilo.

### Dependencias locales en `latino.yaml`

```yaml
dependencias:
  ia:
    ruta: ../biblioteca/ia
```

Solo se soportan rutas locales en v1 (las URLs remotas y otras claves se
rechazan). El manejador resuelve transitivamente, detecta ciclos y añade rutas
de búsqueda para `incluir "<dep>/<archivo>.lat"`.

### Ejemplos y benchmarks de IA

```powershell
# Ejecutar ejemplos de IA
latino ejemplos/ia_mlp.lat --runtime runtime
latino ejemplos/ia_transformer.lat --runtime runtime
latino ejemplos/ia_entrenar_transformer.lat --runtime runtime
latino ejemplos/ia_llama.lat --runtime runtime
latino ejemplos/http.lat --runtime runtime

# Benchmark matmul 512x512 f32 (1 hilo vs 4 hilos vs automático)
latino tools/bench_ia11.lat -o bench_ia11.exe --runtime runtime
.\bench_ia11.exe
```

## Ramas y PRs

- Rama principal de desarrollo: `dev`
- Convención de ramas: `fase-<N>-<descripcion-breve>`
- Los PRs se dirigen siempre a `dev`
