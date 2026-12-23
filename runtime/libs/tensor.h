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

#endif /* LATINO_TENSOR_H */
