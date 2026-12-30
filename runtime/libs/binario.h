/* binario.h — librería nativa de bytes, archivos binarios y mmap
 * (input/PLAN_IA.md, IA2).
 *
 * Uso en Latino: binario.leer(ruta), binario.crear(n), ...
 * El compilador mapea  binario.foo(args)  ->  lat_binario_foo(args)  en C.
 *
 * Contrato de errores (decisiones 5 y 6 de PLAN_IA.md): todas las funciones
 * validan tipo, rango, límites y memoria en la frontera y lanzan una
 * excepción capturable con lat_lanzar_error(...) (capturable con
 * intentar/atrapar). Nunca devuelven nulo en silencio ante un error de E/S ni
 * usan abort()/exit(). Cualquier recurso nativo temporal se libera antes de
 * lanzar. El buffer crudo de un LatBytes no se registra en el GC: solo el
 * struct LatBytes lo está.
 */

#ifndef LATINO_BINARIO_H
#define LATINO_BINARIO_H

#include "latino.h"
#include <stddef.h>

/* --- Archivos binarios ---------------------------------------------------- */

/* Lee el archivo completo en un LatBytes propio (memoria alineada a 64 bytes).
 * Lanza una excepción capturable si la ruta no es cadena o el archivo no se
 * puede abrir/leer. */
LatValor lat_binario_leer(LatValor ruta);

/* Sobrescribe (o crea) el archivo con exactamente los bytes de `b`. Lanza una
 * excepción capturable ante cualquier error de E/S. Devuelve nulo. */
LatValor lat_binario_escribir(LatValor ruta, LatValor b);

/* Mapea el archivo en modo solo lectura (CreateFileMapping/MapViewOfFile en
 * Windows, mmap en Unix). Si no se puede mapear (archivo vacío, sistema sin
 * mmap, etc.) cae a una lectura copiada con lat_binario_leer. Lanza una
 * excepción capturable si el archivo no existe o no se puede leer. */
LatValor lat_binario_mapear(LatValor ruta);

/* --- Construcción, inspección y vistas ----------------------------------- */

/* Crea un LatBytes de `n` bytes inicializados a cero. */
LatValor lat_binario_crear(LatValor n);

/* Copia los bytes de una cadena Latino (sin el NUL terminador) a un LatBytes
 * propio. */
LatValor lat_binario_desde_cadena(LatValor s);

/* Longitud en bytes como número. */
LatValor lat_binario_tamanio(LatValor b);

/* Copia independiente del buffer (dueño propio con memoria alineada). */
LatValor lat_binario_copiar(LatValor b);

/* Vista sobre `b` que cubre `largo` bytes desde `inicio`. La vista no copia
 * datos ni libera el buffer ajeno: mantiene vivo al dueño mediante el GC
 * (marcar_valor recorre el origen). Valida inicio/largo sin desbordar. */
LatValor lat_binario_rebanar(LatValor b, LatValor inicio, LatValor largo);

/* --- Lectura little-endian ----------------------------------------------- */

LatValor lat_binario_leer_u8(LatValor b, LatValor offset);
LatValor lat_binario_leer_u16(LatValor b, LatValor offset);
LatValor lat_binario_leer_u32(LatValor b, LatValor offset);
LatValor lat_binario_leer_u64(LatValor b, LatValor offset);
LatValor lat_binario_leer_i32(LatValor b, LatValor offset);
LatValor lat_binario_leer_i64(LatValor b, LatValor offset);
LatValor lat_binario_leer_f32(LatValor b, LatValor offset);
LatValor lat_binario_leer_f64(LatValor b, LatValor offset);

/* --- Escritura little-endian --------------------------------------------- */

LatValor lat_binario_escribir_u8(LatValor b, LatValor offset, LatValor valor);
LatValor lat_binario_escribir_u16(LatValor b, LatValor offset, LatValor valor);
LatValor lat_binario_escribir_u32(LatValor b, LatValor offset, LatValor valor);
LatValor lat_binario_escribir_u64(LatValor b, LatValor offset, LatValor valor);
LatValor lat_binario_escribir_i32(LatValor b, LatValor offset, LatValor valor);
LatValor lat_binario_escribir_i64(LatValor b, LatValor offset, LatValor valor);
LatValor lat_binario_escribir_f32(LatValor b, LatValor offset, LatValor valor);
LatValor lat_binario_escribir_f64(LatValor b, LatValor offset, LatValor valor);

/* --- Texto UTF-8 ---------------------------------------------------------- */

/* Extrae el rango [inicio, inicio+largo) como cadena Latino. No asume NUL
 * terminador en el buffer fuente (la longitud la fija `largo`). Valida que el
 * rango sea UTF-8 bien formado y rechaza bytes NUL internos con una excepción
 * capturable (las cadenas del runtime son C-string terminadas en NUL, así que
 * un NUL intermedio truncaría el texto en silencio). */
LatValor lat_binario_a_cadena(LatValor b, LatValor inicio, LatValor largo);

/* --- FFI (IA4) ------------------------------------------------------------ */

/* Devuelve LAT_PUNTERO con la dirección del primer byte del buffer de `b`.
 * Solo debe usarse dentro de `inseguro` y mientras el objeto siga vivo; ver
 * decision 7 de PLAN_IA.md. */
LatValor lat_binario_direccion(LatValor b);

#endif /* LATINO_BINARIO_H */
