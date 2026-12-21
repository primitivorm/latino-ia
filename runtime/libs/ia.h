/* ia.h — librería nativa de infraestructura de IA (input/PLAN_IA.md).
 *
 * Uso en Latino: ia.semilla(n), ia.aleatorio(), ia.aleatorio_normal(m, d),
 * ia.permutacion(n), ia.configurar_hilos(n), ...
 * El compilador mapea  ia.foo(args)  ->  lat_ia_foo(args)  en C.
 *
 * IA1 dejó la porción mínima (validación de la semilla); IA3 completa el RNG
 * determinista (xoshiro256** con estado local por hilo), las permutaciones y
 * la configuración de hilos para kernels nativos.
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
#include <stdint.h>

/* Fija la semilla del RNG propio (entero no negativo validado en la
 * frontera). Lanza una excepción capturable si el argumento no es válido. */
LatValor lat_ia_semilla(LatValor n);

/* Número pseudoaleatorio uniforme en [0, 1) del RNG determinista. */
LatValor lat_ia_aleatorio(void);

/* Número pseudoaleatorio con distribución normal (Box-Muller) de media
 * `media` y desviación típica `desv` (ambos números finitos; desv >= 0). */
LatValor lat_ia_aleatorio_normal(LatValor media, LatValor desv);

/* Permutación aleatoria determinista de [0, n) como lista de números. */
LatValor lat_ia_permutacion(LatValor n);

/* Configura el número de hilos que usarán los kernels nativos (solo afecta a
 * kernels sobre buffers crudos; nunca al GC ni al runtime). 0 restablece el
 * valor por defecto. Valida entero no negativo. */
LatValor lat_ia_configurar_hilos(LatValor n);

/* Uso interno por `tensor` (y kernels nativos): siguiente valor uniforme en
 * [0, 1) / entero de 64 bits del RNG con estado local del hilo. No se llama
 * desde código generado, pero forma parte del contrato de determinismo. */
double lat_ia_rng_uniforme(void);
uint64_t lat_ia_rng_u64(void);

/* Número de hilos configurado (0 = valor por defecto de la plataforma). */
size_t lat_ia_hilos_configurados(void);

#endif /* LATINO_IA_H */
