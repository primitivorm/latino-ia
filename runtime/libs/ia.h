/* ia.h — librería nativa de infraestructura de IA (input/PLAN_IA.md).
 *
 * Uso en Latino: ia.semilla(n), ...
 * El compilador mapea  ia.foo(args)  ->  lat_ia_foo(args)  en C.
 *
 * IA1 deja solo la porción mínima de la librería (validación de la semilla)
 * necesaria para probar errores recuperables lanzados por una librería nativa
 * nueva en C, LLVM y REPL. IA3 completa el RNG determinista, permutaciones y
 * configuración de hilos.
 *
 * Contrato de las librerías nativas de IA (decisiones 5 y 6 de PLAN_IA.md):
 * validar en la frontera, liberar cualquier recurso nativo temporal antes de
 * llamar a lat_lanzar_error (nunca abort/exit para errores recuperables) y no
 * tocar LatValor, el GC ni lat_lanzar desde hilos trabajadores nativos: esos
 * hilos solo operan sobre buffers crudos.
 */

#ifndef LATINO_IA_H
#define LATINO_IA_H

#include "latino.h"

/* Fija la semilla del RNG propio (entero no negativo validado en la
 * frontera). Lanza una excepción capturable si el argumento no es válido. */
LatValor lat_ia_semilla(LatValor n);

#endif /* LATINO_IA_H */
