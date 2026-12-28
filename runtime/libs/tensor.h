/* tensor.h — librería nativa de tensores numéricos (input/PLAN_IA.md, IA3).
 *
 * Uso en Latino: tensor.crear([2, 3], "f32"), tensor.matmul(a, b), ...
 * El compilador mapea  tensor.foo(args)  ->  lat_tensor_foo(args)  en C.
 *
 * Tipos de dato: "f32", "f64", "i32", "i64". Aritmética y matmul v1 soportan
 * f32/f64; i32/i64 se usan para tokens, máscaras e índices. Los buffers de
 * datos son contiguos y están alineados a 64 bytes. Las vistas (rebanar,
 * remodelar, transponer, aplanar) comparten el buffer del dueño y lo
 * mantienen vivo a través del GC (cadena `base`).
 *
 * Contrato de errores (decisiones 5 y 6 de PLAN_IA.md): todas las funciones
 * validan tipo, forma, rango, tamaño y memoria en la frontera y lanzan una
 * excepción capturable con lat_lanzar_error(...). Cualquier recurso nativo
 * temporal se libera antes de lanzar. Los kernels nunca lanzan desde hilos
 * trabajadores ni tocan LatValor/GC.
 */

#ifndef LATINO_TENSOR_H
#define LATINO_TENSOR_H

#include "latino.h"
#include <stddef.h>

/* --- Creación ------------------------------------------------------------- */

/* Crea un tensor contiguo con la forma (lista de enteros no negativos) y el
 * tipo ("f32", "f64", "i32" o "i64"), inicializado a cero. */
LatValor lat_tensor_crear(LatValor forma, LatValor tipo);
LatValor lat_tensor_ceros(LatValor forma, LatValor tipo);
LatValor lat_tensor_unos(LatValor forma, LatValor tipo);
/* Rellena todos los elementos con `valor` (validado contra el tipo). */
LatValor lat_tensor_llena(LatValor forma, LatValor tipo, LatValor valor);
/* Tensor con valores pseudoaleatorios del RNG de `ia` (semilla con
 * ia.semilla): uniformes en [0,1) para f32/f64. */
LatValor lat_tensor_aleatorio(LatValor forma, LatValor tipo);
/* Crea un tensor a partir de listas anidadas de números; la forma se infiere
 * del anidamiento (debe ser rectangular). */
LatValor lat_tensor_desde_lista(LatValor lista, LatValor tipo);

/* --- Forma y datos -------------------------------------------------------- */

LatValor lat_tensor_forma(LatValor t);       /* lista de números */
LatValor lat_tensor_grado(LatValor t);       /* número de dimensiones */
LatValor lat_tensor_tipo(LatValor t);        /* "f32" | "f64" | "i32" | "i64" */
LatValor lat_tensor_tamanio(LatValor t);     /* número total de elementos */
LatValor lat_tensor_es_contiguo(LatValor t); /* lógico */
LatValor lat_tensor_a_lista(LatValor t);     /* listas anidadas (depuración) */
LatValor lat_tensor_copiar(LatValor t);      /* copia contigua independiente */

/* Proyección FFI (IA4): LAT_PUNTERO a la dirección del primer elemento
 * (base + desplazamiento en elementos * tamaño del dtype). Solo es válido
 * dentro de un bloque `inseguro` y mientras el tensor (o su dueño, si es una
 * vista) siga vivo; no debe conservarse tras liberar el buffer. */
LatValor lat_tensor_direccion(LatValor t);

/* Vistas (no copian datos; mantienen vivo al dueño mediante el GC). */
LatValor lat_tensor_rebanar(LatValor t, LatValor eje, LatValor inicio, LatValor fin);
LatValor lat_tensor_remodelar(LatValor t, LatValor forma);
LatValor lat_tensor_transponer(LatValor t);
LatValor lat_tensor_aplanar(LatValor t);

/* Acceso por coordenadas: `indices` es una lista con un índice por eje. */
LatValor lat_tensor_leer(LatValor t, LatValor indices);
LatValor lat_tensor_escribir(LatValor t, LatValor indices, LatValor valor);

/* --- Operaciones (f32/f64) ------------------------------------------------ */

/* Elemento a elemento con broadcasting v1: escalar, misma forma o vector de
 * la última dimensión (sesgo/fila). Tipos iguales; si no, error claro. */
LatValor lat_tensor_sumar(LatValor a, LatValor b);
LatValor lat_tensor_restar(LatValor a, LatValor b);
LatValor lat_tensor_multiplicar(LatValor a, LatValor b);
LatValor lat_tensor_multiplicar_escalar(LatValor a, LatValor escalar);
LatValor lat_tensor_negativo(LatValor a);
LatValor lat_tensor_relu(LatValor a);
LatValor lat_tensor_sigmoide(LatValor a);
LatValor lat_tensor_tanh(LatValor a);
LatValor lat_tensor_softmax(LatValor a);

/* Producto matricial 2-D (f32/f64) con kernel CPU bloqueado. */
LatValor lat_tensor_matmul(LatValor a, LatValor b);

/* --- Retropropagación (f32/f64) ----------------------------------------- */

LatValor lat_tensor_matmul_retro_a(LatValor a, LatValor b, LatValor grad_c);
LatValor lat_tensor_matmul_retro_b(LatValor a, LatValor b, LatValor grad_c);
LatValor lat_tensor_relu_retro(LatValor entrada, LatValor gradiente);
LatValor lat_tensor_softmax_retro(LatValor probabilidades, LatValor gradiente);
LatValor lat_tensor_entropia_cruzada_retro(LatValor probabilidades,
                                           LatValor objetivos);
LatValor lat_tensor_entropia_cruzada_prob_retro(LatValor probabilidades,
                                                LatValor objetivos);
LatValor lat_tensor_normalizacion_capa(LatValor entrada, LatValor eps);
LatValor lat_tensor_normalizacion_capa_retro(LatValor entrada,
                                             LatValor gradiente,
                                             LatValor eps);
LatValor lat_tensor_suma_total_retro(LatValor entrada);

/* Pérdida escalar de entropia cruzada para logits convertidos a softmax. */
LatValor lat_tensor_entropia_cruzada(LatValor probabilidades,
                                     LatValor objetivos);

/* Reducciones: devuelven un número (double). */
LatValor lat_tensor_suma_total(LatValor a);
LatValor lat_tensor_media(LatValor a);
LatValor lat_tensor_maximo(LatValor a);
LatValor lat_tensor_minimo(LatValor a);

/* --- Inferencia de transformers (IA8) ------------------------------------ */

/* Embedding por filas: `pesos` es [V, D] f32/f64 e `indices` es un tensor 1-D
 * i32/i64 o una lista de enteros en [0, V); devuelve [L, D] del tipo de pesos. */
LatValor lat_tensor_embedding(LatValor pesos, LatValor indices);

/* Atencion causal multi-cabeza con cache KV preasignada.
 * q, k y v son [L, D] f32/f64 (D divisible entre `cabezas`); cache_k y cache_v
 * son [Lmax, D] del mismo tipo. Escribe las filas [pos_inicio, pos_inicio+L)
 * de ambas caches y atiende causalmente (claves 0..pos_inicio+i) para cada
 * posicion i de la consulta. Devuelve [L, D]. La cache no puede compartir
 * almacenamiento con q/k/v. */
LatValor lat_tensor_atencion_causal_cache(LatValor q, LatValor k, LatValor v,
                                          LatValor cache_k, LatValor cache_v,
                                          LatValor pos_inicio, LatValor cabezas);

/* RMSNorm sobre el ultimo eje: y = x / sqrt(media(x^2) + eps) * peso.
 * `x` es f32/f64 de grado >= 1, `peso` es 1-D [D] del mismo tipo. */
LatValor lat_tensor_rmsnorm(LatValor x, LatValor peso, LatValor eps);

/* Indice (base 0) del primer maximo de un tensor no vacio f32/f64. */
LatValor lat_tensor_argmax(LatValor a);

/* --- Llama / GGUF (IA10) -------------------------------------------------- */

/* RoPE (rotary position embedding) estilo Llama sobre `x` [L, D] f32/f64.
 * `pos_inicio` es la posicion del primer token, `cabezas` divide D,
 * `n_rot` (par, 2 <= n_rot <= D/cabezas) es la dimension rotativa por cabeza
 * y `base` (> 0) la base de frecuencias (10000 en Llama). Rota pares
 * adyacentes (estilo GGUF/llama.cpp): para cada par (2j, 2j+1) con
 * theta = pos * base^(-2j/n_rot):
 *   y0 = x0*cos(theta) - x1*sin(theta)
 *   y1 = x0*sin(theta) + x1*cos(theta)
 * El resto de dimensiones de cada cabeza se copian sin cambios. */
LatValor lat_tensor_rope(LatValor x, LatValor pos_inicio, LatValor cabezas,
                         LatValor n_rot, LatValor base);

/* Atencion causal multi-cabeza con GQA (Grouped-Query Attention) y cache KV.
 * q es [L, Dq]; k y v son [L, Dkv]; cache_k y cache_v son [Lmax, Dkv] del
 * mismo tipo f32/f64. `cabezas` divide Dq, `cabezas_kv` divide Dkv,
 * Dq/cabezas == Dkv/cabezas_kv y `cabezas` es multiplo de `cabezas_kv`.
 * Cada grupo de cabezas de consulta comparte la misma cabeza KV:
 * kv = h / (cabezas / cabezas_kv). Escribe las filas [pos_inicio,
 * pos_inicio+L) de ambas caches y devuelve [L, Dq] del tipo de q. */
LatValor lat_tensor_atencion_causal_gqa_cache(
    LatValor q, LatValor k, LatValor v, LatValor cache_k, LatValor cache_v,
    LatValor pos_inicio, LatValor cabezas, LatValor cabezas_kv);

/* --- Retropropagación de un transformer (IA9) ----------------------------- */

/* Elemento a elemento/binario con broadcasting v1 (mismas reglas que sumar,
 * restar y multiplicar): cada funcion devuelve el gradiente respecto de A o B
 * a partir de `grad` (forma de la salida). */
LatValor lat_tensor_sumar_retro_a(LatValor a, LatValor b, LatValor grad);
LatValor lat_tensor_sumar_retro_b(LatValor a, LatValor b, LatValor grad);
LatValor lat_tensor_multiplicar_retro_a(LatValor a, LatValor b, LatValor grad);
LatValor lat_tensor_multiplicar_retro_b(LatValor a, LatValor b, LatValor grad);

/* Suma todas las dimensiones iniciales (filas) de un tensor de grado >= 1 y
 * devuelve un tensor 1-D [D] con la suma por ultima dimension. */
LatValor lat_tensor_sumar_filas(LatValor t);

/* Gradiente de `tensor.embedding` respecto de `pesos` [V, D]: suma dispersa
 * (scatter-add) de las filas de `grad` [L, D] indicadas por `indices`; devuelve
 * un tensor [V, D] del tipo de `pesos`. */
LatValor lat_tensor_embedding_retro(LatValor pesos, LatValor indices, LatValor grad);

/* Gradiente de rebanar filas `[inicio, inicio + L)` de un tensor 2-D de
 * referencia `t` (solo se usan su forma [N, D] y su tipo): devuelve un tensor
 * [N, D] en ceros con las filas [inicio, inicio + L) copiadas de `grad` [L, D]. */
LatValor lat_tensor_rebanar_retro(LatValor t, LatValor inicio, LatValor grad);

/* Gradiente de `tensor.rmsnorm`: devuelve la lista [dx, dpeso] con las formas
 * de `x` y `peso`; `eps` es un numero finito > 0. */
LatValor lat_tensor_rmsnorm_retro(LatValor x, LatValor peso, LatValor grad,
                                  LatValor eps);

/* Gradiente de la atencion causal multi-cabeza de secuencia completa (sin
 * cache KV): q, k, v y grad son [L, D] del mismo tipo f32/f64 y `cabezas`
 * divide D. Devuelve la lista [dq, dk, dv] con la forma y tipo de q. */
LatValor lat_tensor_atencion_causal_retro(LatValor q, LatValor k, LatValor v,
                                          LatValor grad, LatValor cabezas);

/* Muestreo de un token a partir de logits 1-D f32/f64.
 *   temperatura: numero finito >= 0 (0 = avaricioso tras penalizar)
 *   top_k: entero >= 0 (0 desactiva)
 *   top_p: numero finito en (0, 1] (1 desactiva)
 *   penalizacion: numero finito > 0 (1 = sin penalizacion; estilo Keskar:
 *                 logit > 0 ? logit / penalizacion : logit * penalizacion,
 *                 aplicado una sola vez por token unico del historial)
 *   historial: lista o tensor 1-D i32/i64 de ids en [0, V) (o nulo)
 * Consume un numero uniforme de `ia` cuando temperatura > 0. */
LatValor lat_tensor_muestrear(LatValor logits, LatValor temperatura,
                              LatValor top_k, LatValor top_p,
                              LatValor penalizacion, LatValor historial);

#endif /* LATINO_TENSOR_H */
