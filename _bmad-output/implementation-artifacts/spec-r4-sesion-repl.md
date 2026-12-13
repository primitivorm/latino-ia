---
title: 'Completar el orquestador de sesión R4'
type: 'feature'
created: '2026-12-12'
status: 'in-progress'
baseline_commit: '83259819c99bd771ffa4cb60f2079e93420bd81e'
review_loop_iteration: 0
context:
  - '{project-root}/input/PLAN_REPL.md'
  - '{project-root}/include/sesion_repl.h'
  - '{project-root}/src/sesion_repl.cpp'
---

<!-- Target: 900–1300 tokens. -->

<frozen-after-approval reason="human-owned intent — do not modify unless human renegotiates">

## Intent

**Problem:** `SesionRepl` ya mantiene un AST, un JIT y una barrera de recuperación, pero R4 no está cerrado: no existe una suite que cubra su contrato y el camino de error runtime falla en Windows al volver desde `longjmp`.

**Approach:** Consolidar el orquestador existente, corregir el salto de recuperación del JIT sin alterar el comportamiento normal, eliminar la instrumentación temporal y verificar persistencia, rollback, raíces GC, reinicio y persistencia de fuente con LLVM real.

## Boundaries & Constraints

**Always:** Mantener el pipeline de celdas descrito por R4; preservar declaraciones materializadas tras errores runtime; revertir AST, macros, inclusiones y estado de símbolos tras errores de sintaxis/semántica/codegen/JIT; conservar el marco de raíces de la sesión; mantener el comportamiento CLI sin REPL y la barrera runtime existente.

**Ask First:** Ninguna decisión adicional; usar la implementación y los criterios de `PLAN_REPL.md` como contrato.

**Never:** Implementar editor, historial, colores, comandos adicionales, soporte REPL sin LLVM, redefinición de símbolos o cambios de sintaxis; no agregar diagnósticos de depuración permanentes.

## I/O & Edge-Case Matrix

| Scenario | Input / State | Expected Output / Behavior | Error Handling |
|----------|--------------|---------------------------|----------------|
| Persistencia | `x = 1`, luego `x + 1` | La segunda celda imprime `2` | N/A |
| Declaraciones | función, clase, enum y macro en celdas separadas | Se pueden usar en celdas posteriores | N/A |
| Error runtime | `1 / 0`, luego `x + 2` | Primera celda devuelve `ErrorRuntime`; sesión sigue viva | No termina el proceso; conserva declaraciones ya materializadas |
| Rollback semántico | declaración inválida, luego versión corregida | La primera no queda en el AST/símbolos | Segunda celda se materializa normalmente |
| Raíces GC | global con cadena/lista, luego barrido forzado | El valor global sigue accesible | No libera referencias alcanzables desde JIT |
| Reinicio | sesión con estado, luego `reiniciar()` | Estado vacío y `ans` nuevo | JIT anterior no afecta la nueva sesión |
| Archivo | `guardar()` y `cargar()` | Fuente se conserva y se evalúa como una celda | Archivo inválido devuelve error controlado |

</frozen-after-approval>

## Code Map

- `include/sesion_repl.h` -- API y estado del orquestador.
- `src/sesion_repl.cpp` -- parsing, preparación, rollback, commit, barrera, raíces y comandos.
- `runtime/latino.c` -- barrera de recuperación y desenrollado de raíces; retirar trazas locales.
- `runtime/latino.h` -- contrato público de la barrera.
- `src/CMakeLists.txt` -- integración LLVM de los componentes R4.
- `tests/CMakeLists.txt` -- registro del target `test_repl`.
- `tests/test_repl.cpp` -- cobertura unitaria de aceptación R4.
- `input/PLAN_REPL.md` -- contrato, decisiones D2/D4/D5 y criterios de R4.

## Tasks & Acceptance

**Execution:**
- [ ] `src/sesion_repl.cpp` -- corregir el salto de recuperación de celdas JIT en Windows, evitar macros de Windows que afecten LLVM y retirar toda instrumentación de depuración.
- [ ] `runtime/latino.c` -- conservar el contrato D5 y retirar trazas locales sin cambiar el desenrollado ni la restauración de excepciones.
- [ ] `tests/test_repl.cpp` -- añadir pruebas de persistencia, funciones/clases/enums/macros, error runtime y continuidad, rollback semántico, raíces GC, reinicio, guardar/cargar y errores controlados.
- [ ] `tests/CMakeLists.txt` -- registrar `test_repl` solo con LLVM y enlazar el pipeline completo, runtime estático y dependencias necesarias.
- [ ] `input/PLAN_REPL.md` -- marcar R4 completa y documentar la verificación real después de pasar las pruebas.

**Acceptance Criteria:**
- Given una sesión LLVM activa, when se evalúan celdas consecutivas, then variables, funciones, clases, enums y macros persisten.
- Given una celda que divide por cero, when termina con `ErrorRuntime`, then la siguiente celda ejecuta correctamente.
- Given una celda con error semántico, when se corrige y reevalúa, then no queda declaración parcial ni registro de macro/inclusión contaminado.
- Given globales JIT alcanzables, when se fuerza `lat_recoger`, then sus valores siguen disponibles.
- Given una sesión con estado, when se reinicia, then vuelve al preludio vacío y puede crear nuevas declaraciones.
- Given una sesión con celdas evaluadas, when se guarda y carga, then el archivo contiene las fuentes y la carga devuelve el resultado esperado.
- Given el build LLVM en Windows, when una celda fatal usa la barrera, then el proceso retorna al host sin crash ni mensajes de depuración.

## Spec Change Log

## Design Notes

La barrera debe ejecutarse en el marco del host y no en un helper que retorne. El `setjmp` debe quedar junto a la llamada JIT, con solo punteros/enteros vivos. El `longjmp` debe restaurar raíces, temporales y estado de excepciones antes de devolver `ErrorRuntime`; el JIT sigue materializado.

## Verification

**Commands:**
- `cmake --build build-llvm --config Release --target latino test_repl --parallel 4` -- expected: compila sin warnings nuevos ni errores.
- `ctest --test-dir build-llvm -C Release --output-on-failure -R "^(test_repl|test_runtime_repl|test_sesion_jit)$"` -- expected: 3/3 suites pasan.
- `ctest --test-dir build-llvm -C Release --output-on-failure` -- expected: suite completa en serie pasa.
- `ctest --test-dir build -C Release --output-on-failure` -- expected: build sin LLVM conserva el resto de pruebas.

**Manual checks (if no CLI):**
- Ejecutar `latino --repl` con tubería y una celda `1 / 0` seguida de `2 + 2`; debe imprimir `4` y terminar con código 0.
