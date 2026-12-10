# PLAN_MANEJADOR_PAQUETES.md — Comandos `nuevo`, `construir` y `ejecutar` (v1)

## Objetivo

Agregar a `latino` un manejador de paquetes mínimo, inspirado en Cargo de
Rust, con tres subcomandos:

```powershell
latino nuevo hola_mundo --bin      # crea un paquete binario
latino construir                   # compila (perfil depuracion por defecto)
latino construir --release         # compila en produccion
latino ejecutar                    # compila y ejecuta
```

El proyecto **no** usará `Cargo.toml` ni TOML: el manifiesto será un archivo
YAML llamado `latino.yaml`, con **todas las claves y valores en español**
(`paquete`, `objetivo`, `perfil`, `depuracion`, `produccion`, ...).

v1 es deliberadamente un paquete único y local: no hay repositorio remoto,
resolución de dependencias, scripts de compilación ni compilación
incremental. El objetivo es que un usuario pueda crear, compilar y ejecutar
un proyecto sin escribir a mano las rutas del compilador ni del runtime.

## Decisiones de diseño

### D1 — Subcomandos con despacho determinista y compatibilidad total

`latino` conserva su interfaz actual:

```powershell
latino archivo.lat [opciones] [args...]
```

El despacho se hace sobre `argv[1]`:

- Si es exactamente `nuevo`, `construir`, `ejecutar` o `ayuda`, se ejecuta el
  subcomando.
- En cualquier otro caso se usa la ruta legada (un archivo `.lat`).

Un archivo llamado literalmente `construir` (sin extensión) entra en
conflicto con el subcomando; se documenta que en ese caso hay que invocarlo
como `latino ./construir` o renombrarlo a `construir.lat`. Es el mismo
compromiso que asume Cargo con sus subcomandos.

`latino ayuda`, `latino --ayuda` y `latino -h` muestran la ayuda nueva,
incluida la interfaz legada.

### D2 — Compilación en proceso, no autoinvocación

El manejador **no** vuelve a lanzar `latino` como proceso hijo para
compilar. Se extrae la lógica de compilación que hoy vive en `src/main.cpp`
(desde el parseo del archivo hasta la generación del ejecutable) a un driver
reutilizable:

- `include/driver_compilacion.h` / `src/driver_compilacion.cpp`
- `include/ejecutor_proceso.h` / `src/ejecutor_proceso.cpp` (la actual
  `ejecutarPrograma`, que usa `fork`/`execv` o `_spawnv`)

`main.cpp` queda como capa de CLI: interpreta argumentos, decide si es
subcomando o invocación legada, y llama al driver. El manejador de paquetes
llama al mismo driver con una salida explícita y luego, si corresponde, a
`ejecutarPrograma`.

Ventajas: un solo camino de compilación, errores y códigos de salida
consistentes, y pruebas unitarias que pueden inyectar un compilador falso sin
procesos ni archivos reales.

### D3 — YAML propio, sin dependencias externas

El proyecto no incorpora una biblioteca YAML de terceros. Se implementa un
parser de un **subconjunto estricto de YAML** en:

- `include/yaml_latino.h` / `src/yaml_latino.cpp`

Subconjunto soportado en v1:

- Mapas en bloque con indentación de espacios.
- Secuencias en bloque (`- elemento`).
- Escalares planos, entre comillas simples o dobles (con escapes básicos).
- Comentarios con `#` fuera de comillas.
- Líneas en blanco, CRLF/LF y BOM UTF-8.
- Colecciones vacías en flujo: `[]` y `{}`.

Fuera de alcance del parser (error explícito, nunca interpretación
silenciosa): `|`/`>` (multilínea), anclas/alias (`&`, `*`), etiquetas (`!`),
documentos múltiples (`---`), claves complejas, estilos de flujo no vacíos
(`[a, b]`, `{a: b}`) y tabulaciones para indentar.

El parser es **sintáctico**: devuelve escalares como texto y no decide si
`cierto` es booleano o si `0.1.0` es una versión. La validación semántica
vive en `manifiesto.cpp`. Esta separación permite probar ambos por separado.

### D4 — Términos en español, sin acentos en claves

Las claves usan el mismo estilo que el lenguaje: español sin acentos
(`version`, `descripcion`, `depuracion`, `produccion`, `optimizacion`,
`simbolos`). Los valores canónicos también son españoles:

| Concepto (Cargo) | Término en Latino |
|---|---|
| package | `paquete` |
| manifest | manifiesto (`latino.yaml`) |
| target | `objetivo` |
| binary | `binario` (`--bin`, alias de valor `bin`) |
| library | `biblioteca` (`--lib`, alias de valor `lib`) |
| build | `construir` |
| run | `ejecutar` |
| debug profile | `depuracion` |
| release profile | `produccion` |
| target directory | `destino/` |
| source directory | `fuente/` |
| entry point | `entrada` |

Los nombres de archivo, carpetas y mensajes del manejador también van en
español. Los flags que el usuario pidió explícitamente (`--bin`, `--lib`,
`--release`) se conservan tal cual; se aceptan alias españoles
(`--binario`, `--biblioteca`, `--produccion`) sin publicitarlos como forma
principal.

### D5 — Perfiles y compatibilidad con la CLI actual

La CLI legada `latino archivo.lat` mantiene **exactamente** el comportamiento
actual: backend C con `-O2` (GNU) o sin flags de optimización (MSVC), y
backend LLVM con el nivel de optimización por defecto del `TargetMachine`,
sin pases de IR. Esto preserva las mediciones de paridad de la Fase L12 de
`PLAN_LLVM.md`.

Los subcomandos usan perfiles:

- `depuracion` (por defecto): optimización 0, símbolos de depuración activos.
- `produccion` (`--release`): optimización 2, sin símbolos.

El manifiesto puede ajustar `optimizacion` (0..3) y `simbolos` por perfil.
La CLI legada no cambia su comportamiento; los perfiles son una capa del
manejador de paquetes.

### D6 — Estructura de proyecto y carpeta `destino/`

```
hola_mundo/
├── latino.yaml
├── fuente/
│   └── principal.lat
├── destino/
│   ├── depuracion/
│   └── produccion/
└── .gitignore
```

- `destino/` es el equivalente a `target/` de Cargo. Se ignora en Git.
- Los artefactos de cada perfil viven en su propia carpeta, así que
  `construir` y `construir --release` no se pisan.
- Los nombres de artefacto usan el nombre del paquete (o `objetivo.salida`),
  no el nombre del archivo de entrada.

### D7 — Binario vs. biblioteca

- `--bin` (predeterminado): `fuente/principal.lat` se compila y enlaza a un
  ejecutable en `destino/<perfil>/<salida>[.exe]`.
- `--lib`: `fuente/biblioteca.lat` se recorre por el pipeline completo
  (parseo, módulos, macros, semántico y codegen) y se escribe el artefacto de
  verificación en `destino/<perfil>/<salida>.c` (backend C) o
  `destino/<perfil>/<salida>.ll` (backend LLVM). No se enlaza y **no** se
  puede ejecutar con `latino ejecutar`.

Esto refleja cómo funciona hoy el ecosistema: `importar` consume código
`.lat` en tiempo de compilación, no una biblioteca binaria con ABI estable.
El artefacto de una biblioteca es, por tanto, una verificación completa del
pipeline y un archivo inspeccionable, no un `.rlib` enlazable. El driver ya
tiene los modos `soloC`/`soloIr`; el manejador los reutiliza con una salida
explícita para generar ese artefacto sin tocar los generadores de código.

En v1 no hay dependencias entre paquetes: una biblioteca se consume con
`importar { X } desde "../otra/fuente/biblioteca.lat"` desde el código, como
ya ocurre hoy.

### D8 — Sin scripts de compilación ni acceso a red

El manifiesto es declarativo y no puede ejecutar comandos. No hay
`build.rs`, hooks, `preconstruir`/`postconstruir` ni descarga de paquetes.
Es una decisión de seguridad y de alcance: v1 solo lee archivos locales y
ejecuta el compilador que el propio `latino` ya integra.

### D9 — Diagnóstico por `stderr` y códigos de salida estables

Todo mensaje del manejador (progreso, rutas, errores) va a `stderr`.
`stdout` queda reservado para el programa del usuario, de modo que
`latino ejecutar` se pueda usar en tuberías y comparaciones E2E sin ruido.

| Código | Significado |
|---|---|
| `0` | éxito |
| `1` | error de compilación, E/S o ejecución del programa |
| `2` | uso incorrecto o manifiesto inválido |

`latino ejecutar` propaga el código de salida del programa ejecutado, igual
que hace hoy la CLI legada; ese valor puede coincidir con `1` o `2` sin que
signifique un error del manejador.

## Sintaxis de los comandos

### `latino nuevo`

```powershell
latino nuevo <nombre> [--bin | --lib]
```

- Crea `./<nombre>/` y falla si el directorio ya existe (aunque esté vacío).
- Los flags pueden ir antes o después del nombre:
  `latino nuevo hola_mundo --bin` y `latino nuevo --bin hola_mundo` son
  equivalentes.
- `--bin` es el valor predeterminado; `--lib` crea una biblioteca.
- `--bin` y `--lib` juntos son un error de uso (`rc=2`).
- `<nombre>` es a la vez nombre del directorio y `paquete.nombre`.
- No se inicializa un repositorio Git en v1 (sí se crea `.gitignore`).

Validación del nombre: `^[a-z][a-z0-9_-]{0,63}$`, sin nombres reservados de
Windows (`con`, `prn`, `aux`, `nul`, `com1`..`com9`, `lpt1`..`lpt9`) y sin
puntos ni espacios finales.

Mensajes (siempre por `stderr`):

```
Creando paquete binario `hola_mundo`
  creado latino.yaml
  creado fuente/principal.lat
  creado .gitignore
```

### `latino construir`

```powershell
latino construir [--release | --perfil <depuracion|produccion>]
                 [--backend <c|llvm>] [--runtime <dir>]
                 [--manifiesto <ruta>]
```

- Busca `latino.yaml` en el directorio actual y, si no está, en sus padres.
- `--release` equivale a `--perfil produccion`; el perfil predeterminado es
  `depuracion`.
- `--backend` no especificado usa el mismo predeterminado que la CLI legada
  (LLVM si el build lo incluye, si no C).
- `--runtime` se reenvía al driver (útil al ejecutar desde un checkout del
  compilador; en una instalación normal se usa el runtime compilado en
  `config.h`).
- `--manifiesto` permite apuntar a otro proyecto; todas las rutas relativas
  se resuelven contra el directorio del manifiesto, no contra el `cwd`.
- No acepta argumentos posicionales. Para ejecutar un programa, usar
  `latino ejecutar`.

Salida esperada:

```
Compilando hola_mundo v0.1.0 (perfil depuracion, backend llvm)
Artefacto: destino/depuracion/hola_mundo.exe
```

Para una biblioteca:

```
Verificando biblioteca utilidades v0.1.0 (perfil depuracion, backend llvm)
Artefacto de verificacion: destino/depuracion/utilidades.ll
```

### `latino ejecutar`

```powershell
latino ejecutar [--release | --perfil <...>]
                [--backend <c|llvm>] [--runtime <dir>]
                [--manifiesto <ruta>]
                [-- <argumentos del programa>...]
```

- Compila (siempre, sin caché incremental en v1) y después ejecuta el
  artefacto con los argumentos que siguen a `--`.
- Sin `--`, cualquier argumento posicional es un error de uso, para no
  confundirlo con una ruta de paquete.
- Un paquete `biblioteca` no se puede ejecutar: `rc=2` con un mensaje que
  sugiere `latino construir`.
- El código de salida del programa se propaga tal cual.

Ejemplo con `principal(argc, argv)`:

```powershell
latino ejecutar --release -- uno dos
# stdout: ["uno", "dos"]
```

### `latino ayuda`

```text
Uso: latino <archivo.lat> [opciones]
     latino nuevo <nombre> [--bin|--lib]
     latino construir [--release] [--backend <c|llvm>] [--manifiesto <ruta>]
     latino ejecutar  [--release] [--backend <c|llvm>] [--manifiesto <ruta>] [-- <args>...]
     latino ayuda
```

## Manifiesto `latino.yaml`

### Ejemplo completo

```yaml
# Manifiesto del paquete. Subconjunto estricto de YAML, claves en español.
paquete:
  nombre: hola_mundo
  version: 0.1.0
  descripcion: "Mi primer programa en Latino"
  autores:
    - "Ada Lovelace <ada@ejemplo.com>"
  licencia: MIT

objetivo:
  tipo: binario                 # binario | biblioteca
  entrada: fuente/principal.lat
  salida: hola_mundo

perfiles:
  depuracion:
    optimizacion: 0
    simbolos: cierto
  produccion:
    optimizacion: 2
    simbolos: falso

# dependencias: no soportadas en v1; si aparece, se reporta un error claro.
```

### Esquema y valores predeterminados

| Clave | Tipo | Obligatoria | Predeterminado | Reglas |
|---|---|---|---|---|
| `paquete` | mapa | sí | — | |
| `paquete.nombre` | escalar | sí | — | misma validación que `latino nuevo` |
| `paquete.version` | escalar | sí | — | `MAYOR.MENOR.PARCHE` con pre-release/build opcional |
| `paquete.descripcion` | escalar | no | `""` | texto libre |
| `paquete.autores` | secuencia | no | `[]` | escalares |
| `paquete.licencia` | escalar | no | `""` | texto libre |
| `objetivo` | mapa | no | — | |
| `objetivo.tipo` | escalar | no | `binario` | `binario`/`biblioteca`; alias `bin`/`lib` |
| `objetivo.entrada` | escalar | no | ver abajo | ruta relativa, sin `..` ni absoluta |
| `objetivo.salida` | escalar | no | `paquete.nombre` | nombre simple, sin extensión ni separadores |
| `perfiles` | mapa | no | — | solo `depuracion` y `produccion` |
| `perfiles.depuracion.optimizacion` | entero | no | `0` | `0`..`3` |
| `perfiles.depuracion.simbolos` | lógico | no | `cierto` | `cierto`/`falso` |
| `perfiles.produccion.optimizacion` | entero | no | `2` | `0`..`3` |
| `perfiles.produccion.simbolos` | lógico | no | `falso` | `cierto`/`falso` |
| `dependencias` | — | no | — | v1: error explícito si aparece |

Entrada predeterminada según el tipo:

- `binario` → `fuente/principal.lat`
- `biblioteca` → `fuente/biblioteca.lat`

Reglas adicionales:

- Claves desconocidas son error (detecta errores de tipeo); se informa
  archivo, línea y columna.
- Claves duplicadas son error.
- `entrada` debe existir al construir y debe permanecer dentro del
  directorio del manifiesto (se rechazan rutas absolutas y componentes
  `..`).
- `salida` no puede contener `.`, `/` ni `\`; el `.exe` de Windows lo agrega
  el manejador.
- `version` se valida, pero en v1 no se usa para resolver nada (no hay
  dependencias).

### Lógicos y nulos

- Booleanos canónicos: `cierto` / `falso`. Se aceptan `true` / `false` por
  familiaridad con YAML.
- Nulo: `nulo`, `~` o `null`.

### Descubrimiento del manifiesto

`buscarManifiesto(desde)`:

1. Si existe `latino.yaml` en `desde`, se usa.
2. Si no, se sube directorio a directorio hasta la raíz.
3. Se acepta `latino.yml` como alternativa si no existe `latino.yaml`; si
   existen ambos, es un error de ambigüedad.
4. `--manifiesto <ruta>` omite la búsqueda; si apunta a un directorio, se
   busca `latino.yaml` dentro de él.

## Estructura generada por `latino nuevo`

### Paquete binario (predeterminado)

```
hola_mundo/
├── latino.yaml
├── fuente/
│   └── principal.lat
└── .gitignore
```

`latino.yaml`:

```yaml
# Manifiesto del paquete (subconjunto estricto de YAML, claves en español).
paquete:
  nombre: hola_mundo
  version: 0.1.0

objetivo:
  tipo: binario
  entrada: fuente/principal.lat
```

`fuente/principal.lat`:

```latino
funcion principal()
    escribir("Hola, mundo")
fin
```

`.gitignore`:

```gitignore
destino/
```

### Paquete biblioteca (`--lib`)

```
utilidades/
├── latino.yaml
├── fuente/
│   └── biblioteca.lat
└── .gitignore
```

`latino.yaml`:

```yaml
# Manifiesto del paquete (subconjunto estricto de YAML, claves en español).
paquete:
  nombre: utilidades
  version: 0.1.0

objetivo:
  tipo: biblioteca
  entrada: fuente/biblioteca.lat
```

`fuente/biblioteca.lat`:

```latino
exportar funcion saludar(nombre)
    retornar "Hola, " .. nombre
fin
```

## Arquitectura interna

### Módulos nuevos y modificados

| Archivo | Responsabilidad |
|---|---|
| `include/yaml_latino.h` / `src/yaml_latino.cpp` | Parser del subconjunto YAML, con línea/columna en errores. |
| `include/manifiesto.h` / `src/manifiesto.cpp` | Esquema, valores predeterminados, validación y búsqueda de `latino.yaml`. |
| `include/manejador_paquetes.h` / `src/manejador_paquetes.cpp` | Implementación de `nuevo`, `construir`, `ejecutar` y `ayuda`. |
| `include/driver_compilacion.h` / `src/driver_compilacion.cpp` | Pipeline de compilación extraído de `main.cpp`. |
| `include/ejecutor_proceso.h` / `src/ejecutor_proceso.cpp` | `ejecutarPrograma` extraído de `main.cpp`. |
| `include/perfil.h` | `enum class Perfil` y `AjustesPerfil`. |
| `include/banderas_compilacion.h` / `src/banderas_compilacion.cpp` | Traducción pura de perfil a flags de C/MSVC/LLVM (testeable). |
| `src/main.cpp` | Solo CLI: despacho y parseo de argumentos. |
| `include/invocador_c.h` / `src/invocador_c.cpp` | Acepta perfil; agrega `-O*`/`-g` o `/O*`/`/Zi`/`/DEBUG`. |
| `include/invocador_llvm.h` / `src/invocador_llvm.cpp` | Nivel de `TargetMachine` y pases de IR según perfil. |
| `src/CMakeLists.txt` | Compila los archivos nuevos dentro de `latino`. |
| `tests/CMakeLists.txt` | Registra las suites nuevas. |

No cambian lexer, parser, AST, resolución de módulos, expandidor de macros,
análisis semántico ni los generadores de código (salvo los invocadores y el
driver).

### Flujo de `construir`

```
main
 └─ manejadorPaquetes::construir
     ├─ buscarManifiesto(cwd)
     ├─ cargarManifiesto(ruta)
     ├─ resolver perfil (--release / --perfil / manifiesto)
     ├─ resolver backend (--backend / predeterminado del build)
     ├─ crear destino/<perfil>/
     └─ driverCompilacion::compilarArchivo(opciones)
         ├─ parseo + módulos + macros + semántico
         ├─ backend C o LLVM
         └─ artefacto (binario) o código generado (biblioteca)
```

`ejecutar` es `construir` + `ejecutorProceso::ejecutarPrograma(artefacto,
args)`.

### Opciones del driver

```cpp
struct AjustesPerfil {
    int optimizacion = 2;   // 0..3
    bool simbolos = false;
    bool pasesIR = false;      // solo backend LLVM; legado: false
    bool aplicarPerfil = false; // false = CLI legada; true = manejador
};

struct OpcionesCompilacion {
    std::string rutaFuente;
    std::string salida;          // vacío = derivar del nombre del fuente
    std::string runtimeDir;
    std::string backend;         // "c" | "llvm"
    AjustesPerfil perfil;        // legado: {2, false, false}
    bool modoAst = false;
    bool soloC = false;
    bool soloIr = false;
    bool modoJit = false;
    std::vector<std::string> argumentosPrograma;
};

int compilarArchivo(const OpcionesCompilacion& opciones);
```

La regla actual de auto-ejecución se conserva: solo se ejecuta
automáticamente si hay `principal`/`inicio` y **no** se indicó salida
explícita. El manejador siempre indica salida, así que `construir` nunca
ejecuta y `ejecutar` lanza el proceso de forma explícita.

### Perfiles y banderas

| Perfil / ajuste | C GNU/Clang | C MSVC | LLVM AOT |
|---|---|---|---|
| `optimizacion: 0` | `-O0` | `/Od` | `CodeGenOpt::None`, sin pases IR |
| `optimizacion: 1` | `-O1` | `/O1` | `Less` + pipeline O1 |
| `optimizacion: 2` | `-O2` | `/O2` | `Default` + pipeline O2 |
| `optimizacion: 3` | `-O3` | `/O2` | `Aggressive` + pipeline O3 |
| `simbolos: cierto` | `-g` | `/Zi`, `/DEBUG`, `/Fd:<artefacto>.pdb` | no aplica en v1 |
| CLI legada | `-O2`, sin `-g` | sin flags, sin PDB | `Default`, sin pases IR |

Notas:

- MSVC no tiene `/O3`; el nivel 3 se mapea a `/O2`.
- No se usa `-DNDEBUG`: `@afirmar` se baja a `error(...)` y no depende de
  esa macro.
- `simbolos` solo tiene efecto en el backend C en v1. El backend LLVM todavía
  no emite información de depuración DWARF/PDB; se documenta como limitación.
- Los pases de IR de LLVM se agregan solo en el camino del manejador
  (`pasesIR=true` para `produccion` con optimización > 0). La CLI legada
  conserva el comportamiento actual para no alterar la paridad de la Fase
  L12 de `PLAN_LLVM.md`.
- Los flags de compilación se construyen en funciones puras de
  `banderas_compilacion.cpp` para poder probarlos sin invocar `cl.exe`/`gcc`.

### Inyección para pruebas

`construirPaquete` y `ejecutarPaquete` reciben una estructura de
dependencias con funciones inyectables:

```cpp
struct DependenciasPaquete {
    std::function<int(const OpcionesCompilacion&)> compilar;
    std::function<int(const std::string&, const std::vector<std::string>&)> ejecutar;
};
```

Producción usa el driver real; las pruebas unitarias usan un doble que
registra las opciones recibidas (ruta de salida, perfil, backend) sin
compilar nada.

## Fases

### P1 — Extracción del driver (sin cambio funcional)

- Mover `ejecutarPrograma` a `ejecutor_proceso`.
- Mover el pipeline de `main.cpp` a `driver_compilacion`.
- Introducir `Perfil`/`AjustesPerfil` con valores legados
  `{2, false, false}` y propagarlos a `OpcionesC`/`OpcionesLLVM` sin cambiar
  los flags emitidos.
- `main.cpp` conserva el parseo actual y llama al driver.

Criterio de aceptación: compila en Windows/Linux, `--solo-c` y `--solo-ir`
producen exactamente el mismo texto que antes para `ejemplos/hola.lat`, y la
suite completa de CTest en serie sigue verde (C y, si está disponible, LLVM).

**Completada.** Archivos nuevos: `include/perfil.h`,
`include/ejecutor_proceso.h`/`src/ejecutor_proceso.cpp`,
`include/driver_compilacion.h`/`src/driver_compilacion.cpp`. `src/main.cpp`
quedó como capa de CLI (parsing idéntico) y `src/CMakeLists.txt` registra los
dos `.cpp` nuevos en el target `latino` (los tests no los compilan).

Verificación de la fase:

- Build C y build LLVM: compilan sin errores.
- `--solo-c` sobre `ejemplos/{hola,clases,excepciones,hilos}.lat` y
  `--solo-ir` sobre `hola/clases/hilos`: SHA-256 idéntico antes y después.
- Auto-ejecución con `principal(argc, argv)` verificada en C y LLVM:
  `argc`/`argv` del programa son (`parametros`, `aqui`) y el código de salida
  es 0; con `-o` no se ejecuta.
- CTest build C: 91/91 en verde (en dos tandas por el límite de tiempo del
  comando, no por fallos).
- CTest build LLVM: 161/161 en verde, tras corregir un defecto **preexistente**
  detectado en la primera corrida: `generated/runtime_abi.ll` declara
  `_setjmp(jmp_buf, frame_info)` en este CRT y `GeneradorLLVM` emitía la
  llamada con un solo argumento, así que `verifyModule` rechazaba el módulo
  (`e2e_excepciones_llvm`/`_jit`). El error se reprodujo con el binario previo
  a la extracción, así que no era una regresión del driver. La corrección
  (`RuntimeAbiLLVM::emitirSetjmp`) está descrita en
  `input/PLAN_EXCEPCIONES.md` ("Corrección posterior").

### P2 — Parser YAML mínimo

- `yaml_latino` con mapas, secuencias, escalares, comentarios, comillas,
  BOM/CRLF y errores con línea/columna.
- `tests/test_yaml_latino.cpp` con casos válidos e inválidos.
- Límite de profundidad (32) y detección de indentación con tabulaciones.

Criterio de aceptación: todas las pruebas del parser pasan; ninguna
construcción fuera del subconjunto se interpreta en silencio.

**Completada.** Archivos nuevos: `include/yaml_latino.h`/`src/yaml_latino.cpp`
(registrado en el target `latino` de `src/CMakeLists.txt`) y
`tests/test_yaml_latino.cpp` (registrado como `test_yaml_latino` en
`tests/CMakeLists.txt`). 295 comprobaciones, 0 fallos.

Diseño: `analizarYaml(texto)` devuelve `ResultadoYaml { ok, raiz, error }` y
el error trae línea/columna 1-based. Un único `YamlNodo` representa mapas,
secuencias y escalares (`tipo`, `clave`, `escalar`, `hijos`, `linea`,
`columna`); las entradas de un mapa viven en `hijos` en el orden del
documento, cada una con su `clave`, y `yamlBuscar(mapa, clave)` las consulta.
El parser es sintáctico: `cierto`, `0.1.0`, `~` y `null` llegan como texto.

Límites y reglas verificados: profundidad máxima 32 (el nivel 33 falla con
línea/columna), tabulaciones de indentación rechazadas, claves duplicadas
detectadas (incluida la misma clave con y sin comillas), `#` fuera de comillas
como comentario (un apóstrofo dentro de un escalar plano como `O'Brien` no
abre comilla), comillas simples con `''` y dobles con
`\\ \" \/ \n \t \r \b \f \0`, BOM UTF-8 y CRLF. Se rechazan con error
explícito todas las construcciones fuera del subconjunto: `|`/`>`, `&`, `*`,
`!`, `?`, `%`, `---`/`...`, `[a, b]`, `{a: b}`, mapas en línea (`clave: valor`
como valor o dentro de `- `), escalares con hijos y documentos vacíos.

La prueba incluye el ejemplo completo de manifiesto de este plan para
adelantar la integración de P3.

### P3 — Manifiesto y validación

- `manifiesto` con el esquema de la tabla, valores predeterminados,
  validación de nombre/versión/rutas y búsqueda hacia arriba.
- `tests/test_manifiesto.cpp` con manifiestos válidos e inválidos.
- Mensajes con archivo, línea y columna.

Criterio de aceptación: los casos del esquema están cubiertos, incluidos
`dependencias` (error explícito), rutas con `..`, claves desconocidas y
perfiles fuera de rango.

**Completada.** Archivos nuevos: `include/manifiesto.h` / `src/manifiesto.cpp`
(registrado en el target `latino` de `src/CMakeLists.txt`) y
`tests/test_manifiesto.cpp` (registrado como `test_manifiesto` en
`tests/CMakeLists.txt`). 572 comprobaciones, 0 fallos.

Diseño: `analizarManifiesto(texto, ruta, directorio)` valida el texto ya
parseado por `yaml_latino` y devuelve `ResultadoManifiesto { ok, manifiesto,
error }`; `cargarManifiesto(ruta)` hace la lectura de disco (los errores de
E/S quedan con línea/columna en 0) y `buscarManifiesto(desde)` recorre el
directorio y sus padres, acepta `latino.yml` como alternativa y reporta
ambigüedad si existen ambos. `formatearErrorManifiesto` produce
`archivo:línea:columna: mensaje`. `Manifiesto` expone `paquete`, `objetivo`,
`depuracion`, `produccion`, `ruta` y `directorio`, y `perfilDe` devuelve los
ajustes del perfil pedido; P4-P7 ya pueden consumir esta API.

Validación implementada: raíz y mapas obligatorios, claves desconocidas con
contexto (`paquete`, `objetivo`, `perfiles`, `perfiles.depuracion`), claves
duplicadas delegadas al parser, `paquete.nombre` con
`^[a-z][a-z0-9_-]{0,63}$` y nombres reservados de Windows, `paquete.version`
SemVer 2.0 (`MAYOR.MENOR.PARCHE` con pre-release/build opcional), `autores`
como secuencia de escalares, `objetivo.tipo` (`binario`/`bin`/`biblioteca`/
`lib`), `entrada` relativa sin `..` ni formas absolutas (Unix, unidad Windows
y UNC), `salida` de un solo componente sin `.`/`/`/`\`/`:` ni nombres
reservados, y `perfiles` con optimización 0..3 y símbolos
`cierto`/`falso` (también `true`/`false`). `dependencias` falla siempre con un
mensaje explícito de que v1 no soporta dependencias. Los nulos (`nulo`, `~`,
`null`) en campos opcionales significan "no especificado" y conservan el
valor predeterminado (incluidos `optimizacion`, `simbolos`, `entrada`,
`salida` y `autores`); en los campos obligatorios `paquete.nombre` y
`paquete.version` son un error.

Verificación de la fase: `test_manifiesto` y `test_yaml_latino` en verde en
ambos directorios de build: `build` (sin LLVM encontrado) y `build-llvm`
(LLVM 18.1.6 vía vcpkg), 572 comprobaciones, 0 fallos. La suite no depende del
backend de código generado.

### P4 — `latino nuevo`

- `manejador_paquetes::nuevo` con plantillas binaria y biblioteca.
- `--bin` predeterminado, `--lib`, conflicto de ambos, nombres reservados y
  directorio existente.
- Creación de `.gitignore`.
- Despacho en `main.cpp` y ayuda nueva.

Criterio de aceptación: el proyecto generado compila con la CLI actual sin
editar nada; `nuevo --bin` y `nuevo --lib` producen exactamente los árboles
de la sección anterior.

**Completada.** Archivos nuevos: `include/manejador_paquetes.h` /
`src/manejador_paquetes.cpp` (registrado en el target `latino` de
`src/CMakeLists.txt`) y las suites `tests/test_manejador_paquetes.cpp` /
`tests/test_paquetes_e2e.cpp` (`test_manejador_paquetes`, `test_paquetes_e2e`
y, con LLVM habilitado, `test_paquetes_e2e_llvm`). `src/main.cpp` despacha
`nuevo` y `ayuda`/`--ayuda`/`-h` sobre `argv[1]` sin tocar el parseo ni el
comportamiento de la CLI legada.

Diseño: `crearPaqueteNuevo(const OpcionesNuevo&)` recibe el nombre y los flags
`--bin`/`--lib` (también sus alias `--binario`/`--biblioteca`); resuelve el
conflicto de ambos (rc=2), valida el nombre con `nombrePaqueteValido` y crea
`<nombre>/latino.yaml`, `fuente/principal.lat` o `fuente/biblioteca.lat` y
`.gitignore` con las plantillas exactas de este plan, escritas en modo binario
(LF determinista en Windows y Unix). Un directorio ya existente produce rc=1
sin sobrescribir nada; cualquier fallo de E/S a mitad de la creación elimina
el árbol parcial. Todos los mensajes de progreso van a stderr; `latino ayuda`
escribe la ayuda en stdout y los errores de uso la escriben en stderr.

Para compartir la validación de nombres entre el manifiesto y `nuevo`,
`nombrePaqueteValido` se movió del namespace anónimo de `manifiesto.cpp` a su
API pública (`include/manifiesto.h`) sin cambiar su comportamiento. La suite
unitaria comprueba además que el `latino.yaml` generado pasa
`cargarManifiesto` (integración con P3).

`construir` y `ejecutar` ya se reconocen en el despacho, pero hasta P6/P7
responden con un mensaje explícito de "todavía no implementado" y rc=2, para
que la ayuda nueva no prometa en silencio comandos inexistentes.

Hallazgo de la fase (relevante para el caso `ejecutar_ruta_con_espacios` de
P7): la suite E2E no puede capturar stdout/stderr con `std::system` y
redirecciones `> archivo`, porque `cmd.exe /C` aplica su regla de recorte de
comillas cuando la línea contiene `>`/`2>` y rompe las rutas entrecomilladas
con espacios. `tests/test_paquetes_e2e.cpp` lanza el proceso directamente
(`CreateProcessA` con `STARTF_USESTDHANDLES` en Windows; `fork` + `dup2` +
`/bin/sh -c` en Unix), así que las comillas de las rutas llegan intactas al
programa.

Verificación de la fase:

- Build C y build LLVM: `test_manejador_paquetes`, `test_paquetes_e2e` y
  `test_paquetes_e2e_llvm` en verde. La variante `llvm` compila y ejecuta con
  `--backend llvm` el proyecto generado por `nuevo --bin`, y verifica la
  plantilla de biblioteca con `--solo-c`.
- El proyecto generado por `latino nuevo` compila con la CLI legada sin
  editar nada y produce `Hola, mundo`.
- CTest completo en serie sin `ctest -j`: 95/95 en verde. La corrida completa
  excede el límite de tiempo del comando (7200 s) justo al iniciar la última
  prueba, así que se dividió en dos tandas —94 pruebas y `test_ffi_e2e` por
  separado— sin fallos en ninguna. No hubo regresiones por el despacho de
  `argv[1]` ni por los cambios de ayuda.

### P5 — Perfiles y banderas

- `banderas_compilacion` con la tabla de perfiles.
- `invocador_c`: `-O*`/`-g` y `/O*`/`/Zi`/`/DEBUG`/`/Fd`.
- `invocador_llvm`: `CodeGenOpt` y pipeline de IR opcional.
- La CLI legada no cambia.

Criterio de aceptación: pruebas unitarias de la tabla de flags; binarios de
`depuracion` y `produccion` producen la misma salida en los ejemplos;
`test_excepciones` y `test_hilos_e2e` siguen verdes con `--release` en LLVM
(los `setjmp`/`longjmp` y los trampolines deben sobrevivir a los pases).

**Completada.** Archivos nuevos: `include/banderas_compilacion.h` /
`src/banderas_compilacion.cpp` (registrado en el target `latino`) y
`tests/test_banderas_compilacion.cpp` (`test_banderas_compilacion`, 62
comprobaciones, 0 fallos).

Diseño: `banderasCompilacionC(ajustes, CompiladorC::{Gnu,Msvc})` y
`banderasEnlaceC(...)` son funciones puras que devuelven las listas de flags
de la tabla del plan; `rutaPdb` deriva el `.pdb` del artefacto;
`nivelCodeGenLLVM`, `usarPasesIRLLVM` y `nivelPasesIRLLVM` traducen el perfil
al backend LLVM. `invocador_c` las consume tanto en GNU/Clang como en MSVC
(`/Fd:"<artefacto>.pdb"` con la ruta entrecomillada), e `invocador_llvm`
configura `createTargetMachine` con el `CodeGenOptLevel` del perfil y, solo
en el camino del manejador, ejecuta un `ModulePassManager` construido con
`llvm::PassBuilder` (pipeline por módulo O1/O2/O3) antes de emitir el objeto.
`src/CMakeLists.txt` agrega el componente LLVM `passes`.

Hallazgo de la fase: `AjustesPerfil` necesitó un cuarto campo,
`aplicarPerfil`. Sin él, el perfil `produccion` (`{2, false, ...}`) y la CLI
legada (`{2, false, ...}`) eran indistinguibles, y MSVC habría pasado de no
recibir flags a `/O2`, rompiendo el comportamiento histórico de D5. Con
`aplicarPerfil == false` el modo legado emite exactamente `-O2` en GNU/Clang,
ningún flag en MSVC y `Default` sin pases en LLVM; `ajustesLegado()` y
`ajustesDePerfil(Perfil)` (en `perfil.h`) construyen ambos modos y serán la
base de P6/P7 cuando el manifiesto sobrescriba optimización/símbolos.
`simbolos` sigue sin aplicarse al backend LLVM (limitación de v1 ya
documentada).

Verificación de la fase:

- Build C y build LLVM: compilan sin errores; `test_banderas_compilacion`
  en verde en ambos (62 comprobaciones).
- Verificación E2E de perfiles (con un flag `--perfil` temporal, no
  versionado, sobre 8 ejemplos: `hola`, `excepciones`, `hilos`, `clases`,
  `genericos`, `macros`, `retornos_multiplos`, `diccionarios`): las 32
  combinaciones (2 perfiles × 2 backends = 4 por ejemplo; 8 ejemplos =
  32 compilaciones) compilan, ejecutan y producen la misma salida esperada
  de `#salida:`. Esto incluye `excepciones` y `hilos`
  con el perfil `produccion` en LLVM (CodeGen `Default` + pases O2), donde
  `setjmp`/`longjmp` y los trampolines sobreviven a los pases.
- Regresión de la CLI legada: `e2e_hola`, `e2e_excepciones`, `e2e_hilos`,
  `test_excepciones`, `test_hilos_e2e` y `test_paquetes_e2e(_llvm)` siguen
  verdes en ambos builds (13/13 en el build LLVM, incluidas las variantes
  `_llvm` y `_llvm_jit`).
- Gate completo del build C en serie, sin `ctest -j`: 96/96 en verde
  (5185.49 s) con la suite nueva incluida. La corrida completa del build
  LLVM queda para el gate de P8; en P5 se ejecutaron las 13 pruebas
  relevantes de ese build.
- La cobertura E2E permanente de `--release` llegará con `construir` (P6) y
  `ejecutar` (P7), que ya disponen de `ajustesDePerfil()`.

### P6 — `latino construir`

- Carga del manifiesto, resolución de perfil/backend, creación de
  `destino/<perfil>/`.
- Binario: ejecutable con el nombre de salida.
- Biblioteca: artefacto `.c` o `.ll` de verificación.
- Limpieza best-effort del artefacto parcial si la compilación falla.
- Pruebas unitarias con dependencias inyectadas y E2E con el binario real.

Criterio de aceptación: funciona desde la raíz y desde subdirectorios;
`--release` produce `destino/produccion/`; una biblioteca no se enlaza; los
errores de manifiesto salen con `rc=2`.

Nota para P7 (hallazgo de P1): `ejecutarPrograma` usa `_spawnv` en Windows y
no entrecomilla `argv[0]`; si la ruta del ejecutable contiene espacios, el
nombre se parte y los argumentos se desplazan (el programa ve un `argc`
mayor). Es un problema preexistente, no introducido por la extracción del
driver, pero `latino ejecutar` debe corregirlo antes de prometer robustez de
rutas: entrecomillar correctamente o usar `CreateProcess` con una línea de
comandos armada según las reglas de Windows. Se agrega el caso E2E
`ejecutar_ruta_con_espacios` en P7.

**Completada.** `include/manejador_paquetes.h` expone `OpcionesConstruir`,
`DependenciasPaquete` (las funciones inyectables `compilar`/`ejecutar` del
plan) y `construirPaquete(opciones, dependencias)`. La implementación vive en
`src/manejador_paquetes.cpp`; `dependenciasReales()` (driver +
`ejecutarPrograma`) se movió a `src/manejador_paquetes_produccion.cpp`, un
archivo que solo compila el target `latino`: así
`tests/test_manejador_paquetes.cpp` puede enlazar `manejador_paquetes.cpp` con
dobles inyectados sin arrastrar el pipeline completo ni LLVM. `src/main.cpp`
parsea `construir` y valida los flags antes de llamar al manejador.

Resolución implementada:

- Sin `--manifiesto`, `buscarManifiesto(cwd)` recorre el directorio actual y
  sus padres (acepta `latino.yml`). Con `--manifiesto`, no hay búsqueda hacia
  arriba: un archivo se usa tal cual; un directorio debe contener
  `latino.yaml` (o `latino.yml`, nunca ambos). Cualquier fallo de
  descubrimiento, lectura o esquema sale con `rc=2`.
- `--release` y `--perfil produccion` son equivalentes; `--perfil
  depuracion|produccion` es la forma explícita. Indicar perfiles
  contradictorios, un perfil desconocido, un argumento posicional o un
  `--backend` fuera de `c`/`llvm` es un error de uso (`rc=2`). `--runtime` se
  reenvía al driver.
- Perfil efectivo: `ajustesDePerfil(Perfil)` (depuracion `{0, simbolos}`,
  produccion `{2, sin simbolos}`) con `optimizacion`/`simbolos` sobrescritos
  por `perfiles.<perfil>` del manifiesto y `aplicarPerfil = true`. `pasesIR`
  solo se activa en `produccion` con optimización > 0, según la tabla del
  plan.
- El artefacto se resuelve contra el **directorio del manifiesto**, no contra
  el `cwd`: `destino/<perfil>/<objetivo.salida>` con `.exe` en Windows para
  binarios, `.c` (backend C) o `.ll` (LLVM) para bibliotecas. Una biblioteca
  usa `soloC`/`soloIr`, de modo que recorre parseo, módulos, macros, semántico
  y codegen pero **no** se enlaza (D7). `destino/<perfil>/` se crea antes de
  compilar.
- Si el compilador devuelve un código distinto de cero, se eliminan de forma
  best-effort el artefacto y su `.pdb` derivado (`<artefacto>.pdb`), y
  `construirPaquete` propaga `2` para errores de uso/backend y `1` para
  errores de compilación/E/S. Los mensajes (`Compilando`/`Verificando
  biblioteca`, `Artefacto[: de verificacion]`) van a `stderr` y muestran la
  ruta relativa al `cwd` cuando es posible.
- `latino ayuda` documenta `--perfil`, `--runtime` y `--manifiesto`; la CLI
  legada no cambia y `ejecutar` sigue respondiendo "todavía no implementado"
  hasta P7.

Verificación de la fase:

- `test_manejador_paquetes` crece a 131 comprobaciones, 0 fallos, en ambos
  builds. Con un `CompilacionFalsa` inyectado comprueba: perfil depuracion
  (`destino/depuracion`, optimización 0, símbolos, sin pases IR), `--release`
  (`destino/produccion`, O2, sin símbolos, con pases IR), perfiles
  personalizados del manifiesto (`optimizacion`/`simbolos`/`salida`),
  biblioteca C (`soloC`, `.c`) y LLVM (`soloIr`, `.ll`), descubrimiento desde
  subdirectorios, `--manifiesto` como archivo/directorio/inexistente,
  manifiesto inválido, entrada inexistente, backend desconocido y limpieza
  del artefacto y su `.pdb` cuando la compilación falla.
- `test_paquetes_e2e` agrega `construir_depuracion` (artefacto en
  `destino/depuracion/`, mensajes en stderr, stdout vacío y ejecución real
  con salida `Hola, mundo`), `construir_produccion` (`--release`, sin crear
  `destino/depuracion/`), `construir_subdirectorio` (desde `fuente/`),
  `construir_biblioteca` (`.c`/`.ll` no vacío y sin `.exe`),
  `construir_sin_manifiesto` (`rc=2`) y `construir_manifiesto_invalido`
  (`rc=2`, clave desconocida con archivo y línea, sin crear `destino/`).
- Build C y build LLVM: `test_manejador_paquetes`, `test_paquetes_e2e` y
  `test_paquetes_e2e_llvm` en verde; `e2e_hola` sigue verde como control de
  la CLI legada.
- Gate completo del build C en serie, sin `ctest -j`: 96/96 en verde
  (2451.69 s), con la suite nueva incluida y sin regresiones de la CLI
  legada. La corrida completa del build LLVM queda para el gate de P8; en P6
  se ejecutaron las tres pruebas relevantes de ese build.

### P7 — `latino ejecutar`

- Construir y luego ejecutar con `ejecutarPrograma`.
- Argumentos después de `--`, propagación del código de salida.
- Error claro para paquetes biblioteca.
- Pruebas E2E con `principal(argc, argv)` y con `sis.salir(codigo)`.

Criterio de aceptación: `stdout` del programa intacto, diagnósticos en
`stderr`, código de salida del programa propagado y argumentos visibles en
`argv`.

**Completada.** `include/manejador_paquetes.h` expone `ejecutarPaquete(opciones,
argumentosPrograma, dependencias)`. La resolución que compartían `construir` y
`ejecutar` se extrajo a `resolverProyecto`/`compilarProyecto` dentro de
`src/manejador_paquetes.cpp`, así que `ejecutar` es resolver, compilar y
lanzar el artefacto con `dependencias.ejecutar`; `construirPaquete` quedó como
la misma resolución sin el lanzamiento.

Resolución implementada:

- `src/main.cpp` comparte el parseo de `construir` y `ejecutar`
  (`parsearOpcionesConstruccion`): `--release`, `--perfil`, `--backend`,
  `--runtime` y `--manifiesto` se comportan igual en ambos. Con
  `ejecutar`, `--` termina las opciones y todo lo que sigue se pasa al
  programa tal cual (incluidos valores que empiezan con `-`); un posicional
  antes de `--` es un error de uso (`rc=2`) que explica la forma correcta.
  En `construir`, `--` sigue siendo un error de uso.
- Un paquete `biblioteca` se rechaza con `rc=2` y un mensaje que sugiere
  `latino construir`, **antes** de crear `destino/` y de compilar.
- Tras compilar, `ejecutar` imprime `Ejecutando <artefacto>` en stderr
  (relativo al `cwd` cuando es posible, igual que `Artefacto:`) y llama al
  ejecutor. El código de salida del programa se propaga tal cual, incluido
  `1`/`2`, sin confundirlo con un error del manejador.
- `ejecutarPrograma` (`src/ejecutor_proceso.cpp`) se corrigió en Windows
  (hallazgo pendiente de P6): `_spawnv` no entrecomillaba `argv[0]`, así que
  una ruta con espacios se partía y los argumentos se desplazaban. Ahora
  arma la línea de comandos con las reglas de `CommandLineToArgvW` (comillas
  para argumentos vacíos o con espacios y duplicado de las barras invertidas
  que preceden a una comilla o al cierre) y usa `CreateProcessA` heredando
  los handles, con `WaitForSingleObject` + `GetExitCodeProcess`. Unix
  conserva `fork` + `execv`. La CLI legada también se beneficia del arreglo.

Verificación de la fase:

- `test_manejador_paquetes` crece a 154 comprobaciones, 0 fallos, en ambos
  builds. `CompilacionFalsa` ahora registra también las ejecuciones: se
  comprueba que `ejecutar` compila en `destino/depuracion` o
  `destino/produccion` según el perfil, lanza exactamente el artefacto
  recién compilado, entrega los argumentos intactos (o una lista vacía), no
  lanza nada si la compilación falla, propaga un código 7 del programa y
  rechaza una biblioteca sin compilar ni crear `destino/`.
- `test_paquetes_e2e` agrega `ejecutar_sin_args` (stdout solo con la salida
  del programa, mensajes `Compilando`/`Ejecutando` en stderr, artefacto en
  `destino/depuracion/`), `ejecutar_con_args` (`--release -- uno dos`,
  `principal(argc, argv)` ve `["uno", "dos"]` y el artefacto queda en
  `destino/produccion/`), `ejecutar_codigo_salida` (`sis.salir(7)` propaga
  `rc=7` sin perder el stdout previo), `ejecutar_biblioteca` (`rc=2`, sin
  `destino/`, con sugerencia de `latino construir`),
  `ejecutar_posicional_sin_separador` (`rc=2`, sin compilar) y
  `ejecutar_ruta_con_espacios` (proyecto en un directorio con espacios y un
  argumento con espacio: `argc` y `argv` llegan intactos, lo que cubre el
  arreglo de Windows).
- Build C y build LLVM: `test_manejador_paquetes`, `test_paquetes_e2e` y
  `test_paquetes_e2e_llvm` en verde; `e2e_hola` y `test_principal_e2e` siguen
  verdes como control de la CLI legada (que usa el mismo ejecutor).
- Gate completo del build C en serie, sin `ctest -j`: 96/96 en verde
  (2597.75 s), con las pruebas nuevas incluidas y sin regresiones de la CLI
  legada. La corrida completa del build LLVM sigue reservada al gate de P8.

### P8 — Documentación y gate completo

- `README.md`: sección del manejador con los tres comandos y el manifiesto.
- `CLAUDE.md`: comandos, estructura de proyecto y nuevos archivos.
- `ejemplos/proyecto_hola/` como proyecto de muestra versionado (el glob de
  `ejemplos/*.lat` no lo toca porque está en subdirectorio).
- Actualizar este plan con el estado final.
- Gate: CTest completo en serie con C y con LLVM (incluidas las variantes
  `_llvm` nuevas), sin `ctest -j`.

Criterio de aceptación: suite completa verde y documentación reproducible
desde cero.

**Completada.** Documentación:

- `README.md`: sección "Manejador de paquetes" con los tres comandos, el árbol
  del proyecto, el manifiesto completo y su tabla de claves, el subconjunto
  estricto de YAML, el descubrimiento de `latino.yaml`, la tabla de perfiles
  (GNU/Clang, MSVC y LLVM, más el modo legado), la diferencia binario vs.
  biblioteca, los códigos de salida y `stderr`/`stdout`. Se actualizaron el
  resumen inicial, la tabla de fases (fase 37), la estructura del proyecto y la
  lista de suites de prueba.
- `CLAUDE.md`: los tres comandos en "Uso del CLI", la estructura
  `fuente/` + `destino/`, los archivos nuevos del manejador (P1-P7) y una
  sección propia con las decisiones que conviene recordar: compilación en
  proceso, perfiles y `aplicarPerfil`, bibliotecas sin enlace, resolución de
  rutas contra el manifiesto, diagnóstico por `stderr` y ausencia de red o
  scripts. También se agregaron los archivos nuevos a la tabla de estructura y
  las cinco suites del manejador a la tabla de pruebas.
- `ejemplos/proyecto_hola/`: proyecto de muestra versionado con
  `latino.yaml` (descripción, autores, licencia, perfiles explícitos),
  `fuente/principal.lat` (`Hola, mundo`) y `.gitignore` (`destino/`). El glob
  `ejemplos/*.lat` de CTest no lo toca porque vive en un subdirectorio, así que
  no agrega casos E2E nuevos; se verificó a mano con ambos backends.
- `input/PLAN_MANEJADOR_PAQUETES.md`: este estado final y la sección
  "Estado" marcada como v1 completa.

Verificación del gate (siempre en serie, sin `ctest -j`):

- Build C (`build`, sin LLVM): **96/96 en verde**, en dos tandas
  (52 + 44; 268.58 s + 3054.00 s = 3322.58 s). La primera tanda de la corrida
  completa en segundo plano se interrumpió por el entorno (sin fallos: iba
  87/96 con todo en verde), así que se repitió desde el principio; el resultado
  de arriba es la corrida limpia.
- Build LLVM (`build-llvm`, LLVM 18.1.6): **167/167 en verde**, en tres tandas
  (56 + 56 + 55; 285.91 s + 252.53 s + 3963.90 s = 4502.34 s), incluidas las
  variantes `_llvm`, `_llvm_jit`, `test_paquetes_e2e_llvm` y las cuatro suites
  nuevas del manejador.
- Proyecto de muestra: `latino ejecutar --manifiesto ejemplos/proyecto_hola`
  produce `Hola, mundo` con el backend C y con LLVM; `construir --release`
  deja el artefacto en `destino/produccion/` en ambos casos. Los artefactos de
  la verificación se eliminaron y `destino/` está ignorado en Git.

Con esto el plan v1 (P1-P8) queda completo. No se modificaron el lexer, el
parser, el AST, la resolución de módulos, el expandidor de macros, el análisis
semántico ni los generadores de código; P8 no requirió cambios de código.

## Pruebas

### Suites unitarias

| Suite | Cobertura |
|---|---|
| `test_yaml_latino` | Mapas, secuencias, comillas, comentarios, BOM, CRLF, errores de indentación, duplicados, fuera de subconjunto. |
| `test_manifiesto` | Esquema, obligatorios, defaults, nombre, versión, rutas, perfiles, `dependencias`, descubrimiento. |
| `test_manejador_paquetes` | `nuevo` (árboles, contenido, conflictos), `construir`/`ejecutar` con dependencias inyectadas (opciones y rutas correctas, errores). |
| `test_banderas_compilacion` | Tabla perfil → flags GNU/MSVC/LLVM y preservación del modo legado. |

### Suites E2E (`test_paquetes_e2e`)

Se ejecutan contra el binario `latino` real, en un directorio temporal propio
por backend:

| Caso | Verificación |
|---|---|
| `nuevo_bin` | Árbol y contenido de `latino.yaml`, `principal.lat`, `.gitignore`. |
| `nuevo_lib` | Igual, con `tipo: biblioteca` y `biblioteca.lat`. |
| `nuevo_default` | Sin flag crea un binario. |
| `nuevo_conflicto` | `--bin --lib` → `rc=2`, sin crear nada. |
| `nuevo_existente` | Directorio existente → `rc=1`. |
| `nuevo_nombre_invalido` | Mayúsculas, nombre reservado, etc. → `rc=2`. |
| `construir_depuracion` | Artefacto en `destino/depuracion/`, ejecuta y compara salida. |
| `construir_produccion` | Artefacto en `destino/produccion/`, misma salida. |
| `construir_subdirectorio` | Desde `fuente/`, encuentra el manifiesto. |
| `construir_biblioteca` | `rc=0`, artefacto `.c`/`.ll`, sin enlace. |
| `construir_sin_manifiesto` | `rc=2` con mensaje accionable. |
| `construir_manifiesto_invalido` | Clave desconocida/versión/ruta → `rc=2`, línea indicada. |
| `ejecutar_sin_args` | Salida del programa y `rc=0`. |
| `ejecutar_con_args` | `principal(argc, argv)` recibe `["uno", "dos"]`. |
| `ejecutar_codigo_salida` | `sis.salir(7)` → `latino ejecutar` devuelve `7`. |
| `ejecutar_biblioteca` | `rc=2` con sugerencia de `construir`. |
| `ejecutar_ruta_con_espacios` | Proyecto en una ruta con espacios: argumentos y `argc` correctos (ver nota de P7). |
| `ayuda` | `rc=0` y menciona los tres subcomandos. |

Se registran dos variantes, `test_paquetes_e2e` (backend C) y
`test_paquetes_e2e_llvm` (backend LLVM), igual que el resto de suites E2E.

### Consideraciones de ejecución

- **No usar `ctest -j`**: `invocador_c.cpp`/`invocador_llvm.cpp` escriben el
  archivo temporal en una ruta fija (limitación ya documentada). Las pruebas
  de paquetes compilan y, por tanto, heredan esa restricción.
- Cada suite E2E limpia su directorio temporal al empezar, porque
  `latino nuevo` se niega a crear sobre un directorio existente.
- Los diagnósticos del manejador se comparan en `stderr`; la salida del
  programa se compara en `stdout`.
- El gate de memoria de `tools/valgrind.sh` no cambia. Opcionalmente se puede
  agregar un humo `latino nuevo` + `latino construir` + `latino ejecutar`
  sobre un proyecto generado; el manejador no agrega código al runtime.

## Documentación

- `README.md`: nueva sección "Manejador de paquetes" con los tres comandos,
  el árbol de proyecto, el manifiesto y la tabla de perfiles.
- `CLAUDE.md`: comandos nuevos, estructura `fuente/` + `destino/`, archivos
  nuevos y la nota de perfiles (legado = producción; subcomandos =
  depuración por defecto).
- `input/PLAN_MANEJADOR_PAQUETES.md`: estado final por fase al terminar.
- `ejemplos/proyecto_hola/`: proyecto de muestra compilable con
  `latino construir`.

## Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| La extracción del driver rompe la CLI legada. | P1 es un refactor puro con gate de CTest completo y comparación de `--solo-c`/`--solo-ir`. |
| El subconjunto YAML se queda corto para usuarios acostumbrados a YAML completo. | Documentar el subconjunto, fallar con línea/columna y no ignorar construcciones desconocidas. |
| Los pases de IR de LLVM alteran el comportamiento de excepciones/hilos. | Habilitarlos solo en `produccion` del manejador; probar `test_excepciones` y `test_hilos_e2e` en release; si fallan, degradar a solo `CodeGenOpt` y documentarlo. |
| `simbolos` no aplica a LLVM. | Documentarlo como limitación de v1; el perfil sigue controlando la optimización. |
| Nombres/rutas inválidas en Windows. | Validación estricta de nombre, `salida` sin extensión, `.exe` automático y pruebas en Windows. |
| Pruebas concurrentes con archivos temporales fijos. | Ejecutar CTest en serie; directorios de salida únicos por variante. |
| Expectativa de dependencias tipo Cargo. | v1 lo dice explícitamente en `ayuda`, README y error de `dependencias`; se planifica para v2. |

## Fuera de alcance de v1

- Resolución de dependencias, repositorio, registro, descarga y lockfile.
- Workspaces/monorepos y múltiples objetivos por paquete.
- `latino limpiar`, `latino verificar`, `latino probar`, `latino publicar`,
  `latino agregar`/`quitar`, `latino iniciar` (crear en un directorio
  existente).
- Compilación incremental o caché de artefactos.
- Scripts de compilación, hooks y cualquier ejecución de comandos definida
  en el manifiesto.
- Perfiles personalizados más allá de `depuracion` y `produccion`.
- Información de depuración DWARF/PDB en el backend LLVM.
- `latino ejecutar --jit` (el modo JIT legado sigue disponible).
- Inicialización de Git en `latino nuevo`.
- Cross-compilación.

## Estado

**Plan v1 completo.**

- [x] P1 — Extracción del driver
- [x] P2 — Parser YAML mínimo
- [x] P3 — Manifiesto y validación
- [x] P4 — `latino nuevo`
- [x] P5 — Perfiles y banderas
- [x] P6 — `latino construir`
- [x] P7 — `latino ejecutar`
- [x] P8 — Documentación y gate completo
