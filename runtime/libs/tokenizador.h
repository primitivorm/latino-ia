/* tokenizador.h — librería nativa de tokenización BPE byte-level
 * (input/PLAN_IA.md, IA7).
 *
 * Uso en Latino:
 *   tok = tokenizador.entrenar(corpus, 300)
 *   ids = tokenizador.codificar(tok, "hola mundo")   // tensor i32
 *   texto = tokenizador.decodificar(tok, ids)
 *   tokenizador.guardar(tok, "tok.ltok")
 *   tok2 = tokenizador.cargar("tok.ltok")
 *
 * El compilador mapea  tokenizador.foo(args) -> lat_tokenizador_foo(args) en C.
 *
 * El tokenizador es un valor opaco `LAT_BYTES` que contiene el estado
 * serializado en formato binario little-endian propio ("LTOK", versión 1):
 * vocabulario (ids 0..255 = bytes crudos, 256+ = merges/aprendidos y tokens
 * especiales), merges ordenados y tokens especiales. Cada operación valida y
 * parsea el estado, de modo que las funciones son puras respecto al valor
 * recibido: `entrenar`/`agregar_especial` devuelven un tokenizador nuevo.
 *
 * Pre-tokenización UTF-8: el texto se agrupa por clases (espacios ASCII,
 * palabra —letras/dígitos/`_`/cualquier carácter no ASCII válido—, y otros)
 * respetando límites de puntos de código; nunca se parte una secuencia UTF-8
 * válida. Al ser byte-level, cualquier byte (incluido NUL interior o UTF-8
 * arbitrario) se codifica y decodifica exactamente sin pérdida.
 *
 * Contrato de errores (decisiones 5 y 6 de PLAN_IA.md): validación en la
 * frontera y errores recuperables con lat_lanzar_error(...), liberando antes
 * cualquier recurso nativo temporal. Nunca abort()/exit().
 */

#ifndef LATINO_TOKENIZADOR_H
#define LATINO_TOKENIZADOR_H

#include "latino.h"

/* Crea un tokenizador base sin merges ni tokens especiales: vocabulario de
 * 256 tokens (id i = byte i). */
LatValor lat_tokenizador_nuevo(void);

/* Entrena un BPE byte-level a partir de `corpus` (cadena o bytes; exactamente
 * los bytes del corpus) con tamaño objetivo `tam_vocabulario` >= 256. Aprende
 * merges mientras haya pares adyacentes hasta alcanzar el objetivo o agotar
 * los pares. Devuelve un tokenizador nuevo. */
LatValor lat_tokenizador_entrenar(LatValor corpus, LatValor tam_vocabulario);

/* Devuelve un tokenizador nuevo igual a `tok` con un token especial adicional
 * cuyo texto es `texto` (cadena o bytes no vacío). Los tokens especiales se
 * reconocen literalmente (coincidencia más larga) al codificar y nunca se
 * fusionan con vecinos. Lanza error si el texto está vacío o ya existe. */
LatValor lat_tokenizador_agregar_especial(LatValor tok, LatValor texto);

/* Número total de tokens del vocabulario (incluye base, merges y especiales). */
LatValor lat_tokenizador_vocabulario(LatValor tok);

/* Lista de cadenas con los textos de los tokens especiales, en orden de id. */
LatValor lat_tokenizador_tokens_especiales(LatValor tok);

/* Codifica `texto` (cadena o bytes) y devuelve un tensor `i32` de forma [n].
 * Reconoce tokens especiales antes de aplicar BPE; el resto se pre-tokeniza
 * respetando límites UTF-8 y se codifica con los merges aprendidos. */
LatValor lat_tokenizador_codificar(LatValor tok, LatValor texto);

/* Igual que codificar pero exige `bytes` (LAT_BYTES); admite NUL interior. */
LatValor lat_tokenizador_codificar_bytes(LatValor tok, LatValor bytes);

/* Decodifica `ids` (tensor i32/i64 o lista de enteros en rango) y devuelve el
 * texto como cadena. Lanza error si el resultado contiene bytes NUL internos
 * (usar decodificar_bytes en ese caso). */
LatValor lat_tokenizador_decodificar(LatValor tok, LatValor ids);

/* Decodifica `ids` y devuelve exactamente los bytes resultantes como
 * LAT_BYTES (sin restricción de NUL ni UTF-8). */
LatValor lat_tokenizador_decodificar_bytes(LatValor tok, LatValor ids);

/* Guarda el estado del tokenizador en `ruta` (formato binario versionado).
 * `ruta` debe ser una cadena. */
LatValor lat_tokenizador_guardar(LatValor tok, LatValor ruta);

/* Carga y valida un tokenizador guardado en `ruta`; lanza error capturable
 * ante archivo ausente, formato/versión inválidos, truncado o corrupto. */
LatValor lat_tokenizador_cargar(LatValor ruta);

#endif /* LATINO_TOKENIZADOR_H */
