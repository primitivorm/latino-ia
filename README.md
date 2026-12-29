# latino-ia

Compilador para el lenguaje de programación **Latino**, escrito en C++17.

La especificación del lenguaje está en [SINTAXIS.md](SINTAXIS.md).

## Estado actual — backend de C 100 % implementado ✅ · backend LLVM predeterminado ✅ (L13 pendiente, fuera de alcance temporal)

El compilador transpila código `.lat` a un ejecutable nativo, vía dos
backends de generación de código intercambiables: LLVM (`--backend=llvm`,
predeterminado en builds con `LATINO_LLVM_BACKEND` habilitado, ver
[Backend LLVM](#backend-llvm-en-desarrollo)) y C (`--backend=c`, usado por
defecto si el build no incluye LLVM). Todas las librerías estándar documentadas en
el [Manual-Latino](https://github.com/lenguaje-latino/Manual-Latino) están
implementadas y cubiertas por pruebas E2E, incluyendo tipado gradual
opcional, Programación Orientada a Objetos (clases, herencia, interfaces,
estructuras), genéricos al estilo de Rust (`<T>`, bounds, turbofish),
módulos (`exportar`/`importar`), macros al estilo de Julia (`macro`, `quote`,
`$`, `esc`, `@expandir_macro`, ver [Macros](#macros-al-estilo-de-julia)) y FFI con C
al estilo de Rust (`externo`/`inseguro`, ver [FFI con C](#ffi-con-c-al-estilo-de-rust)),
un manejador de paquetes (`latino nuevo`/`construir`/`ejecutar`, ver
[Manejador de paquetes](#manejador-de-paquetes)) y un REPL interactivo
(`latino` sin argumentos, ver [REPL interactivo](#repl-interactivo-estilo-julia)).

| Fase | Descripción | PR |
|------|-------------|-----|
| 0–1  | Cimientos + Lexer completo | #1 |
| 2    | Diseño del AST | #2 |
| 3    | Parser → AST | #3 |
| 4    | Análisis semántico | #4 |
| 5–6  | Generación de código C + runtime | #5 |
| 7    | Driver / CLI | #6, #7 |
| 8    | Pruebas y ejemplos E2E | #8 |
| 9    | Funciones base (`tipo`, `acadena`, `anumero`, `alogico`, `imprimirf`, …) | #9 |
| 10   | Librería `cadena` (27 funciones) | #10 |
| 11   | Librería `lista` (13 funciones) | #11 |
| 12   | Librería `dic` (5 funciones) | #12 |
| 13   | Librería `mate` (35 funciones) | #13 |
| 14   | Librería `sis` (9 funciones) | #14 |
| 15   | Librería `archivo` (9 funciones) | #15 |
| 16   | Librería `paquete` | #16 |
| 17   | Sistema de módulos (`incluir`) | #17 |
| 18   | Operador RegEx (`~=`) | #18 |
| 19   | Gestión de memoria por conteo de referencias | #19 |
| 20   | Suites de prueba de cobertura completa | #20 |
| 21–26 | 26 funciones nuevas en librerías estándar | #21, #22 |
| 27   | Tipado gradual opcional (`var`/`const`, anotaciones de tipo) | #24, #25 |
| 28   | Programación Orientada a Objetos (clases, herencia, interfaces, estructuras) | #26 |
| 29   | Backend LLVM — ver [Backend LLVM](#backend-llvm-en-desarrollo) (L0-L12 completas, L13 fuera de alcance temporal) | #27–#38 |
| 30   | Módulos: `exportar` / `importar` (M1-M6 completas, M7 diferida) | #39–#45 |
| 31   | Genéricos al estilo de Rust: `<T>`, bounds, `donde`, turbofish (G1-G8 completas) | #46–#47 |
| 32   | FFI con C al estilo de Rust: `externo` / `inseguro` — ver [FFI con C](#ffi-con-c-al-estilo-de-rust) (F1-F8 completas) | #49–#56 |
| 34   | Funciones como valores en diccionarios (callables/triggers) y acceso miembro `.longitud()` a listas y diccionarios | #87 |
| 35   | Múltiples valores de retorno (estilo Go): `retornar v1, v2` y asignación múltiple `a, b = f()` | #91 |
| 36   | Excepciones estilo TypeScript: `lanzar` / `intentar` / `atrapar` / `finalmente` (unchecked, sin exigencia de compilación) | #92 |
| 37   | Manejador de paquetes: `latino nuevo` / `construir` / `ejecutar` y manifiesto `latino.yaml` — ver [Manejador de paquetes](#manejador-de-paquetes) (P1-P8 completas) | #105–#112 |
| 38   | REPL interactivo estilo Julia sobre el JIT de LLVM — ver [REPL interactivo](#repl-interactivo-estilo-julia) (R0-R8 completas) | #114–#123 |
| 39   | Control de flujo `ir_a` (goto estilo C++) con etiquetas `nombre:` y alias `ir` | - |

## Estrategia

```
archivo.lat → Lexer → Parser (AST) → Análisis semántico → Generación de código C → compilador C → ejecutable
```

El código C generado enlaza con `runtime/latino.c` y las librerías de
`runtime/libs/`, que implementan el sistema de tipos dinámicos
(`LatValor`: nulo, lógico, número, cadena, lista, diccionario).

## Estructura del proyecto

| Carpeta / archivo | Contenido |
|-------------------|-----------|
| `src/`            | Compilador: lexer, parser, AST, análisis semántico, generadores C/LLVM, driver CLI, REPL (`repl.cpp`, `sesion_repl.cpp`, `sesion_jit.cpp`, `editor_linea.cpp`) y manejador de paquetes. |
| `include/`        | Cabeceras del compilador. |
| `runtime/latino.c / .h` | Runtime base: tipos, aritmética, IO, memoria ref-contada. |
| `runtime/libs/`   | Librerías estándar en C: `cadena`, `lista`, `dic`, `mate`, `sis`, `archivo`, `paquete`. |
| `ejemplos/`       | Programas `.lat` de ejemplo con anotaciones `#salida:` para pruebas E2E, más `ejemplos/proyecto_hola/` (proyecto de muestra del manejador de paquetes). |
| `tests/`          | Suites de prueba unitarias y E2E (CTest). |
| `input/`          | Planes de trabajo ([PLAN_BASE.md](input/PLAN_BASE.md), [PLAN_LIBS.md](input/PLAN_LIBS.md), [PLAN_POO.md](input/PLAN_POO.md), [PLAN_TIPADO.md](input/PLAN_TIPADO.md), [PLAN_LLVM.md](input/PLAN_LLVM.md), [PLAN_MODULOS.md](input/PLAN_MODULOS.md), [PLAN_GENERICOS.md](input/PLAN_GENERICOS.md), [PLAN_FFI.md](input/PLAN_FFI.md), [PLAN_MACROS.md](input/PLAN_MACROS.md), [PLAN_HILOS.md](input/PLAN_HILOS.md), [PLAN_EXCEPCIONES.md](input/PLAN_EXCEPCIONES.md), [PLAN_MANEJADOR_PAQUETES.md](input/PLAN_MANEJADOR_PAQUETES.md), [PLAN_REPL.md](input/PLAN_REPL.md)). |
| `SINTAXIS.md`     | Especificación completa del lenguaje (fuente de verdad). |

## Construir

Requisitos: CMake 3.12+ y Visual Studio 2022 (Windows) o GCC/Clang (Linux/macOS).

En Windows, `compilar_latino.ps1` automatiza todo el proceso: pregunta si se
quiere soporte para el backend LLVM y, si la respuesta es sí, instala LLVM
con `install_llvm.ps1` (ver [Backend LLVM](#backend-llvm-en-desarrollo)) antes
de configurar y compilar.

```powershell
.\compilar_latino.ps1
# ¿Deseas soporte para el backend LLVM (--backend=llvm)? (s/N)
#   N -> genera y compila en build/     (--backend=llvm no disponible)
#   s -> instala LLVM si hace falta, genera y compila en build-llvm/
```

El ejecutable resultante (`latino.exe`) queda en `<directorio de
build>\src\Release\`. También se puede configurar y compilar a mano:

```powershell
# Genera la solución de Visual Studio 2022 en build/
cmake -B build -G "Visual Studio 17 2022" -A x64

# Compila
cmake --build build --config Release
```

## Uso

```powershell
# Compilar un programa Latino a ejecutable
latino ejemplos/hola.lat -o hola.exe --runtime runtime

# Ejecutar al compilar cuando el programa define principal(argc, argv)
latino principal.lat "parametros" "aqui"

# Saltos con etiqueta (goto estilo C++)
# ir_a nombre  (o su alias: ir nombre) salta a 'nombre:'
# Ejemplo: ejemplos/goto.lat


# Compilar a un ejecutable nombrado e invocarlo por separado
latino principal.lat -o principal.exe --runtime runtime
principal.exe "parametros" "aqui"

# `--` termina las opciones; permite pasar valores que comienzan con '-'
latino principal.lat -- -opcion valor

# Ejecutar directamente en memoria con el backend LLVM, pasando los
# argumentos al momento (sin .obj/.exe intermedio en disco)
latino --jit principal.lat "parametros" "aqui"

# Emitir solo el código C generado (sin compilar)
latino ejemplos/hola.lat --solo-c

# Volcar el AST (depuración)
latino ejemplos/hola.lat --ast

# Abrir el REPL interactivo (requiere el backend LLVM; equivale a --repl)
latino
```

`inicio` es un alias de `principal`. Estas funciones se ejecutan después de
las sentencias de nivel superior y aceptan cero parámetros o `(argc, argv)`;
en el segundo caso reciben el número y la lista de argumentos del usuario,
sin contar el ejecutable. **Si se declaran ambos nombres, `principal` tiene
prioridad.** Sin una función de entrada el CLI conserva el comportamiento de
solo compilar.

## REPL interactivo (estilo Julia)

Ejecutar `latino` **sin argumentos** (o `latino --repl`) abre un REPL que
evalúa cada entrada como una **celda** y conserva el estado de la sesión:
variables, funciones, clases, estructuras, interfaces, enums, macros,
`incluir`/`importar` y `externo`. Usa exclusivamente el backend LLVM en modo
JIT; en un build sin LLVM (`LATINO_LLVM_BACKEND=OFF`) `latino` sin argumentos
imprime un diagnóstico y termina con código `2`. Plan completo en
[input/PLAN_REPL.md](input/PLAN_REPL.md).

```text
latino> 40 + 2
42
latino> x = ans
latino> x * 2
84
latino> ans + 1
85
latino> si x > 40
latino(continuación)>     escribir("grande")
latino(continuación)> fin
grande
latino> :salir
```

- **Celdas:** una o varias líneas. Los bloques abiertos (`si`, `funcion`,
  `clase`, ...) piden continuación con `latino(continuación)>`; una línea que
  termina en operador o deja una comilla/paréntesis abierto también continúa.
- **Resultado y `ans`:** se muestra el valor de la última expresión de la celda
  y queda en `ans`. Una celda de solo definiciones no cambia `ans`. Las cadenas
  se muestran sin comillas, con el mismo formato que `escribir`.
- **Errores:** un error de compilación descarta la celda completa (rollback del
  AST y de las macros); un error de ejecución (`1/0`, `lanzar` sin `atrapar`,
  índice inválido) no termina el proceso: la sesión sigue viva con lo que ya se
  materializó.
- **Persistencia:** no se pueden **redefinir** funciones, clases, estructuras,
  interfaces ni enums con el mismo nombre; reasignar variables sí está
  permitido. Reimportar el mismo módulo en otra celda se rechaza como
  redefinición (limitación v1, usa los nombres ya importados). `incluir` del
  mismo archivo dos veces se ignora en silencio.

Comandos de sesión:

| Entrada | Acción |
|---|---|
| `?` / `:ayuda` | Hoja de ayuda del lenguaje y del REPL |
| `?tema` | Ayuda de un tema (`funcion`, `clase`, `estructura`, `interfaz`, `enum`, `macro`, `hilo`, `excepcion`, `externo`, `modulo`, `incluir`, `repl`) |
| `:salir` / `:q` | Libera el runtime y termina con código 0 |
| `:limpiar` | Limpia la pantalla (solo en terminal) |
| `:reiniciar` | Descarta el JIT y el estado y empieza de cero |
| `:guardar <ruta>` | Escribe las celdas exitosas como fuente `.lat` |
| `:cargar <ruta>` | Lee un archivo y lo evalúa como una celda |
| `:historial` | Muestra el historial numerado |
| `] nuevo ...`, `] construir ...`, `] ejecutar ...`, `] ayuda` | Ejecuta **un** comando del manejador de paquetes y vuelve al prompt |

`]` no es modal y acepta las mismas opciones que la CLI (con comillas para
rutas con espacios). Las rutas de `:guardar`/`:cargar` son relativas al `cwd`.

**Modo no interactivo.** Si `stdin` no es un terminal (tubería o redirección)
no se imprimen prompts ni colores y la semántica es la misma; sirve para
pruebas y automatización:

```powershell
echo "1 + 2" | latino        # imprime 3 y termina con 0
```

Al llegar a EOF con el buffer vacío el REPL sale con 0; con una celda a medias
informa "entrada incompleta" y sale con 1.

**Historial y editor.** En un terminal, el editor de línea admite flechas
(historial y movimiento), Inicio/Fin, Backspace/Delete, `Ctrl-A/B/E/F/K/U/W`,
`Ctrl-L` (limpiar), `Ctrl-C` (cancela la línea o la celda a medias) y `Ctrl-D`
(EOF). El historial se persiste en `%APPDATA%\latino\historial.txt` (Windows) o
`$HOME/.latino_historial` (Unix), sin duplicados consecutivos y con un tope de
1000 entradas. Los colores ANSI se emiten solo en terminal y respetan
`NO_COLOR`; si el terminal no admite el modo raw, se degrada a `getline`.

**Limitaciones de v1:** no hay redefinición/hot-reload, autocompletado,
resaltado ni `Ctrl-R`; `Ctrl-C` no interrumpe una celda en ejecución; un error
fatal dentro de un hilo de usuario sigue terminando el proceso; no se guarda el
estado JIT (solo la fuente con `:guardar`); y el análisis semántico se rehace
sobre todo el AST acumulado por celda (coste O(n²) y módulos LLVM retenidos:
~6 MB al arrancar, ~20 MB con 100 celdas y ~28 MB con 300 en esta máquina).

## Manejador de paquetes

`latino` incluye un manejador de paquetes mínimo inspirado en Cargo, sin TOML:
el manifiesto es un archivo YAML llamado `latino.yaml`, con **claves y valores
en español**. Plan completo en
[input/PLAN_MANEJADOR_PAQUETES.md](input/PLAN_MANEJADOR_PAQUETES.md). v1 es un
paquete único y local: no hay repositorio remoto, resolución de dependencias,
scripts de compilación ni compilación incremental.

```powershell
# Crear un paquete binario (--bin es el valor predeterminado) o una biblioteca
latino nuevo hola_mundo
latino nuevo utilidades --lib

cd hola_mundo

latino construir              # perfil depuracion -> destino/depuracion/
latino construir --release    # perfil produccion -> destino/produccion/
latino ejecutar               # construye y ejecuta el artefacto
latino ejecutar --release -- uno dos   # argumentos para principal(argc, argv)
latino ayuda                  # ayuda completa (también --ayuda y -h)
```

`nuevo` crea el árbol de un proyecto:

```
hola_mundo/
├── latino.yaml
├── fuente/
│   └── principal.lat     # fuente/biblioteca.lat con --lib
├── destino/              # artefactos de cada perfil (ignorado en Git)
│   ├── depuracion/
│   └── produccion/
└── .gitignore            # contiene `destino/`
```

`<nombre>` debe cumplir `^[a-z][a-z0-9_-]{0,63}$` y no ser un nombre reservado
de Windows (`con`, `nul`, `com1`, …). `--bin` y `--lib` juntos son un error.
El directorio no debe existir.

### Manifiesto `latino.yaml`

```yaml
# Subconjunto estricto de YAML, claves en español.
paquete:
  nombre: hola_mundo
  version: 0.1.0
  descripcion: "Mi primer programa en Latino"
  autores:
    - "Ada Lovelace <ada@ejemplo.com>"
  licencia: MIT

objetivo:
  tipo: binario                 # binario | biblioteca (alias bin/lib)
  entrada: fuente/principal.lat
  salida: hola_mundo

perfiles:
  depuracion:
    optimizacion: 0
    simbolos: cierto
  produccion:
    optimizacion: 2
    simbolos: falso
```

| Clave | Obligatoria | Predeterminado |
|---|---|---|
| `paquete.nombre` / `paquete.version` | sí | — |
| `paquete.descripcion` / `paquete.licencia` | no | `""` |
| `paquete.autores` | no | `[]` |
| `objetivo.tipo` | no | `binario` |
| `objetivo.entrada` | no | `fuente/principal.lat` (`fuente/biblioteca.lat` si `biblioteca`) |
| `objetivo.salida` | no | `paquete.nombre` |
| `perfiles.depuracion.optimizacion` / `.simbolos` | no | `0` / `cierto` |
| `perfiles.produccion.optimizacion` / `.simbolos` | no | `2` / `falso` |

- Booleanos canónicos `cierto`/`falso` (se acepta `true`/`false`); nulo
  `nulo`, `~` o `null`.
- `version` es SemVer 2.0 (`MAYOR.MENOR.PARCHE` con pre-release/build opcional).
- `entrada` es una ruta relativa, sin `..` ni formas absolutas;
  `salida` es un nombre simple, sin `.` ni separadores (el `.exe` de Windows lo
  agrega el manejador).
- Claves desconocidas y duplicadas son error, con archivo, línea y columna.
- `dependencias` no está soportado en v1: si aparece, se reporta un error claro.
- El parser es un subconjunto estricto de YAML (mapas y secuencias en bloque,
  escalares, comillas, comentarios, `[]`/`{}` vacíos). Multilínea (`|`/`>`),
  anclas/alias, etiquetas, documentos múltiples, colecciones en flujo no vacías
  y tabulaciones de indentación fallan con un error explícito.

`construir` y `ejecutar` buscan `latino.yaml` en el directorio actual y en sus
padres (se acepta `latino.yml` como alternativa si no existe el `.yaml`).
`--manifiesto <ruta>` apunta a otro archivo o directorio y resuelve todas las
rutas contra el directorio del manifiesto.

### Perfiles

| Ajuste | C GNU/Clang | C MSVC | LLVM |
|---|---|---|---|
| `optimizacion: 0` | `-O0` | `/Od` | `CodeGenOpt::None` |
| `optimizacion: 1` | `-O1` | `/O1` | `Less` + pases O1 |
| `optimizacion: 2` | `-O2` | `/O2` | `Default` + pases O2 |
| `optimizacion: 3` | `-O3` | `/O2` | `Aggressive` + pases O3 |
| `simbolos: cierto` | `-g` | `/Zi`, `/DEBUG`, PDB | no aplica en v1 |
| CLI legada `latino archivo.lat` | `-O2`, sin `-g` | sin flags | `Default`, sin pases |

`depuracion` es el perfil predeterminado de los subcomandos; `--release`
equivale a `--perfil produccion`. La CLI legada (`latino archivo.lat`) conserva
su comportamiento histórico. Los pases de IR de LLVM y los símbolos de
depuración se aplican solo en los subcomandos; el backend LLVM todavía no emite
información DWARF/PDB (limitación de v1).

### Binarios y bibliotecas

- `--bin` (predeterminado): `fuente/principal.lat` se enlaza a
  `destino/<perfil>/<salida>[.exe]`.
- `--lib`: `fuente/biblioteca.lat` recorre todo el pipeline (parseo, módulos,
  macros, semántico y codegen) y deja un artefacto inspeccionable
  `destino/<perfil>/<salida>.c` (backend C) o `.ll` (LLVM). No se enlaza y
  `latino ejecutar` lo rechaza con `rc=2` y una sugerencia de `latino construir`.
  Una biblioteca se consume con `importar { X } desde "../ruta/fuente/biblioteca.lat"`.

Todos los mensajes del manejador (`Compilando`, `Artefacto`, errores) van a
`stderr`; `stdout` queda reservado para el programa del usuario. Códigos de
salida: `0` éxito, `1` error de compilación/E/S/ejecución y `2` uso incorrecto
o manifiesto inválido. `latino ejecutar` propaga el código de salida del
programa.

El proyecto de muestra versionado [`ejemplos/proyecto_hola/`](ejemplos/proyecto_hola/)
se compila con:

```powershell
latino construir --manifiesto ejemplos/proyecto_hola
latino ejecutar  --manifiesto ejemplos/proyecto_hola
# stdout: Hola, mundo
```

## Lenguaje soportado

### Tipos de datos

```latino
n   = 42          # número (double)
s   = "hola"      # cadena
b   = cierto      # lógico (cierto / falso)
x   = nulo        # nulo
lst = [1, 2, 3]   # lista
d   = {"a": 1}    # diccionario
```

### Estructuras de control

```latino
si n > 0
    escribir("positivo")
osi n == 0
    escribir("cero")
sino
    escribir("negativo")
fin

desde i = 1 hasta 5
    escribir(i)
fin

mientras b
    b = falso
fin

repetir
    n = n - 1
hasta n == 0

elegir x
    caso 1: escribir("uno")
    caso 2: escribir("dos")
    defecto: escribir("otro")
fin
```

### Funciones

```latino
funcion suma(a, b)
    retornar a + b
fin

escribir(suma(3, 4))   # 7

# Múltiples valores de retorno (estilo Go)
funcion dividir(a, b)
    retornar a / b, a % b
fin

cociente, residuo = dividir(10, 3)   # cociente=3.33..., residuo=1
escribir(cociente)
escribir(residuo)
```

### Macros al estilo de Julia

Las macros se ejecutan en tiempo de compilación y reciben código sin evaluar.
`quote` construye código, `$` interpola y `@` invoca la macro:

```latino
macro doble(x)
    retornar quote $x * 2 fin
fin

escribir(@doble 21)    # 42

# Higiene: 'temporal' se renombra para no colisionar con la variable del usuario
macro con_temporal(x)
    retornar quote
        temporal = $x
        escribir(temporal + 1)
    fin
fin

y = 3
@con_temporal y        # 4
escribir(y)            # 3
```

También se puede construir/inspeccionar el AST con `Expr(...)` y `:simbolo`,
y usar `esc(...)` para excluir un fragmento de la higiene. Macros integradas:
`@mostrar`, `@afirmar` (alias `@asegurar`), `@tiempo` y `@expandir_macro`. Ver
[SINTAXIS.md](SINTAXIS.md#xiii-macros-estilo-julia) y
[input/PLAN_MACROS.md](input/PLAN_MACROS.md).

### Librerías estándar

```latino
incluir "cadena"
incluir "lista"
incluir "mate"
incluir "sis"
incluir "archivo"
incluir "dic"

escribir(cadena.mayusculas("hola"))       # HOLA
escribir(cadena.longitud("Latino"))       # 6
escribir(lista.longitud([1, 2, 3]))       # 3
escribir(mate.raiz(16))                   # 4
escribir(sis.operativo())                 # "windows" | "linux" | "macos"
archivo.escribir("out.txt", "contenido")

l = [1, 2, 3]
escribir(l.longitud())                    # 3  (acceso miembro a la longitud)
d = {"a": 1, "b": 2}
escribir(d.longitud())                    # 2  (acceso miembro a la longitud)

acciones = {}
acciones["sumar"] = fun(a, b) ret a + b fin
escribir(acciones["sumar"](10, 4))        # 14  (funcion como valor en un diccionario)
```

### Programación Orientada a Objetos

```latino
clase Animal
    publico nombre: cadena

    funcion Animal(nombre: cadena)
        este.nombre = nombre
    fin

    publico funcion hablar(): cadena
        retornar este.nombre .. " hace un sonido"
    fin
fin

clase Perro extiende Animal
    publico funcion hablar(): cadena sobreescribir
        retornar este.nombre .. " dice: ¡Guau!"
    fin
fin

p = nuevo Perro("Rex")
escribir(p.hablar())      # Rex dice: ¡Guau!
escribir(p es Animal)     # cierto
```

También hay soporte para `interfaz` (implementación múltiple) y
`estructura` (tipos valor). Detalle completo en
[input/PLAN_POO.md](input/PLAN_POO.md).

### Genéricos al estilo de Rust

```latino
funcion identidad<T>(x: T): T
    retornar x
fin

escribir(identidad(5))                # 5 — T inferido de "5"
escribir(identidad::<cadena>("hola"))  # hola — turbofish explícito

clase Pila<T>
    privado items: lista
    funcion Pila()
        este.items = []
    fin
    publico funcion apilar(valor: T)
        lista.agregar(este.items, valor)
    fin
fin
```

`<T>` en `funcion`/`clase`/`estructura`/`interfaz`, restricciones ("bounds")
con `:`/`+`/`donde`, y turbofish `::<...>` para instanciación explícita.
Sin monomorphización (erasure: `LatValor` ya es dinámico). Detalle completo
en [input/PLAN_GENERICOS.md](input/PLAN_GENERICOS.md).

### Módulos: `exportar` / `importar`

```latino
# geometria.lat
exportar const PI = 3.14159
exportar funcion area_circulo(r)
    retornar PI * r * r
fin
```

```latino
# principal.lat
importar { area_circulo } desde "geometria.lat"
escribir(area_circulo(2))   # 6.28318
```

Ámbito propio por archivo, al estilo de ES Modules/TypeScript — convive
con `incluir` (que sigue siendo el mecanismo para librerías estándar y
scripts sin necesidad de aislamiento). Detalle completo en
[input/PLAN_MODULOS.md](input/PLAN_MODULOS.md).

### FFI con C al estilo de Rust

```latino
externo
    funcion abs(n: entero32): entero32
    funcion strlen(s: cadena): entero64
fin

inseguro
    escribir(abs(-5))          # 5
    escribir(strlen("hola"))   # 4
fin
```

Un bloque `externo` declara la firma **real** de una función C (tipos con
ancho fijo, punteros opacos) y la llama directamente — resuelto en tiempo
de compilación por el linker del sistema, al estilo de `extern "C"` de
Rust. Toda llamada debe ocurrir dentro de `inseguro ... fin` (o una
`funcion inseguro`), análogo a `unsafe`. Distinto de `incluir "paquete"`
(carga dinámica en runtime con una firma ya empaquetada a Latino) — ambos
mecanismos conviven. Detalle completo en
[input/PLAN_FFI.md](input/PLAN_FFI.md) y en la sección XII de
[SINTAXIS.md](SINTAXIS.md).

### Hilos estilo C#

```latino
hilo t(x: 41)
    imprimir(x + 1)
fin

global cerrojo = hilos.cerrojo()
global total = 0
bloquear(cerrojo)
    total = total + 1
fin
esperar t
```

`hilo`, `esperar` y `bloquear` son palabras reservadas en español;
también está disponible la API `hilos.crear/esperar/dormir/rendir/cerrojo`.
Los argumentos se capturan por valor y las variables compartidas se declaran
con `global`. Funciona en los backends C, LLVM y `--jit`. Detalle completo en
[input/PLAN_HILOS.md](input/PLAN_HILOS.md) y en la sección XIV de
[SINTAXIS.md](SINTAXIS.md).

### Operadores

```latino
# Aritméticos: + - * / % ^
# Relacionales: == != < > <= >=
# Lógicos:      && ||
# Concatenación: ..
# RegEx:         ~=   (cierto si la cadena coincide con el patrón)
# Ternario:      cond ? a : b
```

## Pruebas

```powershell
cd build
ctest --output-on-failure
```

Las pruebas incluyen:
- Unitarias para lexer, AST, parser, análisis semántico y generación de código
  (incluye tipado gradual, POO, genéricos y FFI: `test_tipado`, `test_poo`,
  `test_genericos`, `test_ffi`, `test_runtime_ffi`).
- E2E para cada programa de `ejemplos/` (compila, ejecuta y compara salida),
  incluyendo `test_poo_e2e`, `test_genericos_e2e`, `test_modulos_e2e`,
  `test_modulos_multi` y `test_ffi_e2e`.
- Suites de cobertura por librería: `test_lib_cadena`, `test_lib_lista`, `test_lib_dic`,
  `test_lib_mate`, `test_lib_sis`, `test_lib_archivo`, `test_lib_paquete`, `test_funciones_base`, `test_incluir`.
- `test_codegen_llvm`: mecanismo de ABI del backend LLVM (Fase L2) y, desde
  la Fase 32, codegen de FFI (solo se registra si el build tiene
  `LATINO_LLVM_BACKEND` habilitado).
- `test_modulos`: resolución unitaria de `exportar`/`importar`, sin pasar
  por el binario `latino` real.
- Manejador de paquetes: `test_yaml_latino` (parser del subconjunto YAML),
  `test_manifiesto` (esquema y descubrimiento), `test_manejador_paquetes`
  (`nuevo`/`construir`/`ejecutar` con dependencias inyectadas),
  `test_banderas_compilacion` (tabla perfil → flags) y
  `test_paquetes_e2e` (con el binario real, en variantes `c` y `llvm`).
- REPL: `test_runtime_repl` (barrera de recuperación de errores fatales),
  `test_sesion_jit` (`LLJIT` persistente), `test_repl` (orquestador de sesión
  con LLVM real), `test_repl_e2e` (binario real con `stdin` redirigido),
  `test_editor_linea` (camino de tubería e historial; no depende de LLVM) y
  las ampliaciones de `test_parser` (celda incompleta) y `test_codegen_llvm`
  (codegen de celdas).

## Backend LLVM (en desarrollo)

Segundo backend de generación de código basado en LLVM (`--backend=llvm`),
que convive con el backend de C (`--backend=c`, mantenido como fallback en
builds sin LLVM). Plan completo con las 13 fases (L0-L13) en
[input/PLAN_LLVM.md](input/PLAN_LLVM.md).

**Estado:** L0-L11 completas y verificadas con LLVM real (ver detalle fase
por fase en [CLAUDE.md](CLAUDE.md)). L12 completa: los 27 ejemplos de
`ejemplos/*.lat` producen salida idéntica byte a byte en ambos backends, las
9 suites de librería/POO/módulos pasan en su variante `--backend=llvm`, y no
hay regresión de tiempo de compilación (LLVM resultó ~5% más rápido que C
compilando esos 27 ejemplos) — por lo que `llvm` pasó a ser el backend
predeterminado en builds con `LATINO_LLVM_BACKEND` habilitado. L13 (retiro
de `GeneradorC`) queda fuera de alcance temporal, ver el plan.

**Versión objetivo: LLVM 18.x.** Este backend usa la API C++ nativa de LLVM
(`IRBuilder`), por lo que las bibliotecas de LLVM deben compilarse con el
mismo toolchain que compila `latino.exe` para evitar problemas de ABI de
C++. Instalación recomendada por plataforma:

| Plataforma | Cómo obtener LLVM 18.x |
|---|---|
| Windows | `.\install_llvm.ps1` (clona/arranca vcpkg si hace falta e instala `llvm[core,clang,target-x86]:x64-windows-release`; el triplet `-release` evita compilar también la variante Debug) |
| Linux | Paquete `llvm-18-dev` de la distro (ej. `apt install llvm-18-dev`) |
| macOS | `brew install llvm@18` (Homebrew no lo pone en el `PATH` por defecto; hay que apuntar `CMAKE_PREFIX_PATH`) |

No se recomienda usar binarios de LLVM prebuilt de fuentes genéricas
(distintas al toolchain del proyecto) — ver "Retos técnicos" en
[input/PLAN_LLVM.md](input/PLAN_LLVM.md) para el razonamiento completo.

**Aviso de espacio en disco (Windows/vcpkg):** el feature set completo por
defecto del puerto `llvm` de vcpkg (`clang,default-targets,enable-bindings,
enable-terminfo,enable-zlib,enable-zstd,lld,tools`) construyendo además la
variante Debug puede consumir más de 100 GB en `vcpkg/buildtrees` antes de
fallar por falta de espacio. El comando de arriba (features acotadas +
triplet `-release`) usó ~24 GB y tardó ~2.1 h en esta máquina.

En Windows, `.\compilar_latino.ps1` hace los tres pasos (instalar LLVM,
configurar y compilar) en uno solo — ver [Construir](#construir). También se
puede hacer a mano, tras instalar LLVM con `install_llvm.ps1`:
```powershell
cmake -B build-llvm -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-release
cmake --build build-llvm --config Release
```
(`CMAKE_TOOLCHAIN_FILE` debe fijarse en la primera configuración de un
directorio de build — no se puede inyectar en un `build/` ya configurado sin
LLVM, de ahí el directorio separado `build-llvm`.)

## Infraestructura de IA

El compilador y runtime incluyen infraestructura de IA nativa (`ia`, `binario`,
`tensor`, `serializacion`, `tokenizador`, `http`) y módulos en Latino bajo
`biblioteca/ia/` (autodiff, capas, pérdidas, optimizadores, datos, muestreo,
transformer, entrenamiento, Llama/GGUF y servidor HTTP/1.1 mínimo).

- **Memoria y errores:** `bytes` y `tensor` usan un único bloque registrado en
  el GC con buffers alineados a 64 bytes y vistas con cadena de propiedad; los
  errores de validación/E/S/red son recuperables con `intentar/atrapar`.
- **Hilos:** `matmul` dispone de partición multihilo nativa sobre buffers
  crudos (sin tocar el GC), configurable con `ia.configurar_hilos(n)`. CBLAS es
  opcional con `-DLATINO_CON_BLAS=ON`. El servidor HTTP v1 es monohilo.
- **Dependencias locales:** `latino.yaml` acepta `dependencias.<nombre>.ruta`
  apuntando a paquetes locales (por ejemplo `biblioteca/ia`).

Ejemplos y benchmark:

```powershell
latino ejemplos/ia_mlp.lat --runtime runtime
latino ejemplos/ia_transformer.lat --runtime runtime
latino ejemplos/ia_entrenar_transformer.lat --runtime runtime
latino ejemplos/ia_llama.lat --runtime runtime
latino ejemplos/http.lat --runtime runtime
latino tools/bench_ia11.lat -o bench_ia11.exe --runtime runtime
```
