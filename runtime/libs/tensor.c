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
