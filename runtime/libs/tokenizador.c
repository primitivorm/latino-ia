/* tokenizador.c — implementación de la librería nativa de tokenización BPE
 * byte-level (input/PLAN_IA.md, IA7).
 *
 * Estado serializado (formato binario little-endian, handle LAT_BYTES):
 *   "LTOK"          4 bytes de firma
 *   versión         u32 = 1
 *   n_vocab         u32 (>= 256)
 *   por cada token  u32 largo + bytes
 *   n_merges        u32
 *   por merge       u32 a, u32 b, u32 resultado (resultado = 256 + i)
 *   n_especiales    u32
 *   por especial    u32 id (ids 256+n_merges .. n_vocab-1, en orden)
 *
 * Los ids 0..255 son los bytes crudos; cada merge añade un id nuevo con la
 * concatenación exacta de los bytes de sus dos operandos (a, b < resultado);
 * los tokens especiales se añaden después y se reconocen literalmente antes
 * de BPE. La validación en carga comprueba firma, versión, longitudes,
 * límites, consistencia de bytes de merges y unicidad de especiales.
 */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#define _CRT_SECURE_NO_WARNINGS

#include "tokenizador.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TOK_MAX_VOCAB  1000000u
#define TOK_MAX_ARCHIVO (256ULL * 1024ULL * 1024ULL)

#if defined(_WIN32)
#  define TOK_FSEEK _fseeki64
#  define TOK_FTELL _ftelli64
typedef __int64 TokOff;
#else
#  define TOK_FSEEK fseeko
#  define TOK_FTELL ftello
typedef off_t TokOff;
#endif

/* -------------------------------------------------------------------------
 * Utilidades binarias y buffer alineado
 * ---------------------------------------------------------------------- */

static uint32_t leer_u32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void escribir_u32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

typedef struct {
    uint8_t* datos;
    size_t largo;
    size_t cap;
} Buf;

static int buf_asegurar(Buf* b, size_t extra) {
    if (extra > SIZE_MAX - b->largo) return 0;
    size_t need = b->largo + extra;
    if (need <= b->cap) return 1;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) { cap = need; break; }
        cap *= 2;
    }
    uint8_t* nuevo = (uint8_t*)lat_memoria_alineada_reservar(cap);
    if (!nuevo) return 0;
    if (b->largo) memcpy(nuevo, b->datos, b->largo);
    if (b->datos) lat_memoria_alineada_liberar(b->datos);
    b->datos = nuevo;
    b->cap = cap;
    return 1;
}

static int buf_agregar(Buf* b, const void* datos, size_t n) {
    if (n == 0) return 1;
    if (!buf_asegurar(b, n)) return 0;
    memcpy(b->datos + b->largo, datos, n);
    b->largo += n;
    return 1;
}

static int buf_u32(Buf* b, uint32_t v) {
    uint8_t t[4];
    escribir_u32(t, v);
    return buf_agregar(b, t, 4);
}

static int buf_magia_version(Buf* b) {
    return buf_agregar(b, "LTOK", 4) && buf_u32(b, 1);
}

/* Toma posesión de `datos` (buffer alineado de lat_memoria_alineada_reservar). */
static LatBytes* bytes_dueno_crear(uint8_t* datos, size_t largo) {
    LatBytes* b = (LatBytes*)lat_bloque_nuevo(sizeof(LatBytes), LAT_BLOQUE_BYTES);
    if (!b) return NULL;
    b->refs = 1;
    b->datos = datos;
    b->longitud = largo;
    b->propietario = LAT_BYTES_MALLOC;
    b->origen = NULL;
    b->mapeo = NULL;
    b->longitud_mapeo = 0;
    return b;
}

static LatValor envolver_bytes(LatBytes* b) {
    LatValor v;
    v.tipo = LAT_BYTES;
    v.como.bytes = b;
    return v;
}

/* Asegura que el buffer tenga una dirección válida incluso con 0 bytes y
 * entrega la propiedad a un LatBytes nuevo. Devuelve 0 si falta memoria
 * (en ese caso NO libera b->datos: lo hace el llamador). */
static LatBytes* buf_a_bytes(Buf* b) {
    if (!b->datos) {
        b->datos = (uint8_t*)lat_memoria_alineada_reservar(0);
        if (!b->datos) return NULL;
    }
    LatBytes* lb = bytes_dueno_crear(b->datos, b->largo);
    if (!lb) return NULL;
    b->datos = NULL;
    b->largo = 0;
    b->cap = 0;
    return lb;
}

/* -------------------------------------------------------------------------
 * Vista validada del estado serializado
 * ---------------------------------------------------------------------- */

typedef struct {
    uint32_t a;
    uint32_t b;
    uint32_t res;
} TokMerge;

typedef struct {
    const uint8_t* datos;
    size_t largo;
    uint32_t n_vocab;
    const uint8_t** vocab_ptr;
    uint32_t* vocab_len;
    uint32_t n_merges;
    TokMerge* merges;
    uint32_t n_especiales;
    uint32_t* especiales;
} TokVista;

static void vista_liberar(TokVista* v) {
    free(v->vocab_ptr);
    free(v->vocab_len);
    free(v->merges);
    free(v->especiales);
    memset(v, 0, sizeof(*v));
}

#define TOK_FALLO(...)                                                         \
    do {                                                                       \
        if (err && errcap) snprintf(err, errcap, __VA_ARGS__);                 \
        vista_liberar(v);                                                      \
        return 0;                                                              \
    } while (0)

static int vista_parsear(const uint8_t* d, size_t len, TokVista* v, char* err,
                         size_t errcap) {
    memset(v, 0, sizeof(*v));
    v->datos = d;
    v->largo = len;

    if (len < 12) TOK_FALLO("archivo truncado (cabecera incompleta)");
    if (!d || memcmp(d, "LTOK", 4) != 0)
        TOK_FALLO("firma inválida (se esperaba LTOK)");
    uint32_t version = leer_u32(d + 4);
    if (version != 1u) TOK_FALLO("versión no soportada (%u)", version);

    size_t pos = 8;
    uint32_t n_vocab = leer_u32(d + pos);
    pos += 4;
    if (n_vocab < 256u)
        TOK_FALLO("vocabulario inválido (%u tokens; mínimo 256)", n_vocab);
    if (n_vocab > TOK_MAX_VOCAB)
        TOK_FALLO("vocabulario demasiado grande (%u tokens)", n_vocab);
    v->n_vocab = n_vocab;
    v->vocab_ptr = (const uint8_t**)malloc((size_t)n_vocab * sizeof(*v->vocab_ptr));
    v->vocab_len = (uint32_t*)malloc((size_t)n_vocab * sizeof(*v->vocab_len));
    if (!v->vocab_ptr || !v->vocab_len) TOK_FALLO("memoria insuficiente");

    for (uint32_t id = 0; id < n_vocab; id++) {
        if (len - pos < 4)
            TOK_FALLO("archivo truncado en el vocabulario (token %u)", id);
        uint32_t l = leer_u32(d + pos);
        pos += 4;
        if ((size_t)l > len - pos)
            TOK_FALLO("entrada de vocabulario %u truncada", id);
        if (id < 256u) {
            if (l != 1u || d[pos] != (uint8_t)id)
                TOK_FALLO("token base %u inválido", id);
        } else if (l == 0) {
            TOK_FALLO("token %u vacío", id);
        }
        v->vocab_ptr[id] = d + pos;
        v->vocab_len[id] = l;
        pos += l;
    }

    if (len - pos < 4) TOK_FALLO("archivo truncado en el número de merges");
    uint32_t n_merges = leer_u32(d + pos);
    pos += 4;
    if (n_merges > n_vocab - 256u)
        TOK_FALLO("número de merges inválido (%u)", n_merges);
    v->n_merges = n_merges;
    if (n_merges > 0) {
        v->merges = (TokMerge*)malloc((size_t)n_merges * sizeof(TokMerge));
        if (!v->merges) TOK_FALLO("memoria insuficiente");
    }
    for (uint32_t i = 0; i < n_merges; i++) {
        if (len - pos < 12) TOK_FALLO("archivo truncado en el merge %u", i);
        uint32_t a = leer_u32(d + pos);
        uint32_t b = leer_u32(d + pos + 4);
        uint32_t r = leer_u32(d + pos + 8);
        pos += 12;
        uint32_t esperado = 256u + i;
        if (r != esperado)
            TOK_FALLO("merge %u: id resultante inválido (%u)", i, r);
        if (a >= r || b >= r)
            TOK_FALLO("merge %u: referencias fuera de orden", i);
        uint64_t lsum = (uint64_t)v->vocab_len[a] + (uint64_t)v->vocab_len[b];
        if (lsum != (uint64_t)v->vocab_len[r])
            TOK_FALLO("merge %u: longitud resultante inconsistente", i);
        if (memcmp(v->vocab_ptr[a], v->vocab_ptr[r], v->vocab_len[a]) != 0 ||
            memcmp(v->vocab_ptr[b], v->vocab_ptr[r] + v->vocab_len[a],
                   v->vocab_len[b]) != 0)
            TOK_FALLO("merge %u: bytes resultantes inconsistentes", i);
        v->merges[i].a = a;
        v->merges[i].b = b;
        v->merges[i].res = r;
    }

    if (len - pos < 4) TOK_FALLO("archivo truncado en tokens especiales");
    uint32_t n_esp = leer_u32(d + pos);
    pos += 4;
    uint32_t esp_esperadas = n_vocab - 256u - n_merges;
    if (n_esp != esp_esperadas)
        TOK_FALLO("número de tokens especiales inconsistente (%u, se esperaba %u)",
                  n_esp, esp_esperadas);
    v->n_especiales = n_esp;
    if (n_esp > 0) {
        v->especiales = (uint32_t*)malloc((size_t)n_esp * sizeof(uint32_t));
        if (!v->especiales) TOK_FALLO("memoria insuficiente");
    }
    for (uint32_t j = 0; j < n_esp; j++) {
        if (len - pos < 4)
            TOK_FALLO("archivo truncado en el token especial %u", j);
        uint32_t id = leer_u32(d + pos);
        pos += 4;
        uint32_t esperado = 256u + n_merges + j;
        if (id != esperado)
            TOK_FALLO("token especial %u con id inválido (%u)", j, id);
        for (uint32_t k = 0; k < j; k++) {
            uint32_t otro = v->especiales[k];
            if (v->vocab_len[otro] == v->vocab_len[id] &&
                memcmp(v->vocab_ptr[otro], v->vocab_ptr[id], v->vocab_len[id]) == 0)
                TOK_FALLO("token especial duplicado (%u)", id);
        }
        v->especiales[j] = id;
    }
    if (pos != len)
        TOK_FALLO("datos sobrantes al final del archivo (%zu bytes)", len - pos);
    return 1;
}

#undef TOK_FALLO

static int vista_de_tokenizador(LatValor tok_v, const char* ctx, TokVista* v) {
    if (tok_v.tipo != LAT_BYTES || !tok_v.como.bytes) {
        lat_lanzar_error("%s: se esperaba un tokenizador (use tokenizador.nuevo/entrenar/cargar)",
                         ctx);
        return 0;
    }
    char err[256];
    if (!vista_parsear(tok_v.como.bytes->datos, tok_v.como.bytes->longitud, v,
                       err, sizeof err)) {
        lat_lanzar_error("%s: estado del tokenizador inválido: %s", ctx, err);
        return 0;
    }
    return 1;
}

static const uint8_t TOK_BYTE_VACIO[1] = {0};

static int valor_a_bytes(LatValor v, const uint8_t** datos, size_t* largo) {
    if (v.tipo == LAT_CADENA) {
        if (!v.como.cadena) {
            *datos = TOK_BYTE_VACIO;
            *largo = 0;
        } else {
            *datos = (const uint8_t*)v.como.cadena;
            *largo = strlen(v.como.cadena);
        }
        return 1;
    }
    if (v.tipo == LAT_BYTES && v.como.bytes) {
        *datos = v.como.bytes->datos ? v.como.bytes->datos : TOK_BYTE_VACIO;
        *largo = v.como.bytes->longitud;
        return 1;
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * Pre-tokenización UTF-8 y codificación BPE
 * ---------------------------------------------------------------------- */

/* Avanza un punto de código UTF-8 válido si lo hay; si no, avanza 1 byte.
 * Clases: 0 = espacio ASCII, 1 = palabra (ASCII alfanumérico/`_` o no ASCII
 * válido), 2 = otro (puntuación ASCII o byte inválido). Nunca parte una
 * secuencia UTF-8 válida en varias unidades. */
static size_t utf8_avance_clase(const uint8_t* p, size_t rem, int* clase) {
    uint8_t b = p[0];
    if (b < 0x80) {
        if (b == ' ' || b == '\t' || b == '\n' || b == '\r' || b == '\f' ||
            b == '\v')
            *clase = 0;
        else if (isalnum((unsigned char)b) || b == '_')
            *clase = 1;
        else
            *clase = 2;
        return 1;
    }
    size_t n;
    uint32_t cp;
    if ((b & 0xE0u) == 0xC0u) {
        n = 2;
        cp = b & 0x1Fu;
    } else if ((b & 0xF0u) == 0xE0u) {
        n = 3;
        cp = b & 0x0Fu;
    } else if ((b & 0xF8u) == 0xF0u) {
        n = 4;
        cp = b & 0x07u;
    } else {
        *clase = 2;
        return 1;
    }
    if (rem < n) {
        *clase = 2;
        return 1;
    }
    for (size_t i = 1; i < n; i++) {
        if ((p[i] & 0xC0u) != 0x80u) {
            *clase = 2;
            return 1;
        }
        cp = (cp << 6) | (uint32_t)(p[i] & 0x3Fu);
    }
    int valido = 1;
    if (n == 2 && cp < 0x80u) valido = 0;
    if (n == 3 && cp < 0x800u) valido = 0;
    if (n == 4 && cp < 0x10000u) valido = 0;
    if (cp >= 0xD800u && cp <= 0xDFFFu) valido = 0;
    if (cp > 0x10FFFFu) valido = 0;
    if (!valido) {
        *clase = 2;
        return 1;
    }
    *clase = 1;
    return n;
}

static int utf8_valido(const uint8_t* p, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t b0 = p[i++];
        uint32_t cp;
        size_t continuar;
        if (b0 < 0x80u) {
            cp = b0;
            continuar = 0;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu) {
            cp = b0 & 0x1Fu;
            continuar = 1;
        } else if (b0 >= 0xE0u && b0 <= 0xEFu) {
            cp = b0 & 0x0Fu;
            continuar = 2;
        } else if (b0 >= 0xF0u && b0 <= 0xF4u) {
            cp = b0 & 0x07u;
            continuar = 3;
        } else {
            return 0;
        }
        if (continuar > n - i) return 0;
        for (size_t j = 0; j < continuar; j++) {
            uint8_t b = p[i++];
            if ((b & 0xC0u) != 0x80u) return 0;
            cp = (cp << 6) | (uint32_t)(b & 0x3Fu);
        }
        if (cp >= 0xD800u && cp <= 0xDFFFu) return 0;
        if (cp > 0x10FFFFu) return 0;
        if (continuar == 1 && cp < 0x80u) return 0;
        if (continuar == 2 && cp < 0x800u) return 0;
        if (continuar == 3 && cp < 0x10000u) return 0;
    }
    return 1;
}

static int ids_agregar(uint32_t** arr, size_t* len, size_t* cap, uint32_t valor) {
    if (*len == *cap) {
        size_t nueva = *cap ? (*cap * 2) : 32;
        if (nueva < *cap + 1 || nueva > SIZE_MAX / sizeof(uint32_t)) return 0;
        uint32_t* p = (uint32_t*)realloc(*arr, nueva * sizeof(uint32_t));
        if (!p) return 0;
        *arr = p;
        *cap = nueva;
    }
    (*arr)[(*len)++] = valor;
    return 1;
}

static int tmp_asegurar(uint32_t** buf, size_t* cap, size_t need) {
    if (need <= *cap) return 1;
    size_t nueva = *cap ? *cap : 32;
    while (nueva < need) {
        if (nueva > SIZE_MAX / 2) { nueva = need; break; }
        nueva *= 2;
    }
    if (nueva > SIZE_MAX / sizeof(uint32_t)) return 0;
    uint32_t* p = (uint32_t*)realloc(*buf, nueva * sizeof(uint32_t));
    if (!p) return 0;
    *buf = p;
    *cap = nueva;
    return 1;
}

/* Codifica un segmento sin tokens especiales: agrupa por clase respetando
 * UTF-8 y aplica los merges en orden a cada grupo. Devuelve 0 si falta
 * memoria. */
static int codificar_segmento(const TokVista* v, const uint8_t* datos,
                              size_t largo, uint32_t** salida, size_t* salida_len,
                              size_t* salida_cap, uint32_t** tmp, size_t* tmp_cap) {
    size_t pos = 0;
    while (pos < largo) {
        int clase;
        size_t a0 = utf8_avance_clase(datos + pos, largo - pos, &clase);
        size_t fin = pos + a0;
        while (fin < largo) {
            int c2;
            size_t a2 = utf8_avance_clase(datos + fin, largo - fin, &c2);
            if (c2 != clase) break;
            fin += a2;
        }
        size_t chunk_len = fin - pos;
        if (!tmp_asegurar(tmp, tmp_cap, chunk_len)) return 0;
        for (size_t i = 0; i < chunk_len; i++)
            (*tmp)[i] = (uint32_t)datos[pos + i];
        size_t len = chunk_len;
        for (uint32_t m = 0; m < v->n_merges && len > 1; m++) {
            uint32_t a = v->merges[m].a;
            uint32_t b = v->merges[m].b;
            uint32_t r = v->merges[m].res;
            size_t w = 0;
            size_t i = 0;
            while (i < len) {
                if (i + 1 < len && (*tmp)[i] == a && (*tmp)[i + 1] == b) {
                    (*tmp)[w++] = r;
                    i += 2;
                } else {
                    (*tmp)[w++] = (*tmp)[i++];
                }
            }
            len = w;
        }
        for (size_t i = 0; i < len; i++) {
            if (!ids_agregar(salida, salida_len, salida_cap, (*tmp)[i])) return 0;
        }
        pos = fin;
    }
    return 1;
}

static LatTensor* tensor_i32_1d_crear(size_t n) {
    if (n > SIZE_MAX / sizeof(int32_t)) return NULL;
    size_t bytes = n * sizeof(int32_t);
    void* datos = lat_memoria_alineada_reservar(bytes);
    if (!datos) return NULL;
    if (bytes) memset(datos, 0, bytes);
    size_t* forma = (size_t*)malloc(sizeof(size_t));
    size_t* pasos = (size_t*)malloc(sizeof(size_t));
    if (!forma || !pasos) {
        free(forma);
        free(pasos);
        lat_memoria_alineada_liberar(datos);
        return NULL;
    }
    forma[0] = n;
    pasos[0] = 1;
    LatTensor* t = (LatTensor*)lat_bloque_nuevo(sizeof(LatTensor), LAT_BLOQUE_TENSOR);
    if (!t) {
        free(forma);
        free(pasos);
        lat_memoria_alineada_liberar(datos);
        return NULL;
    }
    t->refs = 1;
    t->tipo = LAT_TENSOR_I32;
    t->grado = 1;
    t->forma = forma;
    t->pasos = pasos;
    t->desplazamiento = 0;
    t->datos = datos;
    t->propietario = datos;
    t->base = NULL;
    t->bytes = bytes;
    return t;
}

/* -------------------------------------------------------------------------
 * nuevo / vocabulario / tokens_especiales
 * ---------------------------------------------------------------------- */

LatValor lat_tokenizador_nuevo(void) {
    const char* ctx = "tokenizador.nuevo";
    Buf b = {0};
    if (!buf_magia_version(&b) || !buf_u32(&b, 256u)) goto fallo;
    for (uint32_t i = 0; i < 256u; i++) {
        uint8_t byte = (uint8_t)i;
        if (!buf_u32(&b, 1u) || !buf_agregar(&b, &byte, 1)) goto fallo;
    }
    if (!buf_u32(&b, 0u) || !buf_u32(&b, 0u)) goto fallo;

    LatBytes* lb = buf_a_bytes(&b);
    if (!lb) goto fallo;
    return envolver_bytes(lb);

fallo:
    if (b.datos) lat_memoria_alineada_liberar(b.datos);
    lat_lanzar_error("%s: memoria insuficiente", ctx);
    return lat_nulo();
}

LatValor lat_tokenizador_vocabulario(LatValor tok_v) {
    const char* ctx = "tokenizador.vocabulario";
    TokVista v;
    if (!vista_de_tokenizador(tok_v, ctx, &v)) return lat_nulo();
    double n = (double)v.n_vocab;
    vista_liberar(&v);
    return lat_numero(n);
}

LatValor lat_tokenizador_tokens_especiales(LatValor tok_v) {
    const char* ctx = "tokenizador.tokens_especiales";
    TokVista v;
    if (!vista_de_tokenizador(tok_v, ctx, &v)) return lat_nulo();
    size_t n = (size_t)v.n_especiales;
    LatValor* arr = NULL;
    if (n > 0) {
        arr = (LatValor*)malloc(n * sizeof(LatValor));
        if (!arr) {
            vista_liberar(&v);
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        for (size_t j = 0; j < n; j++) {
            uint32_t id = v.especiales[j];
            arr[j] = lat_cadena_desde_bytes(v.vocab_ptr[id], v.vocab_len[id]);
            if (arr[j].tipo != LAT_CADENA || !arr[j].como.cadena) {
                free(arr);
                vista_liberar(&v);
                lat_lanzar_error("%s: memoria insuficiente", ctx);
                return lat_nulo();
            }
        }
    }
    LatValor lista = lat_lista_de_args(n, arr);
    free(arr);
    vista_liberar(&v);
    return lista;
}

/* -------------------------------------------------------------------------
 * Entrenamiento BPE
 * ---------------------------------------------------------------------- */

typedef struct {
    uint8_t* datos;
    uint32_t largo;
    uint32_t a;
    uint32_t b;
} TokenClave;

typedef struct {
    uint32_t* tok;
    size_t len;
} Chunk;

typedef struct {
    uint64_t clave;
    uint64_t cuenta;
} EntradaPar;

typedef struct {
    EntradaPar* slots;
    size_t cap;
    size_t usados;
} TablaPares;

static uint64_t hash_par(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

static int tabla_crecer(TablaPares* t) {
    size_t nueva_cap = t->cap ? t->cap * 2 : 256;
    if (t->cap > SIZE_MAX / 2) return 0;
    if (nueva_cap > SIZE_MAX / sizeof(EntradaPar)) return 0;
    EntradaPar* nuevos = (EntradaPar*)calloc(nueva_cap, sizeof(EntradaPar));
    if (!nuevos) return 0;
    size_t mask = nueva_cap - 1;
    for (size_t i = 0; i < t->cap; i++) {
        if (t->slots[i].cuenta == 0) continue;
        size_t pos = (size_t)hash_par(t->slots[i].clave) & mask;
        while (nuevos[pos].cuenta != 0) pos = (pos + 1) & mask;
        nuevos[pos] = t->slots[i];
    }
    free(t->slots);
    t->slots = nuevos;
    t->cap = nueva_cap;
    return 1;
}

static int tabla_insertar(TablaPares* t, uint64_t clave) {
    if ((t->usados + 1) * 10 >= t->cap * 6) {
        if (!tabla_crecer(t)) return 0;
    }
    size_t mask = t->cap - 1;
    size_t pos = (size_t)hash_par(clave) & mask;
    for (;;) {
        EntradaPar* e = &t->slots[pos];
        if (e->cuenta == 0) {
            e->clave = clave;
            e->cuenta = 1;
            t->usados++;
            return 1;
        }
        if (e->clave == clave) {
            e->cuenta++;
            return 1;
        }
        pos = (pos + 1) & mask;
    }
}

static void tabla_limpiar(TablaPares* t) {
    if (t->slots) memset(t->slots, 0, t->cap * sizeof(EntradaPar));
    t->usados = 0;
}

static void tabla_liberar(TablaPares* t) {
    free(t->slots);
    t->slots = NULL;
    t->cap = 0;
    t->usados = 0;
}

static void clave_token_ptr(const TokenClave* claves, const uint8_t* base,
                            uint32_t id, const uint8_t** p, uint32_t* l) {
    if (id < 256u) {
        *p = &base[id];
        *l = 1u;
    } else {
        const TokenClave* c = &claves[id - 256u];
        *p = c->datos;
        *l = c->largo;
    }
}

static void liberar_chunks(Chunk* chunks, size_t n) {
    if (!chunks) return;
    for (size_t i = 0; i < n; i++) free(chunks[i].tok);
    free(chunks);
}

static int agregar_chunk(Chunk** chunks, size_t* n, size_t* cap,
                         const uint8_t* datos, size_t len) {
    if (len == 0) return 1;
    if (*n == *cap) {
        size_t nueva = *cap ? *cap * 2 : 16;
        if (nueva < *cap + 1 || nueva > SIZE_MAX / sizeof(Chunk)) return 0;
        Chunk* p = (Chunk*)realloc(*chunks, nueva * sizeof(Chunk));
        if (!p) return 0;
        *chunks = p;
        *cap = nueva;
    }
    if (len > SIZE_MAX / sizeof(uint32_t)) return 0;
    uint32_t* tok = (uint32_t*)malloc(len * sizeof(uint32_t));
    if (!tok) return 0;
    for (size_t i = 0; i < len; i++) tok[i] = (uint32_t)datos[i];
    (*chunks)[*n].tok = tok;
    (*chunks)[*n].len = len;
    (*n)++;
    return 1;
}

static int pre_tokenizar_corpus(const uint8_t* datos, size_t largo,
                                Chunk** chunks, size_t* n_chunks) {
    size_t cap = 0;
    size_t n = 0;
    size_t pos = 0;
    while (pos < largo) {
        int clase;
        size_t a0 = utf8_avance_clase(datos + pos, largo - pos, &clase);
        size_t fin = pos + a0;
        while (fin < largo) {
            int c2;
            size_t a2 = utf8_avance_clase(datos + fin, largo - fin, &c2);
            if (c2 != clase) break;
            fin += a2;
        }
        if (!agregar_chunk(chunks, &n, &cap, datos + pos, fin - pos)) {
            liberar_chunks(*chunks, n);
            *chunks = NULL;
            return 0;
        }
        pos = fin;
    }
    *n_chunks = n;
    return 1;
}

static int serializar_entrenado(Buf* b, const TokenClave* claves,
                                uint32_t n_merges) {
    if (!buf_magia_version(b)) return 0;
    uint32_t n_vocab = 256u + n_merges;
    if (!buf_u32(b, n_vocab)) return 0;
    for (uint32_t i = 0; i < 256u; i++) {
        uint8_t byte = (uint8_t)i;
        if (!buf_u32(b, 1u) || !buf_agregar(b, &byte, 1)) return 0;
    }
    for (uint32_t i = 0; i < n_merges; i++) {
        const TokenClave* c = &claves[i];
        if (!buf_u32(b, c->largo) || !buf_agregar(b, c->datos, c->largo))
            return 0;
    }
    if (!buf_u32(b, n_merges)) return 0;
    for (uint32_t i = 0; i < n_merges; i++) {
        if (!buf_u32(b, claves[i].a) || !buf_u32(b, claves[i].b) ||
            !buf_u32(b, 256u + i))
            return 0;
    }
    if (!buf_u32(b, 0u)) return 0;
    return 1;
}

LatValor lat_tokenizador_entrenar(LatValor corpus_v, LatValor tam_v) {
    const char* ctx = "tokenizador.entrenar";
    const uint8_t* datos = NULL;
    size_t largo = 0;
    if (!valor_a_bytes(corpus_v, &datos, &largo)) {
        lat_lanzar_error("%s: el corpus debe ser una cadena o bytes", ctx);
        return lat_nulo();
    }
    size_t objetivo = lat_numero_a_tamanio(tam_v, ctx);
    if (objetivo < 256u || objetivo > (size_t)TOK_MAX_VOCAB) {
        lat_lanzar_error("%s: tam_vocabulario debe estar entre 256 y %u",
                         ctx, TOK_MAX_VOCAB);
        return lat_nulo();
    }
    if (largo > 0xFFFFFFFFu) {
        lat_lanzar_error("%s: el corpus es demasiado grande", ctx);
        return lat_nulo();
    }
    if (largo > 0 && !datos) {
        lat_lanzar_error("%s: corpus nulo", ctx);
        return lat_nulo();
    }

    char msg[256];
    msg[0] = '\0';
    Chunk* chunks = NULL;
    size_t n_chunks = 0;
    TokenClave* claves = NULL;
    size_t max_claves = objetivo - 256u;
    if (max_claves > largo) max_claves = largo;
    TablaPares tabla = {0};
    Buf b = {0};
    uint8_t baseBytes[256];
    for (uint32_t i = 0; i < 256u; i++) baseBytes[i] = (uint8_t)i;

    if (max_claves > 0 && largo > 0) {
        if (max_claves > SIZE_MAX / sizeof(TokenClave)) {
            snprintf(msg, sizeof msg, "memoria insuficiente");
            goto fallo;
        }
        claves = (TokenClave*)calloc(max_claves, sizeof(TokenClave));
        if (!claves) {
            snprintf(msg, sizeof msg, "memoria insuficiente");
            goto fallo;
        }
        if (!pre_tokenizar_corpus(datos, largo, &chunks, &n_chunks)) {
            snprintf(msg, sizeof msg, "memoria insuficiente");
            goto fallo;
        }
        if (!tabla_crecer(&tabla)) {
            snprintf(msg, sizeof msg, "memoria insuficiente");
            goto fallo;
        }
    }

    size_t total_tokens = largo;
    uint32_t n_merges = 0;
    while (max_claves > 0 && (size_t)n_merges < max_claves && total_tokens >= 2) {
        tabla_limpiar(&tabla);
        int ok = 1;
        for (size_t ci = 0; ci < n_chunks && ok; ci++) {
            Chunk* ch = &chunks[ci];
            for (size_t i = 0; i + 1 < ch->len; i++) {
                uint64_t clave = ((uint64_t)ch->tok[i] << 32) |
                                 (uint64_t)ch->tok[i + 1];
                if (!tabla_insertar(&tabla, clave)) {
                    snprintf(msg, sizeof msg, "memoria insuficiente");
                    ok = 0;
                    break;
                }
            }
        }
        if (!ok) goto fallo;

        uint64_t mejor_clave = 0;
        uint64_t mejor_cuenta = 0;
        for (size_t s = 0; s < tabla.cap; s++) {
            EntradaPar* e = &tabla.slots[s];
            if (e->cuenta == 0) continue;
            if (e->cuenta > mejor_cuenta ||
                (e->cuenta == mejor_cuenta && e->clave < mejor_clave)) {
                mejor_cuenta = e->cuenta;
                mejor_clave = e->clave;
            }
        }
        if (mejor_cuenta == 0) break;

        uint32_t a = (uint32_t)(mejor_clave >> 32);
        uint32_t b = (uint32_t)(mejor_clave & 0xFFFFFFFFu);
        uint32_t nuevo_id = 256u + n_merges;
        const uint8_t *pa = NULL, *pb = NULL;
        uint32_t la = 0, lb = 0;
        clave_token_ptr(claves, baseBytes, a, &pa, &la);
        clave_token_ptr(claves, baseBytes, b, &pb, &lb);
        uint64_t lsum = (uint64_t)la + (uint64_t)lb;
        if (lsum > 0xFFFFFFFFu) {
            snprintf(msg, sizeof msg, "token resultante demasiado grande");
            goto fallo;
        }
        uint8_t* cb = (uint8_t*)malloc((size_t)(lsum ? lsum : 1));
        if (!cb) {
            snprintf(msg, sizeof msg, "memoria insuficiente");
            goto fallo;
        }
        if (la) memcpy(cb, pa, la);
        if (lb) memcpy(cb + la, pb, lb);
        claves[n_merges].datos = cb;
        claves[n_merges].largo = (uint32_t)lsum;
        claves[n_merges].a = a;
        claves[n_merges].b = b;

        for (size_t ci = 0; ci < n_chunks; ci++) {
            Chunk* ch = &chunks[ci];
            size_t old_len = ch->len;
            size_t w = 0;
            size_t i = 0;
            while (i < old_len) {
                if (i + 1 < old_len && ch->tok[i] == a && ch->tok[i + 1] == b) {
                    ch->tok[w++] = nuevo_id;
                    i += 2;
                } else {
                    ch->tok[w++] = ch->tok[i++];
                }
            }
            ch->len = w;
            total_tokens -= old_len - w;
        }
        n_merges++;
    }

    if (!serializar_entrenado(&b, claves, n_merges)) {
        snprintf(msg, sizeof msg, "memoria insuficiente");
        goto fallo;
    }
    LatBytes* lb = buf_a_bytes(&b);
    if (!lb) {
        snprintf(msg, sizeof msg, "memoria insuficiente");
        goto fallo;
    }
    /* El buffer ya pertenece al LatBytes: se limpia Buf para no liberarlo. */
    liberar_chunks(chunks, n_chunks);
    for (size_t i = 0; i < max_claves; i++) free(claves ? claves[i].datos : NULL);
    free(claves);
    tabla_liberar(&tabla);
    return envolver_bytes(lb);

fallo:
    if (b.datos) lat_memoria_alineada_liberar(b.datos);
    liberar_chunks(chunks, n_chunks);
    if (claves) {
        for (size_t i = 0; i < max_claves; i++) free(claves[i].datos);
        free(claves);
    }
    tabla_liberar(&tabla);
    lat_lanzar_error("%s: %s", ctx, msg[0] ? msg : "memoria insuficiente");
    return lat_nulo();
}

/* -------------------------------------------------------------------------
 * agregar_especial
 * ---------------------------------------------------------------------- */

LatValor lat_tokenizador_agregar_especial(LatValor tok_v, LatValor texto_v) {
    const char* ctx = "tokenizador.agregar_especial";
    const uint8_t* texto = NULL;
    size_t texto_len = 0;
    if (!valor_a_bytes(texto_v, &texto, &texto_len)) {
        lat_lanzar_error("%s: el token especial debe ser una cadena o bytes", ctx);
        return lat_nulo();
    }
    if (texto_len == 0) {
        lat_lanzar_error("%s: el token especial no puede estar vacío", ctx);
        return lat_nulo();
    }
    if (texto_len > 0xFFFFFFFFu) {
        lat_lanzar_error("%s: el token especial es demasiado grande", ctx);
        return lat_nulo();
    }
    TokVista v;
    if (!vista_de_tokenizador(tok_v, ctx, &v)) return lat_nulo();
    if (v.n_vocab >= TOK_MAX_VOCAB) {
        vista_liberar(&v);
        lat_lanzar_error("%s: el vocabulario alcanzó el límite de %u tokens",
                         ctx, TOK_MAX_VOCAB);
        return lat_nulo();
    }
    for (uint32_t j = 0; j < v.n_especiales; j++) {
        uint32_t id = v.especiales[j];
        if ((size_t)v.vocab_len[id] == texto_len &&
            memcmp(v.vocab_ptr[id], texto, texto_len) == 0) {
            vista_liberar(&v);
            lat_lanzar_error("%s: el token especial ya existe", ctx);
            return lat_nulo();
        }
    }

    Buf b = {0};
    int ok = 1;
    if (!buf_magia_version(&b) || !buf_u32(&b, v.n_vocab + 1u)) ok = 0;
    for (uint32_t id = 0; id < v.n_vocab && ok; id++) {
        if (!buf_u32(&b, v.vocab_len[id]) ||
            !buf_agregar(&b, v.vocab_ptr[id], v.vocab_len[id]))
            ok = 0;
    }
    if (ok && (!buf_u32(&b, (uint32_t)texto_len) ||
               !buf_agregar(&b, texto, texto_len)))
        ok = 0;
    if (ok && !buf_u32(&b, v.n_merges)) ok = 0;
    for (uint32_t i = 0; i < v.n_merges && ok; i++) {
        if (!buf_u32(&b, v.merges[i].a) || !buf_u32(&b, v.merges[i].b) ||
            !buf_u32(&b, v.merges[i].res))
            ok = 0;
    }
    if (ok && !buf_u32(&b, v.n_especiales + 1u)) ok = 0;
    for (uint32_t j = 0; j < v.n_especiales && ok; j++) {
        if (!buf_u32(&b, v.especiales[j])) ok = 0;
    }
    if (ok && !buf_u32(&b, v.n_vocab)) ok = 0;

    if (!ok) {
        if (b.datos) lat_memoria_alineada_liberar(b.datos);
        vista_liberar(&v);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    LatBytes* lb = buf_a_bytes(&b);
    if (!lb) {
        if (b.datos) lat_memoria_alineada_liberar(b.datos);
        vista_liberar(&v);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    vista_liberar(&v);
    return envolver_bytes(lb);
}

/* -------------------------------------------------------------------------
 * codificar
 * ---------------------------------------------------------------------- */

static LatValor codificar_comun(LatValor tok_v, const uint8_t* datos,
                                size_t largo, const char* ctx) {
    TokVista v;
    if (!vista_de_tokenizador(tok_v, ctx, &v)) return lat_nulo();

    uint32_t* salida = NULL;
    size_t salida_len = 0, salida_cap = 0;
    uint32_t* tmp = NULL;
    size_t tmp_cap = 0;
    char msg[256];
    msg[0] = '\0';
    int ok = 1;

    if (v.n_especiales == 0) {
        if (!codificar_segmento(&v, datos, largo, &salida, &salida_len,
                                &salida_cap, &tmp, &tmp_cap)) {
            snprintf(msg, sizeof msg, "memoria insuficiente");
            ok = 0;
        }
    } else {
        size_t i = 0;
        size_t seg = 0;
        while (ok && i < largo) {
            uint32_t mejor_id = 0;
            size_t mejor_len = 0;
            for (uint32_t j = 0; j < v.n_especiales; j++) {
                uint32_t id = v.especiales[j];
                size_t l = (size_t)v.vocab_len[id];
                if (l <= mejor_len || l > largo - i) continue;
                if (memcmp(datos + i, v.vocab_ptr[id], l) == 0) {
                    mejor_len = l;
                    mejor_id = id;
                }
            }
            if (mejor_len > 0) {
                if (i > seg &&
                    !codificar_segmento(&v, datos + seg, i - seg, &salida,
                                        &salida_len, &salida_cap, &tmp,
                                        &tmp_cap)) {
                    snprintf(msg, sizeof msg, "memoria insuficiente");
                    ok = 0;
                    break;
                }
                if (!ids_agregar(&salida, &salida_len, &salida_cap, mejor_id)) {
                    snprintf(msg, sizeof msg, "memoria insuficiente");
                    ok = 0;
                    break;
                }
                i += mejor_len;
                seg = i;
            } else {
                i++;
            }
        }
        if (ok && seg < largo) {
            if (!codificar_segmento(&v, datos + seg, largo - seg, &salida,
                                    &salida_len, &salida_cap, &tmp, &tmp_cap)) {
                snprintf(msg, sizeof msg, "memoria insuficiente");
                ok = 0;
            }
        }
    }

    if (ok) {
        LatTensor* t = tensor_i32_1d_crear(salida_len);
        if (!t) {
            snprintf(msg, sizeof msg, "memoria insuficiente");
            ok = 0;
        } else {
            int32_t* dst = (int32_t*)t->datos;
            for (size_t i = 0; i < salida_len; i++) dst[i] = (int32_t)salida[i];
            free(salida);
            free(tmp);
            vista_liberar(&v);
            LatValor res;
            res.tipo = LAT_TENSOR;
            res.como.tensor = t;
            return res;
        }
    }
    free(salida);
    free(tmp);
    vista_liberar(&v);
    lat_lanzar_error("%s: %s", ctx, msg[0] ? msg : "memoria insuficiente");
    return lat_nulo();
}

LatValor lat_tokenizador_codificar(LatValor tok_v, LatValor texto_v) {
    const char* ctx = "tokenizador.codificar";
    const uint8_t* datos = NULL;
    size_t largo = 0;
    if (!valor_a_bytes(texto_v, &datos, &largo)) {
        lat_lanzar_error("%s: el texto debe ser una cadena o bytes", ctx);
        return lat_nulo();
    }
    return codificar_comun(tok_v, datos, largo, ctx);
}

LatValor lat_tokenizador_codificar_bytes(LatValor tok_v, LatValor bytes_v) {
    const char* ctx = "tokenizador.codificar_bytes";
    if (bytes_v.tipo != LAT_BYTES || !bytes_v.como.bytes) {
        lat_lanzar_error("%s: se esperaba un valor bytes", ctx);
        return lat_nulo();
    }
    const uint8_t* datos = bytes_v.como.bytes->datos
                               ? bytes_v.como.bytes->datos
                               : TOK_BYTE_VACIO;
    return codificar_comun(tok_v, datos, bytes_v.como.bytes->longitud, ctx);
}

/* -------------------------------------------------------------------------
 * decodificar
 * ---------------------------------------------------------------------- */

static int tensor_total_elementos(const LatTensor* t, size_t* total_out) {
    size_t total = 1;
    for (size_t d = 0; d < t->grado; d++) {
        size_t dim = t->forma[d];
        if (dim != 0 && total > SIZE_MAX / dim) return 0;
        total *= dim;
    }
    *total_out = total;
    return 1;
}

static size_t tensor_offset_logico(const LatTensor* t, size_t linear) {
    size_t off = t->desplazamiento;
    size_t rem = linear;
    for (size_t d = t->grado; d-- > 0;) {
        size_t dim = t->forma[d];
        size_t coord = dim ? (rem % dim) : 0;
        if (dim) rem /= dim;
        off += coord * t->pasos[d];
    }
    return off;
}

static LatValor decodificar_comun(LatValor tok_v, LatValor ids_v,
                                  int como_bytes, const char* ctx) {
    TokVista v;
    if (!vista_de_tokenizador(tok_v, ctx, &v)) return lat_nulo();

    int es_tensor = 0;
    const LatTensor* t = NULL;
    const LatLista* l = NULL;
    size_t total = 0;
    if (ids_v.tipo == LAT_TENSOR && ids_v.como.tensor) {
        t = ids_v.como.tensor;
        if (t->tipo != LAT_TENSOR_I32 && t->tipo != LAT_TENSOR_I64) {
            vista_liberar(&v);
            lat_lanzar_error("%s: los ids deben ser un tensor i32 o i64", ctx);
            return lat_nulo();
        }
        if (!tensor_total_elementos(t, &total)) {
            vista_liberar(&v);
            lat_lanzar_error("%s: la forma del tensor de ids desborda", ctx);
            return lat_nulo();
        }
        es_tensor = 1;
    } else if (ids_v.tipo == LAT_LISTA && ids_v.como.lista) {
        l = ids_v.como.lista;
        total = l->longitud;
    } else {
        vista_liberar(&v);
        lat_lanzar_error("%s: los ids deben ser un tensor i32/i64 o una lista de enteros",
                         ctx);
        return lat_nulo();
    }

    Buf out = {0};
    char msg[256];
    msg[0] = '\0';
    int ok = 1;
    for (size_t k = 0; k < total && ok; k++) {
        int64_t valor = 0;
        if (es_tensor) {
            size_t off = tensor_offset_logico(t, k);
            if (t->tipo == LAT_TENSOR_I32)
                valor = (int64_t)((const int32_t*)t->datos)[off];
            else
                valor = ((const int64_t*)t->datos)[off];
            if (valor < 0 || (uint64_t)valor >= (uint64_t)v.n_vocab) {
                snprintf(msg, sizeof msg,
                         "id %lld fuera de rango del vocabulario (0..%u)",
                         (long long)valor, v.n_vocab - 1u);
                ok = 0;
                break;
            }
        } else {
            LatValor e = l->datos[k];
            if (e.tipo != LAT_NUMERO || !isfinite(e.como.numero) ||
                trunc(e.como.numero) != e.como.numero) {
                snprintf(msg, sizeof msg,
                         "se esperaba un entero en el id %zu", k);
                ok = 0;
                break;
            }
            double n = e.como.numero;
            if (n < 0.0 || n >= (double)v.n_vocab) {
                snprintf(msg, sizeof msg,
                         "id %.17g fuera de rango del vocabulario (0..%u)",
                         n, v.n_vocab - 1u);
                ok = 0;
                break;
            }
            valor = (int64_t)n;
        }
        uint32_t id = (uint32_t)valor;
        if (!buf_agregar(&out, v.vocab_ptr[id], v.vocab_len[id])) {
            snprintf(msg, sizeof msg, "memoria insuficiente");
            ok = 0;
            break;
        }
    }
    if (ok && !como_bytes && out.largo > 0 &&
        memchr(out.datos, 0, out.largo) != NULL) {
        snprintf(msg, sizeof msg,
                 "el texto decodificado contiene bytes NUL; use decodificar_bytes");
        ok = 0;
    }
    if (ok && !como_bytes && out.largo > 0 &&
        !utf8_valido(out.datos, out.largo)) {
        snprintf(msg, sizeof msg,
                 "el texto decodificado no es UTF-8 valido; use decodificar_bytes");
        ok = 0;
    }
    if (!ok) {
        if (out.datos) lat_memoria_alineada_liberar(out.datos);
        vista_liberar(&v);
        lat_lanzar_error("%s: %s", ctx, msg[0] ? msg : "memoria insuficiente");
        return lat_nulo();
    }
    if (como_bytes) {
        LatBytes* lb = buf_a_bytes(&out);
        if (!lb) {
            if (out.datos) lat_memoria_alineada_liberar(out.datos);
            vista_liberar(&v);
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        vista_liberar(&v);
        return envolver_bytes(lb);
    }
    LatValor s = lat_cadena_desde_bytes(out.datos ? (const void*)out.datos
                                                  : (const void*)"",
                                        out.largo);
    int fallo = (s.tipo != LAT_CADENA || !s.como.cadena);
    if (out.datos) lat_memoria_alineada_liberar(out.datos);
    vista_liberar(&v);
    if (fallo) {
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    return s;
}

LatValor lat_tokenizador_decodificar(LatValor tok_v, LatValor ids_v) {
    return decodificar_comun(tok_v, ids_v, 0, "tokenizador.decodificar");
}

LatValor lat_tokenizador_decodificar_bytes(LatValor tok_v, LatValor ids_v) {
    return decodificar_comun(tok_v, ids_v, 1, "tokenizador.decodificar_bytes");
}

/* -------------------------------------------------------------------------
 * guardar / cargar
 * ---------------------------------------------------------------------- */

LatValor lat_tokenizador_guardar(LatValor tok_v, LatValor ruta_v) {
    const char* ctx = "tokenizador.guardar";
    if (ruta_v.tipo != LAT_CADENA || !ruta_v.como.cadena) {
        lat_lanzar_error("%s: la ruta debe ser una cadena", ctx);
        return lat_nulo();
    }
    if (tok_v.tipo != LAT_BYTES || !tok_v.como.bytes) {
        lat_lanzar_error("%s: se esperaba un tokenizador", ctx);
        return lat_nulo();
    }
    const char* ruta = ruta_v.como.cadena;
    const LatBytes* tb = tok_v.como.bytes;
    TokVista v;
    char err[256];
    if (!vista_parsear(tb->datos, tb->longitud, &v, err, sizeof err)) {
        lat_lanzar_error("%s: estado del tokenizador inválido: %s", ctx, err);
        return lat_nulo();
    }
    vista_liberar(&v);

    FILE* f = fopen(ruta, "wb");
    if (!f) {
        int e = errno;
        lat_lanzar_error("%s: no se pudo abrir '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    if (tb->longitud > 0 &&
        fwrite(tb->datos, 1, tb->longitud, f) != tb->longitud) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo escribir '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    if (fclose(f) != 0) {
        int e = errno;
        lat_lanzar_error("%s: no se pudo cerrar '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    return lat_nulo();
}

LatValor lat_tokenizador_cargar(LatValor ruta_v) {
    const char* ctx = "tokenizador.cargar";
    if (ruta_v.tipo != LAT_CADENA || !ruta_v.como.cadena) {
        lat_lanzar_error("%s: la ruta debe ser una cadena", ctx);
        return lat_nulo();
    }
    const char* ruta = ruta_v.como.cadena;
    FILE* f = fopen(ruta, "rb");
    if (!f) {
        int e = errno;
        lat_lanzar_error("%s: no se pudo abrir '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    if (TOK_FSEEK(f, 0, SEEK_END) != 0) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo posicionar en '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    TokOff tam = TOK_FTELL(f);
    if (tam < 0) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo consultar el tamaño de '%s': %s", ctx,
                         ruta, e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    uint64_t utam = (uint64_t)tam;
    if (utam > TOK_MAX_ARCHIVO) {
        fclose(f);
        lat_lanzar_error("%s: el archivo '%s' es demasiado grande", ctx, ruta);
        return lat_nulo();
    }
    if (TOK_FSEEK(f, 0, SEEK_SET) != 0) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo reposicionar '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    size_t len = (size_t)utam;
    uint8_t* datos = (uint8_t*)lat_memoria_alineada_reservar(len);
    if (!datos) {
        fclose(f);
        lat_lanzar_error("%s: memoria insuficiente para %zu bytes", ctx, len);
        return lat_nulo();
    }
    if (len > 0 && fread(datos, 1, len, f) != len) {
        int e = errno;
        fclose(f);
        lat_memoria_alineada_liberar(datos);
        lat_lanzar_error("%s: no se pudo leer '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    fclose(f);

    TokVista v;
    char err[256];
    if (!vista_parsear(datos, len, &v, err, sizeof err)) {
        lat_memoria_alineada_liberar(datos);
        lat_lanzar_error("%s: archivo de tokenizador inválido '%s': %s", ctx,
                         ruta, err);
        return lat_nulo();
    }
    vista_liberar(&v);
    LatBytes* lb = bytes_dueno_crear(datos, len);
    if (!lb) {
        lat_memoria_alineada_liberar(datos);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    return envolver_bytes(lb);
}
