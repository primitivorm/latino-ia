/* serializacion.h — librería nativa de serialización de pesos y checkpoints
 * (input/PLAN_IA.md, IA5).
 *
 * Uso en Latino:
 *   serializacion.cargar_safetensors(ruta)
 *   serializacion.metadatos(ruta)
 *   serializacion.guardar_safetensors(ruta, tensores, metadatos)
 *   serializacion.guardar_checkpoint(ruta, tensores, estado)
 *   serializacion.cargar_checkpoint(ruta)
 *
 * El compilador mapea  serializacion.foo(args)  ->  lat_serializacion_foo(args)
 * en C.
 *
 * Formatos soportados:
 *   - Safetensors (layout little-endian, cabecera JSON acotada, __metadata__
 *     clave->cadena, dtypes F32/F64/I32/I64 y F16->F32 en carga, buffers
 *     alineados a 64 bytes).
 *   - Checkpoints propios ("LATCKPT\0", versión 1, little-endian, cabecera JSON
 *     con versión y estado arbitrario JSON-serializable, más tensores).
 *
 * Contrato de errores (decisiones 5 y 6 de PLAN_IA.md): todas las funciones
 * validan tipo, formato, límites de cabecera, offsets y desbordes antes de
 * devolver resultado y lanzan una excepción capturable con lat_lanzar_error(...)
 * sin desbordar ni devolver datos parciales. Cualquier recurso nativo temporal
 * se libera antes de lanzar.
 */

#ifndef LATINO_SERIALIZACION_H
#define LATINO_SERIALIZACION_H

#include "latino.h"

/* --- Safetensors ---------------------------------------------------------- */

/* Carga un archivo .safetensors y devuelve un diccionario nombre -> tensor.
 * Soporta F32, F64, I32, I64 y F16 (convertido a F32 en carga). Los buffers
 * cargados quedan alineados a 64 bytes. Lanza excepción ante error de E/S,
 * formato corrupto/truncado o desborde. */
LatValor lat_serializacion_cargar_safetensors(LatValor ruta);

/* Lee y valida la cabecera del archivo (sin cargar los tensores) y devuelve el
 * diccionario de metadatos ("__metadata__" en safetensors, "estado" si es un
 * checkpoint LATCKPT, o los metadatos GGUF si el archivo empieza por "GGUF").
 * Devuelve {} si no hay metadatos. */
LatValor lat_serializacion_metadatos(LatValor ruta);

/* Guarda un diccionario nombre -> tensor en formato .safetensors. `metadatos`
 * puede ser un diccionario (valores cadena, número o lógico convertidos a
 * cadena) o nulo. Acepta vistas no contiguas (escribe en orden lógico). */
LatValor lat_serializacion_guardar_safetensors(LatValor ruta, LatValor tensores,
                                               LatValor metadatos);

/* --- Checkpoints ---------------------------------------------------------- */

/* Guarda un checkpoint binario little-endian ("LATCKPT\0", versión 1) con un
 * diccionario de tensores y un diccionario `estado` (o nulo) serializado en
 * JSON (paso, hiperparámetros, semilla, etc.). */
LatValor lat_serializacion_guardar_checkpoint(LatValor ruta, LatValor tensores,
                                              LatValor estado);

/* Carga un checkpoint y devuelve un diccionario con:
 *   - "version": número (1)
 *   - "tensores": diccionario nombre -> tensor
 *   - "estado": diccionario con los metadatos JSON guardados
 */
LatValor lat_serializacion_cargar_checkpoint(LatValor ruta);

/* --- GGUF v3 (IA10) ------------------------------------------------------- */

/* Carga un archivo GGUF v3 (little-endian) y devuelve un diccionario con:
 *   - "version": numero (3)
 *   - "alineacion": numero (general.alignment, 32 por defecto)
 *   - "metadatos": diccionario clave -> valor (cadenas, numeros, logicos y
 *     listas; los enteros y flotantes se convierten a numero)
 *   - "tensores": diccionario nombre -> tensor f32 (F16 se convierte a
 *     f32; Q8_0 y Q4_0 se decuantizan a f32)
 *   - "cuantizacion": diccionario nombre -> cadena ("F32", "F16",
 *     "Q4_0" o "Q8_0")
 * Las dimensiones GGUF `ne` se devuelven invertidas a la forma convencional
 * row-major (p.ej. ne=[in, out] -> forma [out, in]), que coincide con el
 * orden de los datos en el archivo. Soporta tensores de hasta 4 dimensiones.
 * Lanza excepcion capturable ante archivo ausente, firma/version invalida,
 * truncado, metadatos/tensores corruptos, tipo ggml no soportado o
 * desalineacion. */
LatValor lat_serializacion_cargar_gguf(LatValor ruta);

#endif /* LATINO_SERIALIZACION_H */
