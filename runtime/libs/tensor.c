/* tensor.c — implementación de la librería nativa de tensores numéricos
 * (input/PLAN_IA.md, IA3). */

#define _CRT_SECURE_NO_WARNINGS

#include "tensor.h"
#include "ia.h"

#ifdef LATINO_CON_BLAS
#include "cblas.h"
#endif

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

/* -------------------------------------------------------------------------
 * Utilidades internas
 * ---------------------------------------------------------------------- */

static LatValor envolver_tensor(LatTensor* t) {
    LatValor v;
    v.tipo = LAT_TENSOR;
    v.como.tensor = t;
    return v;
}

static LatTensor* tensor_de_valor(LatValor v, const char* ctx) {
    if (v.tipo != LAT_TENSOR || !v.como.tensor) {
        lat_lanzar_error("%s: se esperaba un tensor", ctx);
        return NULL;
    }
    return v.como.tensor;
}

static size_t tam_elemento_de_tipo(int tipo, const char* ctx) {
    switch (tipo) {
        case LAT_TENSOR_F32: return sizeof(float);
        case LAT_TENSOR_F64: return sizeof(double);
        case LAT_TENSOR_I32: return sizeof(int32_t);
        case LAT_TENSOR_I64: return sizeof(int64_t);
    }
    lat_lanzar_error("%s: tipo de tensor interno desconocido", ctx);
    return 0;
}

static const char* nombre_tipo_tensor(int tipo) {
    switch (tipo) {
        case LAT_TENSOR_F32: return "f32";
        case LAT_TENSOR_F64: return "f64";
        case LAT_TENSOR_I32: return "i32";
        case LAT_TENSOR_I64: return "i64";
    }
    return "?";
}

static int es_tipo_flotante(int tipo) {
    return tipo == LAT_TENSOR_F32 || tipo == LAT_TENSOR_F64;
}

static int tipo_desde_valor(LatValor v, const char* ctx) {
    if (v.tipo != LAT_CADENA || !v.como.cadena) {
        lat_lanzar_error("%s: el tipo debe ser una cadena (\"f32\", \"f64\", \"i32\" o \"i64\")", ctx);
        return LAT_TENSOR_F32;
    }
    const char* s = v.como.cadena;
    if (strcmp(s, "f32") == 0) return LAT_TENSOR_F32;
    if (strcmp(s, "f64") == 0) return LAT_TENSOR_F64;
    if (strcmp(s, "i32") == 0) return LAT_TENSOR_I32;
    if (strcmp(s, "i64") == 0) return LAT_TENSOR_I64;
    lat_lanzar_error("%s: tipo de tensor desconocido '%s' (esperado f32, f64, i32 o i64)",
                     ctx, s);
    return LAT_TENSOR_F32;
}

static int multiplicar_sin_lanzar(size_t a, size_t b, size_t* out) {
    if (a != 0 && b > ((size_t)-1) / a) return 0;
    *out = a * b;
    return 1;
}

/* Producto de las dimensiones de un tensor ya válido (sin lanzar). */
static size_t producto_tensor(const LatTensor* t) {
    size_t total = 1;
    for (size_t i = 0; i < t->grado; i++) {
        if (!multiplicar_sin_lanzar(total, t->forma[i], &total)) return 0;
    }
    return total;
}

/* Pasos row-major en elementos. Devuelve 0 si algún producto desborda. */
static int calcular_pasos(const size_t* forma, size_t grado, size_t* pasos) {
    if (grado == 0) return 1;
    pasos[grado - 1] = 1;
    for (size_t i = grado; i-- > 1;) {
        size_t f = forma[i];
        if (f != 0 && pasos[i] > ((size_t)-1) / f) return 0;
        pasos[i - 1] = pasos[i] * f;
    }
    return 1;
}

/* Valida una forma (lista de enteros no negativos) y reserva el arreglo.
 * `total_out` recibe el producto de dimensiones. Puede lanzar sin dejar
 * memoria reservada. */
static size_t parse_forma(LatValor forma_v, size_t** forma_out, size_t* total_out,
                          const char* ctx) {
    if (forma_v.tipo != LAT_LISTA || !forma_v.como.lista) {
        lat_lanzar_error("%s: la forma debe ser una lista de enteros no negativos", ctx);
        return 0;
    }
    LatLista* l = forma_v.como.lista;
    size_t grado = l->longitud;
    size_t total = 1;
    for (size_t i = 0; i < grado; i++) {
        (void)lat_numero_a_tamanio(l->datos[i], ctx);
        size_t dim = (size_t)l->datos[i].como.numero;
        if (!multiplicar_sin_lanzar(total, dim, &total)) {
            lat_lanzar_error("%s: la forma desborda el número de elementos", ctx);
            return 0;
        }
    }
    size_t* forma = NULL;
    if (grado > 0) {
        if (grado > ((size_t)-1) / sizeof(size_t)) {
            lat_lanzar_error("%s: la forma tiene demasiadas dimensiones", ctx);
            return 0;
        }
        forma = (size_t*)malloc(grado * sizeof(size_t));
        if (!forma) {
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return 0;
        }
        for (size_t i = 0; i < grado; i++)
            forma[i] = (size_t)l->datos[i].como.numero;
    }
    *forma_out = forma;
    if (total_out) *total_out = total;
    return grado;
}

/* Reserva un tensor propietario tomando posesión de `forma` (liberada ante
 * cualquier error antes de lanzar). */
static LatTensor* tensor_reservar_duena(size_t* forma, size_t grado, size_t total,
                                        int tipo, const char* ctx) {
    size_t esz = tam_elemento_de_tipo(tipo, ctx);
    size_t bytes = 0;
    if (!multiplicar_sin_lanzar(total, esz, &bytes)) {
        free(forma);
        lat_lanzar_error("%s: el tamaño del tensor desborda size_t", ctx);
        return NULL;
    }
    size_t* pasos = NULL;
    if (grado > 0) {
        pasos = (size_t*)malloc(grado * sizeof(size_t));
        if (!pasos) {
            free(forma);
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return NULL;
        }
        if (!calcular_pasos(forma, grado, pasos)) {
            free(forma);
            free(pasos);
            lat_lanzar_error("%s: la forma desborda el número de elementos", ctx);
            return NULL;
        }
    }
    void* buf = lat_memoria_alineada_reservar(bytes);
    if (!buf) {
        free(forma);
        free(pasos);
        lat_lanzar_error("%s: memoria insuficiente para %zu bytes", ctx, bytes);
        return NULL;
    }
    if (bytes > 0) memset(buf, 0, bytes);
    LatTensor* t = (LatTensor*)lat_bloque_nuevo(sizeof(LatTensor), LAT_BLOQUE_TENSOR);
    if (!t) {
        lat_memoria_alineada_liberar(buf);
        free(forma);
        free(pasos);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return NULL;
    }
    t->refs = 1;
    t->tipo = tipo;
    t->grado = grado;
    t->forma = forma;
    t->pasos = pasos;
    t->desplazamiento = 0;
    t->datos = buf;
    t->propietario = buf;
    t->base = NULL;
    t->bytes = bytes;
    return t;
}

/* Crea un tensor dueño a partir de forma/tipo validando el tipo antes de
 * reservar nada. */
static LatTensor* tensor_crear_de_args(LatValor forma_v, LatValor tipo_v,
                                       const char* ctx) {
    int tipo = tipo_desde_valor(tipo_v, ctx);
    size_t* forma = NULL;
    size_t total = 0;
    size_t grado = parse_forma(forma_v, &forma, &total, ctx);
    return tensor_reservar_duena(forma, grado, total, tipo, ctx);
}

/* Crea una vista tomando posesión de `forma` y `pasos`. */
static LatTensor* tensor_vista_crear_duena(const LatTensor* origen, size_t* forma,
                                           size_t* pasos, size_t grado,
                                           size_t desplazamiento, const char* ctx) {
    LatTensor* t = (LatTensor*)lat_bloque_nuevo(sizeof(LatTensor), LAT_BLOQUE_TENSOR);
    if (!t) {
        free(forma);
        free(pasos);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return NULL;
    }
    t->refs = 1;
    t->tipo = origen->tipo;
    t->grado = grado;
    t->forma = forma;
    t->pasos = pasos;
    t->desplazamiento = desplazamiento;
    t->datos = origen->datos;
    t->propietario = NULL;
    t->base = origen->base ? origen->base : (LatTensor*)origen;
    t->bytes = 0;
    return t;
}

static size_t* copiar_forma(const LatTensor* t, const char* ctx) {
    if (t->grado == 0) return NULL;
    size_t* f = (size_t*)malloc(t->grado * sizeof(size_t));
    if (!f) {
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return NULL;
    }
    memcpy(f, t->forma, t->grado * sizeof(size_t));
    return f;
}

static LatValor lista_nueva_vacia(size_t n) {
    if (n > ((size_t)-1) / sizeof(LatValor)) {
        lat_lanzar_error("tensor: la lista resultante es demasiado grande");
        return lat_nulo();
    }
    LatLista* l = (LatLista*)malloc(sizeof(LatLista));
    if (!l) {
        lat_lanzar_error("tensor: memoria insuficiente");
        return lat_nulo();
    }
    size_t cap = n ? n : 1;
    l->datos = (LatValor*)malloc(cap * sizeof(LatValor));
    if (!l->datos) {
        free(l);
        lat_lanzar_error("tensor: memoria insuficiente");
        return lat_nulo();
    }
    l->refs = 1;
    l->longitud = n;
    l->capacidad = cap;
    lat_registro_registrar(l, LAT_BLOQUE_LISTA);
    for (size_t i = 0; i < n; i++) l->datos[i] = lat_nulo();
    LatValor r;
    r.tipo = LAT_LISTA;
    r.como.lista = l;
    return r;
}

static void formatear_forma(const LatTensor* t, char* buf, size_t cap) {
    size_t pos = (size_t)snprintf(buf, cap, "[");
    for (size_t i = 0; i < t->grado && pos < cap; i++)
        pos += (size_t)snprintf(buf + pos, cap - pos, "%s%zu",
                                i ? ", " : "", t->forma[i]);
    if (pos < cap) snprintf(buf + pos, cap - pos, "]");
}

/* Valida un número para escribirlo en un tensor del tipo dado y lo devuelve
 * como double (la escritura cruda aplica el cast correspondiente). */
static double valor_a_escribir(LatValor v, int tipo, const char* ctx) {
    if (v.tipo != LAT_NUMERO) {
        lat_lanzar_error("%s: se esperaba un número", ctx);
        return 0.0;
    }
    double n = v.como.numero;
    if (!isfinite(n)) {
        lat_lanzar_error("%s: se esperaba un número finito", ctx);
        return 0.0;
    }
    switch (tipo) {
        case LAT_TENSOR_F32:
            if (fabs(n) > (double)FLT_MAX) {
                lat_lanzar_error("%s: el valor no cabe en f32", ctx);
                return 0.0;
            }
            break;
        case LAT_TENSOR_F64:
            break;
        case LAT_TENSOR_I32:
            if (trunc(n) != n) {
                lat_lanzar_error("%s: se esperaba un número entero para i32", ctx);
                return 0.0;
            }
            if (n < -2147483648.0 || n > 2147483647.0) {
                lat_lanzar_error("%s: el valor no cabe en i32", ctx);
                return 0.0;
            }
            break;
        case LAT_TENSOR_I64:
            if (trunc(n) != n) {
                lat_lanzar_error("%s: se esperaba un número entero para i64", ctx);
                return 0.0;
            }
            if (n < -9223372036854775808.0 || !(n < 9223372036854775808.0)) {
                lat_lanzar_error("%s: el valor no cabe en i64", ctx);
                return 0.0;
            }
            break;
    }
    return n;
}

static void tensor_escribir_en_offset(LatTensor* t, size_t off, double v) {
    switch (t->tipo) {
        case LAT_TENSOR_F32: ((float*)t->datos)[off] = (float)v; break;
        case LAT_TENSOR_F64: ((double*)t->datos)[off] = v; break;
        case LAT_TENSOR_I32: ((int32_t*)t->datos)[off] = (int32_t)v; break;
        case LAT_TENSOR_I64: ((int64_t*)t->datos)[off] = (int64_t)v; break;
    }
}

static double tensor_leer_de_offset(const LatTensor* t, size_t off) {
    switch (t->tipo) {
        case LAT_TENSOR_F32: return (double)((const float*)t->datos)[off];
        case LAT_TENSOR_F64: return ((const double*)t->datos)[off];
        case LAT_TENSOR_I32: return (double)((const int32_t*)t->datos)[off];
        case LAT_TENSOR_I64: return (double)((const int64_t*)t->datos)[off];
    }
    return 0.0;
}

/* Tensor lógicamente contiguo en orden row-major. */
static int tensor_es_contiguo_flag(const LatTensor* t) {
    if (t->grado == 0) return 1;
    for (size_t i = 0; i < t->grado; i++)
        if (t->forma[i] == 0) return 1;
    size_t esperado = 1;
    for (size_t i = t->grado; i-- > 0;) {
        if (t->forma[i] == 1) continue;
        if (t->pasos[i] != esperado) return 0;
        if (!multiplicar_sin_lanzar(esperado, t->forma[i], &esperado)) return 0;
    }
    return 1;
}

/* Desplazamiento (en elementos) del elemento `linear` en orden lógico. */
static size_t tensor_offset_logico(const LatTensor* t, size_t linear, int contiguo) {
    if (contiguo) return t->desplazamiento + linear;
    size_t off = t->desplazamiento;
    for (size_t i = t->grado; i-- > 0;) {
        size_t dim = t->forma[i];
        size_t coord = dim ? (linear % dim) : 0;
        linear = dim ? (linear / dim) : 0;
        off += coord * t->pasos[i];
    }
    return off;
}

static int misma_forma(const LatTensor* a, const LatTensor* b) {
    if (a->grado != b->grado) return 0;
    for (size_t i = 0; i < a->grado; i++)
        if (a->forma[i] != b->forma[i]) return 0;
    return 1;
}

/* -------------------------------------------------------------------------
 * Creación
 * ---------------------------------------------------------------------- */

LatValor lat_tensor_crear(LatValor forma, LatValor tipo) {
    LatTensor* t = tensor_crear_de_args(forma, tipo, "tensor.crear");
    if (!t) return lat_nulo();
    return envolver_tensor(t);
}

LatValor lat_tensor_ceros(LatValor forma, LatValor tipo) {
    LatTensor* t = tensor_crear_de_args(forma, tipo, "tensor.ceros");
    if (!t) return lat_nulo();
    return envolver_tensor(t);  /* el buffer ya se reserva a cero */
}

LatValor lat_tensor_unos(LatValor forma, LatValor tipo) {
    LatTensor* t = tensor_crear_de_args(forma, tipo, "tensor.unos");
    if (!t) return lat_nulo();
    size_t total = producto_tensor(t);
    for (size_t i = 0; i < total; i++) tensor_escribir_en_offset(t, i, 1.0);
    return envolver_tensor(t);
}

LatValor lat_tensor_llena(LatValor forma, LatValor tipo, LatValor valor) {
    const char* ctx = "tensor.llena";
    int tipo_dato = tipo_desde_valor(tipo, ctx);
    double v = valor_a_escribir(valor, tipo_dato, ctx);
    size_t* forma_arr = NULL;
    size_t total = 0;
    size_t grado = parse_forma(forma, &forma_arr, &total, ctx);
    LatTensor* t = tensor_reservar_duena(forma_arr, grado, total, tipo_dato, ctx);
    if (!t) return lat_nulo();
    for (size_t i = 0; i < total; i++) tensor_escribir_en_offset(t, i, v);
    return envolver_tensor(t);
}

LatValor lat_tensor_aleatorio(LatValor forma, LatValor tipo) {
    const char* ctx = "tensor.aleatorio";
    LatTensor* t = tensor_crear_de_args(forma, tipo, ctx);
    if (!t) return lat_nulo();
    size_t total = producto_tensor(t);
    for (size_t i = 0; i < total; i++) {
        if (t->tipo == LAT_TENSOR_F32)
            ((float*)t->datos)[i] = (float)lat_ia_rng_uniforme();
        else if (t->tipo == LAT_TENSOR_F64)
            ((double*)t->datos)[i] = lat_ia_rng_uniforme();
        else if (t->tipo == LAT_TENSOR_I32)
            ((int32_t*)t->datos)[i] = (int32_t)(lat_ia_rng_u64() & 0x7FFFFFFFULL);
        else
            ((int64_t*)t->datos)[i] = (int64_t)(lat_ia_rng_u64() & 0x7FFFFFFFFFFFFFFFULL);
    }
    return envolver_tensor(t);
}

/* --- desde_lista / a_lista ------------------------------------------------ */

#define TENSOR_MAX_GRADO_LISTA 64

static void inferir_forma_lista(LatLista* l, size_t* dims, size_t* grado,
                                const char* ctx) {
    if (*grado >= TENSOR_MAX_GRADO_LISTA) {
        lat_lanzar_error("%s: la lista anidada tiene demasiados niveles", ctx);
        return;
    }
    dims[*grado] = l->longitud;
    (*grado)++;
    if (l->longitud == 0) return;
    LatValor primero = l->datos[0];
    if (primero.tipo == LAT_LISTA) {
        if (!primero.como.lista) {
            lat_lanzar_error("%s: lista anidada nula", ctx);
            return;
        }
        inferir_forma_lista(primero.como.lista, dims, grado, ctx);
    }
}

static void validar_lista_rec(LatLista* l, const size_t* dims, size_t grado,
                              size_t nivel, int tipo, const char* ctx) {
    if (nivel + 1 < grado) {
        for (size_t i = 0; i < l->longitud; i++) {
            LatValor v = l->datos[i];
            if (v.tipo != LAT_LISTA || !v.como.lista) {
                lat_lanzar_error("%s: se esperaba una lista en el nivel %zu", ctx, nivel + 1);
                return;
            }
            if (v.como.lista->longitud != dims[nivel + 1]) {
                lat_lanzar_error("%s: listas anidadas irregulares (longitud %zu, se esperaba %zu)",
                                 ctx, v.como.lista->longitud, dims[nivel + 1]);
                return;
            }
            validar_lista_rec(v.como.lista, dims, grado, nivel + 1, tipo, ctx);
        }
    } else {
        for (size_t i = 0; i < l->longitud; i++)
            (void)valor_a_escribir(l->datos[i], tipo, ctx);
    }
}

static void llenar_lista_rec(LatTensor* t, LatLista* l, size_t nivel,
                             size_t offset, const char* ctx) {
    if (nivel + 1 == t->grado) {
        for (size_t i = 0; i < l->longitud; i++) {
            double v = valor_a_escribir(l->datos[i], t->tipo, ctx);
            tensor_escribir_en_offset(t, offset + i * t->pasos[nivel], v);
        }
    } else {
        for (size_t i = 0; i < l->longitud; i++) {
            LatLista* hija = l->datos[i].como.lista;
            llenar_lista_rec(t, hija, nivel + 1,
                             offset + i * t->pasos[nivel], ctx);
        }
    }
}

LatValor lat_tensor_desde_lista(LatValor lista_v, LatValor tipo_v) {
    const char* ctx = "tensor.desde_lista";
    if (lista_v.tipo != LAT_LISTA || !lista_v.como.lista) {
        lat_lanzar_error("%s: se esperaba una lista (posiblemente anidada) de números", ctx);
        return lat_nulo();
    }
    int tipo = tipo_desde_valor(tipo_v, ctx);
    size_t dims[TENSOR_MAX_GRADO_LISTA];
    size_t grado = 0;
    inferir_forma_lista(lista_v.como.lista, dims, &grado, ctx);
    if (grado == 0) return lat_nulo();  /* inalcanzable: lista_v es una lista */
    validar_lista_rec(lista_v.como.lista, dims, grado, 0, tipo, ctx);

    size_t total = 1;
    for (size_t i = 0; i < grado; i++) {
        if (!multiplicar_sin_lanzar(total, dims[i], &total)) {
            lat_lanzar_error("%s: la lista anidada desborda el número de elementos", ctx);
            return lat_nulo();
        }
    }
    size_t* forma = (size_t*)malloc(grado * sizeof(size_t));
    if (!forma) {
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    for (size_t i = 0; i < grado; i++) forma[i] = dims[i];
    LatTensor* t = tensor_reservar_duena(forma, grado, total, tipo, ctx);
    if (!t) return lat_nulo();
    llenar_lista_rec(t, lista_v.como.lista, 0, t->desplazamiento, ctx);
    return envolver_tensor(t);
}

static LatValor tensor_a_lista_rec(const LatTensor* t, size_t nivel, size_t offset) {
    if (nivel == t->grado) return lat_numero(tensor_leer_de_offset(t, offset));
    size_t n = t->forma[nivel];
    LatValor lista = lista_nueva_vacia(n);
    if (lista.tipo != LAT_LISTA) return lat_nulo();
    LatLista* l = lista.como.lista;
    for (size_t i = 0; i < n; i++)
        l->datos[i] = tensor_a_lista_rec(t, nivel + 1, offset + i * t->pasos[nivel]);
    return lista;
}

LatValor lat_tensor_a_lista(LatValor t_v) {
    const char* ctx = "tensor.a_lista";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    return tensor_a_lista_rec(t, 0, t->desplazamiento);
}

/* -------------------------------------------------------------------------
 * Forma, metadatos y copia
 * ---------------------------------------------------------------------- */

LatValor lat_tensor_forma(LatValor t_v) {
    const char* ctx = "tensor.forma";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    LatValor lista = lista_nueva_vacia(t->grado);
    if (lista.tipo != LAT_LISTA) return lat_nulo();
    for (size_t i = 0; i < t->grado; i++)
        lista.como.lista->datos[i] = lat_numero((double)t->forma[i]);
    return lista;
}

LatValor lat_tensor_grado(LatValor t_v) {
    LatTensor* t = tensor_de_valor(t_v, "tensor.grado");
    return lat_numero((double)t->grado);
}

LatValor lat_tensor_tipo(LatValor t_v) {
    LatTensor* t = tensor_de_valor(t_v, "tensor.tipo");
    return lat_cadena(nombre_tipo_tensor(t->tipo));
}

LatValor lat_tensor_tamanio(LatValor t_v) {
    LatTensor* t = tensor_de_valor(t_v, "tensor.tamanio");
    return lat_numero((double)producto_tensor(t));
}

LatValor lat_tensor_es_contiguo(LatValor t_v) {
    LatTensor* t = tensor_de_valor(t_v, "tensor.es_contiguo");
    return lat_logico(tensor_es_contiguo_flag(t));
}

LatValor lat_tensor_direccion(LatValor t_v) {
    const char* ctx = "tensor.direccion";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    size_t tam = tam_elemento_de_tipo(t->tipo, ctx);
    return lat_puntero((void*)((uint8_t*)t->datos + t->desplazamiento * tam));
}

LatValor lat_tensor_copiar(LatValor t_v) {
    const char* ctx = "tensor.copiar";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    size_t total = producto_tensor(t);
    size_t* forma = copiar_forma(t, ctx);
    LatTensor* out = tensor_reservar_duena(forma, t->grado, total, t->tipo, ctx);
    if (!out) return lat_nulo();
    size_t esz = tam_elemento_de_tipo(t->tipo, ctx);
    int contig = tensor_es_contiguo_flag(t);
    for (size_t i = 0; i < total; i++) {
        size_t off = tensor_offset_logico(t, i, contig);
        memcpy((char*)out->datos + i * esz,
               (const char*)t->datos + off * esz, esz);
    }
    return envolver_tensor(out);
}

/* -------------------------------------------------------------------------
 * Vistas
 * ---------------------------------------------------------------------- */

LatValor lat_tensor_rebanar(LatValor t_v, LatValor eje_v, LatValor inicio_v,
                            LatValor fin_v) {
    const char* ctx = "tensor.rebanar";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    size_t eje = lat_numero_a_tamanio(eje_v, ctx);
    if (eje >= t->grado) {
        lat_lanzar_error("%s: eje %zu fuera de rango para un tensor de grado %zu",
                         ctx, eje, t->grado);
        return lat_nulo();
    }
    size_t inicio = lat_numero_a_tamanio(inicio_v, ctx);
    size_t fin = lat_numero_a_tamanio(fin_v, ctx);
    if (inicio > fin || fin > t->forma[eje]) {
        lat_lanzar_error("%s: rango [%zu, %zu) inválido para el eje %zu de tamaño %zu",
                         ctx, inicio, fin, eje, t->forma[eje]);
        return lat_nulo();
    }
    size_t* forma = copiar_forma(t, ctx);
    if (t->grado > 0 && !forma) return lat_nulo();
    size_t* pasos = NULL;
    if (t->grado > 0) {
        pasos = (size_t*)malloc(t->grado * sizeof(size_t));
        if (!pasos) {
            free(forma);
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        memcpy(pasos, t->pasos, t->grado * sizeof(size_t));
        forma[eje] = fin - inicio;
    }
    size_t desplazamiento = t->desplazamiento + inicio * t->pasos[eje];
    LatTensor* v = tensor_vista_crear_duena(t, forma, pasos, t->grado,
                                            desplazamiento, ctx);
    if (!v) return lat_nulo();
    return envolver_tensor(v);
}

LatValor lat_tensor_remodelar(LatValor t_v, LatValor forma_v) {
    const char* ctx = "tensor.remodelar";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    if (!tensor_es_contiguo_flag(t)) {
        lat_lanzar_error("%s: remodelar requiere un tensor contiguo", ctx);
        return lat_nulo();
    }
    size_t* forma = NULL;
    size_t nuevo_total = 0;
    size_t grado = parse_forma(forma_v, &forma, &nuevo_total, ctx);
    size_t total = producto_tensor(t);
    if (nuevo_total != total) {
        free(forma);
        lat_lanzar_error("%s: no se puede remodelar un tensor de %zu elementos a otra forma de %zu",
                         ctx, total, nuevo_total);
        return lat_nulo();
    }
    size_t* pasos = NULL;
    if (grado > 0) {
        pasos = (size_t*)malloc(grado * sizeof(size_t));
        if (!pasos) {
            free(forma);
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        if (!calcular_pasos(forma, grado, pasos)) {
            free(forma);
            free(pasos);
            lat_lanzar_error("%s: la forma desborda el número de elementos", ctx);
            return lat_nulo();
        }
    }
    LatTensor* v = tensor_vista_crear_duena(t, forma, pasos, grado,
                                            t->desplazamiento, ctx);
    if (!v) return lat_nulo();
    return envolver_tensor(v);
}

LatValor lat_tensor_transponer(LatValor t_v) {
    const char* ctx = "tensor.transponer";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    size_t* forma = copiar_forma(t, ctx);
    if (t->grado > 0 && !forma) return lat_nulo();
    size_t* pasos = NULL;
    if (t->grado > 0) {
        pasos = (size_t*)malloc(t->grado * sizeof(size_t));
        if (!pasos) {
            free(forma);
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        for (size_t i = 0; i < t->grado; i++) {
            forma[i] = t->forma[t->grado - 1 - i];
            pasos[i] = t->pasos[t->grado - 1 - i];
        }
    }
    LatTensor* v = tensor_vista_crear_duena(t, forma, pasos, t->grado,
                                            t->desplazamiento, ctx);
    if (!v) return lat_nulo();
    return envolver_tensor(v);
}

LatValor lat_tensor_aplanar(LatValor t_v) {
    const char* ctx = "tensor.aplanar";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    if (!tensor_es_contiguo_flag(t)) {
        lat_lanzar_error("%s: aplanar requiere un tensor contiguo", ctx);
        return lat_nulo();
    }
    size_t total = producto_tensor(t);
    size_t* forma = (size_t*)malloc(sizeof(size_t));
    size_t* pasos = (size_t*)malloc(sizeof(size_t));
    if (!forma || !pasos) {
        free(forma);
        free(pasos);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    forma[0] = total;
    pasos[0] = 1;
    LatTensor* v = tensor_vista_crear_duena(t, forma, pasos, 1,
                                            t->desplazamiento, ctx);
    if (!v) return lat_nulo();
    return envolver_tensor(v);
}

/* -------------------------------------------------------------------------
 * Acceso por coordenadas
 * ---------------------------------------------------------------------- */

static size_t offset_desde_indices(const LatTensor* t, LatValor indices_v,
                                   const char* ctx) {
    if (indices_v.tipo != LAT_LISTA || !indices_v.como.lista) {
        lat_lanzar_error("%s: los índices deben ser una lista de enteros", ctx);
        return 0;
    }
    LatLista* l = indices_v.como.lista;
    if (l->longitud != t->grado) {
        lat_lanzar_error("%s: se esperaban %zu índices (grado del tensor), se recibieron %zu",
                         ctx, t->grado, l->longitud);
        return 0;
    }
    size_t off = t->desplazamiento;
    for (size_t i = 0; i < t->grado; i++) {
        size_t idx = lat_numero_a_tamanio(l->datos[i], ctx);
        if (idx >= t->forma[i]) {
            lat_lanzar_error("%s: índice %zu fuera de rango para el eje %zu de tamaño %zu",
                             ctx, idx, i, t->forma[i]);
            return 0;
        }
        off += idx * t->pasos[i];
    }
    return off;
}

LatValor lat_tensor_leer(LatValor t_v, LatValor indices_v) {
    const char* ctx = "tensor.leer";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    size_t off = offset_desde_indices(t, indices_v, ctx);
    return lat_numero(tensor_leer_de_offset(t, off));
}

LatValor lat_tensor_escribir(LatValor t_v, LatValor indices_v, LatValor valor_v) {
    const char* ctx = "tensor.escribir";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    size_t off = offset_desde_indices(t, indices_v, ctx);
    double v = valor_a_escribir(valor_v, t->tipo, ctx);
    tensor_escribir_en_offset(t, off, v);
    return lat_nulo();
}

/* -------------------------------------------------------------------------
 * Operaciones elemento a elemento
 * ---------------------------------------------------------------------- */

static LatValor tensor_binario_escalar(const LatTensor* t, double escalar, int op,
                                       int escalar_izquierda, const char* ctx) {
    if (!es_tipo_flotante(t->tipo)) {
        lat_lanzar_error("%s: las operaciones aritméticas solo admiten f32/f64", ctx);
        return lat_nulo();
    }
    size_t total = producto_tensor(t);
    size_t* forma = copiar_forma(t, ctx);
    LatTensor* out = tensor_reservar_duena(forma, t->grado, total, t->tipo, ctx);
    if (!out) return lat_nulo();
    int contig = tensor_es_contiguo_flag(t);
    for (size_t i = 0; i < total; i++) {
        double a = tensor_leer_de_offset(t, tensor_offset_logico(t, i, contig));
        double r;
        if (op == 0)      r = escalar_izquierda ? escalar + a : a + escalar;
        else if (op == 1) r = escalar_izquierda ? escalar - a : a - escalar;
        else              r = escalar_izquierda ? escalar * a : a * escalar;
        tensor_escribir_en_offset(out, i, r);
    }
    return envolver_tensor(out);
}

static LatValor tensor_operacion_binaria(LatValor a_v, LatValor b_v, int op,
                                         const char* ctx) {
    int a_es_tensor = (a_v.tipo == LAT_TENSOR);
    int b_es_tensor = (b_v.tipo == LAT_TENSOR);
    if (!a_es_tensor && !b_es_tensor) {
        lat_lanzar_error("%s: se esperaba al menos un tensor", ctx);
        return lat_nulo();
    }
    if (a_es_tensor && !b_es_tensor) {
        const LatTensor* a = tensor_de_valor(a_v, ctx);
        if (b_v.tipo != LAT_NUMERO || !isfinite(b_v.como.numero)) {
            lat_lanzar_error("%s: el escalar debe ser un número finito", ctx);
            return lat_nulo();
        }
        return tensor_binario_escalar(a, b_v.como.numero, op, 0, ctx);
    }
    if (!a_es_tensor && b_es_tensor) {
        const LatTensor* b = tensor_de_valor(b_v, ctx);
        if (a_v.tipo != LAT_NUMERO || !isfinite(a_v.como.numero)) {
            lat_lanzar_error("%s: el escalar debe ser un número finito", ctx);
            return lat_nulo();
        }
        return tensor_binario_escalar(b, a_v.como.numero, op, 1, ctx);
    }

    const LatTensor* a = tensor_de_valor(a_v, ctx);
    const LatTensor* b = tensor_de_valor(b_v, ctx);
    if (a->tipo != b->tipo) {
        lat_lanzar_error("%s: tipos incompatibles (%s y %s)",
                         ctx, nombre_tipo_tensor(a->tipo), nombre_tipo_tensor(b->tipo));
        return lat_nulo();
    }
    if (!es_tipo_flotante(a->tipo)) {
        lat_lanzar_error("%s: las operaciones aritméticas solo admiten f32/f64", ctx);
        return lat_nulo();
    }

    const LatTensor* base = NULL;
    int b_fila = 0, a_fila = 0;
    if (misma_forma(a, b)) {
        base = a;
    } else if (b->grado == 1 && a->grado >= 1 &&
               b->forma[0] == a->forma[a->grado - 1]) {
        b_fila = 1;
        base = a;
    } else if (a->grado == 1 && b->grado >= 1 &&
               a->forma[0] == b->forma[b->grado - 1]) {
        a_fila = 1;
        base = b;
    } else {
        char fa[128], fb[128];
        formatear_forma(a, fa, sizeof(fa));
        formatear_forma(b, fb, sizeof(fb));
        lat_lanzar_error("%s: formas incompatibles para broadcasting: %s y %s "
                         "(se requiere misma forma, escalar o vector de la última dimensión)",
                         ctx, fa, fb);
        return lat_nulo();
    }

    size_t total = producto_tensor(base);
    size_t* forma = copiar_forma(base, ctx);
    LatTensor* out = tensor_reservar_duena(forma, base->grado, total, a->tipo, ctx);
    if (!out) return lat_nulo();
    int a_contig = tensor_es_contiguo_flag(a);
    int b_contig = tensor_es_contiguo_flag(b);
    size_t ultima = base->grado ? base->forma[base->grado - 1] : 1;
    for (size_t i = 0; i < total; i++) {
        size_t ia = a_fila ? (i % ultima) : i;
        size_t ib = b_fila ? (i % ultima) : i;
        double va = tensor_leer_de_offset(a, tensor_offset_logico(a, ia, a_contig));
        double vb = tensor_leer_de_offset(b, tensor_offset_logico(b, ib, b_contig));
        double r;
        if (op == 0)      r = va + vb;
        else if (op == 1) r = va - vb;
        else              r = va * vb;
        tensor_escribir_en_offset(out, i, r);
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_sumar(LatValor a, LatValor b) {
    return tensor_operacion_binaria(a, b, 0, "tensor.sumar");
}

LatValor lat_tensor_restar(LatValor a, LatValor b) {
    return tensor_operacion_binaria(a, b, 1, "tensor.restar");
}

LatValor lat_tensor_multiplicar(LatValor a, LatValor b) {
    return tensor_operacion_binaria(a, b, 2, "tensor.multiplicar");
}

LatValor lat_tensor_multiplicar_escalar(LatValor a_v, LatValor escalar_v) {
    const char* ctx = "tensor.multiplicar_escalar";
    LatTensor* a = tensor_de_valor(a_v, ctx);
    if (escalar_v.tipo != LAT_NUMERO || !isfinite(escalar_v.como.numero)) {
        lat_lanzar_error("%s: el escalar debe ser un número finito", ctx);
        return lat_nulo();
    }
    return tensor_binario_escalar(a, escalar_v.como.numero, 2, 0, ctx);
}

static LatValor tensor_unaria(LatValor a_v, int es_relu, const char* ctx) {
    LatTensor* a = tensor_de_valor(a_v, ctx);
    if (!es_tipo_flotante(a->tipo)) {
        lat_lanzar_error("%s: las operaciones aritméticas solo admiten f32/f64", ctx);
        return lat_nulo();
    }
    size_t total = producto_tensor(a);
    size_t* forma = copiar_forma(a, ctx);
    LatTensor* out = tensor_reservar_duena(forma, a->grado, total, a->tipo, ctx);
    if (!out) return lat_nulo();
    int contig = tensor_es_contiguo_flag(a);
    for (size_t i = 0; i < total; i++) {
        double x = tensor_leer_de_offset(a, tensor_offset_logico(a, i, contig));
        double r = es_relu ? (x > 0.0 ? x : 0.0) : -x;
        tensor_escribir_en_offset(out, i, r);
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_negativo(LatValor a) {
    return tensor_unaria(a, 0, "tensor.negativo");
}

LatValor lat_tensor_relu(LatValor a) {
    return tensor_unaria(a, 1, "tensor.relu");
}

LatValor lat_tensor_sigmoide(LatValor a_v) {
    const char* ctx = "tensor.sigmoide";
    LatTensor* a = tensor_de_valor(a_v, ctx);
    if (!es_tipo_flotante(a->tipo))
        lat_lanzar_error("%s: solo admite f32/f64", ctx);
    size_t total = producto_tensor(a);
    size_t* forma = copiar_forma(a, ctx);
    LatTensor* out = tensor_reservar_duena(forma, a->grado, total, a->tipo, ctx);
    int contig = tensor_es_contiguo_flag(a);
    for (size_t i = 0; i < total; i++) {
        double x = tensor_leer_de_offset(a, tensor_offset_logico(a, i, contig));
        double y = 1.0 / (1.0 + exp(-x));
        tensor_escribir_en_offset(out, i, y);
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_tanh(LatValor a_v) {
    const char* ctx = "tensor.tanh";
    LatTensor* a = tensor_de_valor(a_v, ctx);
    if (!es_tipo_flotante(a->tipo))
        lat_lanzar_error("%s: solo admite f32/f64", ctx);
    size_t total = producto_tensor(a);
    size_t* forma = copiar_forma(a, ctx);
    LatTensor* out = tensor_reservar_duena(forma, a->grado, total, a->tipo, ctx);
    int contig = tensor_es_contiguo_flag(a);
    for (size_t i = 0; i < total; i++) {
        double x = tensor_leer_de_offset(a, tensor_offset_logico(a, i, contig));
        tensor_escribir_en_offset(out, i, tanh(x));
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_softmax(LatValor a_v) {
    const char* ctx = "tensor.softmax";
    LatTensor* a = tensor_de_valor(a_v, ctx);
    if (!es_tipo_flotante(a->tipo))
        lat_lanzar_error("%s: solo admite f32/f64", ctx);
    if (a->grado != 1 && a->grado != 2)
        lat_lanzar_error("%s: se requiere un tensor 1-D o 2-D", ctx);

    size_t filas = a->grado == 1 ? 1 : a->forma[0];
    size_t columnas = a->grado == 1 ? a->forma[0] : a->forma[1];
    if (filas == 0 || columnas == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);
    size_t total = producto_tensor(a);
    size_t* forma = copiar_forma(a, ctx);
    LatTensor* out = tensor_reservar_duena(forma, a->grado, total, a->tipo, ctx);
    int contig = tensor_es_contiguo_flag(a);
    for (size_t fila = 0; fila < filas; fila++) {
        double maximo = -DBL_MAX;
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = a->grado == 1 ? columna : fila * columnas + columna;
            double x = tensor_leer_de_offset(a, tensor_offset_logico(a, i, contig));
            if (x > maximo) maximo = x;
        }
        double suma = 0.0;
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = a->grado == 1 ? columna : fila * columnas + columna;
            double x = tensor_leer_de_offset(a, tensor_offset_logico(a, i, contig));
            double y = exp(x - maximo);
            suma += y;
            tensor_escribir_en_offset(out, i, y);
        }
        if (suma <= 0.0 || !isfinite(suma))
            lat_lanzar_error("%s: softmax produjo una normalizacion invalida", ctx);
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = a->grado == 1 ? columna : fila * columnas + columna;
            double y = tensor_leer_de_offset(out, i);
            tensor_escribir_en_offset(out, i, y / suma);
        }
    }
    return envolver_tensor(out);
}

/* -------------------------------------------------------------------------
 * Matmul (kernel CPU bloqueado ikj)
 * ---------------------------------------------------------------------- */

#define DEFINIR_MATMUL(NOMBRE, TIPO)                                            \
static void NOMBRE(const LatTensor* a, const LatTensor* b, LatTensor* c,        \
                   int a_contig, int b_contig) {                                \
    const size_t m = a->forma[0];                                               \
    const size_t k = a->forma[1];                                               \
    const size_t n = b->forma[1];                                               \
    const size_t BLOQUE = 64;                                                   \
    TIPO* C = (TIPO*)c->datos;                                                  \
    if (a_contig && b_contig) {                                                 \
        const TIPO* A = (const TIPO*)a->datos + a->desplazamiento;              \
        const TIPO* Bm = (const TIPO*)b->datos + b->desplazamiento;             \
        for (size_t ii = 0; ii < m; ii += BLOQUE) {                             \
            size_t i_fin = ii + BLOQUE < m ? ii + BLOQUE : m;                   \
            for (size_t kk = 0; kk < k; kk += BLOQUE) {                         \
                size_t k_fin = kk + BLOQUE < k ? kk + BLOQUE : k;               \
                for (size_t jj = 0; jj < n; jj += BLOQUE) {                     \
                    size_t j_fin = jj + BLOQUE < n ? jj + BLOQUE : n;           \
                    for (size_t i = ii; i < i_fin; i++) {                       \
                        TIPO* crow = C + i * n;                                 \
                        for (size_t k0 = kk; k0 < k_fin; k0++) {                \
                            TIPO aik = A[i * k + k0];                           \
                            if (aik == (TIPO)0) continue;                       \
                            const TIPO* brow = Bm + k0 * n;                     \
                            for (size_t j = jj; j < j_fin; j++)                 \
                                crow[j] += aik * brow[j];                       \
                        }                                                       \
                    }                                                           \
                }                                                               \
            }                                                                   \
        }                                                                       \
        return;                                                                 \
    }                                                                           \
    for (size_t i = 0; i < m; i++) {                                            \
        for (size_t k0 = 0; k0 < k; k0++) {                                     \
            size_t aoff = a->desplazamiento + i * a->pasos[0] +                 \
                          k0 * a->pasos[1];                                     \
            TIPO aik = ((const TIPO*)a->datos)[aoff];                           \
            if (aik == (TIPO)0) continue;                                       \
            for (size_t j = 0; j < n; j++) {                                    \
                size_t boff = b->desplazamiento + k0 * b->pasos[0] +            \
                              j * b->pasos[1];                                  \
                C[i * n + j] += aik * ((const TIPO*)b->datos)[boff];            \
            }                                                                   \
        }                                                                       \
    }                                                                           \
}

DEFINIR_MATMUL(matmul_f32, float)
DEFINIR_MATMUL(matmul_f64, double)

/* -------------------------------------------------------------------------
 * Matmul multihilo nativo (PLAN_IA.md, IA11)
 *
 * Particiona las filas [0, m) de la salida C entre hilos trabajadores nativos.
 * Los hilos SOLO leen A/Bm y escriben filas disjuntas de C; nunca tocan
 * LatValor, el GC ni lat_lanzar_error. Cada elemento C[i, j] acumula en el
 * mismo orden (kk, k0, j) que el kernel monohilo, así que el resultado es
 * bit-exacto.
 * ---------------------------------------------------------------------- */

#define MATMUL_MAX_HILOS 16
#define MATMUL_UMBRAL_FLOPS 262144.0

static size_t matmul_hilos_efectivos(size_t m, size_t k, size_t n) {
    if (m < 4 || k == 0 || n == 0) return 1;
    double trabajo = (double)m * (double)k * (double)n;
    if (trabajo < MATMUL_UMBRAL_FLOPS) return 1;
    size_t hilos = lat_ia_hilos_configurados();
    if (hilos == 0) {
        /* Por defecto: 1 hilo (determinista/ligero en modelos chicos) hasta
         * que se configure explícitamente, o hasta el número de CPUs en
         * matrices grandes (>= 64x64x64). */
        if (trabajo < 64.0 * 64.0 * 64.0 * 2.0) return 1;
#ifdef _WIN32
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        hilos = si.dwNumberOfProcessors > 0 ? (size_t)si.dwNumberOfProcessors : 1;
#else
        long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
        hilos = ncpu > 0 ? (size_t)ncpu : 1;
#endif
        if (hilos > 8) hilos = 8;
    }
    if (hilos > MATMUL_MAX_HILOS) hilos = MATMUL_MAX_HILOS;
    if (hilos > m) hilos = m;
    return hilos < 1 ? 1 : hilos;
}

/* Ejecutores por plataforma usando un wrapper genérico void(*)(void*) */
typedef void (*MatmulFn)(const void*);

typedef struct {
    MatmulFn fn;
    const void* arg;
} MatmulJob;

#ifdef _WIN32
static DWORD WINAPI matmul_hilo_win32(LPVOID p) {
    MatmulJob* job = (MatmulJob*)p;
    job->fn(job->arg);
    return 0;
}
#else
static void* matmul_hilo_posix(void* p) {
    MatmulJob* job = (MatmulJob*)p;
    job->fn(job->arg);
    return NULL;
}
#endif

static void matmul_despachar(MatmulFn fn, const void* tareas, size_t elem_size,
                             size_t num_hilos) {
    if (num_hilos <= 1) {
        fn(tareas);
        return;
    }
    const char* base = (const char*)tareas;
    MatmulJob jobs[MATMUL_MAX_HILOS];
#ifdef _WIN32
    HANDLE handles[MATMUL_MAX_HILOS];
    size_t creados = 0;
    for (size_t h = 1; h < num_hilos; h++) {
        jobs[h].fn = fn;
        jobs[h].arg = base + h * elem_size;
        handles[creados] = CreateThread(NULL, 0, matmul_hilo_win32, &jobs[h], 0, NULL);
        if (handles[creados]) {
            creados++;
        } else {
            fn(jobs[h].arg);
        }
    }
    fn(base);
    if (creados > 0)
        WaitForMultipleObjects((DWORD)creados, handles, TRUE, INFINITE);
    for (size_t i = 0; i < creados; i++)
        CloseHandle(handles[i]);
#else
    pthread_t pth[MATMUL_MAX_HILOS];
    int ok[MATMUL_MAX_HILOS];
    for (size_t h = 1; h < num_hilos; h++) {
        jobs[h].fn = fn;
        jobs[h].arg = base + h * elem_size;
        if (pthread_create(&pth[h], NULL, matmul_hilo_posix, &jobs[h]) == 0) {
            ok[h] = 1;
        } else {
            ok[h] = 0;
            fn(jobs[h].arg);
        }
    }
    fn(base);
    for (size_t h = 1; h < num_hilos; h++) {
        if (ok[h]) pthread_join(pth[h], NULL);
    }
#endif
}

typedef struct {
    const float* A;
    const float* Bm;
    float* C;
    size_t i_ini;
    size_t i_fin;
    size_t k;
    size_t n;
} MatmulTareaF32;

typedef struct {
    const double* A;
    const double* Bm;
    double* C;
    size_t i_ini;
    size_t i_fin;
    size_t k;
    size_t n;
} MatmulTareaF64;

static void matmul_trabajador_f32(const void* arg) {
    const MatmulTareaF32* t = (const MatmulTareaF32*)arg;
    const size_t BLOQUE = 64;
    const size_t k = t->k, n = t->n;
    for (size_t ii = t->i_ini; ii < t->i_fin; ii += BLOQUE) {
        size_t i_fin = ii + BLOQUE < t->i_fin ? ii + BLOQUE : t->i_fin;
        for (size_t kk = 0; kk < k; kk += BLOQUE) {
            size_t k_fin = kk + BLOQUE < k ? kk + BLOQUE : k;
            for (size_t jj = 0; jj < n; jj += BLOQUE) {
                size_t j_fin = jj + BLOQUE < n ? jj + BLOQUE : n;
                for (size_t i = ii; i < i_fin; i++) {
                    float* crow = t->C + i * n;
                    for (size_t k0 = kk; k0 < k_fin; k0++) {
                        float aik = t->A[i * k + k0];
                        if (aik == 0.0f) continue;
                        const float* brow = t->Bm + k0 * n;
                        for (size_t j = jj; j < j_fin; j++)
                            crow[j] += aik * brow[j];
                    }
                }
            }
        }
    }
}

static void matmul_trabajador_f64(const void* arg) {
    const MatmulTareaF64* t = (const MatmulTareaF64*)arg;
    const size_t BLOQUE = 64;
    const size_t k = t->k, n = t->n;
    for (size_t ii = t->i_ini; ii < t->i_fin; ii += BLOQUE) {
        size_t i_fin = ii + BLOQUE < t->i_fin ? ii + BLOQUE : t->i_fin;
        for (size_t kk = 0; kk < k; kk += BLOQUE) {
            size_t k_fin = kk + BLOQUE < k ? kk + BLOQUE : k;
            for (size_t jj = 0; jj < n; jj += BLOQUE) {
                size_t j_fin = jj + BLOQUE < n ? jj + BLOQUE : n;
                for (size_t i = ii; i < i_fin; i++) {
                    double* crow = t->C + i * n;
                    for (size_t k0 = kk; k0 < k_fin; k0++) {
                        double aik = t->A[i * k + k0];
                        if (aik == 0.0) continue;
                        const double* brow = t->Bm + k0 * n;
                        for (size_t j = jj; j < j_fin; j++)
                            crow[j] += aik * brow[j];
                    }
                }
            }
        }
    }
}

static void matmul_paralelo_f32(const LatTensor* a, const LatTensor* b,
                                LatTensor* c, size_t num_hilos) {
    const size_t m = a->forma[0], k = a->forma[1], n = b->forma[1];
    const float* A = (const float*)a->datos + a->desplazamiento;
    const float* Bm = (const float*)b->datos + b->desplazamiento;
    float* C = (float*)c->datos;
    MatmulTareaF32 tareas[MATMUL_MAX_HILOS];
    size_t base = m / num_hilos, resto = m % num_hilos, cur = 0;
    for (size_t h = 0; h < num_hilos; h++) {
        size_t filas = base + (h < resto ? 1 : 0);
        tareas[h].A = A;
        tareas[h].Bm = Bm;
        tareas[h].C = C;
        tareas[h].i_ini = cur;
        tareas[h].i_fin = cur + filas;
        tareas[h].k = k;
        tareas[h].n = n;
        cur += filas;
    }
    matmul_despachar(matmul_trabajador_f32, tareas, sizeof(MatmulTareaF32), num_hilos);
}

static void matmul_paralelo_f64(const LatTensor* a, const LatTensor* b,
                                LatTensor* c, size_t num_hilos) {
    const size_t m = a->forma[0], k = a->forma[1], n = b->forma[1];
    const double* A = (const double*)a->datos + a->desplazamiento;
    const double* Bm = (const double*)b->datos + b->desplazamiento;
    double* C = (double*)c->datos;
    MatmulTareaF64 tareas[MATMUL_MAX_HILOS];
    size_t base = m / num_hilos, resto = m % num_hilos, cur = 0;
    for (size_t h = 0; h < num_hilos; h++) {
        size_t filas = base + (h < resto ? 1 : 0);
        tareas[h].A = A;
        tareas[h].Bm = Bm;
        tareas[h].C = C;
        tareas[h].i_ini = cur;
        tareas[h].i_fin = cur + filas;
        tareas[h].k = k;
        tareas[h].n = n;
        cur += filas;
    }
    matmul_despachar(matmul_trabajador_f64, tareas, sizeof(MatmulTareaF64), num_hilos);
}

LatValor lat_tensor_matmul(LatValor a_v, LatValor b_v) {
    const char* ctx = "tensor.matmul";
    LatTensor* a = tensor_de_valor(a_v, ctx);
    LatTensor* b = tensor_de_valor(b_v, ctx);
    if (a->grado != 2 || b->grado != 2) {
        lat_lanzar_error("%s: ambos operandos deben ser tensores 2-D (grados %zu y %zu)",
                         ctx, a->grado, b->grado);
        return lat_nulo();
    }
    if (a->tipo != b->tipo) {
        lat_lanzar_error("%s: tipos incompatibles (%s y %s)",
                         ctx, nombre_tipo_tensor(a->tipo), nombre_tipo_tensor(b->tipo));
        return lat_nulo();
    }
    if (!es_tipo_flotante(a->tipo)) {
        lat_lanzar_error("%s: matmul solo admite f32/f64", ctx);
        return lat_nulo();
    }
    size_t m = a->forma[0], k = a->forma[1], n = b->forma[1];
    if (b->forma[0] != k) {
        char fa[128], fb[128];
        formatear_forma(a, fa, sizeof(fa));
        formatear_forma(b, fb, sizeof(fb));
        lat_lanzar_error("%s: dimensiones incompatibles para el producto: %s y %s",
                         ctx, fa, fb);
        return lat_nulo();
    }
    size_t total = 0;
    if (!multiplicar_sin_lanzar(m, n, &total)) {
        lat_lanzar_error("%s: la forma resultante desborda el número de elementos", ctx);
        return lat_nulo();
    }
    size_t* forma = (size_t*)malloc(2 * sizeof(size_t));
    if (!forma) {
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    forma[0] = m;
    forma[1] = n;
    LatTensor* c = tensor_reservar_duena(forma, 2, total, a->tipo, ctx);
    if (!c) return lat_nulo();
    int a_contig = tensor_es_contiguo_flag(a);
    int b_contig = tensor_es_contiguo_flag(b);
#ifdef LATINO_CON_BLAS
    /* PLAN_IA.md (IA4): con LATINO_CON_BLAS y operandos contiguos, el
     * producto usa CBLAS (row-major, sin transponer). Vistas/transpuestas
     * (no contiguas) y dimensiones fuera de INT caen al kernel propio. */
    if (a_contig && b_contig && m > 0 && n > 0 && k > 0 &&
        m <= (size_t)INT_MAX && n <= (size_t)INT_MAX && k <= (size_t)INT_MAX) {
        if (a->tipo == LAT_TENSOR_F32) {
            const float* A = (const float*)a->datos + a->desplazamiento;
            const float* Bm = (const float*)b->datos + b->desplazamiento;
            float* C = (float*)c->datos;
            cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans,
                        (int)m, (int)n, (int)k,
                        1.0f, A, (int)k, Bm, (int)n,
                        0.0f, C, (int)n);
        } else {
            const double* A = (const double*)a->datos + a->desplazamiento;
            const double* Bm = (const double*)b->datos + b->desplazamiento;
            double* C = (double*)c->datos;
            cblas_dgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans,
                        (int)m, (int)n, (int)k,
                        1.0, A, (int)k, Bm, (int)n,
                        0.0, C, (int)n);
        }
        return envolver_tensor(c);
    }
#endif
    if (a_contig && b_contig) {
        size_t num_hilos = matmul_hilos_efectivos(m, k, n);
        if (num_hilos > 1) {
            if (a->tipo == LAT_TENSOR_F32)
                matmul_paralelo_f32(a, b, c, num_hilos);
            else
                matmul_paralelo_f64(a, b, c, num_hilos);
            return envolver_tensor(c);
        }
    }
    if (a->tipo == LAT_TENSOR_F32)
        matmul_f32(a, b, c, a_contig, b_contig);
    else
        matmul_f64(a, b, c, a_contig, b_contig);
    return envolver_tensor(c);
}

LatValor lat_tensor_matmul_retro_a(LatValor a_v, LatValor b_v,
                                   LatValor grad_c_v) {
    const char* ctx = "tensor.matmul_retro_a";
    LatTensor* a = tensor_de_valor(a_v, ctx);
    LatTensor* grad_c = tensor_de_valor(grad_c_v, ctx);
    LatTensor* b = tensor_de_valor(b_v, ctx);
    if (a->grado != 2 || b->grado != 2 || grad_c->grado != 2)
        lat_lanzar_error("%s: se requieren tensores 2-D", ctx);
    size_t m = a->forma[0], k = a->forma[1], n = b->forma[1];
    if (b->forma[0] != k || grad_c->forma[0] != m || grad_c->forma[1] != n)
        lat_lanzar_error("%s: dimensiones incompatibles para gradiente de A", ctx);
    if (grad_c->tipo != b->tipo)
        lat_lanzar_error("%s: tipos incompatibles", ctx);
    LatValor bt = lat_tensor_transponer(b_v);
    return lat_tensor_matmul(grad_c_v, bt);
}

LatValor lat_tensor_matmul_retro_b(LatValor a_v, LatValor b_v,
                                   LatValor grad_c_v) {
    const char* ctx = "tensor.matmul_retro_b";
    LatTensor* grad_c = tensor_de_valor(grad_c_v, ctx);
    LatTensor* a = tensor_de_valor(a_v, ctx);
    LatTensor* b = tensor_de_valor(b_v, ctx);
    if (grad_c->grado != 2 || a->grado != 2 || b->grado != 2)
        lat_lanzar_error("%s: se requieren tensores 2-D", ctx);
    size_t m = a->forma[0], k = a->forma[1], n = b->forma[1];
    if (b->forma[0] != k || grad_c->forma[0] != m || grad_c->forma[1] != n)
        lat_lanzar_error("%s: dimensiones incompatibles para gradiente de B", ctx);
    if (grad_c->tipo != a->tipo)
        lat_lanzar_error("%s: tipos incompatibles", ctx);
    LatValor at = lat_tensor_transponer(a_v);
    return lat_tensor_matmul(at, grad_c_v);
}

LatValor lat_tensor_relu_retro(LatValor entrada_v, LatValor grad_v) {
    const char* ctx = "tensor.relu_retro";
    LatTensor* entrada = tensor_de_valor(entrada_v, ctx);
    LatTensor* grad = tensor_de_valor(grad_v, ctx);
    if (entrada->tipo != grad->tipo)
        lat_lanzar_error("%s: tipos incompatibles", ctx);
    if (!misma_forma(entrada, grad))
        lat_lanzar_error("%s: entrada y gradiente deben tener la misma forma", ctx);
    if (!es_tipo_flotante(entrada->tipo))
        lat_lanzar_error("%s: solo admite f32/f64", ctx);

    size_t total = producto_tensor(entrada);
    size_t* forma = copiar_forma(entrada, ctx);
    LatTensor* out = tensor_reservar_duena(forma, entrada->grado, total,
                                           entrada->tipo, ctx);
    int entrada_contig = tensor_es_contiguo_flag(entrada);
    int grad_contig = tensor_es_contiguo_flag(grad);
    for (size_t i = 0; i < total; i++) {
        double x = tensor_leer_de_offset(
            entrada, tensor_offset_logico(entrada, i, entrada_contig));
        double g = tensor_leer_de_offset(
            grad, tensor_offset_logico(grad, i, grad_contig));
        tensor_escribir_en_offset(out, i, x > 0.0 ? g : 0.0);
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_softmax_retro(LatValor probabilidades_v,
                                  LatValor grad_v) {
    const char* ctx = "tensor.softmax_retro";
    LatTensor* probabilidades = tensor_de_valor(probabilidades_v, ctx);
    LatTensor* grad = tensor_de_valor(grad_v, ctx);
    if (probabilidades->tipo != grad->tipo)
        lat_lanzar_error("%s: tipos incompatibles", ctx);
    if (!misma_forma(probabilidades, grad))
        lat_lanzar_error("%s: probabilidades y gradiente deben tener la misma forma", ctx);
    if (probabilidades->grado != 1 && probabilidades->grado != 2)
        lat_lanzar_error("%s: se requieren tensores 1-D o 2-D", ctx);
    if (!es_tipo_flotante(probabilidades->tipo))
        lat_lanzar_error("%s: solo admite f32/f64", ctx);

    size_t filas = probabilidades->grado == 1 ? 1 : probabilidades->forma[0];
    size_t columnas = probabilidades->grado == 1
                          ? probabilidades->forma[0]
                          : probabilidades->forma[1];
    size_t total = producto_tensor(probabilidades);
    size_t* forma = copiar_forma(probabilidades, ctx);
    LatTensor* out = tensor_reservar_duena(
        forma, probabilidades->grado, total, probabilidades->tipo, ctx);
    int p_contig = tensor_es_contiguo_flag(probabilidades);
    int g_contig = tensor_es_contiguo_flag(grad);
    for (size_t fila = 0; fila < filas; fila++) {
        double dot = 0.0;
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = probabilidades->grado == 1
                           ? columna
                           : fila * columnas + columna;
            double p = tensor_leer_de_offset(
                probabilidades,
                tensor_offset_logico(probabilidades, i, p_contig));
            double g = tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, i, g_contig));
            dot += p * g;
        }
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = probabilidades->grado == 1
                           ? columna
                           : fila * columnas + columna;
            double p = tensor_leer_de_offset(
                probabilidades,
                tensor_offset_logico(probabilidades, i, p_contig));
            double g = tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, i, g_contig));
            tensor_escribir_en_offset(out, i, p * (g - dot));
        }
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_entropia_cruzada_retro(LatValor probabilidades_v,
                                           LatValor objetivos_v) {
    const char* ctx = "tensor.entropia_cruzada_retro";
    LatTensor* probabilidades = tensor_de_valor(probabilidades_v, ctx);
    LatTensor* objetivos = tensor_de_valor(objetivos_v, ctx);
    if (!es_tipo_flotante(probabilidades->tipo))
        lat_lanzar_error("%s: las probabilidades deben ser f32/f64", ctx);

    size_t filas = probabilidades->grado == 1 ? 1 : probabilidades->forma[0];
    size_t columnas = probabilidades->grado == 1
                          ? probabilidades->forma[0]
                          : probabilidades->forma[1];
    if (probabilidades->grado != 1 && probabilidades->grado != 2)
        lat_lanzar_error("%s: se requieren probabilidades 1-D o 2-D", ctx);
    if (filas == 0 || columnas == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);

    size_t total = producto_tensor(probabilidades);
    size_t* forma = copiar_forma(probabilidades, ctx);
    LatTensor* out = tensor_reservar_duena(
        forma, probabilidades->grado, total, probabilidades->tipo, ctx);
    int p_contig = tensor_es_contiguo_flag(probabilidades);
    int o_contig = tensor_es_contiguo_flag(objetivos);

    if (misma_forma(probabilidades, objetivos)) {
        if (objetivos->tipo != probabilidades->tipo)
            lat_lanzar_error("%s: objetivo y probabilidades deben usar el mismo tipo", ctx);
        for (size_t i = 0; i < total; i++) {
            double p = tensor_leer_de_offset(
                probabilidades,
                tensor_offset_logico(probabilidades, i, p_contig));
            double y = tensor_leer_de_offset(
                objetivos, tensor_offset_logico(objetivos, i, o_contig));
            tensor_escribir_en_offset(out, i, (p - y) / (double)filas);
        }
        return envolver_tensor(out);
    }

    if (objetivos->grado != 1 || objetivos->forma[0] != filas)
        lat_lanzar_error("%s: los objetivos deben ser indices 1-D de longitud batch",
                         ctx);
    if (objetivos->tipo != LAT_TENSOR_I32 && objetivos->tipo != LAT_TENSOR_I64)
        lat_lanzar_error("%s: los objetivos por indice deben ser i32/i64", ctx);

    for (size_t i = 0; i < total; i++)
        tensor_escribir_en_offset(out, i, 0.0);
    for (size_t fila = 0; fila < filas; fila++) {
        double indice = tensor_leer_de_offset(
            objetivos, tensor_offset_logico(objetivos, fila, o_contig));
        if (!isfinite(indice) || indice < 0.0 || indice >= (double)columnas)
            lat_lanzar_error("%s: indice de clase fuera de rango", ctx);
        size_t clase = (size_t)indice;
        if ((double)clase != indice)
            lat_lanzar_error("%s: el indice de clase debe ser entero", ctx);
        size_t i = probabilidades->grado == 1 ? clase : fila * columnas + clase;
        double p = tensor_leer_de_offset(
            probabilidades, tensor_offset_logico(probabilidades, i, p_contig));
        tensor_escribir_en_offset(out, i, (p - 1.0) / (double)filas);
    }
    return envolver_tensor(out);
}

/* Derivada de la entropia cruzada respecto de las probabilidades (no de los
 * logits). A diferencia de `entropia_cruzada_retro`, que ya incluye la
 * derivada del softmax y se aplica directamente sobre logits, esta version se
 * encadena con `softmax_retro` cuando el grafo contiene un nodo softmax. */
LatValor lat_tensor_entropia_cruzada_prob_retro(LatValor probabilidades_v,
                                                LatValor objetivos_v) {
    const char* ctx = "tensor.entropia_cruzada_prob_retro";
    LatTensor* probabilidades = tensor_de_valor(probabilidades_v, ctx);
    LatTensor* objetivos = tensor_de_valor(objetivos_v, ctx);
    if (!es_tipo_flotante(probabilidades->tipo))
        lat_lanzar_error("%s: las probabilidades deben ser f32/f64", ctx);
    if (probabilidades->grado != 1 && probabilidades->grado != 2)
        lat_lanzar_error("%s: se requieren probabilidades 1-D o 2-D", ctx);

    size_t filas = probabilidades->grado == 1 ? 1 : probabilidades->forma[0];
    size_t columnas = probabilidades->grado == 1
                          ? probabilidades->forma[0]
                          : probabilidades->forma[1];
    if (filas == 0 || columnas == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);

    size_t total = producto_tensor(probabilidades);
    size_t* forma = copiar_forma(probabilidades, ctx);
    LatTensor* out = tensor_reservar_duena(
        forma, probabilidades->grado, total, probabilidades->tipo, ctx);
    for (size_t i = 0; i < total; i++)
        tensor_escribir_en_offset(out, i, 0.0);

    int p_contig = tensor_es_contiguo_flag(probabilidades);
    int o_contig = tensor_es_contiguo_flag(objetivos);
    if (misma_forma(probabilidades, objetivos)) {
        if (objetivos->tipo != probabilidades->tipo)
            lat_lanzar_error("%s: objetivo y probabilidades deben usar el mismo tipo",
                             ctx);
        for (size_t i = 0; i < total; i++) {
            double y = tensor_leer_de_offset(
                objetivos, tensor_offset_logico(objetivos, i, o_contig));
            if (y == 0.0)
                continue;
            double p = tensor_leer_de_offset(
                probabilidades,
                tensor_offset_logico(probabilidades, i, p_contig));
            if (p <= 0.0)
                lat_lanzar_error("%s: probabilidad no positiva para objetivo", ctx);
            tensor_escribir_en_offset(out, i, -y / (p * (double)filas));
        }
        return envolver_tensor(out);
    }

    if (objetivos->grado != 1 || objetivos->forma[0] != filas)
        lat_lanzar_error("%s: los objetivos deben ser indices 1-D de longitud batch",
                         ctx);
    if (objetivos->tipo != LAT_TENSOR_I32 && objetivos->tipo != LAT_TENSOR_I64)
        lat_lanzar_error("%s: los objetivos por indice deben ser i32/i64", ctx);
    for (size_t fila = 0; fila < filas; fila++) {
        double indice = tensor_leer_de_offset(
            objetivos, tensor_offset_logico(objetivos, fila, o_contig));
        if (!isfinite(indice) || indice < 0.0 || indice >= (double)columnas)
            lat_lanzar_error("%s: indice de clase fuera de rango", ctx);
        size_t clase = (size_t)indice;
        if ((double)clase != indice)
            lat_lanzar_error("%s: el indice de clase debe ser entero", ctx);
        size_t i = probabilidades->grado == 1 ? clase : fila * columnas + clase;
        double p = tensor_leer_de_offset(
            probabilidades, tensor_offset_logico(probabilidades, i, p_contig));
        if (p <= 0.0)
            lat_lanzar_error("%s: probabilidad no positiva para objetivo", ctx);
        tensor_escribir_en_offset(out, i, -1.0 / (p * (double)filas));
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_normalizacion_capa(LatValor entrada_v, LatValor eps_v) {
    const char* ctx = "tensor.normalizacion_capa";
    LatTensor* entrada = tensor_de_valor(entrada_v, ctx);
    if (!es_tipo_flotante(entrada->tipo))
        lat_lanzar_error("%s: solo admite f32/f64", ctx);
    if (eps_v.tipo != LAT_NUMERO || !isfinite(eps_v.como.numero) ||
        eps_v.como.numero <= 0.0)
        lat_lanzar_error("%s: eps debe ser un numero finito mayor que cero", ctx);

    if (entrada->grado != 1 && entrada->grado != 2)
        lat_lanzar_error("%s: se requiere un tensor 1-D o 2-D", ctx);
    size_t filas = entrada->grado == 1 ? 1 : entrada->forma[0];
    size_t columnas = entrada->grado == 1 ? entrada->forma[0] : entrada->forma[1];
    if (filas == 0 || columnas == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);
    size_t total = producto_tensor(entrada);
    size_t* forma = copiar_forma(entrada, ctx);
    LatTensor* out = tensor_reservar_duena(
        forma, entrada->grado, total, entrada->tipo, ctx);
    int contig = tensor_es_contiguo_flag(entrada);
    for (size_t fila = 0; fila < filas; fila++) {
        double media = 0.0;
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = entrada->grado == 1 ? columna : fila * columnas + columna;
            media += tensor_leer_de_offset(
                entrada, tensor_offset_logico(entrada, i, contig));
        }
        media /= (double)columnas;
        double var = 0.0;
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = entrada->grado == 1 ? columna : fila * columnas + columna;
            double x = tensor_leer_de_offset(
                entrada, tensor_offset_logico(entrada, i, contig));
            double d = x - media;
            var += d * d;
        }
        var /= (double)columnas;
        double inv = 1.0 / sqrt(var + eps_v.como.numero);
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = entrada->grado == 1 ? columna : fila * columnas + columna;
            double x = tensor_leer_de_offset(
                entrada, tensor_offset_logico(entrada, i, contig));
            tensor_escribir_en_offset(out, i, (x - media) * inv);
        }
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_normalizacion_capa_retro(LatValor entrada_v,
                                             LatValor grad_v,
                                             LatValor eps_v) {
    const char* ctx = "tensor.normalizacion_capa_retro";
    LatTensor* entrada = tensor_de_valor(entrada_v, ctx);
    LatTensor* grad = tensor_de_valor(grad_v, ctx);
    if (!misma_forma(entrada, grad))
        lat_lanzar_error("%s: entrada y gradiente deben tener la misma forma", ctx);
    if (entrada->tipo != grad->tipo)
        lat_lanzar_error("%s: tipos incompatibles", ctx);
    if (!es_tipo_flotante(entrada->tipo) || !es_tipo_flotante(grad->tipo))
        lat_lanzar_error("%s: entrada y gradiente deben ser f32/f64", ctx);
    if (eps_v.tipo != LAT_NUMERO || !isfinite(eps_v.como.numero) ||
        eps_v.como.numero <= 0.0)
        lat_lanzar_error("%s: eps debe ser un numero finito mayor que cero", ctx);
    if (entrada->grado != 1 && entrada->grado != 2)
        lat_lanzar_error("%s: se requiere un tensor 1-D o 2-D", ctx);

    size_t filas = entrada->grado == 1 ? 1 : entrada->forma[0];
    size_t columnas = entrada->grado == 1 ? entrada->forma[0] : entrada->forma[1];
    if (filas == 0 || columnas == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);
    size_t total = producto_tensor(entrada);
    size_t* forma = copiar_forma(entrada, ctx);
    LatTensor* out = tensor_reservar_duena(
        forma, entrada->grado, total, entrada->tipo, ctx);
    int x_contig = tensor_es_contiguo_flag(entrada);
    int g_contig = tensor_es_contiguo_flag(grad);
    for (size_t fila = 0; fila < filas; fila++) {
        double media = 0.0;
        double suma_g = 0.0;
        double suma_gx = 0.0;
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = entrada->grado == 1 ? columna : fila * columnas + columna;
            double x = tensor_leer_de_offset(
                entrada, tensor_offset_logico(entrada, i, x_contig));
            media += x;
            suma_g += tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, i, g_contig));
        }
        media /= (double)columnas;
        double var = 0.0;
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = entrada->grado == 1 ? columna : fila * columnas + columna;
            double x = tensor_leer_de_offset(
                entrada, tensor_offset_logico(entrada, i, x_contig));
            double d = x - media;
            var += d * d;
            suma_gx += d * tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, i, g_contig));
        }
        var /= (double)columnas;
        double inv = 1.0 / sqrt(var + eps_v.como.numero);
        for (size_t columna = 0; columna < columnas; columna++) {
            size_t i = entrada->grado == 1 ? columna : fila * columnas + columna;
            double x = tensor_leer_de_offset(
                entrada, tensor_offset_logico(entrada, i, x_contig));
            double g = tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, i, g_contig));
            double d = x - media;
            double dx = inv * (g - suma_g / (double)columnas -
                               d * inv * inv * suma_gx / (double)columnas);
            tensor_escribir_en_offset(out, i, dx);
        }
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_suma_total_retro(LatValor entrada_v) {
    const char* ctx = "tensor.suma_total_retro";
    LatTensor* entrada = tensor_de_valor(entrada_v, ctx);
    if (!es_tipo_flotante(entrada->tipo))
        lat_lanzar_error("%s: solo admite f32/f64", ctx);
    size_t total = producto_tensor(entrada);
    size_t* forma = copiar_forma(entrada, ctx);
    LatTensor* out = tensor_reservar_duena(
        forma, entrada->grado, total, entrada->tipo, ctx);
    for (size_t i = 0; i < total; i++)
        tensor_escribir_en_offset(out, i, 1.0);
    return envolver_tensor(out);
}

LatValor lat_tensor_entropia_cruzada(LatValor probabilidades_v,
                                     LatValor objetivos_v) {
    const char* ctx = "tensor.entropia_cruzada";
    LatTensor* probabilidades = tensor_de_valor(probabilidades_v, ctx);
    LatTensor* objetivos = tensor_de_valor(objetivos_v, ctx);
    if (!es_tipo_flotante(probabilidades->tipo))
        lat_lanzar_error("%s: las probabilidades deben ser f32/f64", ctx);

    size_t filas = probabilidades->grado == 1 ? 1 : probabilidades->forma[0];
    size_t columnas = probabilidades->grado == 1
                          ? probabilidades->forma[0]
                          : probabilidades->forma[1];
    if (probabilidades->grado != 1 && probabilidades->grado != 2)
        lat_lanzar_error("%s: se requieren probabilidades 1-D o 2-D", ctx);
    if (filas == 0 || columnas == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);

    int p_contig = tensor_es_contiguo_flag(probabilidades);
    int o_contig = tensor_es_contiguo_flag(objetivos);
    double suma = 0.0;
    if (misma_forma(probabilidades, objetivos)) {
        if (objetivos->tipo != probabilidades->tipo)
            lat_lanzar_error("%s: tipos incompatibles", ctx);
        size_t total = producto_tensor(probabilidades);
        for (size_t i = 0; i < total; i++) {
            double p = tensor_leer_de_offset(
                probabilidades,
                tensor_offset_logico(probabilidades, i, p_contig));
            double y = tensor_leer_de_offset(
                objetivos, tensor_offset_logico(objetivos, i, o_contig));
            if (y != 0.0) {
                if (p <= 0.0)
                    lat_lanzar_error("%s: probabilidad no positiva para objetivo", ctx);
                suma -= y * log(p);
            }
        }
        return lat_numero(suma / (double)filas);
    }
    if (objetivos->grado != 1 || objetivos->forma[0] != filas)
        lat_lanzar_error("%s: los objetivos deben ser indices 1-D de longitud batch", ctx);
    if (objetivos->tipo != LAT_TENSOR_I32 && objetivos->tipo != LAT_TENSOR_I64)
        lat_lanzar_error("%s: los objetivos por indice deben ser i32/i64", ctx);
    for (size_t fila = 0; fila < filas; fila++) {
        double indice = tensor_leer_de_offset(
            objetivos, tensor_offset_logico(objetivos, fila, o_contig));
        if (!isfinite(indice) || indice < 0.0 || indice >= (double)columnas ||
            (double)(size_t)indice != indice)
            lat_lanzar_error("%s: indice de clase fuera de rango o no entero", ctx);
        size_t i = probabilidades->grado == 1
                       ? (size_t)indice
                       : fila * columnas + (size_t)indice;
        double p = tensor_leer_de_offset(
            probabilidades, tensor_offset_logico(probabilidades, i, p_contig));
        if (p <= 0.0)
            lat_lanzar_error("%s: probabilidad no positiva para objetivo", ctx);
        suma -= log(p);
    }
    return lat_numero(suma / (double)filas);
}

/* -------------------------------------------------------------------------
 * Reducciones
 * ---------------------------------------------------------------------- */

/* Reducción: 0 suma_total, 1 media, 2 maximo, 3 minimo. */
static LatValor tensor_reduccion(LatValor a_v, int cual, const char* ctx) {
    LatTensor* a = tensor_de_valor(a_v, ctx);
    if (!es_tipo_flotante(a->tipo)) {
        lat_lanzar_error("%s: las reducciones solo admiten f32/f64", ctx);
        return lat_nulo();
    }
    size_t total = producto_tensor(a);
    if (total == 0 && cual != 0) {
        lat_lanzar_error("%s: no se puede reducir un tensor vacío", ctx);
        return lat_nulo();
    }
    int contig = tensor_es_contiguo_flag(a);
    double acc = 0.0;
    double extremo = 0.0;
    for (size_t i = 0; i < total; i++) {
        double x = tensor_leer_de_offset(a, tensor_offset_logico(a, i, contig));
        if (cual == 0 || cual == 1) acc += x;
        else if (i == 0) extremo = x;
        else if (cual == 2) { if (x > extremo) extremo = x; }
        else { if (x < extremo) extremo = x; }
    }
    if (cual == 0) return lat_numero(acc);
    if (cual == 1) return lat_numero(acc / (double)total);
    return lat_numero(extremo);
}

LatValor lat_tensor_suma_total(LatValor a) {
    return tensor_reduccion(a, 0, "tensor.suma_total");
}

LatValor lat_tensor_media(LatValor a) {
    return tensor_reduccion(a, 1, "tensor.media");
}

LatValor lat_tensor_maximo(LatValor a) {
    return tensor_reduccion(a, 2, "tensor.maximo");
}

LatValor lat_tensor_minimo(LatValor a) {
    return tensor_reduccion(a, 3, "tensor.minimo");
}

/* -------------------------------------------------------------------------
 * Inferencia de transformers (IA8)
 * ---------------------------------------------------------------------- */

static int convertir_id_indice(double v, size_t limite, size_t* out) {
    if (!isfinite(v) || v < 0.0 || !(v < (double)limite)) return 0;
    if (trunc(v) != v) return 0;
    *out = (size_t)v;
    return 1;
}

LatValor lat_tensor_embedding(LatValor pesos_v, LatValor indices_v) {
    const char* ctx = "tensor.embedding";
    LatTensor* pesos = tensor_de_valor(pesos_v, ctx);
    if (!es_tipo_flotante(pesos->tipo))
        lat_lanzar_error("%s: los pesos deben ser f32/f64", ctx);
    if (pesos->grado != 2)
        lat_lanzar_error("%s: los pesos deben ser un tensor 2-D [V, D]", ctx);
    size_t V = pesos->forma[0];
    size_t D = pesos->forma[1];
    if (V == 0 || D == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);

    size_t L = 0;
    size_t* ids = NULL;
    if (indices_v.tipo == LAT_LISTA && indices_v.como.lista) {
        LatLista* l = indices_v.como.lista;
        L = l->longitud;
        if (L == 0)
            lat_lanzar_error("%s: no se admiten secuencias vacias", ctx);
        ids = (size_t*)malloc(L * sizeof(size_t));
        if (!ids) {
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        for (size_t i = 0; i < L; i++) {
            LatValor v = l->datos[i];
            if (v.tipo != LAT_NUMERO || !convertir_id_indice(v.como.numero, V, &ids[i])) {
                free(ids);
                lat_lanzar_error("%s: indice %zu fuera de rango [0, %zu) o no entero",
                                 ctx, i, V);
                return lat_nulo();
            }
        }
    } else if (indices_v.tipo == LAT_TENSOR && indices_v.como.tensor) {
        LatTensor* ind = indices_v.como.tensor;
        if (ind->grado != 1)
            lat_lanzar_error("%s: los indices deben ser un tensor 1-D", ctx);
        if (ind->tipo != LAT_TENSOR_I32 && ind->tipo != LAT_TENSOR_I64)
            lat_lanzar_error("%s: los indices deben ser i32/i64", ctx);
        L = ind->forma[0];
        if (L == 0)
            lat_lanzar_error("%s: no se admiten secuencias vacias", ctx);
        ids = (size_t*)malloc(L * sizeof(size_t));
        if (!ids) {
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        int contig = tensor_es_contiguo_flag(ind);
        for (size_t i = 0; i < L; i++) {
            double v = tensor_leer_de_offset(
                ind, tensor_offset_logico(ind, i, contig));
            if (!convertir_id_indice(v, V, &ids[i])) {
                free(ids);
                lat_lanzar_error("%s: indice %zu fuera de rango [0, %zu) o no entero",
                                 ctx, i, V);
                return lat_nulo();
            }
        }
    } else {
        lat_lanzar_error("%s: los indices deben ser una lista o un tensor 1-D i32/i64", ctx);
        return lat_nulo();
    }

    size_t total = 0;
    if (!multiplicar_sin_lanzar(L, D, &total)) {
        free(ids);
        lat_lanzar_error("%s: la forma resultante desborda el numero de elementos", ctx);
        return lat_nulo();
    }
    size_t* forma = (size_t*)malloc(2 * sizeof(size_t));
    if (!forma) {
        free(ids);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    forma[0] = L;
    forma[1] = D;
    LatTensor* out = tensor_reservar_duena(forma, 2, total, pesos->tipo, ctx);
    if (!out) {
        free(ids);
        return lat_nulo();
    }
    int p_contig = tensor_es_contiguo_flag(pesos);
    for (size_t i = 0; i < L; i++) {
        size_t fila = ids[i] * D;
        for (size_t d = 0; d < D; d++) {
            double x = tensor_leer_de_offset(
                pesos, tensor_offset_logico(pesos, fila + d, p_contig));
            tensor_escribir_en_offset(out, i * D + d, x);
        }
    }
    free(ids);
    return envolver_tensor(out);
}

LatValor lat_tensor_atencion_causal_cache(LatValor q_v, LatValor k_v,
                                          LatValor v_v, LatValor cache_k_v,
                                          LatValor cache_v_v, LatValor pos_inicio_v,
                                          LatValor cabezas_v) {
    const char* ctx = "tensor.atencion_causal_cache";
    LatTensor* q = tensor_de_valor(q_v, ctx);
    LatTensor* k = tensor_de_valor(k_v, ctx);
    LatTensor* v = tensor_de_valor(v_v, ctx);
    LatTensor* cache_k = tensor_de_valor(cache_k_v, ctx);
    LatTensor* cache_v = tensor_de_valor(cache_v_v, ctx);

    if (!es_tipo_flotante(q->tipo) || !es_tipo_flotante(k->tipo) ||
        !es_tipo_flotante(v->tipo) || !es_tipo_flotante(cache_k->tipo) ||
        !es_tipo_flotante(cache_v->tipo))
        lat_lanzar_error("%s: q, k, v y las cache deben ser f32/f64", ctx);
    if (k->tipo != q->tipo || v->tipo != q->tipo ||
        cache_k->tipo != q->tipo || cache_v->tipo != q->tipo)
        lat_lanzar_error("%s: todos los tensores deben tener el mismo tipo", ctx);
    if (q->grado != 2 || k->grado != 2 || v->grado != 2 ||
        cache_k->grado != 2 || cache_v->grado != 2)
        lat_lanzar_error("%s: q, k, v y las cache deben ser tensores 2-D", ctx);
    if (!misma_forma(q, k) || !misma_forma(q, v))
        lat_lanzar_error("%s: q, k y v deben tener la misma forma [L, D]", ctx);
    if (!misma_forma(cache_k, cache_v))
        lat_lanzar_error("%s: cache_k y cache_v deben tener la misma forma [Lmax, D]", ctx);

    size_t L = q->forma[0];
    size_t D = q->forma[1];
    size_t Lmax = cache_k->forma[0];
    size_t Dcache = cache_k->forma[1];
    if (L == 0 || D == 0 || Lmax == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);
    if (Dcache != D)
        lat_lanzar_error("%s: la dimension de las cache (%zu) no coincide con D (%zu)",
                         ctx, Dcache, D);

    size_t pos_inicio = lat_numero_a_tamanio(pos_inicio_v, ctx);
    size_t cabezas = lat_numero_a_tamanio(cabezas_v, ctx);
    if (cabezas == 0)
        lat_lanzar_error("%s: cabezas debe ser un entero positivo", ctx);
    if (D % cabezas != 0)
        lat_lanzar_error("%s: D (%zu) debe ser divisible entre cabezas (%zu)",
                         ctx, D, cabezas);
    if (pos_inicio > Lmax || L > Lmax - pos_inicio)
        lat_lanzar_error("%s: la cache no tiene capacidad para L=%zu en pos_inicio=%zu (Lmax=%zu)",
                         ctx, L, pos_inicio, Lmax);

    if (cache_k->datos == cache_v->datos || cache_k->datos == q->datos ||
        cache_k->datos == k->datos || cache_k->datos == v->datos ||
        cache_v->datos == q->datos || cache_v->datos == k->datos ||
        cache_v->datos == v->datos)
        lat_lanzar_error("%s: la cache no puede compartir almacenamiento con q, k o v", ctx);

    int k_contig = tensor_es_contiguo_flag(k);
    int v_contig = tensor_es_contiguo_flag(v);
    int ck_contig = tensor_es_contiguo_flag(cache_k);
    int cv_contig = tensor_es_contiguo_flag(cache_v);

    size_t total_salida = 0;
    if (!multiplicar_sin_lanzar(L, D, &total_salida)) {
        lat_lanzar_error("%s: la forma resultante desborda el numero de elementos", ctx);
        return lat_nulo();
    }
    double* salida = (double*)malloc(total_salida * sizeof(double));
    double* pesos_at = (double*)malloc(Lmax * sizeof(double));
    if (!salida || !pesos_at) {
        free(salida);
        free(pesos_at);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }

    /* Almacenar K/V de la posicion actual en la cache (antes de atender). */
    for (size_t i = 0; i < L; i++) {
        for (size_t d = 0; d < D; d++) {
            size_t fila_k = tensor_offset_logico(k, i * D + d, k_contig);
            size_t fila_v = tensor_offset_logico(v, i * D + d, v_contig);
            tensor_escribir_en_offset(
                cache_k, tensor_offset_logico(cache_k, (pos_inicio + i) * D + d, ck_contig),
                tensor_leer_de_offset(k, fila_k));
            tensor_escribir_en_offset(
                cache_v, tensor_offset_logico(cache_v, (pos_inicio + i) * D + d, cv_contig),
                tensor_leer_de_offset(v, fila_v));
        }
    }

    const int q_contig = tensor_es_contiguo_flag(q);
    const size_t hd = D / cabezas;
    const double escala = 1.0 / sqrt((double)hd);
    int invalido = 0;

    for (size_t i = 0; i < L && !invalido; i++) {
        size_t p = pos_inicio + i;
        size_t n_claves = p + 1;
        for (size_t h = 0; h < cabezas && !invalido; h++) {
            size_t base_h = h * hd;
            double maximo = 0.0;
            for (size_t j = 0; j < n_claves; j++) {
                double dot = 0.0;
                for (size_t d = 0; d < hd; d++) {
                    double qv = tensor_leer_de_offset(
                        q, tensor_offset_logico(q, i * D + base_h + d, q_contig));
                    double kv = tensor_leer_de_offset(
                        cache_k,
                        tensor_offset_logico(cache_k, j * D + base_h + d, ck_contig));
                    dot += qv * kv;
                }
                if (!isfinite(dot)) { invalido = 1; break; }
                double score = dot * escala;
                pesos_at[j] = score;
                if (j == 0 || score > maximo) maximo = score;
            }
            if (invalido) break;
            double suma = 0.0;
            for (size_t j = 0; j < n_claves; j++) {
                double w = exp(pesos_at[j] - maximo);
                if (!isfinite(w)) { invalido = 1; break; }
                pesos_at[j] = w;
                suma += w;
            }
            if (invalido || !isfinite(suma) || suma <= 0.0) {
                invalido = 1;
                break;
            }
            for (size_t d = 0; d < hd; d++) {
                double acc = 0.0;
                for (size_t j = 0; j < n_claves; j++) {
                    double vv = tensor_leer_de_offset(
                        cache_v,
                        tensor_offset_logico(cache_v, j * D + base_h + d, cv_contig));
                    acc += (pesos_at[j] / suma) * vv;
                }
                if (!isfinite(acc)) { invalido = 1; break; }
                salida[i * D + base_h + d] = acc;
            }
        }
    }
    free(pesos_at);
    if (invalido) {
        free(salida);
        lat_lanzar_error("%s: la atencion produjo valores no finitos", ctx);
        return lat_nulo();
    }

    size_t* forma = (size_t*)malloc(2 * sizeof(size_t));
    if (!forma) {
        free(salida);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    forma[0] = L;
    forma[1] = D;
    LatTensor* out = tensor_reservar_duena(forma, 2, total_salida, q->tipo, ctx);
    if (!out) {
        free(salida);
        return lat_nulo();
    }
    for (size_t i = 0; i < total_salida; i++)
        tensor_escribir_en_offset(out, i, salida[i]);
    free(salida);
    return envolver_tensor(out);
}

/* -------------------------------------------------------------------------
 * Llama / GGUF (IA10): RoPE y atencion causal GQA con cache KV
 * ---------------------------------------------------------------------- */

LatValor lat_tensor_rope(LatValor x_v, LatValor pos_inicio_v, LatValor cabezas_v,
                         LatValor n_rot_v, LatValor base_v) {
    const char* ctx = "tensor.rope";
    LatTensor* x = tensor_de_valor(x_v, ctx);
    if (!es_tipo_flotante(x->tipo))
        lat_lanzar_error("%s: x debe ser f32/f64", ctx);
    if (x->grado != 2)
        lat_lanzar_error("%s: x debe ser un tensor 2-D [L, D]", ctx);
    size_t L = x->forma[0];
    size_t D = x->forma[1];
    if (L == 0 || D == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);

    size_t cabezas = lat_numero_a_tamanio(cabezas_v, ctx);
    if (cabezas == 0)
        lat_lanzar_error("%s: cabezas debe ser un entero positivo", ctx);
    if (D % cabezas != 0)
        lat_lanzar_error("%s: D (%zu) debe ser divisible entre cabezas (%zu)",
                         ctx, D, cabezas);
    size_t hd = D / cabezas;
    size_t n_rot = lat_numero_a_tamanio(n_rot_v, ctx);
    if (n_rot < 2 || n_rot > hd || n_rot % 2 != 0)
        lat_lanzar_error("%s: n_rot debe ser par y estar en [2, %zu]", ctx, hd);
    size_t pos_inicio = lat_numero_a_tamanio(pos_inicio_v, ctx);
    if (base_v.tipo != LAT_NUMERO || !isfinite(base_v.como.numero) ||
        base_v.como.numero <= 0.0)
        lat_lanzar_error("%s: base debe ser un numero finito mayor que cero", ctx);
    double base = base_v.como.numero;
    if (pos_inicio > SIZE_MAX - L)
        lat_lanzar_error("%s: pos_inicio desborda el rango de posiciones", ctx);

    size_t total = 0;
    if (!multiplicar_sin_lanzar(L, D, &total)) {
        lat_lanzar_error("%s: la forma desborda el numero de elementos", ctx);
        return lat_nulo();
    }
    size_t* forma = copiar_forma(x, ctx);
    LatTensor* out = tensor_reservar_duena(forma, 2, total, x->tipo, ctx);
    if (!out) return lat_nulo();

    int contig = tensor_es_contiguo_flag(x);
    for (size_t i = 0; i < total; i++)
        tensor_escribir_en_offset(
            out, i, tensor_leer_de_offset(x, tensor_offset_logico(x, i, contig)));

    size_t half = n_rot / 2;
    for (size_t fila = 0; fila < L; fila++) {
        double pos = (double)(pos_inicio + fila);
        for (size_t c = 0; c < cabezas; c++) {
            size_t base_fila = fila * D + c * hd;
            for (size_t j = 0; j < half; j++) {
                double theta = pos * pow(base, -2.0 * (double)j / (double)n_rot);
                double co = cos(theta);
                double si = sin(theta);
                double x0 = tensor_leer_de_offset(out, base_fila + 2 * j);
                double x1 = tensor_leer_de_offset(out, base_fila + 2 * j + 1);
                tensor_escribir_en_offset(out, base_fila + 2 * j,
                                          x0 * co - x1 * si);
                tensor_escribir_en_offset(out, base_fila + 2 * j + 1,
                                          x0 * si + x1 * co);
            }
        }
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_atencion_causal_gqa_cache(
    LatValor q_v, LatValor k_v, LatValor v_v, LatValor cache_k_v,
    LatValor cache_v_v, LatValor pos_inicio_v, LatValor cabezas_v,
    LatValor cabezas_kv_v) {
    const char* ctx = "tensor.atencion_causal_gqa_cache";
    LatTensor* q = tensor_de_valor(q_v, ctx);
    LatTensor* k = tensor_de_valor(k_v, ctx);
    LatTensor* v = tensor_de_valor(v_v, ctx);
    LatTensor* cache_k = tensor_de_valor(cache_k_v, ctx);
    LatTensor* cache_v = tensor_de_valor(cache_v_v, ctx);

    if (!es_tipo_flotante(q->tipo) || !es_tipo_flotante(k->tipo) ||
        !es_tipo_flotante(v->tipo) || !es_tipo_flotante(cache_k->tipo) ||
        !es_tipo_flotante(cache_v->tipo))
        lat_lanzar_error("%s: q, k, v y las cache deben ser f32/f64", ctx);
    if (k->tipo != q->tipo || v->tipo != q->tipo ||
        cache_k->tipo != q->tipo || cache_v->tipo != q->tipo)
        lat_lanzar_error("%s: todos los tensores deben tener el mismo tipo", ctx);
    if (q->grado != 2 || k->grado != 2 || v->grado != 2 ||
        cache_k->grado != 2 || cache_v->grado != 2)
        lat_lanzar_error("%s: q, k, v y las cache deben ser tensores 2-D", ctx);
    if (k->forma[0] != q->forma[0] || v->forma[0] != q->forma[0])
        lat_lanzar_error("%s: q, k y v deben tener el mismo numero de filas L", ctx);
    if (k->forma[1] != v->forma[1])
        lat_lanzar_error("%s: k y v deben tener la misma dimension Dkv", ctx);
    if (!misma_forma(cache_k, cache_v))
        lat_lanzar_error("%s: cache_k y cache_v deben tener la misma forma [Lmax, Dkv]", ctx);

    size_t L = q->forma[0];
    size_t Dq = q->forma[1];
    size_t Dkv = k->forma[1];
    size_t Lmax = cache_k->forma[0];
    size_t Dcache = cache_k->forma[1];
    if (L == 0 || Dq == 0 || Dkv == 0 || Lmax == 0)
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);
    if (Dcache != Dkv)
        lat_lanzar_error("%s: la dimension de las cache (%zu) no coincide con Dkv (%zu)",
                         ctx, Dcache, Dkv);

    size_t pos_inicio = lat_numero_a_tamanio(pos_inicio_v, ctx);
    size_t cabezas = lat_numero_a_tamanio(cabezas_v, ctx);
    size_t cabezas_kv = lat_numero_a_tamanio(cabezas_kv_v, ctx);
    if (cabezas == 0 || cabezas_kv == 0)
        lat_lanzar_error("%s: cabezas y cabezas_kv deben ser enteros positivos", ctx);
    if (Dq % cabezas != 0 || Dkv % cabezas_kv != 0)
        lat_lanzar_error("%s: Dq y Dkv deben ser divisibles entre sus cabezas", ctx);
    size_t hd = Dq / cabezas;
    if (hd != Dkv / cabezas_kv)
        lat_lanzar_error("%s: la dimension por cabeza de q y de k/v no coincide", ctx);
    if (cabezas % cabezas_kv != 0)
        lat_lanzar_error("%s: cabezas (%zu) debe ser multiplo de cabezas_kv (%zu)",
                         ctx, cabezas, cabezas_kv);
    if (pos_inicio > Lmax || L > Lmax - pos_inicio)
        lat_lanzar_error("%s: la cache no tiene capacidad para L=%zu en pos_inicio=%zu (Lmax=%zu)",
                         ctx, L, pos_inicio, Lmax);

    if (cache_k->datos == cache_v->datos || cache_k->datos == q->datos ||
        cache_k->datos == k->datos || cache_k->datos == v->datos ||
        cache_v->datos == q->datos || cache_v->datos == k->datos ||
        cache_v->datos == v->datos)
        lat_lanzar_error("%s: la cache no puede compartir almacenamiento con q, k o v", ctx);

    int k_contig = tensor_es_contiguo_flag(k);
    int v_contig = tensor_es_contiguo_flag(v);
    int ck_contig = tensor_es_contiguo_flag(cache_k);
    int cv_contig = tensor_es_contiguo_flag(cache_v);
    int q_contig = tensor_es_contiguo_flag(q);

    size_t total_salida = 0;
    if (!multiplicar_sin_lanzar(L, Dq, &total_salida)) {
        lat_lanzar_error("%s: la forma resultante desborda el numero de elementos", ctx);
        return lat_nulo();
    }
    double* salida = (double*)malloc(total_salida * sizeof(double));
    double* pesos_at = (double*)malloc(Lmax * sizeof(double));
    if (!salida || !pesos_at) {
        free(salida);
        free(pesos_at);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }

    /* Almacenar K/V de la posicion actual en la cache (antes de atender). */
    for (size_t i = 0; i < L; i++) {
        for (size_t d = 0; d < Dkv; d++) {
            size_t fila_k = tensor_offset_logico(k, i * Dkv + d, k_contig);
            size_t fila_v = tensor_offset_logico(v, i * Dkv + d, v_contig);
            tensor_escribir_en_offset(
                cache_k, tensor_offset_logico(cache_k, (pos_inicio + i) * Dkv + d, ck_contig),
                tensor_leer_de_offset(k, fila_k));
            tensor_escribir_en_offset(
                cache_v, tensor_offset_logico(cache_v, (pos_inicio + i) * Dkv + d, cv_contig),
                tensor_leer_de_offset(v, fila_v));
        }
    }

    const double escala = 1.0 / sqrt((double)hd);
    const size_t repeticiones = cabezas / cabezas_kv;
    int invalido = 0;

    for (size_t i = 0; i < L && !invalido; i++) {
        size_t p = pos_inicio + i;
        size_t n_claves = p + 1;
        for (size_t h = 0; h < cabezas && !invalido; h++) {
            size_t kvh = h / repeticiones;
            size_t base_q = h * hd;
            size_t base_kv = kvh * hd;
            double maximo = 0.0;
            for (size_t j = 0; j < n_claves; j++) {
                double dot = 0.0;
                for (size_t d = 0; d < hd; d++) {
                    double qv = tensor_leer_de_offset(
                        q, tensor_offset_logico(q, i * Dq + base_q + d, q_contig));
                    double kv = tensor_leer_de_offset(
                        cache_k,
                        tensor_offset_logico(cache_k, j * Dkv + base_kv + d, ck_contig));
                    dot += qv * kv;
                }
                if (!isfinite(dot)) { invalido = 1; break; }
                double score = dot * escala;
                pesos_at[j] = score;
                if (j == 0 || score > maximo) maximo = score;
            }
            if (invalido) break;
            double suma = 0.0;
            for (size_t j = 0; j < n_claves; j++) {
                double w = exp(pesos_at[j] - maximo);
                if (!isfinite(w)) { invalido = 1; break; }
                pesos_at[j] = w;
                suma += w;
            }
            if (invalido || !isfinite(suma) || suma <= 0.0) {
                invalido = 1;
                break;
            }
            for (size_t d = 0; d < hd; d++) {
                double acc = 0.0;
                for (size_t j = 0; j < n_claves; j++) {
                    double vv = tensor_leer_de_offset(
                        cache_v,
                        tensor_offset_logico(cache_v, j * Dkv + base_kv + d, cv_contig));
                    acc += (pesos_at[j] / suma) * vv;
                }
                if (!isfinite(acc)) { invalido = 1; break; }
                salida[i * Dq + base_q + d] = acc;
            }
        }
    }
    free(pesos_at);
    if (invalido) {
        free(salida);
        lat_lanzar_error("%s: la atencion produjo valores no finitos", ctx);
        return lat_nulo();
    }

    size_t* forma = (size_t*)malloc(2 * sizeof(size_t));
    if (!forma) {
        free(salida);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    forma[0] = L;
    forma[1] = Dq;
    LatTensor* out = tensor_reservar_duena(forma, 2, total_salida, q->tipo, ctx);
    if (!out) {
        free(salida);
        return lat_nulo();
    }
    for (size_t i = 0; i < total_salida; i++)
        tensor_escribir_en_offset(out, i, salida[i]);
    free(salida);
    return envolver_tensor(out);
}

LatValor lat_tensor_rmsnorm(LatValor x_v, LatValor peso_v, LatValor eps_v) {
    const char* ctx = "tensor.rmsnorm";
    LatTensor* x = tensor_de_valor(x_v, ctx);
    LatTensor* peso = tensor_de_valor(peso_v, ctx);
    if (!es_tipo_flotante(x->tipo) || !es_tipo_flotante(peso->tipo))
        lat_lanzar_error("%s: solo admite f32/f64", ctx);
    if (x->tipo != peso->tipo)
        lat_lanzar_error("%s: x y peso deben tener el mismo tipo", ctx);
    if (x->grado < 1)
        lat_lanzar_error("%s: x debe tener grado >= 1", ctx);
    if (peso->grado != 1)
        lat_lanzar_error("%s: peso debe ser un tensor 1-D [D]", ctx);
    size_t D = x->forma[x->grado - 1];
    if (D == 0 || peso->forma[0] != D)
        lat_lanzar_error("%s: la ultima dimension de x (%zu) debe coincidir con peso (%zu)",
                         ctx, D, peso->forma[0]);
    if (eps_v.tipo != LAT_NUMERO || !isfinite(eps_v.como.numero) ||
        eps_v.como.numero <= 0.0)
        lat_lanzar_error("%s: eps debe ser un numero finito mayor que cero", ctx);

    size_t total = producto_tensor(x);
    if (total == 0)
        lat_lanzar_error("%s: no se admiten tensores vacios", ctx);
    size_t filas = total / D;
    double* valores = (double*)malloc(total * sizeof(double));
    if (!valores) {
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    int x_contig = tensor_es_contiguo_flag(x);
    int p_contig = tensor_es_contiguo_flag(peso);
    double eps = eps_v.como.numero;
    int invalido = 0;
    for (size_t fila = 0; fila < filas && !invalido; fila++) {
        size_t base = fila * D;
        double suma = 0.0;
        for (size_t d = 0; d < D; d++) {
            double xv = tensor_leer_de_offset(
                x, tensor_offset_logico(x, base + d, x_contig));
            if (!isfinite(xv)) { invalido = 1; break; }
            suma += xv * xv;
        }
        if (invalido) break;
        double media = suma / (double)D;
        double inv = 1.0 / sqrt(media + eps);
        if (!isfinite(inv) || inv <= 0.0) { invalido = 1; break; }
        for (size_t d = 0; d < D; d++) {
            double xv = tensor_leer_de_offset(
                x, tensor_offset_logico(x, base + d, x_contig));
            double pv = tensor_leer_de_offset(
                peso, tensor_offset_logico(peso, d, p_contig));
            double y = xv * inv * pv;
            if (!isfinite(y)) { invalido = 1; break; }
            valores[base + d] = y;
        }
    }
    if (invalido) {
        free(valores);
        lat_lanzar_error("%s: la normalizacion produjo valores no finitos", ctx);
        return lat_nulo();
    }
    size_t* forma = copiar_forma(x, ctx);
    LatTensor* out = tensor_reservar_duena(
        forma, x->grado, total, x->tipo, ctx);
    if (!out) {
        free(valores);
        return lat_nulo();
    }
    for (size_t i = 0; i < total; i++) tensor_escribir_en_offset(out, i, valores[i]);
    free(valores);
    return envolver_tensor(out);
}

/* -------------------------------------------------------------------------
 * Retropropagación de un transformer (IA9)
 * ---------------------------------------------------------------------- */

/* Gradiente de una operación binaria con broadcasting v1 (mismas reglas que
 * sumar/multiplicar): op 0 = suma (factor 1), op 2 = producto (factor = otro).
 * lado 0 devuelve el gradiente respecto de A; lado 1 respecto de B. */
static LatValor tensor_binaria_retro(LatValor a_v, LatValor b_v,
                                      LatValor grad_v, int op, int lado,
                                      const char* ctx) {
    int a_es_tensor = (a_v.tipo == LAT_TENSOR);
    int b_es_tensor = (b_v.tipo == LAT_TENSOR);
    if (!a_es_tensor && !b_es_tensor) {
        lat_lanzar_error("%s: se esperaba al menos un tensor", ctx);
        return lat_nulo();
    }

    int lado_es_tensor = lado == 0 ? a_es_tensor : b_es_tensor;
    LatValor lado_v = lado == 0 ? a_v : b_v;
    LatValor otro_v = lado == 0 ? b_v : a_v;

    if (!lado_es_tensor) {
        /* El lado pedido es un escalar: su gradiente es un número. */
        if (lado_v.tipo != LAT_NUMERO || !isfinite(lado_v.como.numero)) {
            lat_lanzar_error("%s: el escalar debe ser un número finito", ctx);
            return lat_nulo();
        }
        const LatTensor* otro = tensor_de_valor(otro_v, ctx);
        if (!es_tipo_flotante(otro->tipo)) {
            lat_lanzar_error("%s: las operaciones aritméticas solo admiten f32/f64", ctx);
            return lat_nulo();
        }
        const LatTensor* grad = tensor_de_valor(grad_v, ctx);
        if (grad->tipo != otro->tipo) {
            lat_lanzar_error("%s: tipos incompatibles (%s y %s)", ctx,
                             nombre_tipo_tensor(otro->tipo),
                             nombre_tipo_tensor(grad->tipo));
            return lat_nulo();
        }
        if (!misma_forma(otro, grad))
            lat_lanzar_error("%s: el gradiente debe tener la forma del tensor", ctx);
        size_t total = producto_tensor(otro);
        int o_contig = tensor_es_contiguo_flag(otro);
        int g_contig = tensor_es_contiguo_flag(grad);
        double suma = 0.0;
        for (size_t i = 0; i < total; i++) {
            double factor = 1.0;
            if (op == 2)
                factor = tensor_leer_de_offset(
                    otro, tensor_offset_logico(otro, i, o_contig));
            double g = tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, i, g_contig));
            suma += factor * g;
        }
        return lat_numero(suma);
    }

    const LatTensor* req = tensor_de_valor(lado_v, ctx);
    if (!es_tipo_flotante(req->tipo)) {
        lat_lanzar_error("%s: las operaciones aritméticas solo admiten f32/f64", ctx);
        return lat_nulo();
    }

    const LatTensor* otro = NULL;
    double otro_escalar = 0.0;
    if (otro_v.tipo == LAT_TENSOR) {
        otro = tensor_de_valor(otro_v, ctx);
        if (!es_tipo_flotante(otro->tipo)) {
            lat_lanzar_error("%s: las operaciones aritméticas solo admiten f32/f64", ctx);
            return lat_nulo();
        }
        if (otro->tipo != req->tipo) {
            lat_lanzar_error("%s: tipos incompatibles (%s y %s)", ctx,
                             nombre_tipo_tensor(req->tipo),
                             nombre_tipo_tensor(otro->tipo));
            return lat_nulo();
        }
    } else {
        if (otro_v.tipo != LAT_NUMERO || !isfinite(otro_v.como.numero)) {
            lat_lanzar_error("%s: el escalar debe ser un número finito", ctx);
            return lat_nulo();
        }
        otro_escalar = otro_v.como.numero;
    }

    const LatTensor* base = req;
    int req_fila = 0;
    int otro_fila = 0;
    if (otro) {
        if (misma_forma(req, otro)) {
            base = req;
        } else if (otro->grado == 1 && req->grado >= 1 &&
                   otro->forma[0] == req->forma[req->grado - 1]) {
            base = req;
            otro_fila = 1;
        } else if (req->grado == 1 && otro->grado >= 1 &&
                   req->forma[0] == otro->forma[otro->grado - 1]) {
            base = otro;
            req_fila = 1;
        } else {
            char fr[128], fo[128];
            formatear_forma(req, fr, sizeof(fr));
            formatear_forma(otro, fo, sizeof(fo));
            lat_lanzar_error("%s: formas incompatibles para broadcasting: %s y %s "
                             "(se requiere misma forma, escalar o vector de la última dimensión)",
                             ctx, fr, fo);
            return lat_nulo();
        }
    }

    const LatTensor* grad = tensor_de_valor(grad_v, ctx);
    if (grad->tipo != req->tipo) {
        lat_lanzar_error("%s: tipos incompatibles (%s y %s)", ctx,
                         nombre_tipo_tensor(req->tipo),
                         nombre_tipo_tensor(grad->tipo));
        return lat_nulo();
    }
    if (!misma_forma(grad, base)) {
        char fg[128], fb[128];
        formatear_forma(grad, fg, sizeof(fg));
        formatear_forma(base, fb, sizeof(fb));
        lat_lanzar_error("%s: la forma del gradiente %s no coincide con la salida %s",
                         ctx, fg, fb);
        return lat_nulo();
    }

    size_t total = producto_tensor(base);
    size_t total_req = producto_tensor(req);
    size_t* forma = copiar_forma(req, ctx);
    LatTensor* out = tensor_reservar_duena(forma, req->grado, total_req,
                                           req->tipo, ctx);
    if (!out) return lat_nulo();

    int otro_contig = otro ? tensor_es_contiguo_flag(otro) : 0;
    int grad_contig = tensor_es_contiguo_flag(grad);
    size_t ultima = base->grado ? base->forma[base->grado - 1] : 1;

    for (size_t i = 0; i < total; i++) {
        double g = tensor_leer_de_offset(
            grad, tensor_offset_logico(grad, i, grad_contig));
        double factor = 1.0;
        if (op == 2) {
            if (!otro) {
                factor = otro_escalar;
            } else {
                size_t io = otro_fila ? (i % ultima) : i;
                factor = tensor_leer_de_offset(
                    otro, tensor_offset_logico(otro, io, otro_contig));
            }
        }
        double contrib = factor * g;
        if (req_fila) {
            size_t io = i % ultima;
            double actual = tensor_leer_de_offset(out, io);
            tensor_escribir_en_offset(out, io, actual + contrib);
        } else {
            tensor_escribir_en_offset(out, i, contrib);
        }
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_sumar_retro_a(LatValor a, LatValor b, LatValor grad) {
    return tensor_binaria_retro(a, b, grad, 0, 0, "tensor.sumar_retro_a");
}

LatValor lat_tensor_sumar_retro_b(LatValor a, LatValor b, LatValor grad) {
    return tensor_binaria_retro(a, b, grad, 0, 1, "tensor.sumar_retro_b");
}

LatValor lat_tensor_multiplicar_retro_a(LatValor a, LatValor b, LatValor grad) {
    return tensor_binaria_retro(a, b, grad, 2, 0, "tensor.multiplicar_retro_a");
}

LatValor lat_tensor_multiplicar_retro_b(LatValor a, LatValor b, LatValor grad) {
    return tensor_binaria_retro(a, b, grad, 2, 1, "tensor.multiplicar_retro_b");
}

LatValor lat_tensor_sumar_filas(LatValor t_v) {
    const char* ctx = "tensor.sumar_filas";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    if (!es_tipo_flotante(t->tipo)) {
        lat_lanzar_error("%s: solo admite f32/f64", ctx);
        return lat_nulo();
    }
    if (t->grado < 1) {
        lat_lanzar_error("%s: se requiere un tensor de grado >= 1", ctx);
        return lat_nulo();
    }
    size_t D = t->forma[t->grado - 1];
    size_t total = producto_tensor(t);
    size_t* forma = (size_t*)malloc(sizeof(size_t));
    if (!forma) {
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    forma[0] = D;
    LatTensor* out = tensor_reservar_duena(forma, 1, D, t->tipo, ctx);
    if (!out) return lat_nulo();
    if (D == 0) return envolver_tensor(out);
    int contig = tensor_es_contiguo_flag(t);
    for (size_t i = 0; i < total; i++) {
        double x = tensor_leer_de_offset(
            t, tensor_offset_logico(t, i, contig));
        size_t col = i % D;
        double actual = tensor_leer_de_offset(out, col);
        tensor_escribir_en_offset(out, col, actual + x);
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_embedding_retro(LatValor pesos_v, LatValor indices_v,
                                    LatValor grad_v) {
    const char* ctx = "tensor.embedding_retro";
    LatTensor* pesos = tensor_de_valor(pesos_v, ctx);
    if (!es_tipo_flotante(pesos->tipo)) {
        lat_lanzar_error("%s: los pesos deben ser f32/f64", ctx);
        return lat_nulo();
    }
    if (pesos->grado != 2) {
        lat_lanzar_error("%s: los pesos deben ser un tensor 2-D [V, D]", ctx);
        return lat_nulo();
    }
    size_t V = pesos->forma[0];
    size_t D = pesos->forma[1];
    if (V == 0 || D == 0) {
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);
        return lat_nulo();
    }
    LatTensor* grad = tensor_de_valor(grad_v, ctx);
    if (grad->tipo != pesos->tipo) {
        lat_lanzar_error("%s: tipos incompatibles (%s y %s)", ctx,
                         nombre_tipo_tensor(pesos->tipo),
                         nombre_tipo_tensor(grad->tipo));
        return lat_nulo();
    }
    if (grad->grado != 2 || grad->forma[1] != D) {
        lat_lanzar_error("%s: el gradiente debe ser un tensor 2-D [L, D]", ctx);
        return lat_nulo();
    }

    size_t L = 0;
    size_t* ids = NULL;
    if (indices_v.tipo == LAT_LISTA && indices_v.como.lista) {
        LatLista* l = indices_v.como.lista;
        L = l->longitud;
        if (L == 0) {
            lat_lanzar_error("%s: no se admiten secuencias vacias", ctx);
            return lat_nulo();
        }
        ids = (size_t*)malloc(L * sizeof(size_t));
        if (!ids) {
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        for (size_t i = 0; i < L; i++) {
            LatValor v = l->datos[i];
            if (v.tipo != LAT_NUMERO || !convertir_id_indice(v.como.numero, V, &ids[i])) {
                free(ids);
                lat_lanzar_error("%s: indice %zu fuera de rango [0, %zu) o no entero",
                                 ctx, i, V);
                return lat_nulo();
            }
        }
    } else if (indices_v.tipo == LAT_TENSOR && indices_v.como.tensor) {
        LatTensor* ind = indices_v.como.tensor;
        if (ind->grado != 1) {
            lat_lanzar_error("%s: los indices deben ser un tensor 1-D", ctx);
            return lat_nulo();
        }
        if (ind->tipo != LAT_TENSOR_I32 && ind->tipo != LAT_TENSOR_I64) {
            lat_lanzar_error("%s: los indices deben ser i32/i64", ctx);
            return lat_nulo();
        }
        L = ind->forma[0];
        if (L == 0) {
            lat_lanzar_error("%s: no se admiten secuencias vacias", ctx);
            return lat_nulo();
        }
        ids = (size_t*)malloc(L * sizeof(size_t));
        if (!ids) {
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        int contig = tensor_es_contiguo_flag(ind);
        for (size_t i = 0; i < L; i++) {
            double v = tensor_leer_de_offset(
                ind, tensor_offset_logico(ind, i, contig));
            if (!convertir_id_indice(v, V, &ids[i])) {
                free(ids);
                lat_lanzar_error("%s: indice %zu fuera de rango [0, %zu) o no entero",
                                 ctx, i, V);
                return lat_nulo();
            }
        }
    } else {
        lat_lanzar_error("%s: los indices deben ser una lista o un tensor 1-D i32/i64", ctx);
        return lat_nulo();
    }
    if (grad->forma[0] != L) {
        free(ids);
        lat_lanzar_error("%s: la primera dimension del gradiente (%zu) debe ser L (%zu)",
                         ctx, grad->forma[0], L);
        return lat_nulo();
    }

    size_t total = 0;
    if (!multiplicar_sin_lanzar(V, D, &total)) {
        free(ids);
        lat_lanzar_error("%s: la forma resultante desborda el numero de elementos", ctx);
        return lat_nulo();
    }
    size_t* forma = copiar_forma(pesos, ctx);
    LatTensor* out = tensor_reservar_duena(forma, 2, total, pesos->tipo, ctx);
    if (!out) {
        free(ids);
        return lat_nulo();
    }
    int g_contig = tensor_es_contiguo_flag(grad);
    for (size_t i = 0; i < L; i++) {
        size_t fila = ids[i] * D;
        for (size_t d = 0; d < D; d++) {
            double g = tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, i * D + d, g_contig));
            double actual = tensor_leer_de_offset(out, fila + d);
            tensor_escribir_en_offset(out, fila + d, actual + g);
        }
    }
    free(ids);
    return envolver_tensor(out);
}

LatValor lat_tensor_rebanar_retro(LatValor t_v, LatValor inicio_v,
                                  LatValor grad_v) {
    const char* ctx = "tensor.rebanar_retro";
    LatTensor* t = tensor_de_valor(t_v, ctx);
    if (t->grado != 2) {
        lat_lanzar_error("%s: se requiere un tensor 2-D de referencia [N, D]", ctx);
        return lat_nulo();
    }
    size_t N = t->forma[0];
    size_t D = t->forma[1];
    size_t inicio = lat_numero_a_tamanio(inicio_v, ctx);
    LatTensor* grad = tensor_de_valor(grad_v, ctx);
    if (grad->tipo != t->tipo) {
        lat_lanzar_error("%s: tipos incompatibles (%s y %s)", ctx,
                         nombre_tipo_tensor(t->tipo),
                         nombre_tipo_tensor(grad->tipo));
        return lat_nulo();
    }
    if (grad->grado != 2) {
        lat_lanzar_error("%s: el gradiente debe ser un tensor 2-D [L, D]", ctx);
        return lat_nulo();
    }
    if (grad->forma[1] != D) {
        lat_lanzar_error("%s: la segunda dimension del gradiente (%zu) debe ser D (%zu)",
                         ctx, grad->forma[1], D);
        return lat_nulo();
    }
    size_t L = grad->forma[0];
    if (inicio > N || L > N - inicio) {
        lat_lanzar_error("%s: el rango [%zu, %zu) no cabe en N (%zu)",
                         ctx, inicio, inicio + L, N);
        return lat_nulo();
    }
    size_t total = 0;
    if (!multiplicar_sin_lanzar(N, D, &total)) {
        lat_lanzar_error("%s: la forma resultante desborda el numero de elementos", ctx);
        return lat_nulo();
    }
    size_t* forma = copiar_forma(t, ctx);
    LatTensor* out = tensor_reservar_duena(forma, 2, total, t->tipo, ctx);
    if (!out) return lat_nulo();
    int g_contig = tensor_es_contiguo_flag(grad);
    for (size_t i = 0; i < L; i++) {
        for (size_t d = 0; d < D; d++) {
            double v = tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, i * D + d, g_contig));
            tensor_escribir_en_offset(out, (inicio + i) * D + d, v);
        }
    }
    return envolver_tensor(out);
}

LatValor lat_tensor_rmsnorm_retro(LatValor x_v, LatValor peso_v,
                                  LatValor grad_v, LatValor eps_v) {
    const char* ctx = "tensor.rmsnorm_retro";
    LatTensor* x = tensor_de_valor(x_v, ctx);
    LatTensor* peso = tensor_de_valor(peso_v, ctx);
    if (!es_tipo_flotante(x->tipo) || !es_tipo_flotante(peso->tipo)) {
        lat_lanzar_error("%s: solo admite f32/f64", ctx);
        return lat_nulo();
    }
    if (x->tipo != peso->tipo) {
        lat_lanzar_error("%s: x y peso deben tener el mismo tipo", ctx);
        return lat_nulo();
    }
    if (x->grado < 1) {
        lat_lanzar_error("%s: x debe tener grado >= 1", ctx);
        return lat_nulo();
    }
    if (peso->grado != 1) {
        lat_lanzar_error("%s: peso debe ser un tensor 1-D [D]", ctx);
        return lat_nulo();
    }
    size_t D = x->forma[x->grado - 1];
    if (D == 0 || peso->forma[0] != D) {
        lat_lanzar_error("%s: la ultima dimension de x (%zu) debe coincidir con peso (%zu)",
                         ctx, D, peso->forma[0]);
        return lat_nulo();
    }
    LatTensor* grad = tensor_de_valor(grad_v, ctx);
    if (grad->tipo != x->tipo) {
        lat_lanzar_error("%s: tipos incompatibles (%s y %s)", ctx,
                         nombre_tipo_tensor(x->tipo),
                         nombre_tipo_tensor(grad->tipo));
        return lat_nulo();
    }
    if (!misma_forma(x, grad)) {
        lat_lanzar_error("%s: el gradiente debe tener la misma forma que x", ctx);
        return lat_nulo();
    }
    if (eps_v.tipo != LAT_NUMERO || !isfinite(eps_v.como.numero) ||
        eps_v.como.numero <= 0.0) {
        lat_lanzar_error("%s: eps debe ser un numero finito mayor que cero", ctx);
        return lat_nulo();
    }
    size_t total = producto_tensor(x);
    if (total == 0) {
        lat_lanzar_error("%s: no se admiten tensores vacios", ctx);
        return lat_nulo();
    }
    size_t filas = total / D;

    size_t* forma_dx = copiar_forma(x, ctx);
    LatTensor* out_dx = tensor_reservar_duena(forma_dx, x->grado, total,
                                               x->tipo, ctx);
    if (!out_dx) return lat_nulo();
    size_t* forma_dp = copiar_forma(peso, ctx);
    LatTensor* out_dp = tensor_reservar_duena(forma_dp, 1, D, peso->tipo, ctx);
    if (!out_dp) return lat_nulo();

    int x_contig = tensor_es_contiguo_flag(x);
    int p_contig = tensor_es_contiguo_flag(peso);
    int g_contig = tensor_es_contiguo_flag(grad);
    double eps = eps_v.como.numero;
    for (size_t fila = 0; fila < filas; fila++) {
        size_t base = fila * D;
        double suma = 0.0;
        for (size_t d = 0; d < D; d++) {
            double xv = tensor_leer_de_offset(
                x, tensor_offset_logico(x, base + d, x_contig));
            suma += xv * xv;
        }
        double inv = 1.0 / sqrt(suma / (double)D + eps);
        double suma_gpx = 0.0;
        for (size_t d = 0; d < D; d++) {
            double xv = tensor_leer_de_offset(
                x, tensor_offset_logico(x, base + d, x_contig));
            double pv = tensor_leer_de_offset(
                peso, tensor_offset_logico(peso, d, p_contig));
            double gv = tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, base + d, g_contig));
            suma_gpx += gv * pv * xv;
        }
        double coef = inv * inv * inv * suma_gpx / (double)D;
        for (size_t d = 0; d < D; d++) {
            double xv = tensor_leer_de_offset(
                x, tensor_offset_logico(x, base + d, x_contig));
            double pv = tensor_leer_de_offset(
                peso, tensor_offset_logico(peso, d, p_contig));
            double gv = tensor_leer_de_offset(
                grad, tensor_offset_logico(grad, base + d, g_contig));
            double dx = inv * gv * pv - xv * coef;
            tensor_escribir_en_offset(out_dx, base + d, dx);
            double dp_actual = tensor_leer_de_offset(out_dp, d);
            tensor_escribir_en_offset(out_dp, d,
                                      dp_actual + gv * xv * inv);
        }
    }
    LatValor resultados[2];
    resultados[0] = envolver_tensor(out_dx);
    resultados[1] = envolver_tensor(out_dp);
    return lat_lista_de_args(2, resultados);
}

LatValor lat_tensor_atencion_causal_retro(LatValor q_v, LatValor k_v,
                                          LatValor v_v, LatValor grad_v,
                                          LatValor cabezas_v) {
    const char* ctx = "tensor.atencion_causal_retro";
    LatTensor* q = tensor_de_valor(q_v, ctx);
    LatTensor* k = tensor_de_valor(k_v, ctx);
    LatTensor* v = tensor_de_valor(v_v, ctx);
    LatTensor* grad = tensor_de_valor(grad_v, ctx);
    if (!es_tipo_flotante(q->tipo) || !es_tipo_flotante(k->tipo) ||
        !es_tipo_flotante(v->tipo) || !es_tipo_flotante(grad->tipo)) {
        lat_lanzar_error("%s: q, k, v y grad deben ser f32/f64", ctx);
        return lat_nulo();
    }
    if (k->tipo != q->tipo || v->tipo != q->tipo || grad->tipo != q->tipo) {
        lat_lanzar_error("%s: todos los tensores deben tener el mismo tipo", ctx);
        return lat_nulo();
    }
    if (q->grado != 2 || k->grado != 2 || v->grado != 2 || grad->grado != 2) {
        lat_lanzar_error("%s: q, k, v y grad deben ser tensores 2-D", ctx);
        return lat_nulo();
    }
    if (!misma_forma(q, k) || !misma_forma(q, v)) {
        lat_lanzar_error("%s: q, k y v deben tener la misma forma [L, D]", ctx);
        return lat_nulo();
    }
    if (!misma_forma(q, grad)) {
        lat_lanzar_error("%s: grad debe tener la misma forma que q [L, D]", ctx);
        return lat_nulo();
    }
    size_t L = q->forma[0];
    size_t D = q->forma[1];
    if (L == 0 || D == 0) {
        lat_lanzar_error("%s: no se admiten dimensiones vacias", ctx);
        return lat_nulo();
    }
    size_t cabezas = lat_numero_a_tamanio(cabezas_v, ctx);
    if (cabezas == 0) {
        lat_lanzar_error("%s: cabezas debe ser un entero positivo", ctx);
        return lat_nulo();
    }
    if (D % cabezas != 0) {
        lat_lanzar_error("%s: D (%zu) debe ser divisible entre cabezas (%zu)",
                         ctx, D, cabezas);
        return lat_nulo();
    }
    size_t total = 0;
    if (!multiplicar_sin_lanzar(L, D, &total) ||
        total > ((size_t)-1) / sizeof(double)) {
        lat_lanzar_error("%s: la forma resultante desborda el numero de elementos", ctx);
        return lat_nulo();
    }

    double* dq = (double*)calloc(total, sizeof(double));
    double* dk = (double*)calloc(total, sizeof(double));
    double* dv = (double*)calloc(total, sizeof(double));
    double* w = (double*)malloc(L * sizeof(double));
    double* da = (double*)malloc(L * sizeof(double));
    if (!dq || !dk || !dv || !w || !da) {
        free(dq); free(dk); free(dv); free(w); free(da);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }

    int q_contig = tensor_es_contiguo_flag(q);
    int k_contig = tensor_es_contiguo_flag(k);
    int v_contig = tensor_es_contiguo_flag(v);
    int g_contig = tensor_es_contiguo_flag(grad);
    size_t hd = D / cabezas;
    double escala = 1.0 / sqrt((double)hd);
    int invalido = 0;

    for (size_t i = 0; i < L && !invalido; i++) {
        for (size_t h = 0; h < cabezas && !invalido; h++) {
            size_t base_h = h * hd;
            double maximo = -DBL_MAX;
            for (size_t j = 0; j <= i; j++) {
                double dot = 0.0;
                for (size_t d = 0; d < hd; d++) {
                    double qv = tensor_leer_de_offset(
                        q, tensor_offset_logico(q, i * D + base_h + d, q_contig));
                    double kv = tensor_leer_de_offset(
                        k, tensor_offset_logico(k, j * D + base_h + d, k_contig));
                    dot += qv * kv;
                }
                if (!isfinite(dot)) { invalido = 1; break; }
                double score = dot * escala;
                w[j] = score;
                if (j == 0 || score > maximo) maximo = score;
            }
            if (invalido) break;
            double suma = 0.0;
            for (size_t j = 0; j <= i; j++) {
                double e = exp(w[j] - maximo);
                if (!isfinite(e)) { invalido = 1; break; }
                w[j] = e;
                suma += e;
            }
            if (invalido || !isfinite(suma) || suma <= 0.0) {
                invalido = 1;
                break;
            }
            for (size_t j = 0; j <= i; j++) w[j] /= suma;

            double dot_out_g = 0.0;
            for (size_t j = 0; j <= i; j++) {
                double acc = 0.0;
                for (size_t d = 0; d < hd; d++) {
                    double vv = tensor_leer_de_offset(
                        v, tensor_offset_logico(v, j * D + base_h + d, v_contig));
                    double gv = tensor_leer_de_offset(
                        grad, tensor_offset_logico(grad, i * D + base_h + d, g_contig));
                    acc += vv * gv;
                }
                if (!isfinite(acc)) { invalido = 1; break; }
                da[j] = acc;
                dot_out_g += w[j] * acc;
            }
            if (invalido) break;
            if (!isfinite(dot_out_g)) { invalido = 1; break; }
            for (size_t j = 0; j <= i; j++)
                da[j] = escala * w[j] * (da[j] - dot_out_g);

            for (size_t d = 0; d < hd && !invalido; d++) {
                double qi = tensor_leer_de_offset(
                    q, tensor_offset_logico(q, i * D + base_h + d, q_contig));
                double gi = tensor_leer_de_offset(
                    grad, tensor_offset_logico(grad, i * D + base_h + d, g_contig));
                double acum_dq = 0.0;
                for (size_t j = 0; j <= i; j++) {
                    double kj = tensor_leer_de_offset(
                        k, tensor_offset_logico(k, j * D + base_h + d, k_contig));
                    double factor = da[j];
                    acum_dq += factor * kj;
                    size_t idx_j = j * D + base_h + d;
                    dk[idx_j] += factor * qi;
                    dv[idx_j] += w[j] * gi;
                    if (!isfinite(acum_dq) || !isfinite(dk[idx_j]) ||
                        !isfinite(dv[idx_j])) {
                        invalido = 1;
                        break;
                    }
                }
                if (invalido) break;
                dq[i * D + base_h + d] += acum_dq;
                if (!isfinite(dq[i * D + base_h + d])) {
                    invalido = 1;
                    break;
                }
            }
        }
    }
    free(w);
    free(da);
    if (invalido) {
        free(dq); free(dk); free(dv);
        lat_lanzar_error("%s: el gradiente produjo valores no finitos", ctx);
        return lat_nulo();
    }

    size_t* forma_dq = copiar_forma(q, ctx);
    LatTensor* out_dq = tensor_reservar_duena(forma_dq, 2, total, q->tipo, ctx);
    if (!out_dq) {
        free(dq); free(dk); free(dv);
        return lat_nulo();
    }
    size_t* forma_dk = copiar_forma(q, ctx);
    LatTensor* out_dk = tensor_reservar_duena(forma_dk, 2, total, q->tipo, ctx);
    if (!out_dk) {
        free(dq); free(dk); free(dv);
        return lat_nulo();
    }
    size_t* forma_dv = copiar_forma(q, ctx);
    LatTensor* out_dv = tensor_reservar_duena(forma_dv, 2, total, q->tipo, ctx);
    if (!out_dv) {
        free(dq); free(dk); free(dv);
        return lat_nulo();
    }
    for (size_t i = 0; i < total; i++) {
        tensor_escribir_en_offset(out_dq, i, dq[i]);
        tensor_escribir_en_offset(out_dk, i, dk[i]);
        tensor_escribir_en_offset(out_dv, i, dv[i]);
    }
    free(dq); free(dk); free(dv);
    LatValor resultados[3];
    resultados[0] = envolver_tensor(out_dq);
    resultados[1] = envolver_tensor(out_dk);
    resultados[2] = envolver_tensor(out_dv);
    return lat_lista_de_args(3, resultados);
}

LatValor lat_tensor_argmax(LatValor a_v) {
    const char* ctx = "tensor.argmax";
    LatTensor* a = tensor_de_valor(a_v, ctx);
    if (!es_tipo_flotante(a->tipo))
        lat_lanzar_error("%s: solo admite f32/f64", ctx);
    size_t total = producto_tensor(a);
    if (total == 0)
        lat_lanzar_error("%s: no se puede buscar el maximo de un tensor vacio", ctx);
    int contig = tensor_es_contiguo_flag(a);
    double mejor = 0.0;
    size_t indice = 0;
    for (size_t i = 0; i < total; i++) {
        double x = tensor_leer_de_offset(a, tensor_offset_logico(a, i, contig));
        if (!isfinite(x))
            lat_lanzar_error("%s: el tensor contiene valores no finitos", ctx);
        if (i == 0 || x > mejor) {
            mejor = x;
            indice = i;
        }
    }
    return lat_numero((double)indice);
}

typedef struct {
    double valor;
    size_t indice;
} CandidatoMuestreo;

static int comparar_candidatos_muestreo(const void* a, const void* b) {
    const CandidatoMuestreo* ca = (const CandidatoMuestreo*)a;
    const CandidatoMuestreo* cb = (const CandidatoMuestreo*)b;
    if (ca->valor > cb->valor) return -1;
    if (ca->valor < cb->valor) return 1;
    if (ca->indice < cb->indice) return -1;
    if (ca->indice > cb->indice) return 1;
    return 0;
}

static void muestreo_liberar(double* vals, unsigned char* vistos,
                             CandidatoMuestreo* cand, size_t* hist) {
    free(vals);
    free(vistos);
    free(cand);
    free(hist);
}

LatValor lat_tensor_muestrear(LatValor logits_v, LatValor temperatura_v,
                              LatValor top_k_v, LatValor top_p_v,
                              LatValor penalizacion_v, LatValor historial_v) {
    const char* ctx = "tensor.muestrear";
    LatTensor* logits = tensor_de_valor(logits_v, ctx);
    if (!es_tipo_flotante(logits->tipo))
        lat_lanzar_error("%s: los logits deben ser f32/f64", ctx);
    if (logits->grado != 1)
        lat_lanzar_error("%s: los logits deben ser un tensor 1-D [V]", ctx);
    size_t V = logits->forma[0];
    if (V == 0)
        lat_lanzar_error("%s: los logits no pueden estar vacios", ctx);

    if (temperatura_v.tipo != LAT_NUMERO || !isfinite(temperatura_v.como.numero) ||
        temperatura_v.como.numero < 0.0)
        lat_lanzar_error("%s: temperatura debe ser un numero finito >= 0", ctx);
    double temperatura = temperatura_v.como.numero;

    size_t top_k = 0;
    if (top_k_v.tipo != LAT_NUMERO || !isfinite(top_k_v.como.numero) ||
        top_k_v.como.numero < 0.0 || trunc(top_k_v.como.numero) != top_k_v.como.numero)
        lat_lanzar_error("%s: top_k debe ser un entero >= 0", ctx);
    if (top_k_v.como.numero >= (double)V) top_k = V;
    else top_k = (size_t)top_k_v.como.numero;

    if (top_p_v.tipo != LAT_NUMERO || !isfinite(top_p_v.como.numero) ||
        top_p_v.como.numero <= 0.0 || top_p_v.como.numero > 1.0)
        lat_lanzar_error("%s: top_p debe ser un numero finito en (0, 1]", ctx);
    double top_p = top_p_v.como.numero;

    if (penalizacion_v.tipo != LAT_NUMERO || !isfinite(penalizacion_v.como.numero) ||
        penalizacion_v.como.numero <= 0.0)
        lat_lanzar_error("%s: penalizacion debe ser un numero finito > 0", ctx);
    double penalizacion = penalizacion_v.como.numero;

    int l_contig = tensor_es_contiguo_flag(logits);
    for (size_t i = 0; i < V; i++) {
        double x = tensor_leer_de_offset(
            logits, tensor_offset_logico(logits, i, l_contig));
        if (!isfinite(x))
            lat_lanzar_error("%s: los logits contienen valores no finitos", ctx);
    }

    size_t H = 0;
    size_t* hist = NULL;
    if (historial_v.tipo == LAT_NULO) {
        H = 0;
    } else if (historial_v.tipo == LAT_LISTA && historial_v.como.lista) {
        LatLista* l = historial_v.como.lista;
        H = l->longitud;
        if (H > 0) {
            hist = (size_t*)malloc(H * sizeof(size_t));
            if (!hist) {
                lat_lanzar_error("%s: memoria insuficiente", ctx);
                return lat_nulo();
            }
            for (size_t i = 0; i < H; i++) {
                LatValor hv = l->datos[i];
                if (hv.tipo != LAT_NUMERO ||
                    !convertir_id_indice(hv.como.numero, V, &hist[i])) {
                    free(hist);
                    lat_lanzar_error("%s: historial[%zu] fuera de rango [0, %zu) o no entero",
                                     ctx, i, V);
                    return lat_nulo();
                }
            }
        }
    } else if (historial_v.tipo == LAT_TENSOR && historial_v.como.tensor) {
        LatTensor* ht = historial_v.como.tensor;
        if (ht->grado != 1)
            lat_lanzar_error("%s: el historial debe ser un tensor 1-D", ctx);
        if (ht->tipo != LAT_TENSOR_I32 && ht->tipo != LAT_TENSOR_I64)
            lat_lanzar_error("%s: el historial debe ser i32/i64", ctx);
        H = ht->forma[0];
        if (H > 0) {
            hist = (size_t*)malloc(H * sizeof(size_t));
            if (!hist) {
                lat_lanzar_error("%s: memoria insuficiente", ctx);
                return lat_nulo();
            }
            int h_contig = tensor_es_contiguo_flag(ht);
            for (size_t i = 0; i < H; i++) {
                double hv = tensor_leer_de_offset(
                    ht, tensor_offset_logico(ht, i, h_contig));
                if (!convertir_id_indice(hv, V, &hist[i])) {
                    free(hist);
                    lat_lanzar_error("%s: historial[%zu] fuera de rango [0, %zu) o no entero",
                                     ctx, i, V);
                    return lat_nulo();
                }
            }
        }
    } else {
        lat_lanzar_error("%s: el historial debe ser una lista, un tensor 1-D i32/i64 o nulo", ctx);
        return lat_nulo();
    }

    double* vals = (double*)malloc(V * sizeof(double));
    unsigned char* vistos = (unsigned char*)calloc(V, 1);
    CandidatoMuestreo* cand =
        (CandidatoMuestreo*)malloc(V * sizeof(CandidatoMuestreo));
    if (!vals || !vistos || !cand) {
        muestreo_liberar(vals, vistos, cand, hist);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }

    for (size_t i = 0; i < V; i++) {
        vals[i] = tensor_leer_de_offset(
            logits, tensor_offset_logico(logits, i, l_contig));
    }

    /* Penalizacion de repeticion: una sola vez por token unico del historial. */
    for (size_t i = 0; i < H; i++) {
        size_t id = hist[i];
        if (vistos[id]) continue;
        vistos[id] = 1;
        double s = vals[id];
        vals[id] = (s > 0.0) ? (s / penalizacion) : (s * penalizacion);
        if (!isfinite(vals[id])) {
            muestreo_liberar(vals, vistos, cand, hist);
            lat_lanzar_error("%s: los logits no finitos tras la penalizacion", ctx);
            return lat_nulo();
        }
    }

    if (temperatura == 0.0) {
        size_t mejor = 0;
        for (size_t i = 1; i < V; i++)
            if (vals[i] > vals[mejor]) mejor = i;
        muestreo_liberar(vals, vistos, cand, hist);
        return lat_numero((double)mejor);
    }

    for (size_t i = 0; i < V; i++) {
        vals[i] /= temperatura;
        if (!isfinite(vals[i])) {
            muestreo_liberar(vals, vistos, cand, hist);
            lat_lanzar_error("%s: los logits no finitos tras dividir por temperatura", ctx);
            return lat_nulo();
        }
        cand[i].valor = vals[i];
        cand[i].indice = i;
    }
    qsort(cand, V, sizeof(CandidatoMuestreo), comparar_candidatos_muestreo);

    size_t n = (top_k > 0 && top_k < V) ? top_k : V;
    double maximo = cand[0].valor;
    double suma = 0.0;
    for (size_t i = 0; i < n; i++) {
        double w = exp(cand[i].valor - maximo);
        if (!isfinite(w)) {
            muestreo_liberar(vals, vistos, cand, hist);
            lat_lanzar_error("%s: el softmax de muestreo produjo valores no finitos", ctx);
            return lat_nulo();
        }
        cand[i].valor = w;
        suma += w;
    }
    if (!isfinite(suma) || suma <= 0.0) {
        muestreo_liberar(vals, vistos, cand, hist);
        lat_lanzar_error("%s: el softmax de muestreo produjo una normalizacion invalida", ctx);
        return lat_nulo();
    }
    for (size_t i = 0; i < n; i++) cand[i].valor /= suma;

    if (top_p < 1.0) {
        double acumulado = 0.0;
        size_t corte = 0;
        for (size_t i = 0; i < n; i++) {
            acumulado += cand[i].valor;
            corte = i + 1;
            if (acumulado >= top_p) break;
        }
        if (corte > 0) n = corte;
        /* Renormalizar sobre el conjunto recortado (la masa restante < 1). */
        double masa = 0.0;
        for (size_t i = 0; i < n; i++) masa += cand[i].valor;
        if (!isfinite(masa) || masa <= 0.0) {
            muestreo_liberar(vals, vistos, cand, hist);
            lat_lanzar_error("%s: top_p dejo una masa de probabilidad invalida", ctx);
            return lat_nulo();
        }
        for (size_t i = 0; i < n; i++) cand[i].valor /= masa;
    }

    double u = lat_ia_rng_uniforme();
    double acumulado = 0.0;
    size_t elegido = cand[n - 1].indice;
    for (size_t i = 0; i < n; i++) {
        acumulado += cand[i].valor;
        if (u < acumulado) {
            elegido = cand[i].indice;
            break;
        }
    }
    muestreo_liberar(vals, vistos, cand, hist);
    return lat_numero((double)elegido);
}
