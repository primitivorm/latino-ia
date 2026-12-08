# Plan de excepciones en Latino (estilo TypeScript)

## Objetivo

Añadir al lenguaje Latino un mecanismo de excepciones **al estilo TypeScript**:
- Todas las excepciones son **unchecked** (no verificadas): el compilador **no exige** envolver llamadas en `intentar/atrapar`.
- Una función que lanza una excepción se documenta con la anotación `@lanzar` para que IDEs y linters adviertan, pero esto no afecta a la compilación.
- Error solo ocurre en **runtime** cuando se ejecuta `lanzar`.
- Se añade una clase `Error` en el runtime con campo `mensaje`.
- Se añaden sentencias `lanzar`, `intentar/atrapar` y bloque opcional `finalmente`.

## Alcance (v1)

- [x] E1: Lexer — palabras reservadas `lanzar`, `intentar`, `atrapar`, `finalmente`.
- [x] E2: AST — nodos `Lanzar`, `IntentarAtrapar`, `RamaAtrapar` (helper); visitantes por defecto no-op.
- [x] E3: Parser — `parseLanzar()`, `parseIntentarAtrapar()`, `atrapar (ident : tipo?) { cuerpo }`, `finalmente { cuerpo }`.
- [x] E4: Semántico — `@lanzar` ignorado (metadata en `FuncionDef`); `lanzar` chequea suave que el operando sea objeto/Error pero no rechaza; no se exige `intentar/atrapar` al llamar funciones con `lanzar`.
- [x] E5: Runtime — clase `Error` (`LAT_OBJETO`) con campo `mensaje`; constructor `Error(mensaje)`; `lat_lanzar()` (salto no local vía `setjmp`/`longjmp`); `lat_intentar_begin/end`; `lat_error` ya no usa `exit(1)` directamente dentro de un intento activo.
- [x] E6: Codegen C (`GeneradorC`) — `lanzar expr` → `lat_lanzar(...)`; `intentar/atrapar/finalmente` → bloque C con `setjmp` + dispatch por tipo.
- [x] E7: Codegen LLVM (`GeneradorLLVM`) — equivalente con `alloca`/`br`/`switch` o llamadas al runtime de excepciones.
- [x] E8: Pruebas — `tests/test_excepciones.cpp` (parser + semántico + codegen C) y `tests/test_excepciones_e2e.cpp` (programas `.lat` con `#salida:`).
- [x] E9: Ejemplo — `ejemplos/excepciones.lat`.

## Fuera de alcance (v1)

- Checked exceptions obligatorias (estilo Java).
- `@lanzar` con efecto en compilación (solo metadata/documentación).
- `tipoArgs`/`turbofish` en `lanzar`.
- Excepciones cruzando fronteras de módulos con nombres mangled especiales (heredan el comportamiento de `PLAN_MODULOS.md`).

## Notas de diseño

- `@lanzar` se parsea como anotación de función (similar a `@macro` existente) pero se ignora en semántico y codegen.
- El mecanismo de salto usa `setjmp`/`longjmp` en C; en LLVM se emite branching explícito sobre una celda de excepción en el marco de función.
- El backend LLVM importa desde `generated/runtime_abi.ll` tanto el símbolo nativo invocado por `setjmp` como el layout de `g_excepcion_buf`; así no fija nombres ni tamaños de `jmp_buf` por plataforma.
- Antes de `longjmp`, el runtime retira los marcos de raíces de las funciones que se desenrollan y restaura la profundidad de temporales guardada al entrar a `intentar`.
- `lanzar nulo` o `lanzar` de un valor no-objeto se trata como error de runtime (clase genérica).

## Corrección posterior (2026-12-08)

En este entorno (UCRT de MSVC 19.44 / VS 2022 17.14), Clang compila el
`setjmp` de `tools/abi_probe.c` como
`call i32 @_setjmp(ptr %buf, ptr %frame)` con
`%frame = call ptr @llvm.frameaddress.p0(i32 0)`, es decir, `_setjmp` recibe
**dos** argumentos (el CRT moderno lo declara así para el desenrollado
basado en SEH). `GeneradorLLVM` emitía la llamada con un solo argumento, de
modo que `verifyModule` rechazaba el módulo y `ejemplos/excepciones.lat` no
compilaba con `--backend llvm` (fallaban `e2e_excepciones_llvm` y
`e2e_excepciones_llvm_jit`).

La firma real ya estaba en `generated/runtime_abi.ll`; el generador era el
que la ignoraba. `RuntimeAbiLLVM` ahora expone
`emitirSetjmp(builder, destino, buffer)`, que:

- reproduce los argumentos que acompañan al buffer **desde el sitio de
  llamada del probe**, sin fijar una aridad por plataforma;
- materializa las constantes tal cual (glibc usa
  `__sigsetjmp(jmp_buf, savemask)`, con `savemask` constante);
- para `llvm.frameaddress` emite la dirección del marco **del llamador** en
  el punto de inserción actual (no la del probe, cuyo marco ya no existe
  cuando ocurre el `longjmp`);
- devuelve `nullptr` ante una forma desconocida, y el generador aborta con
  un mensaje en vez de emitir IR inválido.

Verificado con LLVM 18.1.6 real: `ejemplos/excepciones.lat` compila y
ejecuta con salida correcta en AOT y en `--jit`; las 161 pruebas de CTest
del build LLVM pasan en serie (incluidas `test_excepciones`,
`test_codegen_llvm`, `e2e_excepciones`, `e2e_excepciones_llvm` y
`e2e_excepciones_llvm_jit`), y las 91 del build C siguen verdes.
