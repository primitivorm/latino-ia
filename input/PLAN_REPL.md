# PLAN_REPL.md — REPL interactivo al estilo de Julia

## Objetivo

Agregar a `latino` un REPL interactivo inspirado en el de Julia:

- Ejecutar `latino` **sin argumentos** inicia el REPL.
- Cada entrada se evalúa como una **celda** (unidad de compilación/ejecución),
  con prompts `latino>` y `latino(continuación)>`.
- El estado de la sesión (variables, funciones, clases, estructuras, enums,
  macros, `incluir`/`importar` y `externo`) **persiste entre celdas**.
- Un error de compilación descarta la celda y continúa; un error de ejecución
  (`lat_error`, división entre cero, `lanzar` sin `atrapar`, etc.) también
  **no termina el proceso**.
- Se muestra el valor de la última expresión de la celda, al estilo de Julia,
  y queda disponible en `ans`.
- Modos y comandos de sesión: `?` (ayuda), `]` (manejador de paquetes),
  `:ayuda`, `:salir`, `:limpiar`, `:reiniciar`, `:guardar`, `:cargar`,
  `:historial`.
- Cuando `stdin` no es un terminal (tubería/redirección), el REPL funciona en
  **modo no interactivo**: sin prompts ni colores, con la misma semántica,
  para poder probarlo con CTest.

El REPL usa exclusivamente el **backend LLVM en modo JIT**. El backend C no se
modifica y no gana un REPL en v1.

## Alcance (v1)

- [x] R0: Runtime — barrera de recuperación de errores fatales.
- [x] R1: CLI y andamiaje — `latino` sin argumentos, `--repl`, ayuda, build sin LLVM.
- [x] R2: Sesión JIT reutilizable (`SesionJit`) extraída del modo `--jit`.
- [x] R3: Codegen LLVM de celdas (`GeneradorLLVM::generarCelda`).
- [x] R4: Orquestador de sesión (`SesionRepl`): estado, rollback, raíces GC.
- [x] R5: Front-end interactivo y modo no interactivo (`getline`).
- [x] R6: Editor de línea con historial y colores (solo TTY).
- [x] R7: Comandos de sesión (`:guardar`, `:cargar`, `:reiniciar`, `]`, `?`).
- [x] R8: Pruebas, documentación y cierre.

## Decisiones de diseño

### D1 — `latino` sin argumentos inicia el REPL; requiere LLVM

El despacho de `main.cpp` cambia así:

| Invocación | Comportamiento |
|---|---|
| `latino` | REPL interactivo (o no interactivo si `stdin` no es TTY) |
| `latino --repl` | Igual, explícito; no admite archivo, `-o`, `--ast`, `--solo-c`, `--solo-ir` ni `--jit` |
| `latino --repl --backend c` | Error de uso (`rc=2`): el REPL requiere LLVM |
| `latino archivo.lat ...` | CLI legada, sin cambios |
| `latino ayuda` / `--ayuda` / `-h` | Ayuda, sin cambios (se le agrega la línea del REPL) |
| `latino --backend c` sin archivo | Sigue siendo error "Falta el archivo de entrada" |

En un build sin LLVM (`LATINO_LLVM_BACKEND=OFF`), `latino` sin argumentos
imprime un diagnóstico claro y termina con `rc=2`:

```
El REPL requiere el backend LLVM, que no está habilitado en este build.
Compile con LATINO_LLVM_BACKEND=ON (ver input/PLAN_LLVM.md) o use:
  latino archivo.lat
  latino --ayuda
```

No se implementa un REPL sobre el backend C: obligaría a un intérprete o a
recompilar/enlazar un ejecutable por celda, justo lo que el JIT evita.

### D2 — Modelo de celdas con programa acumulado y codegen incremental

La sesión mantiene un **AST preparado acumulado** (`Programa`) con todo lo
declarado en celdas anteriores, y por cada celda nueva:

1. Parsea **solo la celda nueva**.
2. Resuelve sus `incluir`/`importar`, expande sus macros y la agrega al AST
   acumulado (con rollback si algo falla).
3. Ejecuta el análisis semántico sobre el **AST acumulado completo**. Es
   puro y sin efectos secundarios; reanalizar celdas viejas evita tener que
   construir un "contexto semántico de sesión" aparte. El coste O(n²) es
   aceptable para una sesión de REPL y se puede optimizar después.
4. Genera **un módulo LLVM nuevo** que:
   - declara como `external` los símbolos ya definidos en módulos anteriores;
   - define las declaraciones nuevas de esta celda (funciones, clases,
     estructuras, interfaces, enums, variables de nivel superior);
   - define `void @__latino_celda_<N>()` con **solo las sentencias de esta
     celda**.
5. Agrega el módulo a un `LLJIT` persistente y llama a
   `__latino_celda_<N>()`.

Así no se reejecutan las sentencias de celdas anteriores (sus efectos
secundarios ya ocurrieron), no se reexpanden sus macros (no se repiten
`@mostrar` ni `@tiempo`) y las declaraciones viejas se referencian por nombre
desde el JIT, que mantiene vivos todos los módulos de la sesión.

**No se permite redefinir** una función, clase, estructura, interfaz o enum
con el mismo nombre en una celda posterior: el análisis semántico del AST
acumulado lo detecta como redefinición y la celda se rechaza. Reasignar una
variable de nivel superior sí está permitido (es una `Asignacion` normal).
La redefinición estilo Julia queda fuera de alcance de v1 (ver "Fuera de
alcance").

### D3 — Estado persistente en globales JIT con linkage externo

Hoy `GeneradorLLVM::declararGlobales` crea cada variable de nivel superior
como un `llvm::GlobalVariable` con `InternalLinkage` y nombre `v_<nombre>`.
Eso no sirve entre módulos: un módulo posterior no puede resolver un símbolo
interno de otro.

En modo REPL:

- La primera celda que introduce una variable crea su `GlobalVariable` con
  **`ExternalLinkage`** y cero inicializado (`LAT_NULO` es el valor 0).
- Las celdas posteriores crean una **declaración externa** del mismo
  `GlobalVariable` (sin inicializador), que el JIT resuelve contra la
  definición de la celda que la introdujo.
- El mapa `globales_` del generador sigue apuntando a la `GlobalVariable`
  (definida o declarada), así que `genExpr(Identificador)` y
  `genAsignacion` no cambian.

Las mismas reglas aplican a funciones y métodos:

- Una función nueva se define con su nombre canónico `lat_fn_<nombre>`.
- Una función vieja se declara externa con la misma firma (incluido el
  atributo `sret` del primer parámetro).
- Un método nuevo se define como `lat_fn_<Clase>_<metodo>`; uno viejo se
  declara externo. `NuevoExpr` y `LlamadaBase` siguen llamando a
  `declararMetodo`, que en modo REPL decide entre definición y declaración.

Los símbolos internos que **no** se referencian por nombre desde otras
celdas (funciones anónimas, wrappers de función-valor, trampolines de hilo)
llevan un prefijo único por celda (`__latino_celda_<N>_...`) para evitar
colisiones en el `JITDylib` compartido. Sin ese prefijo, dos celdas generarían
`lat_fn_anon_0`, `lat_fn_wrapper_f`, etc. y el JIT fallaría por símbolo
duplicado.

### D4 — Raíces GC: el host registra las celdas globales del JIT

Las `GlobalVariable` del JIT son memoria estática del módulo, no están en el
registro del GC y el runtime no las conoce. Si una recolección ocurriera sin
raíces, podría liberar cadenas/listas/diccionarios alcanzables solo desde
ellas.

La sesión resuelve la dirección de cada global (`v_x`, `ans`,
`__repl_resultado`, ...) con `LLJIT::lookup` y mantiene un arreglo estable de
`LatValor*` registrado con `lat_raices_empujar`. `__repl_resultado` no forma
parte del AST del usuario: `generarCelda` la agrega explícitamente a
`globales_` (definición en la primera celda, declaración externa después) y
la sesión la incluye en las raíces junto con `ans`. Al agregar una global
nueva:

1. `lat_raices_sacar()` para retirar el marco de la sesión.
2. Reasignar el arreglo de punteros (nunca se muta mientras está registrado).
3. `lat_raices_empujar(arreglo.data(), arreglo.size())`.

El marco de la sesión queda como marco más externo del hilo principal. Las
funciones generadas siguen empujando/sacando sus propios marcos como hoy.
`lat_recoger` solo barre si `g_marcosActivos == 1`; con el marco de la sesión
activo esa condición se cumple al final de una celda sin hilos, y todas las
globales están cubiertas.

`ans` se implementa como una variable de nivel superior más (`ans = nulo` en
el preludio de la sesión), incluida en las raíces y en el AST acumulado para
que el analizador semántico la vea declarada.

### D5 — Recuperación de errores de ejecución sin matar el proceso

Hoy el runtime termina el proceso con `exit(1)` en muchos caminos:
`abortar`, `lat_error`, `lat_lanzar` sin `intentar`, `lat_verificar_tipo`,
`lat_ffi_verificar_tipo`, errores de índices/arreglos, `lat_hilo_error`,
`lista.a_lista` sobre un rango inválido, etc. Un REPL no puede sobrevivir así.

Se agrega al runtime una **barrera de recuperación**:

```c
/* runtime/latino.h */
#include <setjmp.h>

void lat_repl_entrar(void);       /* snapshot de raíces/temporales + activa=1 */
jmp_buf *lat_repl_buffer(void);   /* buffer TLS donde el host hace setjmp */
void lat_repl_salir(void);        /* éxito: activa=0, descarta el snapshot */
void lat_repl_restaurar(void);    /* tras longjmp: desenrolla raíces/temporales */
int  lat_repl_activo(void);       /* TLS; 0 en hilos de usuario */

/* Imprime un error con el prefijo estándar y recupera/termina. */
void lat_fatal(const char *mensaje);

/* Para sitios que ya imprimieron su propio mensaje: longjmp si hay REPL,
 * exit(1) si no. No imprime nada (preserva los mensajes actuales). */
void lat_repl_recuperar(void);
```

El host hace el `setjmp` **directamente en su propio marco**, nunca en una
función auxiliar que retorne:

```cpp
lat_repl_entrar();
if (setjmp(*lat_repl_buffer()) == 0) {
    fnCelda();                 // llamada al símbolo JIT, sin objetos C++ vivos
    lat_repl_salir();
} else {
    lat_repl_restaurar();      // el runtime ya imprimió el diagnóstico
    estado = ErrorRuntime;
}
```

Reglas de implementación:

- `setjmp` se hace en una función de `SesionRepl` que no tenga destructores
  C++ no triviales vivos entre el `setjmp` y la llamada a `fnCelda()`.
- `lat_repl_entrar` también guarda `g_excepcion_tope` y `g_excepcion_valor`;
  `lat_repl_restaurar` los restaura. Sin eso, un error fatal dentro de un
  `intentar` abandonado dejaría la pila de `setjmp` con entradas colgadas y
  un `lanzar` posterior podría saltar a un marco que ya no existe.
- `lat_repl_restaurar` reutiliza el mismo desenrollado de marcos de raíces que
  ya usa `lat_excepcion_desenrollar_raices` (se extrae a un helper común) y
  hace `fflush(stdout)` antes del salto, igual que `lat_lanzar`.
- En Windows, el `longjmp` del CRT no puede atravesar un marco JIT generado por
  LLVM sin metadata de desenrollado. `SesionRepl` ejecuta cada celda en una
  fibra; `lat_repl_instalar_fibra` registra la fibra host y
  `lat_repl_recuperar` vuelve a ella antes de restaurar raíces. El host elimina
  la fibra suspendida y la sesión continúa. El camino `setjmp`/`longjmp` se
  conserva en Unix y en pruebas directas del runtime de Windows.
- Todos los `exit(1)` del runtime y de `runtime/libs/*` se reemplazan por
  `lat_fatal(...)` o por el `fprintf` existente seguido de
  `lat_repl_recuperar()`. En modo CLI normal el comportamiento y los mensajes
  deben quedar **idénticos**.
- `g_repl_*` son TLS. Un error fatal dentro de un hilo creado por `hilo`
  (que no tiene barrera) sigue terminando el proceso: se documenta como
  limitación de v1.
- `Ctrl-C` durante la **ejecución** de una celda no se captura en v1 (haría
  falta instrumentar el código JIT o un mecanismo cooperativo). `Ctrl-C` en el
  prompt sí cancela la línea (fase R6).

### D6 — Detección de celda incompleta

El parser hoy lanza `ErrorSintaxis` y `Parser::parse()` imprime el error y
devuelve `nullptr`. Para el REPL se agrega una entrada que no imprime y
distingue "error" de "falta terminar":

```cpp
struct ResultadoParseo {
    std::unique_ptr<Programa> programa;
    bool incompleto = false;   // el error ocurrió en FinDeArchivo
    int linea = 0;
    std::string mensaje;
};

ResultadoParseo Parser::parseParaRepl();
```

`Parser::error` marca `incompleto` cuando el token actual es
`TokenType::FinDeArchivo` (por ejemplo, un `si` sin `fin`, una `(` sin cerrar
o una cadena sin terminar). El REPL, ante `incompleto`, muestra
`latino(continuación)>` y sigue acumulando líneas.

Además, el front-end aplica una **heurística léxica mínima** antes de parsear:
si la última línea termina en un operador binario (`+`, `-`, `*`, `/`, `%`,
`^`, `..`, `=`, `==`, `!=`, `<`, `>`, `<=`, `>=`, `&&`, `||`, `,`, `:`, `?`)
o deja una comilla/paréntesis/corchete/llave abiertos, pide continuación
aunque el parser no haya llegado a EOF. Es una regla del REPL, no un cambio
en la gramática de Latino (los saltos de línea siguen siendo terminadores de
sentencia en un archivo `.lat`).

### D7 — Eco de resultados y `ans`

- Solo se muestra el valor si la **última sentencia de nivel superior de la
  celda** es una `ExprSentencia`.
- El generador, en modo REPL, evalúa esa expresión y copia el resultado a una
  global de sesión `__repl_resultado` (y a `ans`).
- El host lee `__repl_resultado` y lo imprime con `lat_a_cadena` si su tipo no
  es `LAT_NULO`. Así `escribir("hola")` no imprime un `nulo` extra, y una
  asignación (`x = 1`) no produce eco.
- El formato es el de `escribir`/`lat_a_cadena`: las cadenas se muestran sin
  comillas. Una representación con comillas al estilo Julia queda para v2.
- `ans` conserva el último valor mostrado. En una celda sin expresión final
  (por ejemplo, solo definiciones) `ans` no cambia. v1 no actualiza `ans` en
  asignaciones.

### D8 — Front-end: prompts, modos y modo no interactivo

Prompts:

```
latino>
latino(continuación)>
```

Modos y comandos (solo cuando el buffer está vacío):

| Entrada | Acción |
|---|---|
| `?` | Hoja de ayuda del lenguaje y del REPL |
| `?tema` | Ayuda de un tema conocido (`funcion`, `clase`, `macro`, `hilo`, ...) |
| `] nuevo ...`, `] construir ...`, `] ejecutar ...`, `] ayuda` | Reenvía al manejador de paquetes en proceso |
| `:ayuda` | Igual que `?` |
| `:salir` / `:q` | Libera el runtime y termina con código 0 |
| `:limpiar` | Limpia la pantalla (secuencia ANSI / `cls`) |
| `:reiniciar` | Descarta la sesión JIT y el estado, y empieza de cero |
| `:guardar <ruta>` | Escribe las celdas exitosas como fuente `.lat` |
| `:cargar <ruta>` | Lee un archivo y lo evalúa como una celda |
| `:historial` | Muestra el historial numerado |

`]` no es modal en v1: ejecuta **un** comando de paquete y vuelve a
`latino>`. Se apoya en `crearPaqueteNuevo`, `construirPaquete` y
`ejecutarPaquete` (`include/manejador_paquetes.h`), con un parseo mínimo de
sus opciones. Los diagnósticos del manejador siguen yendo a `stderr`.

Detección de terminal: `_isatty(_fileno(stdin))` en Windows,
`isatty(STDIN_FILENO)` en Unix. Si no es TTY:

- no se imprimen prompts ni colores;
- se leen líneas de `stdin` con la misma lógica de continuación;
- al llegar a EOF se termina con código 0;
- los resultados y errores van a `stdout`/`stderr` como siempre.

Esto permite `echo "1 + 2" | latino` y las pruebas E2E con CTest.

### D9 — Macros, `incluir` e `importar` entre celdas

**Macros.** `ExpandidorMacros` es estático y hoy elimina los `MacroDef` del
programa. Para que una macro definida en una celda se pueda usar en otra, se
agrega un registro de sesión opcional:

```cpp
struct RegistroMacros {
    std::unordered_map<std::string, std::shared_ptr<MacroDef>> definiciones;
    int contadorGensym = 0;
};

static bool expandir(Programa &programa, std::ostream &reporte,
                     RegistroMacros *sesion = nullptr);
```

- Al encontrar un `MacroDef`, se guarda una copia profunda en
  `sesion->definiciones` (se reutilizan `copiarSent`/`copiarExpr`, hoy
  privados del expandedor).
- Al expandir una invocación, se busca primero en el programa y luego en el
  registro de sesión.
- `contadorGensym` persiste en la sesión para que los nombres generados por
  `generar_simbolo`/higiene no colisionen entre celdas.
- Si la celda falla después de registrar macros, se restaura el snapshot del
  registro (no quedan macros a medio definir).
- Redefinir una macro en una celda posterior es válido: gana la última
  definición (son compile-time).

**`incluir`.** `procesarInclusionesLat` hoy es estático en
`driver_compilacion.cpp`. Se extrae a un helper compartido que recibe el
`std::set<std::string>& visitados`; la sesión conserva ese conjunto entre
celdas. Incluir dos veces el mismo archivo en celdas distintas se ignora
silenciosamente, como ya ocurre dentro de un mismo pipeline.

**`importar`.** Se admite en cualquier celda. La resolución manglea los
nombres de forma determinista (`__mod_<slug>__<nombre>`). Limitación de v1:
volver a importar **el mismo módulo** en otra celda produce declaraciones
duplicadas y el análisis semántico rechaza la celda como redefinición; el
usuario puede seguir usando los nombres ya importados. Un caché de módulos
con tablas de exportación por sesión queda para v2.

**`externo`.** Se permite en cualquier celda. `recolectarExterno` es
idempotente sobre el AST acumulado. En el JIT, la resolución de símbolos
nativos depende del proceso; en Windows se agrega
`DynamicLibrarySearchGenerator::GetForCurrentProcess()` como **segundo**
generador (después del runtime DLL) para que `abs`, `strlen`, etc. de la CRT
resuelvan. Si un símbolo no existe, la celda falla con el error del JIT y el
REPL continúa.

### D10 — Salida y diagnóstico

- `stdout`: resultados, prompts (solo TTY) y salida del programa del usuario.
- `stderr`: errores de sintaxis/semánticos, errores de ejecución, avisos y
  diagnósticos del manejador de paquetes.
- En modo no interactivo no hay prompts: `stdout` queda limpio para comparar
  en pruebas.
- `@mostrar`/`@expandir_macro` siguen imprimiendo en tiempo de compilación
  por `stdout`, una sola vez por celda (no se reexpanden celdas viejas).

### D11 — Salida y reinicio seguros

El modo `--jit` actual llama a `lat_liberar_todo()`, `fflush(nullptr)` y
`std::_Exit(codigo)` para evitar el crash de desenrollado de C++ en Windows
(hallazgo L10). El REPL reutiliza esa mitigación al salir:

```cpp
lat_liberar_todo();
std::fflush(nullptr);
std::_Exit(0);
```

`Ctrl-D`/EOF y `:salir` pasan por ese camino. `:reiniciar` destruye el
`SesionJit` (o lo jubila si se confirma el problema de teardown), llama a
`lat_liberar_todo()` (que también vacía el registro de enums) y crea una
sesión nueva. Si destruir el `LLJIT` a mitad de proceso resultara inestable en
Windows, se conserva el JIT viejo en una lista de "jubilados" y se documenta
el crecimiento de memoria; la decisión final se toma en R3 con LLVM real.

### D12 — Sin cambios en el backend C ni en la CLI legada

`GeneradorC`, `compilarArchivo`, `construirPaquete`/`ejecutarPaquete` y el
formato de los artefactos no cambian. El REPL es una capa nueva que usa el
pipeline existente (parser, módulos, macros, semántico) y el generador LLVM.
Las pruebas actuales deben seguir pasando sin modificaciones.

## Arquitectura

```
                 stdin (TTY o tubería)
                          |
                    EditorLinea (R6) / getline (R5)
                          |
                     SesionRepl (R4)
        +-----------------+------------------+
        |                 |                  |
   Parser::parseParaRepl  ExpandidorMacros  ResolutorModulos /
        |                 |  (RegistroMacros)  procesarInclusionesLat
        +-----------------+------------------+
                          |
                 AnalizadorSemantico (AST acumulado)
                          |
              GeneradorLLVM::generarCelda (R3)
                          |
                  SesionJit (LLJIT persistente, R2)
                          |
                 runtime/latino.c (barrera REPL, R0)
```

### Archivos nuevos

| Archivo | Responsabilidad |
|---|---|
| `include/repl.h` / `src/repl.cpp` | Punto de entrada, bucle interactivo, comandos, modo no interactivo |
| `include/sesion_repl.h` / `src/sesion_repl.cpp` | Orquestación de celdas, AST acumulado, rollback, raíces GC |
| `include/sesion_jit.h` / `src/sesion_jit.cpp` | `LLJIT` persistente, carga del runtime, lookup y llamada de símbolos |
| `include/editor_linea.h` / `src/editor_linea.cpp` | Editor de línea TTY, historial, colores (R6) |
| `include/registro_macros.h` (o dentro de `expandidor_macros.h`) | Registro de macros de sesión |
| `tests/test_repl.cpp` | Pruebas unitarias de `SesionRepl` |
| `tests/test_repl_e2e.cpp` | Pruebas de punta a punta con el binario real |
| `tests/test_runtime_repl.cpp` | Pruebas de la barrera de recuperación del runtime |

### Archivos existentes que se tocan

| Archivo | Cambio |
|---|---|
| `src/main.cpp` | Despacho de `argc == 1`/`--repl`; guardas `LATINO_CON_LLVM` |
| `include/compiler_llvm.h` / `src/compiler_llvm.cpp` | `OpcionesGeneracionRepl`, `generarCelda`, linkage externo, prefijos, eco |
| `include/invocador_llvm.h` / `src/invocador_llvm.cpp` | `ejecutarJit` pasa a usar `SesionJit`; se conserva `_Exit` en el llamador |
| `runtime/latino.h` / `runtime/latino.c` | API `lat_repl_*`, `lat_fatal`, helper de desenrollado, reemplazo de `exit(1)` |
| `runtime/libs/lista.c`, `runtime/libs/hilos.c` | Reemplazo de `exit(1)` por `lat_repl_recuperar()` |
| `include/parser.h` / `src/parser.cpp` | `ResultadoParseo` y `parseParaRepl()` |
| `include/expandidor_macros.h` / `src/expandidor_macros.cpp` | Registro de macros y contador de gensym de sesión |
| `src/driver_compilacion.cpp` | Extraer `procesarInclusionesLat` a un helper reutilizable |
| `src/CMakeLists.txt` | Nuevas fuentes bajo `if(LATINO_LLVM_BACKEND)` |
| `src/manejador_paquetes.cpp` | Texto de `imprimirAyuda` con el REPL |
| `README.md`, `CLAUDE.md` | Documentación del REPL y sus límites |

## Fases

### R0 — Runtime: recuperación de errores fatales

**Objetivo:** que un error de ejecución no termine el proceso cuando hay una
barrera REPL activa, sin cambiar el comportamiento normal.

Tareas:

1. Extraer de `lat_excepcion_desenrollar_raices` un helper
   `lat_desenrollar_hasta(MarcoRaices *objetivo, size_t temporales)`.
2. Agregar estado TLS: `g_replActiva`, `g_replBuffer`, `g_replRaices`,
   `g_replTemporales`, `g_replExcepcionTope`, `g_replExcepcionValor`,
   `g_replProfundidad`.
3. Implementar `lat_repl_entrar`, `lat_repl_buffer`, `lat_repl_salir`,
   `lat_repl_restaurar`, `lat_repl_activo`.
4. Implementar `lat_fatal` y `lat_repl_recuperar`. `lat_fatal` imprime
   `Error de ejecución: <mensaje>` y hace `fflush(stdout)`; `lat_repl_recuperar`
   no imprime y también hace `fflush(stdout)` antes del salto.
5. Reemplazar los `exit(1)` de `latino.c`:
   - `abortar` → `lat_fatal(mensaje)`.
   - `lat_error` → imprime y `lat_repl_recuperar()`.
   - `lat_lanzar` sin `intentar` → imprime y `lat_repl_recuperar()`.
   - `lat_verificar_tipo`, `lat_ffi_verificar_tipo`, errores de arreglos,
     `lat_intentar_push` desbordado, `lat_hilo_error` → `lat_repl_recuperar()`
     tras su mensaje actual.
6. Reemplazar `exit(1)` en `runtime/libs/lista.c` y `runtime/libs/hilos.c`.
7. En `lat_liberar_todo`, asegurarse de que el estado `g_repl*` quede limpio
   (no debe quedar una barrera apuntando a marcos liberados).

Criterios de aceptación:

- Sin barrera, los mensajes y códigos de salida son idénticos a los actuales.
- Con barrera, `lat_error`, `1/0`, `lanzar` sin `atrapar`, índice inválido y
  `lat_verificar_tipo` recuperan el control y dejan `g_raices` consistente.
- Las 80/140+ pruebas existentes siguen pasando en serie.

### R1 — CLI, andamiaje y build sin LLVM

Tareas:

1. `include/repl.h`:
   ```cpp
   struct OpcionesRepl {
       bool interactivo = true;      // se ajusta a isatty en tiempo de ejecución
       std::string backend = "llvm";
       std::vector<std::string> argumentos;
   };
   int iniciarRepl(const OpcionesRepl &opciones = {});
   ```
2. `src/repl.cpp`: bucle mínimo que lee líneas con `std::getline`, acumula y
   llama a `SesionRepl::evaluar`. En esta fase no hay editor raw ni colores.
3. `src/main.cpp`:
   - `argc == 1` → `iniciarRepl()`.
   - `--repl` en el parseo de opciones → validar que no haya archivo ni
     opciones incompatibles y llamar a `iniciarRepl()`.
   - `#ifdef LATINO_CON_LLVM` alrededor del include/llamada; sin LLVM,
     imprimir el diagnóstico de D1 y devolver 2.
4. `src/CMakeLists.txt`: agregar `repl.cpp` y `sesion_repl.cpp` dentro del
   bloque `if(LATINO_LLVM_BACKEND)`. El código sin LLVM no se compila.
5. `imprimirAyuda`: agregar la línea "latino (sin argumentos) — REPL
   interactivo (requiere LLVM)".

Criterios de aceptación:

- En un build LLVM, `latino` sin argumentos abre el REPL; `--ayuda` sigue
  mostrando la ayuda y terminando con 0.
- En un build sin LLVM, `latino` sin argumentos muestra el diagnóstico y
  termina con 2.
- `latino archivo.lat` no cambia.

### R2 — `SesionJit`: LLJIT persistente reutilizable

Tareas:

1. Extraer de `ejecutarJit` la creación del `LLJIT`, la carga del runtime
   (`latino_runtime_estatico` por ruta en Windows,
   `GetForCurrentProcess` en ELF/Mach-O) y la inicialización del target.
2. `SesionJit`:
   ```cpp
   class SesionJit {
   public:
       static std::unique_ptr<SesionJit> crear(std::string *error);
       bool agregarModulo(std::unique_ptr<llvm::Module> modulo,
                          std::unique_ptr<llvm::LLVMContext> contexto,
                          std::string *error);
       void *buscar(const std::string &nombre, std::string *error);
       bool llamarVoid(const std::string &nombre, std::string *error);
       llvm::LLJIT &lljit();
   };
   ```
3. Usar `mangleAndIntern` para los nombres de símbolos (prefijo `_` en
   Mach-O) en vez de asumir el nombre crudo.
4. En Windows, agregar un segundo `DynamicLibrarySearchGenerator`
   `GetForCurrentProcess()` para resolver símbolos de la CRT usados por
   `externo` (D9). Verificar que no sombree al runtime DLL.
5. `ejecutarJit` se reescribe sobre `SesionJit`, conservando exactamente el
   `_Exit` y los mensajes actuales. El REPL no usa `_Exit` hasta `:salir`.

Criterios de aceptación:

- `latino --jit ejemplos/hola.lat` sigue funcionando igual.
- Un módulo que referencia un símbolo definido en un módulo agregado antes
  resuelve y ejecuta correctamente (prueba unitaria con LLVM real).
- `SesionJit` no destruye el `LLJIT` entre celdas.

### R3 — Codegen LLVM de celdas

Tareas:

1. Agregar a `compiler_llvm.h`:
   ```cpp
   struct OpcionesGeneracionRepl {
       std::string prefijoSimbolos;          // "__latino_celda_3_"
       std::string nombreFuncionCelda;       // "__latino_celda_3"
       // Símbolos ya materializados en módulos anteriores. Todo nombre del
       // AST acumulado que NO esté aquí se define en este módulo.
       std::set<std::string> variablesDefinidas;
       std::set<std::string> funcionesDefinidas;
       std::set<std::string> metodosDefinidos;   // "Clase.metodo"
       std::set<std::string> tiposDefinidos;     // clases/estructuras/interfaces
       std::set<std::string> enumsDefinidos;
       const ListaSent *sentenciasCelda = nullptr;
       bool primeraCelda = false;
       bool capturarResultado = false;
       std::string nombreGlobalResultado = "__repl_resultado";
       std::string nombreGlobalAns = "ans";
   };

   std::unique_ptr<llvm::Module> generarCelda(
       Programa &acumulado, const OpcionesGeneracionRepl &opciones);
   ```
2. `declararGlobales(programa, modulo, definidas)`:
   - nombre no definido → `ExternalLinkage` con inicializador nulo (lo define
     este módulo);
   - nombre definido → `ExternalLinkage` sin inicializador (declaración
     externa).
   La sesión calcula el conjunto de globales del AST acumulado completo
   (`recolectarVariables`), no solo de la celda: así el preludio `ans` y las
   variables globales de celdas viejas quedan cubiertos.
3. `declararFuncion(f, modulo, externa)` y
   `declararMetodo(clase, metodo, modulo, externa)`: mismas firmas y
   atributos, con `ExternalLinkage` cuando ya existen.
4. `generarCelda`:
   - `recolectarTipos`/`recolectarExterno` sobre el AST acumulado;
   - `declararGlobales` en modo REPL, más `__repl_resultado` explícita;
   - declarar todas las funciones del AST acumulado, definir solo las que no
     están en `funcionesDefinidas`; igual para métodos, clases, estructuras,
     interfaces y enums;
   - recolectar anónimas solo de `sentenciasCelda`, con nombres prefijados;
   - registrar los miembros de enums **nuevos** (`lat_enum_agregar_miembro`);
   - en la primera celda, emitir `lat_set_args(0, nullptr)` y
     `lat_abi_verificar(...)` (mismo cálculo que `generar()`);
   - crear `void @__latino_celda_<N>()` cuyo prólogo escribe `nulo` en
     `__repl_resultado` (así una celda sin expresión final no repite el eco
     anterior), traducir `sentenciasCelda` con `genBloque`, capturar el
     resultado si corresponde, `lat_recoger_nulo`, `ret void`.
5. `genSentencia(ExprSentencia)`: si `capturarResultado_` está activo,
   copiar el valor a `__repl_resultado` y a `ans`. El flag solo se activa al
   traducir la última sentencia de la celda si es una `ExprSentencia`.
6. Prefijar `lat_fn_anon_`, `lat_fn_wrapper_`, `lat_hilo_tramp_` con
   `prefijoSimbolos`.
7. Verificar con `llvm::verifyModule`; si falla, devolver `nullptr` sin tocar
   el JIT.

Criterios de aceptación (con LLVM 18 real):

- IR de una celda contiene `__latino_celda_0`, `@v_x` con linkage externo y
  una declaración externa de una función de la celda anterior.
- Una celda que solo define una función no ejecuta su cuerpo.
- El eco se emite solo para la última `ExprSentencia`.
- El prólogo de `__latino_celda_N` escribe `nulo` en `__repl_resultado`.
- No hay colisiones de `lat_fn_anon_0` entre dos celdas.

### R4 — `SesionRepl`: orquestación, rollback y raíces

Tareas:

1. `SesionRepl` con:
   ```cpp
   class SesionRepl {
   public:
       SesionRepl(std::ostream &salida, std::ostream &errores);
       ResultadoCelda evaluar(const std::string &fuente);
       bool guardar(const std::string &ruta) const;
       ResultadoCelda cargar(const std::string &ruta);
       void reiniciar();
   private:
       Programa acumulado;
       std::vector<std::string> celdasFuente;
       // Símbolos ya materializados por celdas anteriores: son exactamente
       // los conjuntos que recibe OpcionesGeneracionRepl en R3.
       std::set<std::string> variablesDefinidas;
       std::set<std::string> funcionesDefinidas;
       std::set<std::string> metodosDefinidos;   // "Clase.metodo"
       std::set<std::string> tiposDefinidos;
       std::set<std::string> enumsDefinidos;
       std::set<std::string> archivosIncluidos;
       RegistroMacros macros;
       std::vector<LatValor *> celdasGlobales;
       std::unique_ptr<SesionJit> jit;
       int indiceCelda = 0;
   };
   ```
2. Preludio de sesión: `ans = nulo` como primera sentencia del AST acumulado
   (así el analizador semántico la ve declarada y `recolectarVariables` la
   incluye). No forma parte de `sentenciasCelda`: nunca se ejecuta, y su valor
   inicial sale de la cero-inicialización de su `GlobalVariable`.
3. `evaluar`:
   - parsear con `parseParaRepl`; si `incompleto`, devolver `Incompleta`;
   - preparar la celda: `incluir` (visitados compartidos), `importar`,
     macros con `RegistroMacros`;
   - guardar snapshots de tamaños, macros y visitados;
   - agregar las sentencias preparadas al AST acumulado;
   - analizar el AST completo; si falla, restaurar snapshots y devolver
     `ErrorSemantico`;
   - generar el módulo con `generarCelda`; si falla, rollback;
   - `jit->agregarModulo`; si falla, rollback;
   - actualizar `variablesDefinidas`/`funcionesDefinidas`/`metodosDefinidos`/
     `tiposDefinidos`/`enumsDefinidos` con lo que el módulo acaba de definir, y
     registrar las globales nuevas como raíces;
   - llamar a la celda con la barrera de R0;
   - leer `__repl_resultado` y, si su tipo no es `LAT_NULO`, imprimirlo con
     `lat_a_cadena` (`ans` ya quedó actualizado por el código generado, así
     que el host no toca esa global);
   - devolver `Ok` o `ErrorRuntime`.
4. Las declaraciones de una celda con error de **runtime** persisten (igual
   que en Julia: la definición ya se materializó); los efectos ya ocurridos
   no se revierten. Los errores de sintaxis/semántica/codegen sí hacen
   rollback completo del AST y del registro de macros.
5. `:reiniciar`: destruir/jubilar el JIT, `lat_liberar_todo()`, limpiar
   todos los registros, volver a crear el JIT y el preludio.
6. `guardar`: unir `celdasFuente` con líneas en blanco. `cargar`: leer el
   archivo completo y evaluarlo como una celda.

Criterios de aceptación:

- Variables, funciones, clases, enums y macros persisten entre celdas.
- `1 / 0` no termina la sesión; la siguiente celda funciona.
- Una celda con error semántico no deja declaraciones a medio agregar.
- `:reiniciar` deja la sesión como recién iniciada.
- Las globales del JIT sobreviven a un `lat_recoger` forzado.

### R5 — Front-end interactivo y no interactivo

Tareas:

1. `src/repl.cpp`: bucle con buffer, prompts, `parseParaRepl`/`Incompleta`,
   comandos `:`/`?`/`]`.
2. `EditorLinea` con implementación `getline` (sin raw mode todavía).
3. Modo no interactivo: mismo bucle sin prompts cuando `stdin` no es TTY.
4. `?` y `?tema`: hoja de ayuda en español con la sintaxis rápida y los
   comandos del REPL.
5. `]`: parseo mínimo y llamada a `crearPaqueteNuevo`,
   `construirPaquete`, `ejecutarPaquete` o `imprimirAyuda`.
6. Manejo de EOF: si el buffer está vacío, `:salir`; si hay una celda
   incompleta, reportar "entrada incompleta" y salir con 1 (o descartar y
   salir con 0, a decidir en la implementación; se prefiere 1 para que una
   tubería truncada no pase desapercibida).

Criterios de aceptación:

- `echo '1 + 2' | latino` imprime `3` y termina con 0.
- Un bloque multilínea por tubería funciona.
- `latino` en terminal muestra `latino>` y `latino(continuación)>`.
- `:salir`, `:guardar` y `:cargar` funcionan.
- `] ayuda` y `] construir` no rompen la sesión.

### R6 — Editor de línea, historial y colores

Tareas:

1. Implementación raw de `EditorLinea`:
   - Windows: `_getch()`/`ReadConsoleInput`; Unix: `termios` + `read`.
   - Flechas arriba/abajo, Inicio/Fin, Backspace/Delete.
   - `Ctrl-A`/`Ctrl-E`/`Ctrl-K`/`Ctrl-U`/`Ctrl-W`, `Ctrl-L` (limpiar),
     `Ctrl-C` (cancelar línea y volver al prompt), `Ctrl-D` (EOF en línea
     vacía).
   - `Ctrl-R` (búsqueda inversa) queda fuera de v1.
2. Historial en memoria y persistido en
   `%APPDATA%\latino\historial.txt` (Windows) o
   `$HOME/.latino_historial` (Unix); sin duplicados consecutivos, tope de
   1000 entradas. `:historial` lo muestra numerado.
3. Colores ANSI solo en TTY, respetando `NO_COLOR`; habilitar
   `ENABLE_VIRTUAL_TERMINAL_PROCESSING` en Windows 10+.
4. Si el editor raw falla, degradar a `getline` sin historial ni colores.

Criterios de aceptación:

- En terminal, las flechas navegan el historial y `Ctrl-C` cancela sin
  terminar el proceso.
- En tubería no se emite ningún escape ANSI ni prompt.
- El historial sobrevive entre ejecuciones.

### R7 — Comandos de sesión y modos

Tareas:

1. `:guardar`/`:cargar` con rutas relativas al `cwd` y errores claros.
2. `:reiniciar` según D11.
3. `:limpiar` multiplataforma.
4. `]` con `nuevo`, `construir`, `ejecutar`, `ayuda`; reutilizar el parseo de
   opciones del manejador (extraer lo común de `main.cpp` si hace falta).
5. `?tema`: tabla estática de temas (`funcion`, `clase`, `estructura`,
   `interfaz`, `enum`, `macro`, `hilo`, `excepcion`, `externo`, `modulo`,
   `incluir`, `repl`). Sin sistema de documentación nuevo.

Criterios de aceptación:

- `:guardar sesion.lat` y luego `:cargar sesion.lat` reproducen el estado
  declarativo (no el estado de ejecución).
- `] construir --release` compila el paquete del `cwd` y vuelve al prompt.
- `?macro` muestra ayuda sin salir del REPL.

### R8 — Pruebas, documentación y cierre

Tareas:

1. Registrar las pruebas nuevas en `tests/CMakeLists.txt` solo cuando
   `LATINO_LLVM_BACKEND` esté habilitado (salvo `test_runtime_repl`, que
   depende solo del runtime).
2. Ejecutar `ctest` completo **en serie** en `build/` (sin LLVM) y
   `build-llvm/` (LLVM 18.1 real), nunca con `-j`.
3. Actualizar `README.md` (sección de uso/REPL) y `CLAUDE.md` (estructura,
   pipeline, limitaciones).
4. Revisar que `tools/abi_probe.c` no necesite cambios: el código generado no
   llama a `lat_repl_*` (las llama el host), y `lat_fatal` es interno.
5. Medir el coste de arranque y de una celda trivial; documentar el
   crecimiento de memoria por módulos retenidos.

Criterios de aceptación:

- Todas las pruebas nuevas y existentes pasan en ambos builds.
- No hay regresiones en la CLI legada, `--jit`, AOT, paquetes, macros, POO,
  genéricos, FFI, hilos ni excepciones.
- La documentación describe el REPL, sus comandos y sus límites.

## Pruebas

### `tests/test_runtime_repl.cpp` (runtime)

- `lat_repl_entrar()` + `setjmp` + `lat_error(...)` → recupera y el proceso
  sigue.
- `división entre cero` → recupera.
- `lanzar` sin `atrapar` con barrera → recupera; sin barrera, un proceso hijo
  termina con 1 (si el harness lo permite).
- Tras recuperar, `g_raices`/`g_numTemporales` vuelven al snapshot; una
  recolección posterior no corrompe.
- `lat_repl_activo()` es 0 en un hilo creado con `hilo`.

### `tests/test_parser.cpp` (ampliación)

- `si cierto\n` → `incompleto = true`.
- `si cierto\nfin\n` → completo.
- `funcion f(\n` → incompleto.
- `"cadena sin cerrar` → incompleto.
- `1 +` → el parser puede reportar error; la heurística del REPL decide
  continuación (probar la heurística en `test_repl.cpp`).

### `tests/test_repl.cpp` (unitarias, LLVM)

Con `SesionRepl` y `std::ostringstream`:

- `x = 1` + `x + 1` → `2`.
- `funcion doble(n) ... fin` + `doble(21)` → `42`.
- `clase Punto ... fin` + `nuevo Punto(2, 3).x` → `2`.
- `ans` tras una expresión; no cambia tras una definición.
- `1 / 0` → `ErrorRuntime`; la celda siguiente funciona.
- Celda con error semántico → no queda declarada; repetirla corregida
  funciona.
- `si cierto` → `Incompleta`; con `fin` → `Ok`.
- Macro definida en una celda e invocada en otra.
- `incluir` de un archivo temporal en dos celdas no duplica declaraciones.
- Reimportar el mismo módulo → error controlado (limitación D9).
- Redefinir una función → error controlado.
- `:reiniciar` limpia variables y funciones.
- `lat_recoger` forzado tras varias celdas no libera valores vivos.

### `tests/test_codegen_llvm.cpp` (ampliación)

- `generarCelda` emite `__latino_celda_0`, `main` ausente, `@v_x` externo.
- Una función vieja aparece como `declare` externa.
- `lat_fn_anon_` lleva el prefijo de la celda.
- `verifyModule` pasa en todos los casos.
- El eco solo se emite para la última `ExprSentencia`.

### `tests/test_repl_e2e.cpp` (E2E, LLVM)

Invoca el binario real con `stdin` por tubería y compara `stdout`/código:

| Caso | Entrada | Salida esperada |
|---|---|---|
| Expresión | `1 + 2\n` | `3\n` |
| Estado | `x = 10\nx * 2\n` | `20\n` |
| Función | `funcion doble(n)\n retornar n * 2\nfin\ndoble(21)\n` | `42\n` |
| Multilínea | `si cierto\n escribir("ok")\nfin\n` | `ok\n` |
| Error y recuperación | `1 / 0\n2 + 2\n` | `4\n` en stdout, error en stderr, `rc=0` |
| `ans` | `40 + 2\nans\n` | `42\n42\n` |
| `:salir` | `:salir\n` | `rc=0` |
| `:guardar`/`:cargar` | archivo temporal | estado equivalente |
| Sin LLVM | `latino` | diagnóstico y `rc=2` (solo build sin LLVM) |

Las pruebas E2E deben usar un directorio temporal propio y limpiarlo; no
dependen de la terminal ni de colores.

## Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| `longjmp` a través de marcos C++ | `setjmp` en una función sin objetos no triviales vivos; llamada al JIT por puntero a función; documentar la disciplina |
| Crash de desenrollado al salir en Windows | Mismo `_Exit` + `fflush` + `lat_liberar_todo` que `--jit`; verificar en R3/R8 |
| Globales JIT no visibles para el GC | Arreglo estable de `LatValor*` registrado con `lat_raices_empujar`; prueba con `lat_recoger` forzado |
| Símbolos duplicados entre módulos | Prefijo por celda para símbolos internos; prohibir redefinición de declaraciones en v1 |
| `LLJIT` acumula módulos y memoria | Documentar; `:reiniciar` libera; una futura fase puede usar `ResourceTracker` |
| Reimportar módulos duplica declaraciones | Limitación documentada; error semántico controlado; caché de módulos en v2 |
| Macros con nombres generados colisionan | `contadorGensym` persistente en `RegistroMacros` |
| `Ctrl-C` no interrumpe una celda en ejecución | Fuera de alcance v1; documentar |
| Errores en hilos matan el proceso | La barrera es TLS; documentar que solo el hilo principal se recupera |
| Sin LLVM no hay REPL | Diagnóstico claro y `rc=2`; el requisito se cumple en el build estándar con LLVM |
| Reanalizar todo el AST es O(n²) | Aceptable para sesiones humanas; optimización incremental futura |
| El parser imprime a `stderr` y no se captura | v1 usa `stderr` real; las pruebas E2E lo capturan; un sink de diagnósticos queda para v2 |

## Fuera de alcance (v1)

- REPL sobre el backend C.
- Redefinición/hot-reload de funciones, clases, estructuras, interfaces o
  enums (sí se permite reasignar variables).
- Interrumpir una celda en ejecución con `Ctrl-C`.
- Autocompletado, resaltado de sintaxis y `Ctrl-R`.
- Sistema de documentación real para `?tema` (solo tabla estática).
- `]` modal como el Pkg de Julia (v1 ejecuta un comando por línea).
- `;` para modo shell.
- Guardar/restaurar el estado JIT completo (solo se guarda la fuente).
- Caché de módulos importados entre celdas.
- Reexpansión incremental de macros o análisis semántico incremental.
- Soporte de `principal`/`inicio` como entrypoint automático al definirla
  (en el REPL se llama explícitamente).
- Cambios en `SINTAXIS.md`: el REPL no agrega sintaxis al lenguaje.

## Estado

R0-R8 completas. R0 (barrera de recuperación del runtime) y R2 (`SesionJit`)
son independientes del resto; R1 dejó la CLI y el andamiaje. La verificación
final se hizo con LLVM 18 real (`build-llvm/`) y con el build sin LLVM
(`build/`), con `ctest` en serie (nunca `-j`).

**R3 (codegen LLVM de celdas):** `GeneradorLLVM::generarCelda` genera el
módulo de una celda sobre el AST acumulado de la sesión y sin `main`:
`declararGlobales` en modo REPL usa `ExternalLinkage` (definición cero
inicializada para lo nuevo, declaración externa para lo ya materializado);
`declararFuncion`/`declararMetodo` reciben `externa` y aplican el mismo
criterio; las funciones anónimas, wrappers y trampolines de hilo llevan
`prefijoSimbolos` para no colisionar en el JITDylib compartido; solo se
registran en `lat_enum_agregar_miembro` los enums nuevos; la primera celda
emite `lat_set_args(0, nullptr)` y `lat_abi_verificar(...)`; el prólogo de
`__latino_celda_<N>` escribe `nulo` en `__repl_resultado` y solo la última
`ExprSentencia` de la celda guarda su valor en `__repl_resultado` y `ans`
(eco estilo Julia, D7). `OpcionesGeneracionRepl` identifica las sentencias de
la celda por `inicioSentenciasCelda` (índice en el AST acumulado) en vez de
`sentenciasCelda`: las sentencias son `unique_ptr` y ya se movieron al AST
acumulado, así que una lista prestada sería frágil. `SesionRepl` calcula los
conjuntos de símbolos definidos al final de cada celda, de modo que la celda
en curso nunca se considera "ya materializada".

Verificado con LLVM 18.1 real (`build-llvm/`): `test_codegen_llvm` cubre las
células 0 y N (linkage externo, `declare` de funciones viejas, ausencia de
`main`, eco solo de la última expresión, prefijo de funciones anónimas) con
`llvm::verifyModule`, y el REPL real (`latino --repl` en modo tubería) ejecuta
variables, funciones, funciones anónimas y clases creadas en celdas
anteriores. `ctest` completo en serie en `build-llvm/` sin regresiones y el
build sin LLVM (`build/`) compila sin cambios (ninguno de sus targets usa
`compiler_llvm.*`).

**R4 (orquestador de sesión):** `SesionRepl` mantiene el programa acumulado,
los conjuntos de símbolos y el registro persistente de macros; hace rollback
de AST, macros e inclusiones ante errores de compilación y conserva el estado
cuando la celda ya fue materializada y falla en runtime. La sesión registra
las globales JIT como raíces del GC, guarda/carga fuentes y puede reiniciar el
JIT y el runtime. En Windows, cada celda JIT se ejecuta en una fibra para
evitar el `longjmp` inseguro de MSVC a través de marcos LLVM; el camino
directo `setjmp`/`longjmp` sigue cubierto por `test_runtime_repl`.

Verificado con LLVM 18.1 real (`build-llvm/`): `test_repl` cubre persistencia
de variables, funciones, clases, enums y macros; continuidad tras error
runtime; rollback semántico y de macros; raíces GC; reinicio; guardar/cargar.
`test_runtime_repl` y `test_sesion_jit` siguen en verde.

**R5 (front-end interactivo y no interactivo):** `src/repl.cpp` implementa el
bucle completo: acumula líneas en una celda, imprime `latino>` /
`latino(continuación)>` solo en TTY, despacha `:`/`?`/`]` cuando el buffer
está vacío y termina con `lat_liberar_todo()` + `fflush(nullptr)` + `_Exit`
(D11) tanto en `:salir`/EOF como ante `ErrorInterno`. `EditorLinea`
(`include/editor_linea.h` / `src/editor_linea.cpp`) es todavía la
implementación `std::getline` de R5: el prompt lo imprime el editor y solo si
es interactivo; R6 la reemplaza por el editor raw con historial y colores.
EOF con el buffer vacío sale con 0; con una celda a medias, imprime "entrada
incompleta" y sale con 1.

Hallazgos de esta fase:

- **`parseParaRepl` no marcaba `incompleto` nunca.** Se corrigió en el
  parser: un error sobre `FinDeArchivo` (un `si` sin `fin`, ...) o sobre el
  último `FinDeLinea` de la entrada (una firma cortada como `funcion f(`)
  marca la celda como incompleta. Además, el lexer expone
  `Lexer::entradaIncompleta()` para cadena o comentario multilínea sin
  cerrar: antes el lexer solo reportaba el error por stderr y devolvía EOF,
  así que el parser "tenía éxito" con un programa vacío.
- **La heurística D6 sola no bastaba: había que empalmar líneas.** Unir las
  líneas con `\n` rompía `1 +` seguido de `2`: el parser no salta
  `FinDeLinea` dentro de una expresión, así que fallaba con "se esperaba una
  expresión (se encontró '\n')" en la línea anterior. Ahora, cuando lo
  acumulado queda esperando un operador (`+ - * / % ^ = < > ! & | , : ?`) o
  dentro de un paréntesis abierto (una firma `funcion suma(a,` + `b)`), el
  front-end recorta el buffer hasta el último carácter significativo
  (descartando un comentario final de esa línea) y empalma la línea nueva con
  un espacio. En Latino los paréntesis nunca delimitan un bloque de
  sentencias, así que el empalme es seguro; `[`/`{` abiertos no lo necesitan
  (listas, llamadas y diccionarios ya saltan nuevas líneas), y una cadena
  multilínea conserva sus saltos porque son válidos en Latino.
- **Parseo de paquetes compartido (adelanta parte de R7):**
  `include/cli_paquetes.h` / `src/cli_paquetes.cpp` contienen el parseo de
  `nuevo`/`construir`/`ejecutar` que vivía en `main.cpp`; la CLI y el modo
  `]` del REPL aceptan exactamente las mismas opciones y mensajes. `]`
  ejecuta **un** comando por línea (no es modal) y sus diagnósticos van a
  stderr.
- `:cargar` avisa si el archivo termina con una celda incompleta (antes el
  fallo era silencioso).
- `test_repl_e2e` ejecuta el binario real con stdin redirigido: en Windows
  hay que envolver toda la línea de `cmd /c` entre comillas extra para que
  las redirecciones funcionen junto a la ruta entrecomillada del ejecutable.

Verificación: `test_parser` 90 comprobaciones (6 nuevas de celda
incompleta), `test_repl_e2e` 67 comprobaciones en modo no interactivo
(expresión, estado, funciones, multilínea, continuación por operador, firma
multilínea, anidamiento, error runtime y recuperación, `ans`, `:salir`, EOF
incompleto, `?`/`:ayuda`/`?tema`, tema y comando desconocidos, `:limpiar` sin
ANSI por tubería, `:historial`, `] ayuda`, `] construir` con manifiesto
inválido, `:reiniciar` y `:guardar`/`:cargar`). `test_lexer`,
`test_semantico`, `test_repl`, `test_codegen_llvm`, `test_sesion_jit` y
`test_runtime_repl` siguen en verde.

Corrida completa en serie (nunca `ctest -j`): 171/171 en `build-llvm/`
(LLVM 18.1 real, con las variantes `_llvm`) y 97/97 en `build/` (sin LLVM).

**R6 (editor de línea, historial y colores):** `EditorLinea` tiene ahora un
editor raw activo solo cuando stdin y stdout son terminales:

- **Windows:** `ReadConsoleInputW` + `ENABLE_VIRTUAL_TERMINAL_PROCESSING`
  (sin VT se degrada a `getline`); se desactivan `ENABLE_LINE_INPUT`,
  `ENABLE_ECHO_INPUT` y `ENABLE_PROCESSED_INPUT` para recibir Ctrl-C como
  evento de teclado. **Unix:** `termios` (sin `ICANON`/`ECHO`/`ISIG`/`IXON`)
  y `read(2)`; las secuencias CSI/SS3 se interpretan a mano y Escape solo no
  bloquea (espera de 50 ms con `select`). El modo raw de entrada se activa
  solo mientras se edita una línea (como readline) y se restaura al aceptar,
  cancelar o llegar a EOF, de modo que durante la ejecución de una celda el
  terminal recupera su modo normal; la salida VT de Windows queda habilitada
  durante toda la sesión y se restaura al salir.
- **Teclas:** flechas arriba/abajo (historial), izquierda/derecha, Inicio/Fin,
  Backspace/Delete, Ctrl-A/B/E/F (inicio/derecha/fin/izquierda),
  Ctrl-P/N (historial), Ctrl-K/U/W (borrar), Ctrl-L (limpiar), Ctrl-C
  (cancela la línea y la celda a medias; `EstadoLectura::Cancelada`), Ctrl-D
  (EOF en línea vacía; borra el carácter bajo el cursor si hay texto).
  `Ctrl-R` sigue fuera de v1.
- **Historial:** se alimenta automáticamente en `leer()` (líneas no vacías,
  sin duplicados consecutivos, tope de 1000). Se persiste en
  `%APPDATA%\latino\historial.txt` (Windows) o `$HOME/.latino_historial`
  (Unix). Solo se carga/guarda con editor raw en TTY: en tubería el historial
  es solo el de la sesión, de modo que `:historial` no se contamina con
  ejecuciones previas ni escribe archivos durante las pruebas.
- **Colores:** prompt (`latino>` / `latino(continuación)>`) y banner con ANSI
  cyan/negrita solo en TTY y si `NO_COLOR` no está definido (no vacío). El
  redibujado mide el prompt sin contar escapes y calcula filas/columnas con
  el ancho real del terminal (`GetConsoleScreenBufferInfo` / `TIOCGWINSZ`),
  asumiendo *deferred wrap* y recortando al margen derecho. En Windows el
  editor escribe UTF-8 convertido a UTF-16 con `WriteConsoleW` (con soporte
  de surrogates) para no depender de la página de códigos.
- **Degradación:** si el terminal no admite el modo raw/VT (o stdout está
  redirigido, o `TERM=dumb` en Unix), se usa `std::getline`, sin colores ni
  historial persistido (el historial en memoria de la sesión se conserva).
- **Salida segura:** `repl.cpp` restaura el modo de terminal y guarda el
  historial antes de `terminarSesion()` (`lat_liberar_todo` + `fflush` +
  `_Exit`), porque `_Exit` no ejecuta destructores; el destructor también
  restaura el modo en salidas normales. `:limpiar` delega en
  `EditorLinea::limpiarPantalla()` (ANSI con VT; `cls` como reserva en
  Windows; no-op en tubería).
- `repl.cpp` ya no mantiene su propio vector de historial: `:historial` lee
  `editor.historial()`.

Hallazgo/limitación de esta fase: el camino raw necesita un terminal real y
no puede ejercitarse desde CTest con stdin redirigido (la sesión de
desarrollo tiene stdin/stdout redirigidos). Se añadió `test_editor_linea`
(20 comprobaciones) para el camino de tubería y las reglas del historial
(CRLF, última línea sin `\n`, sin prompts ni ANSI, sin vacíos ni duplicados
consecutivos, tope de 1000); la navegación con flechas, Ctrl-C y la
persistencia entre ejecuciones quedan pendientes de una prueba manual en
terminal Windows/Unix.

Verificación parcial: `build-llvm` y `build` compilan sin avisos en los
archivos nuevos; `test_editor_linea`, `test_repl_e2e`, `test_repl`,
`test_sesion_jit`, `test_runtime_repl` y `test_parser` en verde (este último
en `build-llvm`). La corrida completa en serie y la documentación de
`README.md`/`CLAUDE.md` corresponden a R8.

**R7 (comandos de sesión y modos):** los comandos ya existían desde R5
(`:ayuda`, `:salir`, `:limpiar`, `:reiniciar`, `:guardar`, `:cargar`,
`:historial`, `?`/`?tema` y `]` con el parseo compartido de
`cli_paquetes.h`); R7 los endurece y cierra sus criterios de aceptación:

- **`:guardar`/`:cargar`:** `SesionRepl::guardar` gana un `motivo` opcional
  (con `errno`/`strerror`) y comprueba el `flush` final; `cargar` informa el
  motivo real del fallo de apertura. El front-end ya no imprime un error
  genérico: muestra la ruta y el motivo. Las rutas son relativas al `cwd` y
  admiten espacios internos; si el usuario entrecomilla la ruta completa
  (`:guardar "sesion con espacios.lat"`), `descomillarRuta` quita las
  comillas.
- **`]`:** `dividirArgumentos` respeta comillas simples y dobles (las barras
  invertidas son literales, para rutas de Windows) y conserva argumentos
  vacíos entrecomillados; una comilla sin cerrar produce un error de uso sin
  romper la sesión. Así funcionan `] construir --manifiesto "ruta con
  espacios"` y los argumentos del programa tras `--` con espacios. `]` sigue
  siendo **no modal**: ejecuta un comando por línea y los diagnósticos del
  manejador van a `stderr`.
- **`?tema`:** la tabla estática cubre los doce temas del plan y ahora es
  insensible a mayúsculas (`?Macro` funciona); un tema desconocido informa
  los disponibles y la sesión continúa.
- **`:reiniciar`:** verificado que descarta variables, funciones, clases y
  macros (no solo variables), reinicia el gensym de macros y deja `ans` como
  `nulo`; el JIT anterior queda jubilado (D11) y la sesión sigue operativa.
- **`:limpiar`:** se mantiene en `EditorLinea::limpiarPantalla()` (ANSI con
  VT, `cls` como reserva en Windows, no-op en tubería).

Verificación con LLVM 18.1 real (`build-llvm/`): `test_repl` (94
comprobaciones) cubre el reinicio completo y el motivo del fallo de
`:guardar`; `test_repl_e2e` (108 comprobaciones, modo no interactivo) cubre
los doce `?tema`, rutas relativas y entrecomilladas de `:guardar`/`:cargar`,
errores claros con la sesión viva, `] nuevo` + `] construir --release` desde
el `cwd` del paquete con artefacto real, `] ejecutar`, y `--manifiesto "ruta
con espacios"` entrecomillado. `test_repl`, `test_sesion_jit`,
`test_runtime_repl`, `test_editor_linea` y `test_parser` siguen en verde. La
corrida completa en serie y la documentación de usuario quedan para R8.

**R8 (pruebas, documentación y cierre):** cierra el plan. Las suites del REPL
ya estaban registradas en `tests/CMakeLists.txt` desde sus fases: `test_repl`,
`test_sesion_jit` y `test_repl_e2e` dentro de `if(LATINO_LLVM_BACKEND)`;
`test_runtime_repl` y `test_editor_linea` en ambos builds (no dependen de
LLVM). Las ampliaciones de `test_parser` (celda incompleta) y
`test_codegen_llvm` (codegen de celdas) viven en sus targets existentes.

`tools/abi_probe.c` se revisó y **no necesitó cambios**: el código generado
por las celdas no llama a `lat_repl_*` (las llama el host desde C++) y
`lat_fatal`/`lat_repl_recuperar` son internos del runtime; la barrera no
forma parte de la ABI que el backend LLVM importa desde
`generated/runtime_abi.ll`.

Documentación: `README.md` gana la sección
[REPL interactivo](../README.md#repl-interactivo-estilo-julia) (uso, celdas,
`ans`, errores, tabla de comandos, modo no interactivo, historial/editor y
limitaciones) y actualiza la tabla de fases, la estructura y la lista de
suites. `CLAUDE.md` documenta la arquitectura (`repl.cpp`, `sesion_repl.cpp`,
`sesion_jit.cpp`, `editor_linea.cpp`, `cli_paquetes.cpp`), las decisiones
D1-D12, los hallazgos, las limitaciones y la verificación. `SINTAXIS.md` no
cambia: el REPL no agrega sintaxis al lenguaje.

Medición de R8 (Windows x64, `build-llvm/`, Release, mediana de 10 corridas):
arranque + `:salir` ~47 ms; arranque + celda `1 + 1` ~44 ms (la primera celda
JIT no añade un coste apreciable al arranque); 100 celdas `v<i> = <i>` ~1,1 s,
300 celdas ~8,4 s y 1000 celdas ~118 s — el coste por celda crece porque el
análisis semántico y parte del codegen se rehacen sobre todo el AST acumulado
(O(n²) documentado). Memoria máxima observada: ~6,4 MB solo con el arranque,
~20 MB con 100 celdas y ~28 MB con 300; cada celda retiene su módulo LLVM en
el `JITDylib` compartido hasta `:reiniciar`, que jubila el JIT anterior en
Windows (D11) y libera el estado del runtime con `lat_liberar_todo()`. Una
futura fase puede usar `ResourceTracker`/`JITDylib` por celda o análisis
incremental.

Verificación final: `ctest` completo **en serie** (nunca `ctest -j`) en
`build-llvm/` (LLVM 18.1 real, 172/172 en verde en 4518.83 s, incluidas las
variantes `_llvm`) y en `build/` (sin LLVM, 98/98 en verde en 1852.56 s). No
hay regresiones en la CLI legada, `--jit`, AOT, paquetes, macros, POO,
genéricos, FFI, hilos ni excepciones. Con esto el plan v1 (fases R0-R8) queda completo; los puntos de
"Fuera de alcance" siguen fuera de v1.

