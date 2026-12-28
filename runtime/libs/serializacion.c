/* serializacion.c — implementación de la librería nativa de serialización
 * de pesos (safetensors) y checkpoints (input/PLAN_IA.md, IA5). */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#define _CRT_SECURE_NO_WARNINGS

#include "serializacion.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  define SER_FSEEK _fseeki64
#  define SER_FTELL _ftelli64
typedef __int64 SerOff;
#else
#  define SER_FSEEK fseeko
#  define SER_FTELL ftello
typedef off_t SerOff;
#endif

/* Límite defensivo para cabeceras JSON (100 MiB, alineado con safetensors). */
#define SER_MAX_CABECERA_BYTES ((uint64_t)(100ULL * 1024ULL * 1024ULL))
#define SER_MAX_PROFUNDIDAD    64

static const uint8_t SER_CKPT_MAGIC[8] = {'L', 'A', 'T', 'C', 'K', 'P', 'T', 0};
#define SER_CKPT_HEADER_BYTES 24ULL
#define SER_CKPT_VERSION      1U

/* -------------------------------------------------------------------------
 * Endianness y helpers de bytes / FP16
 * ---------------------------------------------------------------------- */

static int host_es_little_endian(void) {
    static const uint16_t x = 1;
    return *((const uint8_t*)&x) == 1;
}

static uint16_t leer_u16_le(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t leer_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t leer_u64_le(const uint8_t* p) {
    uint64_t v = 0;
    for (size_t i = 0; i < 8; i++) v |= ((uint64_t)p[i]) << (8 * i);
    return v;
}

static void escribir_u32_le(uint8_t* p, uint32_t v) {
    for (size_t i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void escribir_u64_le(uint8_t* p, uint64_t v) {
    for (size_t i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void invertir_bytes_elem(uint8_t* buf, size_t count, size_t esz) {
    if (esz <= 1) return;
    for (size_t i = 0; i < count; i++) {
        uint8_t* p = buf + i * esz;
        for (size_t a = 0, b = esz - 1; a < b; a++, b--) {
            uint8_t tmp = p[a];
            p[a] = p[b];
            p[b] = tmp;
        }
    }
}

/* IEEE 754 binary16 -> binary32. */
static float f16_a_f32(uint16_t h) {
    uint32_t sign = ((uint32_t)(h & 0x8000u)) << 16;
    uint32_t exp = (uint32_t)((h >> 10) & 0x1Fu);
    uint32_t mant = (uint32_t)(h & 0x03FFu);
    uint32_t u;
    if (exp == 0) {
        if (mant == 0) {
            u = sign;
        } else {
            uint32_t e = 127 - 14;
            while ((mant & 0x0400u) == 0) {
                mant <<= 1;
                e--;
            }
            mant &= 0x03FFu;
            u = sign | (e << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        if (mant == 0) {
            u = sign | 0x7F800000u;
        } else {
            u = sign | 0x7FC00000u | (mant << 13);
        }
    } else {
        u = sign | ((exp + (127u - 15u)) << 23) | (mant << 13);
    }
    float out;
    memcpy(&out, &u, sizeof(out));
    return out;
}

static int mul_size(size_t a, size_t b, size_t* out) {
    if (a != 0 && b > ((size_t)-1) / a) return 0;
    *out = a * b;
    return 1;
}

static int mul_u64(uint64_t a, uint64_t b, uint64_t* out) {
    if (a != 0 && b > UINT64_MAX / a) return 0;
    *out = a * b;
    return 1;
}

static const char* ruta_de_valor(LatValor v, const char* ctx) {
    if (v.tipo != LAT_CADENA || !v.como.cadena) {
        lat_lanzar_error("%s: se esperaba una cadena con la ruta del archivo", ctx);
        return NULL;
    }
    return v.como.cadena;
}

/* -------------------------------------------------------------------------
 * Validación UTF-8
 * ---------------------------------------------------------------------- */

static int validar_utf8(const uint8_t* p, size_t len) {
    size_t i = 0;
    while (i < len) {
        uint8_t b0 = p[i];
        if (b0 == 0) return 0; /* NUL interno no permitido en JSON/cadenas */
        if (b0 < 0x80) {
            i++;
        } else if ((b0 & 0xE0) == 0xC0) {
            if (i + 1 >= len) return 0;
            uint8_t b1 = p[i + 1];
            if ((b1 & 0xC0) != 0x80) return 0;
            uint32_t cp = ((uint32_t)(b0 & 0x1F) << 6) | (uint32_t)(b1 & 0x3F);
            if (cp < 0x80) return 0;
            i += 2;
        } else if ((b0 & 0xF0) == 0xE0) {
            if (i + 2 >= len) return 0;
            uint8_t b1 = p[i + 1], b2 = p[i + 2];
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return 0;
            uint32_t cp = ((uint32_t)(b0 & 0x0F) << 12) |
                          ((uint32_t)(b1 & 0x3F) << 6) | (uint32_t)(b2 & 0x3F);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
            i += 3;
        } else if ((b0 & 0xF8) == 0xF0) {
            if (i + 3 >= len) return 0;
            uint8_t b1 = p[i + 1], b2 = p[i + 2], b3 = p[i + 3];
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80)
                return 0;
            uint32_t cp = ((uint32_t)(b0 & 0x07) << 18) |
                          ((uint32_t)(b1 & 0x3F) << 12) |
                          ((uint32_t)(b2 & 0x3F) << 6) | (uint32_t)(b3 & 0x3F);
            if (cp < 0x10000 || cp > 0x10FFFF) return 0;
            i += 4;
        } else {
            return 0;
        }
    }
    return 1;
}

/* -------------------------------------------------------------------------
 * Buffer dinámico para construir JSON
 * ---------------------------------------------------------------------- */

typedef struct {
    char* datos;
    size_t len;
    size_t cap;
    int error;
} StrBuf;

static void sb_init(StrBuf* sb, size_t cap_inicial) {
    sb->len = 0;
    sb->cap = cap_inicial ? cap_inicial : 256;
    sb->datos = (char*)malloc(sb->cap);
    sb->error = (sb->datos == NULL);
    if (!sb->error) sb->datos[0] = '\0';
}

static void sb_free(StrBuf* sb) {
    free(sb->datos);
    sb->datos = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static int sb_asegurar(StrBuf* sb, size_t extra) {
    if (sb->error) return 0;
    if (extra > ((size_t)-1) - sb->len - 1) {
        sb->error = 1;
        return 0;
    }
    size_t req = sb->len + extra + 1;
    if (req <= sb->cap) return 1;
    size_t ncap = sb->cap;
    while (ncap < req) {
        if (ncap > ((size_t)-1) / 2) {
            ncap = req;
            break;
        }
        ncap *= 2;
    }
    char* p = (char*)realloc(sb->datos, ncap);
    if (!p) {
        sb->error = 1;
        return 0;
    }
    sb->datos = p;
    sb->cap = ncap;
    return 1;
}

static void sb_append_n(StrBuf* sb, const char* s, size_t n) {
    if (!sb_asegurar(sb, n)) return;
    if (n > 0) memcpy(sb->datos + sb->len, s, n);
    sb->len += n;
    sb->datos[sb->len] = '\0';
}

static void sb_append_cstr(StrBuf* sb, const char* s) {
    sb_append_n(sb, s, strlen(s));
}

static void sb_append_char(StrBuf* sb, char c) {
    if (!sb_asegurar(sb, 1)) return;
    sb->datos[sb->len++] = c;
    sb->datos[sb->len] = '\0';
}

static void sb_append_u64(StrBuf* sb, uint64_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)v);
    if (n > 0) sb_append_n(sb, tmp, (size_t)n);
}

static void sb_append_json_str(StrBuf* sb, const char* s) {
    static const char hex[] = "0123456789abcdef";
    sb_append_char(sb, '"');
    if (s) {
        for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
            unsigned char c = *p;
            switch (c) {
                case '"':  sb_append_n(sb, "\\\"", 2); break;
                case '\\': sb_append_n(sb, "\\\\", 2); break;
                case '\b': sb_append_n(sb, "\\b", 2);  break;
                case '\f': sb_append_n(sb, "\\f", 2);  break;
                case '\n': sb_append_n(sb, "\\n", 2);  break;
                case '\r': sb_append_n(sb, "\\r", 2);  break;
                case '\t': sb_append_n(sb, "\\t", 2);  break;
                default:
                    if (c < 0x20) {
                        char esc[7] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 0x0F], 0};
                        sb_append_n(sb, esc, 6);
                    } else {
                        sb_append_char(sb, (char)c);
                    }
                    break;
            }
        }
    }
    sb_append_char(sb, '"');
}

/* Serializa un LatValor arbitrario (JSON válido) para `estado` de checkpoint.
 * Devuelve 1 en éxito, 0 si hay tipo no soportado/NaN/Inf/ciclo (escribe msg). */
static int sb_append_latvalor_json(StrBuf* sb, LatValor v, int prof,
                                   char* err_buf, size_t err_cap) {
    if (prof > SER_MAX_PROFUNDIDAD) {
        snprintf(err_buf, err_cap, "profundidad máxima de JSON excedida (posible ciclo)");
        return 0;
    }
    switch (v.tipo) {
        case LAT_NULO:
            sb_append_cstr(sb, "null");
            return !sb->error;
        case LAT_LOGICO:
            sb_append_cstr(sb, v.como.logico ? "true" : "false");
            return !sb->error;
        case LAT_NUMERO: {
            double d = v.como.numero;
            if (!isfinite(d)) {
                snprintf(err_buf, err_cap, "no se puede serializar NaN/Infinito en JSON");
                return 0;
            }
            if (d == 0.0) {
                sb_append_char(sb, '0');
            } else {
                char num[64];
                int n = snprintf(num, sizeof(num), "%.17g", d);
                if (n <= 0) {
                    snprintf(err_buf, err_cap, "error al formatear número JSON");
                    return 0;
                }
                sb_append_n(sb, num, (size_t)n);
            }
            return !sb->error;
        }
        case LAT_CADENA:
            sb_append_json_str(sb, v.como.cadena ? v.como.cadena : "");
            return !sb->error;
        case LAT_LISTA: {
            LatLista* l = v.como.lista;
            sb_append_char(sb, '[');
            if (l) {
                for (size_t i = 0; i < l->longitud; i++) {
                    if (i > 0) sb_append_char(sb, ',');
                    if (!sb_append_latvalor_json(sb, l->datos[i], prof + 1, err_buf, err_cap))
                        return 0;
                }
            }
            sb_append_char(sb, ']');
            return !sb->error;
        }
        case LAT_DICCIONARIO: {
            LatDic* d = v.como.dic;
            sb_append_char(sb, '{');
            if (d) {
                for (size_t i = 0; i < d->longitud; i++) {
                    if (i > 0) sb_append_char(sb, ',');
                    sb_append_json_str(sb, d->claves[i] ? d->claves[i] : "");
                    sb_append_char(sb, ':');
                    if (!sb_append_latvalor_json(sb, d->valores[i], prof + 1, err_buf, err_cap))
                        return 0;
                }
            }
            sb_append_char(sb, '}');
            return !sb->error;
        }
        default:
            snprintf(err_buf, err_cap,
                     "tipo no serializable en estado JSON (solo número, cadena, lógico, nulo, lista o diccionario)");
            return 0;
    }
}

/* -------------------------------------------------------------------------
 * Parser JSON estricto en C sobre buffer acotado (sin asumir NUL)
 * ---------------------------------------------------------------------- */

typedef enum {
    JSON_NULO = 0,
    JSON_BOOL,
    JSON_NUM,
    JSON_CADENA,
    JSON_ARREGLO,
    JSON_OBJETO
} JsonTipo;

typedef struct JsonVal JsonVal;

typedef struct {
    char* clave;
    size_t clave_len;
    JsonVal* valor;
} JsonPar;

struct JsonVal {
    JsonTipo tipo;
    union {
        int booleano;
        struct {
            double dbl;
            uint64_t u64;
            int es_u64;
        } num;
        struct {
            char* datos;
            size_t len;
        } cad;
        struct {
            JsonVal** items;
            size_t len;
            size_t cap;
        } arr;
        struct {
            JsonPar* pares;
            size_t len;
            size_t cap;
        } obj;
    } v;
};

static void json_val_liberar(JsonVal* jv) {
    if (!jv) return;
    switch (jv->tipo) {
        case JSON_CADENA:
            free(jv->v.cad.datos);
            break;
        case JSON_ARREGLO:
            for (size_t i = 0; i < jv->v.arr.len; i++)
                json_val_liberar(jv->v.arr.items[i]);
            free(jv->v.arr.items);
            break;
        case JSON_OBJETO:
            for (size_t i = 0; i < jv->v.obj.len; i++) {
                free(jv->v.obj.pares[i].clave);
                json_val_liberar(jv->v.obj.pares[i].valor);
            }
            free(jv->v.obj.pares);
            break;
        default:
            break;
    }
    free(jv);
}

typedef struct {
    const uint8_t* p;
    size_t len;
    size_t pos;
    char err[256];
} JsonParser;

static void jp_saltar_espacios(JsonParser* jp) {
    while (jp->pos < jp->len) {
        uint8_t c = jp->p[jp->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            jp->pos++;
        else
            break;
    }
}

static int hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static int jp_leer_hex4(JsonParser* jp, uint32_t* out) {
    if (jp->pos + 4 > jp->len) {
        snprintf(jp->err, sizeof(jp->err), "escape \\u truncado en JSON");
        return 0;
    }
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int d = hex_val(jp->p[jp->pos + i]);
        if (d < 0) {
            snprintf(jp->err, sizeof(jp->err), "dígito hexadecimal inválido en \\u");
            return 0;
        }
        v = (v << 4) | (uint32_t)d;
    }
    jp->pos += 4;
    *out = v;
    return 1;
}

static void sb_append_utf8_cp(StrBuf* sb, uint32_t cp) {
    if (cp <= 0x7F) {
        sb_append_char(sb, (char)cp);
    } else if (cp <= 0x7FF) {
        char buf[2];
        buf[0] = (char)(0xC0 | (cp >> 6));
        buf[1] = (char)(0x80 | (cp & 0x3F));
        sb_append_n(sb, buf, 2);
    } else if (cp <= 0xFFFF) {
        char buf[3];
        buf[0] = (char)(0xE0 | (cp >> 12));
        buf[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[2] = (char)(0x80 | (cp & 0x3F));
        sb_append_n(sb, buf, 3);
    } else {
        char buf[4];
        buf[0] = (char)(0xF0 | (cp >> 18));
        buf[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        buf[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[3] = (char)(0x80 | (cp & 0x3F));
        sb_append_n(sb, buf, 4);
    }
}

static int jp_leer_cadena(JsonParser* jp, char** out_str, size_t* out_len) {
    if (jp->pos >= jp->len || jp->p[jp->pos] != '"') {
        snprintf(jp->err, sizeof(jp->err), "se esperaba '\"' en JSON");
        return 0;
    }
    jp->pos++;
    StrBuf sb;
    sb_init(&sb, 32);
    if (sb.error) {
        snprintf(jp->err, sizeof(jp->err), "memoria insuficiente al parsear cadena JSON");
        return 0;
    }

    while (jp->pos < jp->len) {
        uint8_t c = jp->p[jp->pos++];
        if (c == '"') {
            if (sb.error) {
                sb_free(&sb);
                snprintf(jp->err, sizeof(jp->err), "memoria insuficiente al parsear cadena JSON");
                return 0;
            }
            *out_str = sb.datos;
            *out_len = sb.len;
            return 1;
        }
        if (c < 0x20) {
            sb_free(&sb);
            snprintf(jp->err, sizeof(jp->err), "carácter de control sin escapar en cadena JSON");
            return 0;
        }
        if (c == '\\') {
            if (jp->pos >= jp->len) {
                sb_free(&sb);
                snprintf(jp->err, sizeof(jp->err), "secuencia de escape truncada en JSON");
                return 0;
            }
            uint8_t esc = jp->p[jp->pos++];
            switch (esc) {
                case '"':  sb_append_char(&sb, '"');  break;
                case '\\': sb_append_char(&sb, '\\'); break;
                case '/':  sb_append_char(&sb, '/');  break;
                case 'b':  sb_append_char(&sb, '\b'); break;
                case 'f':  sb_append_char(&sb, '\f'); break;
                case 'n':  sb_append_char(&sb, '\n'); break;
                case 'r':  sb_append_char(&sb, '\r'); break;
                case 't':  sb_append_char(&sb, '\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!jp_leer_hex4(jp, &cp)) {
                        sb_free(&sb);
                        return 0;
                    }
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (jp->pos + 2 > jp->len || jp->p[jp->pos] != '\\' ||
                            jp->p[jp->pos + 1] != 'u') {
                            sb_free(&sb);
                            snprintf(jp->err, sizeof(jp->err), "sustituto UTF-16 sin pareja en JSON");
                            return 0;
                        }
                        jp->pos += 2;
                        uint32_t lo = 0;
                        if (!jp_leer_hex4(jp, &lo) || lo < 0xDC00 || lo > 0xDFFF) {
                            sb_free(&sb);
                            snprintf(jp->err, sizeof(jp->err), "sustituto bajo UTF-16 inválido en JSON");
                            return 0;
                        }
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        sb_free(&sb);
                        snprintf(jp->err, sizeof(jp->err), "sustituto UTF-16 aislado en JSON");
                        return 0;
                    }
                    if (cp == 0) {
                        sb_free(&sb);
                        snprintf(jp->err, sizeof(jp->err), "byte NUL (\\u0000) no permitido en cadena JSON");
                        return 0;
                    }
                    sb_append_utf8_cp(&sb, cp);
                    break;
                }
                default:
                    sb_free(&sb);
                    snprintf(jp->err, sizeof(jp->err), "escape JSON desconocido '\\%c'", (char)esc);
                    return 0;
            }
        } else {
            sb_append_char(&sb, (char)c);
        }
        if (sb.error) {
            sb_free(&sb);
            snprintf(jp->err, sizeof(jp->err), "memoria insuficiente al parsear cadena JSON");
            return 0;
        }
    }
    sb_free(&sb);
    snprintf(jp->err, sizeof(jp->err), "cadena JSON sin cerrar");
    return 0;
}

static JsonVal* jp_leer_valor(JsonParser* jp, int prof);

static JsonVal* jp_leer_numero(JsonParser* jp) {
    size_t inicio = jp->pos;
    int es_entero_puro = 1;

    if (jp->pos < jp->len && jp->p[jp->pos] == '-') {
        es_entero_puro = 0;
        jp->pos++;
    }
    if (jp->pos >= jp->len || !isdigit(jp->p[jp->pos])) {
        snprintf(jp->err, sizeof(jp->err), "número JSON inválido");
        return NULL;
    }
    if (jp->p[jp->pos] == '0') {
        jp->pos++;
        if (jp->pos < jp->len && isdigit(jp->p[jp->pos])) {
            snprintf(jp->err, sizeof(jp->err), "cero inicial inválido en número JSON");
            return NULL;
        }
    } else {
        while (jp->pos < jp->len && isdigit(jp->p[jp->pos])) jp->pos++;
    }
    if (jp->pos < jp->len && jp->p[jp->pos] == '.') {
        es_entero_puro = 0;
        jp->pos++;
        if (jp->pos >= jp->len || !isdigit(jp->p[jp->pos])) {
            snprintf(jp->err, sizeof(jp->err), "parte decimal inválida en número JSON");
            return NULL;
        }
        while (jp->pos < jp->len && isdigit(jp->p[jp->pos])) jp->pos++;
    }
    if (jp->pos < jp->len && (jp->p[jp->pos] == 'e' || jp->p[jp->pos] == 'E')) {
        es_entero_puro = 0;
        jp->pos++;
        if (jp->pos < jp->len && (jp->p[jp->pos] == '+' || jp->p[jp->pos] == '-'))
            jp->pos++;
        if (jp->pos >= jp->len || !isdigit(jp->p[jp->pos])) {
            snprintf(jp->err, sizeof(jp->err), "exponente inválido en número JSON");
            return NULL;
        }
        while (jp->pos < jp->len && isdigit(jp->p[jp->pos])) jp->pos++;
    }

    size_t tok_len = jp->pos - inicio;
    char stack_buf[64];
    char* heap_buf = NULL;
    const char* nstr;
    if (tok_len < sizeof(stack_buf)) {
        memcpy(stack_buf, jp->p + inicio, tok_len);
        stack_buf[tok_len] = '\0';
        nstr = stack_buf;
    } else {
        heap_buf = (char*)malloc(tok_len + 1);
        if (!heap_buf) {
            snprintf(jp->err, sizeof(jp->err), "memoria insuficiente en número JSON");
            return NULL;
        }
        memcpy(heap_buf, jp->p + inicio, tok_len);
        heap_buf[tok_len] = '\0';
        nstr = heap_buf;
    }

    errno = 0;
    char* fin = NULL;
    double dbl = strtod(nstr, &fin);
    if (fin != nstr + tok_len || !isfinite(dbl)) {
        free(heap_buf);
        snprintf(jp->err, sizeof(jp->err), "número JSON fuera de rango");
        return NULL;
    }

    uint64_t u64 = 0;
    int es_u64 = 0;
    if (es_entero_puro) {
        es_u64 = 1;
        for (size_t i = 0; i < tok_len; i++) {
            uint64_t dig = (uint64_t)(nstr[i] - '0');
            if (u64 > (UINT64_MAX - dig) / 10ULL) {
                es_u64 = 0;
                break;
            }
            u64 = u64 * 10ULL + dig;
        }
    }
    free(heap_buf);

    JsonVal* jv = (JsonVal*)calloc(1, sizeof(JsonVal));
    if (!jv) {
        snprintf(jp->err, sizeof(jp->err), "memoria insuficiente");
        return NULL;
    }
    jv->tipo = JSON_NUM;
    jv->v.num.dbl = dbl;
    jv->v.num.u64 = u64;
    jv->v.num.es_u64 = es_u64;
    return jv;
}

static uint64_t fnv1a_hash(const char* s, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)s[i];
        h *= 1099511628211ULL;
    }
    return h;
}

/* Verifica ausencia de claves duplicadas en un objeto JSON en O(N). */
static int obj_sin_duplicados(const JsonVal* obj) {
    size_t n = obj->v.obj.len;
    if (n <= 1) return 1;
    if (n <= 16) {
        for (size_t i = 0; i < n; i++) {
            for (size_t j = i + 1; j < n; j++) {
                if (obj->v.obj.pares[i].clave_len == obj->v.obj.pares[j].clave_len &&
                    memcmp(obj->v.obj.pares[i].clave, obj->v.obj.pares[j].clave,
                           obj->v.obj.pares[i].clave_len) == 0)
                    return 0;
            }
        }
        return 1;
    }
    size_t cap = 32;
    while (cap < n * 2) cap *= 2;
    size_t* tabla = (size_t*)malloc(cap * sizeof(size_t));
    if (!tabla) return 0;
    for (size_t i = 0; i < cap; i++) tabla[i] = (size_t)-1;
    size_t mask = cap - 1;
    for (size_t i = 0; i < n; i++) {
        const char* k = obj->v.obj.pares[i].clave;
        size_t klen = obj->v.obj.pares[i].clave_len;
        size_t idx = (size_t)fnv1a_hash(k, klen) & mask;
        while (tabla[idx] != (size_t)-1) {
            size_t prev = tabla[idx];
            if (obj->v.obj.pares[prev].clave_len == klen &&
                memcmp(obj->v.obj.pares[prev].clave, k, klen) == 0) {
                free(tabla);
                return 0;
            }
            idx = (idx + 1) & mask;
        }
        tabla[idx] = i;
    }
    free(tabla);
    return 1;
}

static JsonVal* jp_leer_arreglo(JsonParser* jp, int prof) {
    jp->pos++; /* '[' */
    JsonVal* arr = (JsonVal*)calloc(1, sizeof(JsonVal));
    if (!arr) {
        snprintf(jp->err, sizeof(jp->err), "memoria insuficiente");
        return NULL;
    }
    arr->tipo = JSON_ARREGLO;

    jp_saltar_espacios(jp);
    if (jp->pos < jp->len && jp->p[jp->pos] == ']') {
        jp->pos++;
        return arr;
    }

    for (;;) {
        jp_saltar_espacios(jp);
        JsonVal* elem = jp_leer_valor(jp, prof + 1);
        if (!elem) {
            json_val_liberar(arr);
            return NULL;
        }
        if (arr->v.arr.len == arr->v.arr.cap) {
            size_t ncap = arr->v.arr.cap ? arr->v.arr.cap * 2 : 4;
            JsonVal** ni = (JsonVal**)realloc(arr->v.arr.items, ncap * sizeof(JsonVal*));
            if (!ni) {
                json_val_liberar(elem);
                json_val_liberar(arr);
                snprintf(jp->err, sizeof(jp->err), "memoria insuficiente");
                return NULL;
            }
            arr->v.arr.items = ni;
            arr->v.arr.cap = ncap;
        }
        arr->v.arr.items[arr->v.arr.len++] = elem;

        jp_saltar_espacios(jp);
        if (jp->pos >= jp->len) {
            json_val_liberar(arr);
            snprintf(jp->err, sizeof(jp->err), "arreglo JSON sin cerrar");
            return NULL;
        }
        if (jp->p[jp->pos] == ']') {
            jp->pos++;
            return arr;
        }
        if (jp->p[jp->pos] != ',') {
            json_val_liberar(arr);
            snprintf(jp->err, sizeof(jp->err), "se esperaba ',' o ']' en arreglo JSON");
            return NULL;
        }
        jp->pos++;
    }
}

static JsonVal* jp_leer_objeto(JsonParser* jp, int prof) {
    jp->pos++; /* '{' */
    JsonVal* obj = (JsonVal*)calloc(1, sizeof(JsonVal));
    if (!obj) {
        snprintf(jp->err, sizeof(jp->err), "memoria insuficiente");
        return NULL;
    }
    obj->tipo = JSON_OBJETO;

    jp_saltar_espacios(jp);
    if (jp->pos < jp->len && jp->p[jp->pos] == '}') {
        jp->pos++;
        return obj;
    }

    for (;;) {
        jp_saltar_espacios(jp);
        char* clave = NULL;
        size_t clave_len = 0;
        if (!jp_leer_cadena(jp, &clave, &clave_len)) {
            json_val_liberar(obj);
            return NULL;
        }
        jp_saltar_espacios(jp);
        if (jp->pos >= jp->len || jp->p[jp->pos] != ':') {
            free(clave);
            json_val_liberar(obj);
            snprintf(jp->err, sizeof(jp->err), "se esperaba ':' tras la clave en JSON");
            return NULL;
        }
        jp->pos++;
        jp_saltar_espacios(jp);
        JsonVal* val = jp_leer_valor(jp, prof + 1);
        if (!val) {
            free(clave);
            json_val_liberar(obj);
            return NULL;
        }
        if (obj->v.obj.len == obj->v.obj.cap) {
            size_t ncap = obj->v.obj.cap ? obj->v.obj.cap * 2 : 8;
            JsonPar* np = (JsonPar*)realloc(obj->v.obj.pares, ncap * sizeof(JsonPar));
            if (!np) {
                free(clave);
                json_val_liberar(val);
                json_val_liberar(obj);
                snprintf(jp->err, sizeof(jp->err), "memoria insuficiente");
                return NULL;
            }
            obj->v.obj.pares = np;
            obj->v.obj.cap = ncap;
        }
        obj->v.obj.pares[obj->v.obj.len].clave = clave;
        obj->v.obj.pares[obj->v.obj.len].clave_len = clave_len;
        obj->v.obj.pares[obj->v.obj.len].valor = val;
        obj->v.obj.len++;

        jp_saltar_espacios(jp);
        if (jp->pos >= jp->len) {
            json_val_liberar(obj);
            snprintf(jp->err, sizeof(jp->err), "objeto JSON sin cerrar");
            return NULL;
        }
        if (jp->p[jp->pos] == '}') {
            jp->pos++;
            if (!obj_sin_duplicados(obj)) {
                json_val_liberar(obj);
                snprintf(jp->err, sizeof(jp->err), "clave duplicada en objeto JSON");
                return NULL;
            }
            return obj;
        }
        if (jp->p[jp->pos] != ',') {
            json_val_liberar(obj);
            snprintf(jp->err, sizeof(jp->err), "se esperaba ',' o '}' en objeto JSON");
            return NULL;
        }
        jp->pos++;
    }
}

static JsonVal* jp_leer_valor(JsonParser* jp, int prof) {
    if (prof > SER_MAX_PROFUNDIDAD) {
        snprintf(jp->err, sizeof(jp->err), "profundidad máxima de JSON excedida");
        return NULL;
    }
    jp_saltar_espacios(jp);
    if (jp->pos >= jp->len) {
        snprintf(jp->err, sizeof(jp->err), "fin inesperado de cabecera JSON");
        return NULL;
    }
    uint8_t c = jp->p[jp->pos];
    if (c == '{') return jp_leer_objeto(jp, prof);
    if (c == '[') return jp_leer_arreglo(jp, prof);
    if (c == '"') {
        char* s = NULL;
        size_t slen = 0;
        if (!jp_leer_cadena(jp, &s, &slen)) return NULL;
        JsonVal* jv = (JsonVal*)calloc(1, sizeof(JsonVal));
        if (!jv) {
            free(s);
            snprintf(jp->err, sizeof(jp->err), "memoria insuficiente");
            return NULL;
        }
        jv->tipo = JSON_CADENA;
        jv->v.cad.datos = s;
        jv->v.cad.len = slen;
        return jv;
    }
    if (c == 't') {
        if (jp->pos + 4 <= jp->len && memcmp(jp->p + jp->pos, "true", 4) == 0) {
            jp->pos += 4;
            JsonVal* jv = (JsonVal*)calloc(1, sizeof(JsonVal));
            if (!jv) { snprintf(jp->err, sizeof(jp->err), "memoria insuficiente"); return NULL; }
            jv->tipo = JSON_BOOL;
            jv->v.booleano = 1;
            return jv;
        }
        snprintf(jp->err, sizeof(jp->err), "literal inválido en JSON");
        return NULL;
    }
    if (c == 'f') {
        if (jp->pos + 5 <= jp->len && memcmp(jp->p + jp->pos, "false", 5) == 0) {
            jp->pos += 5;
            JsonVal* jv = (JsonVal*)calloc(1, sizeof(JsonVal));
            if (!jv) { snprintf(jp->err, sizeof(jp->err), "memoria insuficiente"); return NULL; }
            jv->tipo = JSON_BOOL;
            jv->v.booleano = 0;
            return jv;
        }
        snprintf(jp->err, sizeof(jp->err), "literal inválido en JSON");
        return NULL;
    }
    if (c == 'n') {
        if (jp->pos + 4 <= jp->len && memcmp(jp->p + jp->pos, "null", 4) == 0) {
            jp->pos += 4;
            JsonVal* jv = (JsonVal*)calloc(1, sizeof(JsonVal));
            if (!jv) { snprintf(jp->err, sizeof(jp->err), "memoria insuficiente"); return NULL; }
            jv->tipo = JSON_NULO;
            return jv;
        }
        snprintf(jp->err, sizeof(jp->err), "literal inválido en JSON");
        return NULL;
    }
    if (c == '-' || isdigit(c)) {
        return jp_leer_numero(jp);
    }
    snprintf(jp->err, sizeof(jp->err), "carácter inesperado '%c' en JSON",
             (c >= 0x20 && c < 0x7F) ? (char)c : '?');
    return NULL;
}

static JsonVal* parsear_json_objeto(const uint8_t* buf, size_t len,
                                    char* err_buf, size_t err_cap) {
    if (!validar_utf8(buf, len)) {
        snprintf(err_buf, err_cap, "cabecera JSON no es UTF-8 válido");
        return NULL;
    }
    JsonParser jp;
    jp.p = buf;
    jp.len = len;
    jp.pos = 0;
    jp.err[0] = '\0';

    jp_saltar_espacios(&jp);
    if (jp.pos >= jp.len || jp.p[jp.pos] != '{') {
        snprintf(err_buf, err_cap, "la cabecera JSON debe ser un objeto '{...}'");
        return NULL;
    }
    JsonVal* raiz = jp_leer_objeto(&jp, 0);
    if (!raiz) {
        snprintf(err_buf, err_cap, "%s", jp.err);
        return NULL;
    }
    jp_saltar_espacios(&jp);
    if (jp.pos != jp.len) {
        json_val_liberar(raiz);
        snprintf(err_buf, err_cap, "datos inesperados al final de la cabecera JSON");
        return NULL;
    }
    return raiz;
}

static const JsonVal* json_obj_buscar(const JsonVal* obj, const char* clave) {
    if (!obj || obj->tipo != JSON_OBJETO) return NULL;
    size_t klen = strlen(clave);
    for (size_t i = 0; i < obj->v.obj.len; i++) {
        if (obj->v.obj.pares[i].clave_len == klen &&
            memcmp(obj->v.obj.pares[i].clave, clave, klen) == 0)
            return obj->v.obj.pares[i].valor;
    }
    return NULL;
}

/* Convierte un JsonVal arbitrario a LatValor (usado para `estado` de checkpoint). */
static LatValor json_a_latvalor(const JsonVal* jv) {
    switch (jv->tipo) {
        case JSON_NULO:
            return lat_nulo();
        case JSON_BOOL:
            return lat_logico(jv->v.booleano);
        case JSON_NUM:
            return lat_numero(jv->v.num.dbl);
        case JSON_CADENA:
            return lat_cadena_desde_bytes(jv->v.cad.datos, jv->v.cad.len);
        case JSON_ARREGLO: {
            size_t n = jv->v.arr.len;
            LatValor* args = n ? (LatValor*)malloc(n * sizeof(LatValor)) : NULL;
            if (n && !args) return lat_nulo();
            for (size_t i = 0; i < n; i++) args[i] = json_a_latvalor(jv->v.arr.items[i]);
            LatValor res = lat_lista_de_args(n, args);
            free(args);
            return res;
        }
        case JSON_OBJETO: {
            size_t n = jv->v.obj.len;
            LatValor* args = n ? (LatValor*)malloc(n * 2 * sizeof(LatValor)) : NULL;
            if (n && !args) return lat_nulo();
            for (size_t i = 0; i < n; i++) {
                args[i * 2] = lat_cadena_desde_bytes(jv->v.obj.pares[i].clave,
                                                     jv->v.obj.pares[i].clave_len);
                args[i * 2 + 1] = json_a_latvalor(jv->v.obj.pares[i].valor);
            }
            LatValor res = lat_dic_de_args(n, args);
            free(args);
            return res;
        }
    }
    return lat_nulo();
}

/* -------------------------------------------------------------------------
 * Descriptores de tensores y E/S binaria segura
 * ---------------------------------------------------------------------- */

typedef struct {
    char* nombre;
    size_t nombre_len;
    int tipo_lat;       /* LAT_TENSOR_F32/F64/I32/I64 */
    int desde_f16;      /* 1 si el archivo guarda F16 (convertir a F32 en carga) */
    size_t esz_archivo; /* bytes por elemento en el archivo */
    size_t esz_destino; /* bytes por elemento en memoria */
    size_t grado;
    size_t* forma;
    size_t* pasos;
    size_t numel;
    size_t bytes_destino;
    uint64_t offset_inicio;
    uint64_t offset_fin;
    void* buf;          /* buffer alineado a 64 bytes */
} SerTensorDesc;

static void ser_tensor_desc_limpiar(SerTensorDesc* descs, size_t n) {
    if (!descs) return;
    for (size_t i = 0; i < n; i++) {
        free(descs[i].nombre);
        free(descs[i].forma);
        free(descs[i].pasos);
        if (descs[i].buf) lat_memoria_alineada_liberar(descs[i].buf);
    }
    free(descs);
}

static size_t tam_elem_tipo(int tipo) {
    switch (tipo) {
        case LAT_TENSOR_F32: return sizeof(float);
        case LAT_TENSOR_F64: return sizeof(double);
        case LAT_TENSOR_I32: return sizeof(int32_t);
        case LAT_TENSOR_I64: return sizeof(int64_t);
    }
    return 0;
}

static const char* dtype_safetensors_de_tipo(int tipo) {
    switch (tipo) {
        case LAT_TENSOR_F32: return "F32";
        case LAT_TENSOR_F64: return "F64";
        case LAT_TENSOR_I32: return "I32";
        case LAT_TENSOR_I64: return "I64";
    }
    return NULL;
}

static int parse_dtype_safetensors(const char* s, size_t len,
                                   int* tipo_out, int* f16_out, size_t* esz_out) {
    if (len == 3 && memcmp(s, "F32", 3) == 0) {
        *tipo_out = LAT_TENSOR_F32;
        *f16_out = 0;
        *esz_out = 4;
        return 1;
    }
    if (len == 3 && memcmp(s, "F64", 3) == 0) {
        *tipo_out = LAT_TENSOR_F64;
        *f16_out = 0;
        *esz_out = 8;
        return 1;
    }
    if (len == 3 && memcmp(s, "I32", 3) == 0) {
        *tipo_out = LAT_TENSOR_I32;
        *f16_out = 0;
        *esz_out = 4;
        return 1;
    }
    if (len == 3 && memcmp(s, "I64", 3) == 0) {
        *tipo_out = LAT_TENSOR_I64;
        *f16_out = 0;
        *esz_out = 8;
        return 1;
    }
    if (len == 3 && memcmp(s, "F16", 3) == 0) {
        *tipo_out = LAT_TENSOR_F32;
        *f16_out = 1;
        *esz_out = 2;
        return 1;
    }
    return 0;
}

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

static int parsear_entrada_tensor(const char* nombre, size_t nombre_len,
                                  const JsonVal* entry, uint64_t data_section_size,
                                  SerTensorDesc* out, char* err_buf, size_t err_cap) {
    memset(out, 0, sizeof(*out));
    if (!entry || entry->tipo != JSON_OBJETO) {
        snprintf(err_buf, err_cap, "descriptor de tensor '%s' no es un objeto", nombre);
        return 0;
    }
    const JsonVal* jdtype = json_obj_buscar(entry, "dtype");
    const JsonVal* jshape = json_obj_buscar(entry, "shape");
    const JsonVal* joffs = json_obj_buscar(entry, "data_offsets");
    if (!jdtype || jdtype->tipo != JSON_CADENA) {
        snprintf(err_buf, err_cap, "tensor '%s': falta 'dtype' válido", nombre);
        return 0;
    }
    if (!parse_dtype_safetensors(jdtype->v.cad.datos, jdtype->v.cad.len,
                                 &out->tipo_lat, &out->desde_f16, &out->esz_archivo)) {
        snprintf(err_buf, err_cap, "tensor '%s': dtype '%s' no soportado",
                 nombre, jdtype->v.cad.datos);
        return 0;
    }
    out->esz_destino = tam_elem_tipo(out->tipo_lat);

    if (!jshape || jshape->tipo != JSON_ARREGLO) {
        snprintf(err_buf, err_cap, "tensor '%s': falta 'shape' válido", nombre);
        return 0;
    }
    size_t grado = jshape->v.arr.len;
    if (grado > ((size_t)-1) / sizeof(size_t)) {
        snprintf(err_buf, err_cap, "tensor '%s': demasiadas dimensiones", nombre);
        return 0;
    }
    uint64_t numel_u64 = 1;
    for (size_t i = 0; i < grado; i++) {
        const JsonVal* d = jshape->v.arr.items[i];
        if (!d || d->tipo != JSON_NUM || !d->v.num.es_u64 ||
            d->v.num.u64 > (uint64_t)((size_t)-1)) {
            snprintf(err_buf, err_cap, "tensor '%s': dimensión inválida en 'shape'", nombre);
            return 0;
        }
        if (!mul_u64(numel_u64, d->v.num.u64, &numel_u64)) {
            snprintf(err_buf, err_cap, "tensor '%s': la forma desborda uint64", nombre);
            return 0;
        }
    }
    if (numel_u64 > (uint64_t)((size_t)-1)) {
        snprintf(err_buf, err_cap, "tensor '%s': cantidad de elementos desborda size_t", nombre);
        return 0;
    }
    out->numel = (size_t)numel_u64;

    uint64_t expected_archivo_u64 = 0;
    if (!mul_u64(numel_u64, (uint64_t)out->esz_archivo, &expected_archivo_u64)) {
        snprintf(err_buf, err_cap, "tensor '%s': tamaño en archivo desborda uint64", nombre);
        return 0;
    }
    if (!mul_size(out->numel, out->esz_destino, &out->bytes_destino)) {
        snprintf(err_buf, err_cap, "tensor '%s': tamaño en memoria desborda size_t", nombre);
        return 0;
    }

    if (!joffs || joffs->tipo != JSON_ARREGLO || joffs->v.arr.len != 2) {
        snprintf(err_buf, err_cap, "tensor '%s': 'data_offsets' debe tener 2 elementos", nombre);
        return 0;
    }
    const JsonVal* j0 = joffs->v.arr.items[0];
    const JsonVal* j1 = joffs->v.arr.items[1];
    if (!j0 || j0->tipo != JSON_NUM || !j0->v.num.es_u64 ||
        !j1 || j1->tipo != JSON_NUM || !j1->v.num.es_u64) {
        snprintf(err_buf, err_cap, "tensor '%s': 'data_offsets' deben ser enteros no negativos", nombre);
        return 0;
    }
    uint64_t begin = j0->v.num.u64;
    uint64_t end = j1->v.num.u64;
    if (begin > end || end > data_section_size) {
        snprintf(err_buf, err_cap,
                 "tensor '%s': data_offsets [%llu, %llu] fuera de la sección de datos (%llu bytes)",
                 nombre, (unsigned long long)begin, (unsigned long long)end,
                 (unsigned long long)data_section_size);
        return 0;
    }
    if ((end - begin) != expected_archivo_u64) {
        snprintf(err_buf, err_cap,
                 "tensor '%s': rango de datos (%llu bytes) no coincide con la forma/dtype (%llu bytes)",
                 nombre, (unsigned long long)(end - begin),
                 (unsigned long long)expected_archivo_u64);
        return 0;
    }
    out->offset_inicio = begin;
    out->offset_fin = end;

    out->nombre = (char*)malloc(nombre_len + 1);
    if (!out->nombre) {
        snprintf(err_buf, err_cap, "memoria insuficiente");
        return 0;
    }
    memcpy(out->nombre, nombre, nombre_len + 1);
    out->nombre_len = nombre_len;
    out->grado = grado;
    if (grado > 0) {
        out->forma = (size_t*)malloc(grado * sizeof(size_t));
        out->pasos = (size_t*)malloc(grado * sizeof(size_t));
        if (!out->forma || !out->pasos) {
            snprintf(err_buf, err_cap, "memoria insuficiente");
            return 0;
        }
        for (size_t i = 0; i < grado; i++)
            out->forma[i] = (size_t)jshape->v.arr.items[i]->v.num.u64;
        if (!calcular_pasos(out->forma, grado, out->pasos)) {
            snprintf(err_buf, err_cap, "tensor '%s': pasos desbordan size_t", nombre);
            return 0;
        }
    }
    return 1;
}

static FILE* abrir_y_medir_lectura(const char* ruta, uint64_t* file_size_out,
                                   const char* ctx) {
    FILE* f = fopen(ruta, "rb");
    if (!f) {
        int e = errno;
        lat_lanzar_error("%s: no se pudo abrir '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return NULL;
    }
    if (SER_FSEEK(f, 0, SEEK_END) != 0) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo posicionar en '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return NULL;
    }
    SerOff tam = SER_FTELL(f);
    if (tam < 0) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo consultar el tamaño de '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return NULL;
    }
    if (SER_FSEEK(f, 0, SEEK_SET) != 0) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo rebobinar '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return NULL;
    }
    *file_size_out = (uint64_t)tam;
    return f;
}

/* Lee `count` tensores desde `f` empezando en `data_base` (relativo al inicio
 * del archivo). En cualquier error libera `descs` y cierra `f` antes de lanzar. */
static void leer_datos_tensores(FILE* f, uint64_t data_base, SerTensorDesc* descs,
                                size_t count, JsonVal* raiz_a_liberar,
                                const char* ctx) {
    int le = host_es_little_endian();
    for (size_t i = 0; i < count; i++) {
        SerTensorDesc* d = &descs[i];
        d->buf = lat_memoria_alineada_reservar(d->bytes_destino);
        if (!d->buf) {
            fclose(f);
            json_val_liberar(raiz_a_liberar);
            ser_tensor_desc_limpiar(descs, count);
            lat_lanzar_error("%s: memoria insuficiente para tensor '%s' (%zu bytes)",
                             ctx, d->nombre, d->bytes_destino);
            return;
        }
        if (d->bytes_destino > 0) memset(d->buf, 0, d->bytes_destino);
        uint64_t bytes_leer = d->offset_fin - d->offset_inicio;
        if (bytes_leer == 0) continue;

        uint64_t pos_abs = data_base + d->offset_inicio;
        if (pos_abs > (uint64_t)INT64_MAX) {
            fclose(f);
            json_val_liberar(raiz_a_liberar);
            ser_tensor_desc_limpiar(descs, count);
            lat_lanzar_error("%s: desplazamiento fuera de rango en archivo", ctx);
            return;
        }
        if (SER_FSEEK(f, (SerOff)pos_abs, SEEK_SET) != 0) {
            fclose(f);
            json_val_liberar(raiz_a_liberar);
            ser_tensor_desc_limpiar(descs, count);
            lat_lanzar_error("%s: error al posicionar datos del tensor '%s'", ctx, d->nombre);
            return;
        }
        if (!d->desde_f16) {
            size_t nread = fread(d->buf, 1, (size_t)bytes_leer, f);
            if (nread != (size_t)bytes_leer) {
                fclose(f);
                json_val_liberar(raiz_a_liberar);
                ser_tensor_desc_limpiar(descs, count);
                lat_lanzar_error("%s: archivo truncado al leer datos de '%s'", ctx, d->nombre);
                return;
            }
            if (!le) invertir_bytes_elem((uint8_t*)d->buf, d->numel, d->esz_destino);
        } else {
            uint8_t* tmp = (uint8_t*)malloc((size_t)bytes_leer);
            if (!tmp) {
                fclose(f);
                json_val_liberar(raiz_a_liberar);
                ser_tensor_desc_limpiar(descs, count);
                lat_lanzar_error("%s: memoria insuficiente al leer F16", ctx);
                return;
            }
            size_t nread = fread(tmp, 1, (size_t)bytes_leer, f);
            if (nread != (size_t)bytes_leer) {
                free(tmp);
                fclose(f);
                json_val_liberar(raiz_a_liberar);
                ser_tensor_desc_limpiar(descs, count);
                lat_lanzar_error("%s: archivo truncado al leer datos F16 de '%s'", ctx, d->nombre);
                return;
            }
            float* dst = (float*)d->buf;
            for (size_t k = 0; k < d->numel; k++)
                dst[k] = f16_a_f32(leer_u16_le(tmp + k * 2));
            free(tmp);
        }
    }
}

/* Transfiere cada SerTensorDesc ya leído a un LatDic nombre -> LatTensor. */
static LatValor construir_dic_tensores(SerTensorDesc* descs, size_t count,
                                       const char* ctx) {
    LatValor* args = count ? (LatValor*)malloc(count * 2 * sizeof(LatValor)) : NULL;
    if (count && !args) {
        ser_tensor_desc_limpiar(descs, count);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    for (size_t i = 0; i < count; i++) {
        SerTensorDesc* d = &descs[i];
        LatTensor* t = (LatTensor*)lat_bloque_nuevo(sizeof(LatTensor), LAT_BLOQUE_TENSOR);
        if (!t) {
            free(args);
            ser_tensor_desc_limpiar(descs, count);
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        t->refs = 1;
        t->tipo = d->tipo_lat;
        t->grado = d->grado;
        t->forma = d->forma;
        t->pasos = d->pasos;
        t->desplazamiento = 0;
        t->datos = d->buf;
        t->propietario = d->buf;
        t->base = NULL;
        t->bytes = d->bytes_destino;

        /* Propiedad transferida al LatTensor. */
        d->forma = NULL;
        d->pasos = NULL;
        d->buf = NULL;

        LatValor tv;
        tv.tipo = LAT_TENSOR;
        tv.como.tensor = t;
        args[i * 2] = lat_cadena_desde_bytes(d->nombre, d->nombre_len);
        args[i * 2 + 1] = tv;
    }
    LatValor dic = lat_dic_de_args(count, args);
    free(args);
    ser_tensor_desc_limpiar(descs, count);
    return dic;
}

/* -------------------------------------------------------------------------
 * Lectura de cabecera safetensors (compartida por cargar_safetensors y metadatos)
 * ---------------------------------------------------------------------- */

static void validar_metadata_safetensors(const JsonVal* jmeta, char* err_buf,
                                         size_t err_cap) {
    if (!jmeta || jmeta->tipo != JSON_OBJETO) {
        snprintf(err_buf, err_cap, "'__metadata__' debe ser un objeto JSON clave->cadena");
        return;
    }
    for (size_t i = 0; i < jmeta->v.obj.len; i++) {
        if (jmeta->v.obj.pares[i].valor->tipo != JSON_CADENA) {
            snprintf(err_buf, err_cap,
                     "'__metadata__'['%s'] debe ser una cadena",
                     jmeta->v.obj.pares[i].clave);
            return;
        }
    }
    err_buf[0] = '\0';
}

static LatValor lat_dic_de_metadata_st(const JsonVal* jmeta) {
    if (!jmeta) return lat_dic_de_args(0, NULL);
    size_t n = jmeta->v.obj.len;
    LatValor* args = n ? (LatValor*)malloc(n * 2 * sizeof(LatValor)) : NULL;
    if (n && !args) return lat_dic_de_args(0, NULL);
    for (size_t i = 0; i < n; i++) {
        const JsonPar* p = &jmeta->v.obj.pares[i];
        args[i * 2] = lat_cadena_desde_bytes(p->clave, p->clave_len);
        args[i * 2 + 1] = lat_cadena_desde_bytes(p->valor->v.cad.datos,
                                                 p->valor->v.cad.len);
    }
    LatValor res = lat_dic_de_args(n, args);
    free(args);
    return res;
}

static void leer_cabecera_safetensors(FILE* f, uint64_t file_size, const char* ctx,
                                      uint64_t* header_len_out, JsonVal** raiz_out,
                                      SerTensorDesc** descs_out, size_t* n_tensores_out,
                                      const JsonVal** jmeta_out) {
    if (file_size < 8ULL) {
        fclose(f);
        lat_lanzar_error("%s: archivo safetensors truncado (menor de 8 bytes)", ctx);
        return;
    }
    uint8_t hdr8[8];
    if (fread(hdr8, 1, 8, f) != 8) {
        fclose(f);
        lat_lanzar_error("%s: no se pudo leer el tamaño de cabecera safetensors", ctx);
        return;
    }
    uint64_t hlen = leer_u64_le(hdr8);
    if (hlen < 2ULL || hlen > SER_MAX_CABECERA_BYTES || hlen > file_size - 8ULL) {
        fclose(f);
        lat_lanzar_error("%s: tamaño de cabecera safetensors inválido (%llu bytes)",
                         ctx, (unsigned long long)hlen);
        return;
    }
    uint8_t* jbuf = (uint8_t*)malloc((size_t)hlen);
    if (!jbuf) {
        fclose(f);
        lat_lanzar_error("%s: memoria insuficiente para cabecera (%llu bytes)",
                         ctx, (unsigned long long)hlen);
        return;
    }
    if (fread(jbuf, 1, (size_t)hlen, f) != (size_t)hlen) {
        free(jbuf);
        fclose(f);
        lat_lanzar_error("%s: cabecera safetensors truncada", ctx);
        return;
    }
    char err[256];
    err[0] = '\0';
    JsonVal* raiz = parsear_json_objeto(jbuf, (size_t)hlen, err, sizeof(err));
    free(jbuf);
    if (!raiz) {
        fclose(f);
        lat_lanzar_error("%s: %s", ctx, err);
        return;
    }

    uint64_t data_section_size = file_size - 8ULL - hlen;
    const JsonVal* jmeta = NULL;
    size_t max_tensores = raiz->v.obj.len;
    SerTensorDesc* descs = max_tensores
        ? (SerTensorDesc*)calloc(max_tensores, sizeof(SerTensorDesc))
        : NULL;
    if (max_tensores && !descs) {
        json_val_liberar(raiz);
        fclose(f);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return;
    }

    size_t nt = 0;
    for (size_t i = 0; i < raiz->v.obj.len; i++) {
        const JsonPar* p = &raiz->v.obj.pares[i];
        if (p->clave_len == 12 && memcmp(p->clave, "__metadata__", 12) == 0) {
            validar_metadata_safetensors(p->valor, err, sizeof(err));
            if (err[0] != '\0') {
                ser_tensor_desc_limpiar(descs, nt);
                json_val_liberar(raiz);
                fclose(f);
                lat_lanzar_error("%s: %s", ctx, err);
                return;
            }
            jmeta = p->valor;
            continue;
        }
        if (!parsear_entrada_tensor(p->clave, p->clave_len, p->valor,
                                    data_section_size, &descs[nt], err, sizeof(err))) {
            ser_tensor_desc_limpiar(descs, nt + 1);
            json_val_liberar(raiz);
            fclose(f);
            lat_lanzar_error("%s: %s", ctx, err);
            return;
        }
        nt++;
    }

    *header_len_out = hlen;
    *raiz_out = raiz;
    *descs_out = descs;
    *n_tensores_out = nt;
    if (jmeta_out) *jmeta_out = jmeta;
}

/* -------------------------------------------------------------------------
 * Lectura de cabecera checkpoint LATCKPT
 * ---------------------------------------------------------------------- */

static void leer_cabecera_checkpoint(FILE* f, uint64_t file_size, const char* ctx,
                                     uint64_t* json_len_out, JsonVal** raiz_out,
                                     const JsonVal** jestado_out,
                                     SerTensorDesc** descs_out, size_t* n_tensores_out) {
    if (file_size < SER_CKPT_HEADER_BYTES) {
        fclose(f);
        lat_lanzar_error("%s: archivo checkpoint truncado (menor de 24 bytes)", ctx);
        return;
    }
    uint8_t hdr[24];
    if (fread(hdr, 1, 24, f) != 24) {
        fclose(f);
        lat_lanzar_error("%s: no se pudo leer la cabecera del checkpoint", ctx);
        return;
    }
    if (memcmp(hdr, SER_CKPT_MAGIC, 8) != 0) {
        fclose(f);
        lat_lanzar_error("%s: firma mágica de checkpoint inválida", ctx);
        return;
    }
    uint32_t ver = leer_u32_le(hdr + 8);
    uint32_t flags = leer_u32_le(hdr + 12);
    uint64_t jlen = leer_u64_le(hdr + 16);
    if (ver != SER_CKPT_VERSION) {
        fclose(f);
        lat_lanzar_error("%s: versión de checkpoint %u no soportada", ctx, ver);
        return;
    }
    if (flags != 0) {
        fclose(f);
        lat_lanzar_error("%s: banderas de checkpoint (%u) no soportadas", ctx, flags);
        return;
    }
    if (jlen < 2ULL || jlen > SER_MAX_CABECERA_BYTES ||
        jlen > file_size - SER_CKPT_HEADER_BYTES) {
        fclose(f);
        lat_lanzar_error("%s: tamaño de cabecera JSON de checkpoint inválido (%llu bytes)",
                         ctx, (unsigned long long)jlen);
        return;
    }

    uint8_t* jbuf = (uint8_t*)malloc((size_t)jlen);
    if (!jbuf) {
        fclose(f);
        lat_lanzar_error("%s: memoria insuficiente para cabecera (%llu bytes)",
                         ctx, (unsigned long long)jlen);
        return;
    }
    if (fread(jbuf, 1, (size_t)jlen, f) != (size_t)jlen) {
        free(jbuf);
        fclose(f);
        lat_lanzar_error("%s: cabecera de checkpoint truncada", ctx);
        return;
    }

    char err[256];
    err[0] = '\0';
    JsonVal* raiz = parsear_json_objeto(jbuf, (size_t)jlen, err, sizeof(err));
    free(jbuf);
    if (!raiz) {
        fclose(f);
        lat_lanzar_error("%s: %s", ctx, err);
        return;
    }

    const JsonVal* jver = json_obj_buscar(raiz, "version");
    const JsonVal* jestado = json_obj_buscar(raiz, "estado");
    const JsonVal* jtens = json_obj_buscar(raiz, "tensores");
    if (!jver || jver->tipo != JSON_NUM || !jver->v.num.es_u64 ||
        jver->v.num.u64 != SER_CKPT_VERSION) {
        json_val_liberar(raiz);
        fclose(f);
        lat_lanzar_error("%s: campo 'version' inválido en cabecera de checkpoint", ctx);
        return;
    }
    if (!jestado || jestado->tipo != JSON_OBJETO) {
        json_val_liberar(raiz);
        fclose(f);
        lat_lanzar_error("%s: campo 'estado' debe ser un objeto JSON", ctx);
        return;
    }
    if (!jtens || jtens->tipo != JSON_OBJETO) {
        json_val_liberar(raiz);
        fclose(f);
        lat_lanzar_error("%s: campo 'tensores' debe ser un objeto JSON", ctx);
        return;
    }

    uint64_t data_section_size = file_size - SER_CKPT_HEADER_BYTES - jlen;
    size_t nt = jtens->v.obj.len;
    SerTensorDesc* descs = nt ? (SerTensorDesc*)calloc(nt, sizeof(SerTensorDesc)) : NULL;
    if (nt && !descs) {
        json_val_liberar(raiz);
        fclose(f);
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return;
    }
    for (size_t i = 0; i < nt; i++) {
        const JsonPar* p = &jtens->v.obj.pares[i];
        if (!parsear_entrada_tensor(p->clave, p->clave_len, p->valor,
                                    data_section_size, &descs[i], err, sizeof(err))) {
            ser_tensor_desc_limpiar(descs, i + 1);
            json_val_liberar(raiz);
            fclose(f);
            lat_lanzar_error("%s: %s", ctx, err);
            return;
        }
    }

    *json_len_out = jlen;
    *raiz_out = raiz;
    *jestado_out = jestado;
    *descs_out = descs;
    *n_tensores_out = nt;
}

/* -------------------------------------------------------------------------
 * Escritura común de descriptores y buffers de tensores
 * ---------------------------------------------------------------------- */

typedef struct {
    const char* nombre;
    const LatTensor* tensor;
    size_t numel;
    size_t bytes;
    uint64_t off_inicio;
    uint64_t off_fin;
} SerWriteItem;

static int es_tensor_contiguo(const LatTensor* t) {
    if (t->grado == 0) return 1;
    for (size_t i = 0; i < t->grado; i++)
        if (t->forma[i] == 0) return 1;
    size_t esperado = 1;
    for (size_t i = t->grado; i-- > 0;) {
        if (t->forma[i] == 1) continue;
        if (t->pasos[i] != esperado) return 0;
        if (!mul_size(esperado, t->forma[i], &esperado)) return 0;
    }
    return 1;
}

static size_t tensor_offset_logico(const LatTensor* t, size_t linear) {
    size_t off = t->desplazamiento;
    for (size_t i = t->grado; i-- > 0;) {
        size_t dim = t->forma[i];
        size_t coord = dim ? (linear % dim) : 0;
        linear = dim ? (linear / dim) : 0;
        off += coord * t->pasos[i];
    }
    return off;
}

static void validar_dic_tensores_salida(LatValor tensores_v, int prohibir_metadata_key,
                                        SerWriteItem** items_out, size_t* count_out,
                                        const char* ctx) {
    if (tensores_v.tipo != LAT_DICCIONARIO || !tensores_v.como.dic) {
        lat_lanzar_error("%s: se esperaba un diccionario nombre -> tensor", ctx);
        return;
    }
    LatDic* dic = tensores_v.como.dic;
    size_t n = dic->longitud;
    SerWriteItem* items = n ? (SerWriteItem*)calloc(n, sizeof(SerWriteItem)) : NULL;
    if (n && !items) {
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return;
    }

    uint64_t cursor = 0;
    for (size_t i = 0; i < n; i++) {
        const char* nombre = dic->claves[i];
        if (!nombre) nombre = "";
        if (prohibir_metadata_key && strcmp(nombre, "__metadata__") == 0) {
            free(items);
            lat_lanzar_error("%s: la clave '__metadata__' está reservada", ctx);
            return;
        }
        LatValor tv = dic->valores[i];
        if (tv.tipo != LAT_TENSOR || !tv.como.tensor) {
            free(items);
            lat_lanzar_error("%s: el valor de '%s' debe ser un tensor", ctx, nombre);
            return;
        }
        const LatTensor* t = tv.como.tensor;
        size_t esz = tam_elem_tipo(t->tipo);
        if (esz == 0) {
            free(items);
            lat_lanzar_error("%s: tipo de tensor desconocido en '%s'", ctx, nombre);
            return;
        }
        size_t numel = 1;
        for (size_t k = 0; k < t->grado; k++) {
            if (!mul_size(numel, t->forma[k], &numel)) {
                free(items);
                lat_lanzar_error("%s: forma desborda size_t en '%s'", ctx, nombre);
                return;
            }
        }
        size_t bytes = 0;
        if (!mul_size(numel, esz, &bytes)) {
            free(items);
            lat_lanzar_error("%s: tamaño en bytes desborda size_t en '%s'", ctx, nombre);
            return;
        }
        if ((uint64_t)bytes > UINT64_MAX - cursor) {
            free(items);
            lat_lanzar_error("%s: tamaño total del archivo desborda uint64", ctx);
            return;
        }
        items[i].nombre = nombre;
        items[i].tensor = t;
        items[i].numel = numel;
        items[i].bytes = bytes;
        items[i].off_inicio = cursor;
        cursor += (uint64_t)bytes;
        items[i].off_fin = cursor;
    }

    *items_out = items;
    *count_out = n;
}

static void sb_append_tensor_entry(StrBuf* sb, const SerWriteItem* it) {
    sb_append_json_str(sb, it->nombre);
    sb_append_cstr(sb, ":{\"dtype\":\"");
    sb_append_cstr(sb, dtype_safetensors_de_tipo(it->tensor->tipo));
    sb_append_cstr(sb, "\",\"shape\":[");
    for (size_t i = 0; i < it->tensor->grado; i++) {
        if (i > 0) sb_append_char(sb, ',');
        sb_append_u64(sb, (uint64_t)it->tensor->forma[i]);
    }
    sb_append_cstr(sb, "],\"data_offsets\":[");
    sb_append_u64(sb, it->off_inicio);
    sb_append_char(sb, ',');
    sb_append_u64(sb, it->off_fin);
    sb_append_cstr(sb, "]}");
}

static int escribir_payload_tensores(FILE* f, const SerWriteItem* items, size_t count) {
    int le = host_es_little_endian();
    uint8_t chunk[4096 * 8]; /* >= 32 KiB, múltiplo de hasta 8 bytes */
    for (size_t i = 0; i < count; i++) {
        const SerWriteItem* it = &items[i];
        if (it->bytes == 0) continue;
        const LatTensor* t = it->tensor;
        size_t esz = tam_elem_tipo(t->tipo);
        const uint8_t* base_ptr = (const uint8_t*)t->datos;
        if (es_tensor_contiguo(t)) {
            const uint8_t* src = base_ptr + t->desplazamiento * esz;
            if (le) {
                if (fwrite(src, 1, it->bytes, f) != it->bytes) return 0;
            } else {
                size_t por_lote = sizeof(chunk) / esz;
                size_t off = 0;
                while (off < it->numel) {
                    size_t n = it->numel - off;
                    if (n > por_lote) n = por_lote;
                    memcpy(chunk, src + off * esz, n * esz);
                    invertir_bytes_elem(chunk, n, esz);
                    if (fwrite(chunk, 1, n * esz, f) != n * esz) return 0;
                    off += n;
                }
            }
        } else {
            size_t por_lote = sizeof(chunk) / esz;
            size_t off = 0;
            while (off < it->numel) {
                size_t n = it->numel - off;
                if (n > por_lote) n = por_lote;
                for (size_t k = 0; k < n; k++) {
                    size_t elem_idx = tensor_offset_logico(t, off + k);
                    memcpy(chunk + k * esz, base_ptr + elem_idx * esz, esz);
                }
                if (!le) invertir_bytes_elem(chunk, n, esz);
                if (fwrite(chunk, 1, n * esz, f) != n * esz) return 0;
                off += n;
            }
        }
    }
    return 1;
}

static void sb_pad_8bytes(StrBuf* sb, size_t base_offset) {
    size_t rem = (base_offset + sb->len) % 8;
    if (rem != 0) {
        size_t pad = 8 - rem;
        for (size_t i = 0; i < pad; i++) sb_append_char(sb, ' ');
    }
}

/* -------------------------------------------------------------------------
 * Lector GGUF v3 (IA10)
 *
 * Formato (little-endian):
 *   "GGUF" | version:u32 (=3) | tensor_count:u64 | metadata_kv_count:u64
 *   metadata_kv_count x { clave:string | tipo:u32 | valor }
 *   tensor_count x { nombre:string | n_dim:u32 | ne:u64[n_dim] | tipo:u32
 *                    | offset:u64 (relativo a la seccion de datos) }
 *   <relleno hasta general.alignment (32 por defecto)> | datos alineados
 *
 * Los strings GGUF son u64 longitud + bytes UTF-8 (sin NUL). Los tipos de
 * metadato 0..12 son uint8/int8/uint16/int16/uint32/int32/float32/bool/
 * string/array/uint64/int64/float64. Los enteros y flotantes se convierten a
 * numero de Latino, los bool a logico y los arrays a lista.
 *
 * Tipos ggml soportados: F32 (0), F16 (1), Q4_0 (2) y Q8_0 (8). Todos se
 * exponen como tensores f32 (F16 se convierte y Q4_0/Q8_0 se decuantizan),
 * con las dimensiones `ne` invertidas a la forma row-major convencional
 * (ne=[in, out] -> forma [out, in], que es el orden de los datos).
 * ---------------------------------------------------------------------- */

#define GGUF_VERSION_ESPERADA 3U
#define GGUF_MAX_CADENA ((uint64_t)(256ULL * 1024ULL * 1024ULL))
#define GGUF_MAX_METADATOS 1000000ULL
#define GGUF_MAX_TENSORES 1000000ULL
#define GGUF_MAX_DIMENSIONES 4U
#define GGUF_MAX_LISTA_ELEMENTOS 100000000ULL
#define GGUF_MAX_PROFUNDIDAD 16

#define GGML_TIPO_F32 0U
#define GGML_TIPO_F16 1U
#define GGML_TIPO_Q4_0 2U
#define GGML_TIPO_Q8_0 8U

typedef struct {
    char* clave;
    size_t clave_len;
    LatValor valor;
} GgufMetaPar;

typedef struct {
    uint32_t ggml_tipo;
    uint64_t offset;
    uint64_t bytes_archivo;
} GgufTensorInfo;

typedef struct {
    FILE* f;
    const char* ctx;
    uint64_t size;
    uint64_t pos;
    char err[512];
    GgufMetaPar* meta;
    size_t n_meta;
    size_t cap_meta;
    SerTensorDesc* descs;
    size_t n_descs;
    GgufTensorInfo* infos;
    size_t n_infos;
    uint32_t alineacion;
    uint64_t data_start;
} GgufLectura;

static void gguf_lectura_limpiar(GgufLectura* g, int cerrar_archivo) {
    if (g->meta) {
        for (size_t i = 0; i < g->n_meta; i++) {
            free(g->meta[i].clave);
            lat_valor_liberar(g->meta[i].valor);
        }
        free(g->meta);
    }
    g->meta = NULL;
    g->n_meta = 0;
    g->cap_meta = 0;
    if (g->descs) {
        ser_tensor_desc_limpiar(g->descs, g->n_descs);
        g->descs = NULL;
        g->n_descs = 0;
    }
    free(g->infos);
    g->infos = NULL;
    g->n_infos = 0;
    if (cerrar_archivo && g->f) {
        fclose(g->f);
        g->f = NULL;
    }
}

static int gguf_fijar_error(GgufLectura* g, const char* fmt, ...) {
    if (g->err[0] == '\0') {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(g->err, sizeof(g->err), fmt, ap);
        va_end(ap);
    }
    return 0;
}

static void gguf_abortar(GgufLectura* g) {
    char msg[600];
    snprintf(msg, sizeof(msg), "%s: %s", g->ctx,
             g->err[0] ? g->err : "error desconocido en archivo GGUF");
    gguf_lectura_limpiar(g, 1);
    lat_lanzar_error("%s", msg);
}

static int gguf_leer_bytes(GgufLectura* g, void* dst, size_t n) {
    if (g->pos > g->size || (uint64_t)n > g->size - g->pos)
        return gguf_fijar_error(g, "archivo truncado (faltan datos en offset %llu)",
                                (unsigned long long)g->pos);
    if (n > 0 && fread(dst, 1, n, g->f) != n)
        return gguf_fijar_error(g, "error de lectura en offset %llu",
                                (unsigned long long)g->pos);
    g->pos += (uint64_t)n;
    return 1;
}

static int gguf_u8(GgufLectura* g, uint8_t* out) {
    uint8_t b = 0;
    if (!gguf_leer_bytes(g, &b, 1)) return 0;
    *out = b;
    return 1;
}

static int gguf_u16(GgufLectura* g, uint16_t* out) {
    uint8_t b[2];
    if (!gguf_leer_bytes(g, b, 2)) return 0;
    *out = leer_u16_le(b);
    return 1;
}

static int gguf_u32(GgufLectura* g, uint32_t* out) {
    uint8_t b[4];
    if (!gguf_leer_bytes(g, b, 4)) return 0;
    *out = leer_u32_le(b);
    return 1;
}

static int gguf_u64(GgufLectura* g, uint64_t* out) {
    uint8_t b[8];
    if (!gguf_leer_bytes(g, b, 8)) return 0;
    *out = leer_u64_le(b);
    return 1;
}

static int gguf_f32(GgufLectura* g, float* out) {
    uint32_t bits = 0;
    if (!gguf_u32(g, &bits)) return 0;
    memcpy(out, &bits, sizeof(*out));
    return 1;
}

static int gguf_f64(GgufLectura* g, double* out) {
    uint64_t bits = 0;
    if (!gguf_u64(g, &bits)) return 0;
    memcpy(out, &bits, sizeof(*out));
    return 1;
}

static int gguf_cadena(GgufLectura* g, char** out, size_t* len_out,
                       const char* que) {
    uint64_t len = 0;
    if (!gguf_u64(g, &len)) return 0;
    if (len > GGUF_MAX_CADENA)
        return gguf_fijar_error(g, "%s: cadena demasiado larga (%llu bytes)",
                                que, (unsigned long long)len);
    if (g->pos > g->size || len > g->size - g->pos)
        return gguf_fijar_error(g, "%s: cadena truncada (%llu bytes)",
                                que, (unsigned long long)len);
    char* s = (char*)malloc((size_t)len + 1);
    if (!s)
        return gguf_fijar_error(g, "memoria insuficiente para %s", que);
    if (len > 0 && fread(s, 1, (size_t)len, g->f) != (size_t)len) {
        free(s);
        return gguf_fijar_error(g, "%s: error de lectura", que);
    }
    g->pos += len;
    s[(size_t)len] = '\0';
    if (!validar_utf8((const uint8_t*)s, (size_t)len)) {
        free(s);
        return gguf_fijar_error(g, "%s: texto UTF-8 invalido o con NUL", que);
    }
    *out = s;
    if (len_out) *len_out = (size_t)len;
    return 1;
}

/* Bytes minimos que consume un valor de tipo `tipo` (0 si no se soporta). */
static int gguf_tipo_meta_min_bytes(uint32_t tipo) {
    switch (tipo) {
        case 0: case 1: case 7: return 1;
        case 2: case 3: return 2;
        case 4: case 5: case 6: return 4;
        case 8: case 10: case 11: case 12: return 8;
        case 9: return 12;
        default: return 0;
    }
}

static int gguf_valor_meta(GgufLectura* g, uint32_t tipo, LatValor* out,
                           int prof, const char* clave) {
    switch (tipo) {
        case 0: {
            uint8_t v = 0;
            if (!gguf_u8(g, &v)) return 0;
            *out = lat_numero((double)v);
            return 1;
        }
        case 1: {
            uint8_t v = 0;
            if (!gguf_u8(g, &v)) return 0;
            *out = lat_numero((double)(int8_t)v);
            return 1;
        }
        case 2: {
            uint16_t v = 0;
            if (!gguf_u16(g, &v)) return 0;
            *out = lat_numero((double)v);
            return 1;
        }
        case 3: {
            uint16_t v = 0;
            if (!gguf_u16(g, &v)) return 0;
            *out = lat_numero((double)(int16_t)v);
            return 1;
        }
        case 4: {
            uint32_t v = 0;
            if (!gguf_u32(g, &v)) return 0;
            *out = lat_numero((double)v);
            return 1;
        }
        case 5: {
            uint32_t v = 0;
            if (!gguf_u32(g, &v)) return 0;
            *out = lat_numero((double)(int32_t)v);
            return 1;
        }
        case 6: {
            float v = 0.0f;
            if (!gguf_f32(g, &v)) return 0;
            if (!isfinite(v))
                return gguf_fijar_error(g, "metadato '%s': flotante f32 no finito", clave);
            *out = lat_numero((double)v);
            return 1;
        }
        case 7: {
            uint8_t v = 0;
            if (!gguf_u8(g, &v)) return 0;
            if (v > 1)
                return gguf_fijar_error(g, "metadato '%s': booleano invalido (%u)",
                                        clave, (unsigned)v);
            *out = lat_logico(v != 0);
            return 1;
        }
        case 8: {
            char* s = NULL;
            size_t slen = 0;
            if (!gguf_cadena(g, &s, &slen, "cadena de metadato")) return 0;
            *out = lat_cadena_desde_bytes(s, slen);
            free(s);
            return 1;
        }
        case 9: {
            if (prof >= GGUF_MAX_PROFUNDIDAD)
                return gguf_fijar_error(g, "metadato '%s': listas anidadas demasiado profundas", clave);
            uint32_t elem_tipo = 0;
            uint64_t n = 0;
            if (!gguf_u32(g, &elem_tipo)) return 0;
            int min_bytes = gguf_tipo_meta_min_bytes(elem_tipo);
            if (min_bytes == 0)
                return gguf_fijar_error(g, "metadato '%s': tipo de elemento %u no soportado",
                                        clave, elem_tipo);
            if (!gguf_u64(g, &n)) return 0;
            uint64_t restante = g->size - g->pos;
            if (n > GGUF_MAX_LISTA_ELEMENTOS ||
                n > restante / (uint64_t)min_bytes)
                return gguf_fijar_error(g, "metadato '%s': lista invalida (largo %llu)",
                                        clave, (unsigned long long)n);
            LatValor* items = NULL;
            if (n > 0) {
                if (n > (uint64_t)(SIZE_MAX / sizeof(LatValor)))
                    return gguf_fijar_error(g, "metadato '%s': lista demasiado grande", clave);
                items = (LatValor*)calloc((size_t)n, sizeof(LatValor));
                if (!items)
                    return gguf_fijar_error(g, "metadato '%s': memoria insuficiente para la lista", clave);
            }
            uint64_t hechos = 0;
            for (; hechos < n; hechos++) {
                if (!gguf_valor_meta(g, elem_tipo, &items[hechos], prof + 1, clave)) {
                    for (uint64_t k = 0; k < hechos; k++)
                        lat_valor_liberar(items[k]);
                    free(items);
                    return 0;
                }
            }
            *out = lat_lista_de_args((size_t)n, items);
            free(items);
            return 1;
        }
        case 10: {
            uint64_t v = 0;
            if (!gguf_u64(g, &v)) return 0;
            *out = lat_numero((double)v);
            return 1;
        }
        case 11: {
            uint64_t v = 0;
            if (!gguf_u64(g, &v)) return 0;
            *out = lat_numero((double)(int64_t)v);
            return 1;
        }
        case 12: {
            double v = 0.0;
            if (!gguf_f64(g, &v)) return 0;
            if (!isfinite(v))
                return gguf_fijar_error(g, "metadato '%s': flotante f64 no finito", clave);
            *out = lat_numero(v);
            return 1;
        }
    }
    return gguf_fijar_error(g, "metadato '%s': tipo %u no soportado", clave, tipo);
}

static int gguf_meta_agregar(GgufLectura* g, char* clave, size_t clave_len,
                             LatValor valor) {
    if (g->n_meta == g->cap_meta) {
        size_t nueva = g->cap_meta ? g->cap_meta * 2 : 16;
        if (nueva > (size_t)GGUF_MAX_METADATOS)
            nueva = (size_t)GGUF_MAX_METADATOS;
        if (nueva <= g->n_meta || nueva > SIZE_MAX / sizeof(GgufMetaPar)) {
            free(clave);
            lat_valor_liberar(valor);
            return gguf_fijar_error(g, "demasiados metadatos");
        }
        GgufMetaPar* p = (GgufMetaPar*)realloc(g->meta, nueva * sizeof(GgufMetaPar));
        if (!p) {
            free(clave);
            lat_valor_liberar(valor);
            return gguf_fijar_error(g, "memoria insuficiente para metadatos");
        }
        g->meta = p;
        g->cap_meta = nueva;
    }
    g->meta[g->n_meta].clave = clave;
    g->meta[g->n_meta].clave_len = clave_len;
    g->meta[g->n_meta].valor = valor;
    g->n_meta++;
    return 1;
}

static int gguf_leer_metadatos(GgufLectura* g, uint64_t count) {
    if (count > GGUF_MAX_METADATOS)
        return gguf_fijar_error(g, "cantidad de metadatos excesiva (%llu)",
                                (unsigned long long)count);
    if (count > (g->size - g->pos) / 13ULL)
        return gguf_fijar_error(g, "cantidad de metadatos (%llu) supera el tamano del archivo",
                                (unsigned long long)count);

    for (uint64_t i = 0; i < count; i++) {
        char* clave = NULL;
        size_t clave_len = 0;
        if (!gguf_cadena(g, &clave, &clave_len, "clave de metadato")) return 0;
        if (clave_len == 0) {
            free(clave);
            return gguf_fijar_error(g, "clave de metadato vacia");
        }
        uint32_t tipo = 0;
        if (!gguf_u32(g, &tipo)) {
            free(clave);
            return 0;
        }
        if (gguf_tipo_meta_min_bytes(tipo) == 0) {
            int ok = gguf_fijar_error(g, "metadato '%s': tipo %u no soportado", clave, tipo);
            free(clave);
            return ok;
        }
        LatValor valor;
        memset(&valor, 0, sizeof(valor));
        valor.tipo = LAT_NULO;
        if (!gguf_valor_meta(g, tipo, &valor, 0, clave)) {
            free(clave);
            return 0;
        }
        for (size_t k = 0; k < g->n_meta; k++) {
            if (strcmp(g->meta[k].clave, clave) == 0) {
                int ok = gguf_fijar_error(g, "metadato duplicado '%s'", clave);
                free(clave);
                lat_valor_liberar(valor);
                return ok;
            }
        }
        if (strcmp(clave, "general.alignment") == 0) {
            if (valor.tipo != LAT_NUMERO || !isfinite(valor.como.numero) ||
                valor.como.numero != floor(valor.como.numero) ||
                valor.como.numero < 1.0 || valor.como.numero > 1048576.0) {
                int ok = gguf_fijar_error(g,
                    "general.alignment invalido (debe ser un entero entre 1 y 1048576)");
                free(clave);
                lat_valor_liberar(valor);
                return ok;
            }
            uint32_t al = (uint32_t)valor.como.numero;
            if ((al & (al - 1U)) != 0U) {
                int ok = gguf_fijar_error(g,
                    "general.alignment (%u) debe ser potencia de dos", al);
                free(clave);
                lat_valor_liberar(valor);
                return ok;
            }
            g->alineacion = al;
        }
        if (!gguf_meta_agregar(g, clave, clave_len, valor)) return 0;
    }
    return 1;
}

static int gguf_leer_tabla_tensores(GgufLectura* g, uint64_t count) {
    if (count > GGUF_MAX_TENSORES)
        return gguf_fijar_error(g, "cantidad de tensores excesiva (%llu)",
                                (unsigned long long)count);
    if (count > (g->size - g->pos) / 32ULL)
        return gguf_fijar_error(g, "cantidad de tensores (%llu) supera el tamano del archivo",
                                (unsigned long long)count);

    size_t nt = (size_t)count;
    g->descs = nt ? (SerTensorDesc*)calloc(nt, sizeof(SerTensorDesc)) : NULL;
    g->infos = nt ? (GgufTensorInfo*)calloc(nt, sizeof(GgufTensorInfo)) : NULL;
    if (nt && (!g->descs || !g->infos))
        return gguf_fijar_error(g, "memoria insuficiente para la tabla de tensores");
    g->n_descs = 0;
    g->n_infos = nt;

    for (size_t i = 0; i < nt; i++) {
        char* nombre = NULL;
        size_t nombre_len = 0;
        if (!gguf_cadena(g, &nombre, &nombre_len, "nombre de tensor")) {
            g->n_infos = i;
            return 0;
        }
        if (nombre_len == 0) {
            free(nombre);
            g->n_infos = i;
            return gguf_fijar_error(g, "nombre de tensor vacio");
        }
        for (size_t k = 0; k < i; k++) {
            if (strcmp(g->descs[k].nombre, nombre) == 0) {
                int ok = gguf_fijar_error(g, "tensor duplicado '%s'", nombre);
                free(nombre);
                g->n_infos = i;
                return ok;
            }
        }
        SerTensorDesc* d = &g->descs[i];
        GgufTensorInfo* info = &g->infos[i];
        d->nombre = nombre;
        d->nombre_len = nombre_len;
        g->n_descs = i + 1;

        uint32_t ndim = 0;
        if (!gguf_u32(g, &ndim)) return 0;
        if (ndim < 1 || ndim > GGUF_MAX_DIMENSIONES)
            return gguf_fijar_error(g, "tensor '%s': cantidad de dimensiones %u no soportada (1..4)",
                                    nombre, ndim);
        uint64_t ne[GGUF_MAX_DIMENSIONES];
        for (uint32_t k = 0; k < ndim; k++) {
            if (!gguf_u64(g, &ne[k])) return 0;
            if (ne[k] == 0)
                return gguf_fijar_error(g, "tensor '%s': dimension %u igual a cero",
                                        nombre, k);
        }

        d->grado = ndim;
        d->forma = (size_t*)malloc(ndim * sizeof(size_t));
        d->pasos = (size_t*)malloc(ndim * sizeof(size_t));
        if (!d->forma || !d->pasos)
            return gguf_fijar_error(g, "memoria insuficiente para tensor '%s'", nombre);
        uint64_t numel64 = 1;
        for (size_t k = 0; k < ndim; k++) {
            uint64_t dim = ne[ndim - 1 - k];
            if (dim > (uint64_t)SIZE_MAX)
                return gguf_fijar_error(g, "tensor '%s': dimension desborda size_t", nombre);
            d->forma[k] = (size_t)dim;
            if (!mul_u64(numel64, dim, &numel64))
                return gguf_fijar_error(g, "tensor '%s': numero de elementos desborda", nombre);
        }
        if (numel64 > (uint64_t)SIZE_MAX)
            return gguf_fijar_error(g, "tensor '%s': numero de elementos desborda size_t", nombre);
        if (!calcular_pasos(d->forma, ndim, d->pasos))
            return gguf_fijar_error(g, "tensor '%s': forma desborda size_t", nombre);

        uint64_t bytes_destino = 0;
        if (!mul_u64(numel64, 4ULL, &bytes_destino) ||
            bytes_destino > (uint64_t)SIZE_MAX)
            return gguf_fijar_error(g, "tensor '%s': tamano en bytes desborda", nombre);
        d->numel = (size_t)numel64;
        d->bytes_destino = (size_t)bytes_destino;
        d->tipo_lat = LAT_TENSOR_F32;
        d->esz_destino = 4;
        d->desde_f16 = 0;

        uint32_t gtype = 0;
        if (!gguf_u32(g, &gtype)) return 0;
        uint64_t bytes_archivo = 0;
        switch (gtype) {
            case GGML_TIPO_F32:
                d->esz_archivo = 4;
                if (!mul_u64(numel64, 4ULL, &bytes_archivo))
                    return gguf_fijar_error(g, "tensor '%s': tamano en bytes desborda", nombre);
                break;
            case GGML_TIPO_F16:
                d->esz_archivo = 2;
                d->desde_f16 = 1;
                if (!mul_u64(numel64, 2ULL, &bytes_archivo))
                    return gguf_fijar_error(g, "tensor '%s': tamano en bytes desborda", nombre);
                break;
            case GGML_TIPO_Q4_0:
            case GGML_TIPO_Q8_0: {
                if (numel64 % 32ULL != 0ULL)
                    return gguf_fijar_error(g,
                        "tensor '%s': los tensores cuantizados requieren un numero de elementos multiplo de 32",
                        nombre);
                uint64_t nbloques = numel64 / 32ULL;
                uint64_t bytes_bloque = (gtype == GGML_TIPO_Q4_0) ? 18ULL : 34ULL;
                if (!mul_u64(nbloques, bytes_bloque, &bytes_archivo))
                    return gguf_fijar_error(g, "tensor '%s': tamano en bytes desborda", nombre);
                d->esz_archivo = (size_t)bytes_bloque;
                break;
            }
            default:
                return gguf_fijar_error(g,
                    "tensor '%s': tipo ggml %u no soportado (solo F32, F16, Q4_0 y Q8_0)",
                    nombre, gtype);
        }

        uint64_t offset = 0;
        if (!gguf_u64(g, &offset)) return 0;
        info->ggml_tipo = gtype;
        info->offset = offset;
        info->bytes_archivo = bytes_archivo;
    }

    uint64_t al = g->alineacion;
    uint64_t rem = g->pos % al;
    uint64_t data_start = g->pos;
    if (rem != 0) {
        uint64_t pad = al - rem;
        if (g->pos > UINT64_MAX - pad)
            return gguf_fijar_error(g, "desborde al alinear la seccion de datos");
        data_start = g->pos + pad;
    }
    if (data_start > g->size)
        return gguf_fijar_error(g, "archivo truncado antes de la seccion de datos");
    g->data_start = data_start;

    uint64_t disponible = g->size - data_start;
    for (size_t i = 0; i < nt; i++) {
        GgufTensorInfo* info = &g->infos[i];
        const char* nombre = g->descs[i].nombre;
        if (info->offset % al != 0ULL)
            return gguf_fijar_error(g, "tensor '%s': desplazamiento %llu no alineado a %u",
                                    nombre, (unsigned long long)info->offset, g->alineacion);
        if (info->offset > disponible ||
            info->bytes_archivo > disponible - info->offset)
            return gguf_fijar_error(g, "tensor '%s': datos truncados (offset %llu, %llu bytes)",
                                    nombre, (unsigned long long)info->offset,
                                    (unsigned long long)info->bytes_archivo);
    }
    return 1;
}

static int gguf_leer_tensor_datos(GgufLectura* g, size_t i) {
    SerTensorDesc* d = &g->descs[i];
    GgufTensorInfo* info = &g->infos[i];
    const char* nombre = d->nombre;
    d->buf = lat_memoria_alineada_reservar(d->bytes_destino);
    if (!d->buf)
        return gguf_fijar_error(g, "memoria insuficiente para tensor '%s' (%zu bytes)",
                                nombre, d->bytes_destino);
    if (d->bytes_destino > 0) memset(d->buf, 0, d->bytes_destino);

    uint64_t pos_abs = g->data_start + info->offset;
    if (pos_abs > (uint64_t)INT64_MAX)
        return gguf_fijar_error(g, "tensor '%s': desplazamiento fuera de rango", nombre);
    if (SER_FSEEK(g->f, (SerOff)pos_abs, SEEK_SET) != 0)
        return gguf_fijar_error(g, "tensor '%s': error al posicionar los datos", nombre);

    switch (info->ggml_tipo) {
        case GGML_TIPO_F32: {
            if (d->bytes_destino > 0 &&
                fread(d->buf, 1, d->bytes_destino, g->f) != d->bytes_destino)
                return gguf_fijar_error(g, "tensor '%s': archivo truncado al leer datos", nombre);
            if (!host_es_little_endian())
                invertir_bytes_elem((uint8_t*)d->buf, d->numel, sizeof(float));
            return 1;
        }
        case GGML_TIPO_F16: {
            float* dst = (float*)d->buf;
            uint8_t tmp[2048]; /* 1024 elementos f16 por lote */
            size_t restante = d->numel;
            size_t hechos = 0;
            while (restante > 0) {
                size_t n = restante > 1024 ? 1024 : restante;
                if (fread(tmp, 1, n * 2, g->f) != n * 2)
                    return gguf_fijar_error(g, "tensor '%s': archivo truncado al leer datos", nombre);
                for (size_t k = 0; k < n; k++)
                    dst[hechos + k] = f16_a_f32(leer_u16_le(tmp + k * 2));
                hechos += n;
                restante -= n;
            }
            return 1;
        }
        case GGML_TIPO_Q4_0: {
            float* dst = (float*)d->buf;
            size_t nbloques = d->numel / 32;
            uint8_t blk[18];
            for (size_t b = 0; b < nbloques; b++) {
                if (fread(blk, 1, 18, g->f) != 18)
                    return gguf_fijar_error(g, "tensor '%s': archivo truncado al leer datos", nombre);
                float escala = f16_a_f32(leer_u16_le(blk));
                for (size_t j = 0; j < 16; j++) {
                    int x0 = (int)(blk[2 + j] & 0x0FU) - 8;
                    int x1 = (int)(blk[2 + j] >> 4) - 8;
                    dst[b * 32 + j] = (float)x0 * escala;
                    dst[b * 32 + j + 16] = (float)x1 * escala;
                }
            }
            return 1;
        }
        case GGML_TIPO_Q8_0: {
            float* dst = (float*)d->buf;
            size_t nbloques = d->numel / 32;
            uint8_t blk[34];
            for (size_t b = 0; b < nbloques; b++) {
                if (fread(blk, 1, 34, g->f) != 34)
                    return gguf_fijar_error(g, "tensor '%s': archivo truncado al leer datos", nombre);
                float escala = f16_a_f32(leer_u16_le(blk));
                for (size_t j = 0; j < 32; j++) {
                    int8_t q = (int8_t)blk[2 + j];
                    dst[b * 32 + j] = (float)q * escala;
                }
            }
            return 1;
        }
        default:
            return gguf_fijar_error(g, "tensor '%s': tipo ggml %u no soportado",
                                    nombre, info->ggml_tipo);
    }
}

static int gguf_cargar_datos(GgufLectura* g) {
    for (size_t i = 0; i < g->n_descs; i++) {
        if (!gguf_leer_tensor_datos(g, i)) return 0;
    }
    return 1;
}

static const char* gguf_nombre_cuantizacion(uint32_t tipo) {
    switch (tipo) {
        case GGML_TIPO_F32: return "F32";
        case GGML_TIPO_F16: return "F16";
        case GGML_TIPO_Q4_0: return "Q4_0";
        case GGML_TIPO_Q8_0: return "Q8_0";
    }
    return "desconocido";
}

static int gguf_dic_cuantizacion(GgufLectura* g, LatValor* out) {
    size_t n = g->n_descs;
    LatValor* args = n ? (LatValor*)malloc(n * 2 * sizeof(LatValor)) : NULL;
    if (n && !args)
        return gguf_fijar_error(g, "memoria insuficiente para el diccionario de cuantizacion");
    for (size_t i = 0; i < n; i++) {
        args[i * 2] = lat_cadena_desde_bytes(g->descs[i].nombre, g->descs[i].nombre_len);
        args[i * 2 + 1] = lat_cadena(gguf_nombre_cuantizacion(g->infos[i].ggml_tipo));
    }
    *out = lat_dic_de_args(n, args);
    free(args);
    return 1;
}

/* Transfiere los metadatos al diccionario Latino y libera las claves C. */
static int gguf_meta_a_dic(GgufLectura* g, LatValor* out) {
    size_t n = g->n_meta;
    LatValor* args = n ? (LatValor*)malloc(n * 2 * sizeof(LatValor)) : NULL;
    if (n && !args)
        return gguf_fijar_error(g, "memoria insuficiente para construir metadatos");
    for (size_t i = 0; i < n; i++) {
        args[i * 2] = lat_cadena_desde_bytes(g->meta[i].clave, g->meta[i].clave_len);
        args[i * 2 + 1] = g->meta[i].valor;
    }
    *out = lat_dic_de_args(n, args);
    free(args);
    for (size_t i = 0; i < n; i++) free(g->meta[i].clave);
    free(g->meta);
    g->meta = NULL;
    g->n_meta = 0;
    g->cap_meta = 0;
    return 1;
}

static LatValor gguf_cargar_impl(const char* ruta, int solo_metadatos,
                                 const char* ctx) {
    uint64_t file_size = 0;
    FILE* f = abrir_y_medir_lectura(ruta, &file_size, ctx);
    GgufLectura g;
    memset(&g, 0, sizeof(g));
    g.f = f;
    g.ctx = ctx;
    g.size = file_size;
    g.alineacion = 32;

    uint8_t magic[4];
    if (!gguf_leer_bytes(&g, magic, 4)) {
        gguf_abortar(&g);
        return lat_nulo();
    }
    if (memcmp(magic, "GGUF", 4) != 0) {
        gguf_fijar_error(&g, "firma magica invalida (se esperaba 'GGUF')");
        gguf_abortar(&g);
        return lat_nulo();
    }
    uint32_t version = 0;
    if (!gguf_u32(&g, &version)) {
        gguf_abortar(&g);
        return lat_nulo();
    }
    if (version != GGUF_VERSION_ESPERADA) {
        gguf_fijar_error(&g, "version GGUF %u no soportada (se requiere %u)",
                         version, (unsigned)GGUF_VERSION_ESPERADA);
        gguf_abortar(&g);
        return lat_nulo();
    }
    uint64_t n_tensores = 0;
    uint64_t n_metadatos = 0;
    if (!gguf_u64(&g, &n_tensores) || !gguf_u64(&g, &n_metadatos)) {
        gguf_abortar(&g);
        return lat_nulo();
    }
    if (!gguf_leer_metadatos(&g, n_metadatos) ||
        !gguf_leer_tabla_tensores(&g, n_tensores)) {
        gguf_abortar(&g);
        return lat_nulo();
    }

    LatValor metadatos;
    memset(&metadatos, 0, sizeof(metadatos));
    metadatos.tipo = LAT_NULO;
    if (!gguf_meta_a_dic(&g, &metadatos)) {
        gguf_abortar(&g);
        return lat_nulo();
    }
    if (solo_metadatos) {
        gguf_lectura_limpiar(&g, 1);
        return metadatos;
    }
    if (!gguf_cargar_datos(&g)) {
        lat_valor_liberar(metadatos);
        gguf_abortar(&g);
        return lat_nulo();
    }

    uint32_t alineacion = g.alineacion;
    LatValor cuantizacion;
    memset(&cuantizacion, 0, sizeof(cuantizacion));
    cuantizacion.tipo = LAT_NULO;
    if (!gguf_dic_cuantizacion(&g, &cuantizacion)) {
        lat_valor_liberar(metadatos);
        gguf_abortar(&g);
        return lat_nulo();
    }

    SerTensorDesc* descs = g.descs;
    size_t n_descs = g.n_descs;
    g.descs = NULL;
    g.n_descs = 0;
    LatValor tensores = construir_dic_tensores(descs, n_descs, ctx);
    gguf_lectura_limpiar(&g, 1);

    LatValor args[10];
    args[0] = lat_cadena("version");
    args[1] = lat_numero((double)GGUF_VERSION_ESPERADA);
    args[2] = lat_cadena("alineacion");
    args[3] = lat_numero((double)alineacion);
    args[4] = lat_cadena("metadatos");
    args[5] = metadatos;
    args[6] = lat_cadena("tensores");
    args[7] = tensores;
    args[8] = lat_cadena("cuantizacion");
    args[9] = cuantizacion;
    return lat_dic_de_args(5, args);
}

/* -------------------------------------------------------------------------
 * API pública
 * ---------------------------------------------------------------------- */

LatValor lat_serializacion_cargar_gguf(LatValor ruta_v) {
    const char* ctx = "serializacion.cargar_gguf";
    const char* ruta = ruta_de_valor(ruta_v, ctx);
    return gguf_cargar_impl(ruta, 0, ctx);
}

LatValor lat_serializacion_cargar_safetensors(LatValor ruta_v) {
    const char* ctx = "serializacion.cargar_safetensors";
    const char* ruta = ruta_de_valor(ruta_v, ctx);
    uint64_t file_size = 0;
    FILE* f = abrir_y_medir_lectura(ruta, &file_size, ctx);

    uint64_t hlen = 0;
    JsonVal* raiz = NULL;
    SerTensorDesc* descs = NULL;
    size_t n_tensores = 0;
    leer_cabecera_safetensors(f, file_size, ctx, &hlen, &raiz, &descs, &n_tensores, NULL);

    leer_datos_tensores(f, 8ULL + hlen, descs, n_tensores, raiz, ctx);
    fclose(f);
    json_val_liberar(raiz);

    return construir_dic_tensores(descs, n_tensores, ctx);
}

LatValor lat_serializacion_metadatos(LatValor ruta_v) {
    const char* ctx = "serializacion.metadatos";
    const char* ruta = ruta_de_valor(ruta_v, ctx);
    uint64_t file_size = 0;
    FILE* f = abrir_y_medir_lectura(ruta, &file_size, ctx);

    if (file_size >= 4ULL) {
        uint8_t probe[8];
        size_t probe_len = file_size < 8ULL ? (size_t)file_size : 8;
        if (fread(probe, 1, probe_len, f) != probe_len) {
            fclose(f);
            lat_lanzar_error("%s: error al leer '%s'", ctx, ruta);
            return lat_nulo();
        }
        if (SER_FSEEK(f, 0, SEEK_SET) != 0) {
            fclose(f);
            lat_lanzar_error("%s: error al reposicionar '%s'", ctx, ruta);
            return lat_nulo();
        }
        if (memcmp(probe, "GGUF", 4) == 0) {
            fclose(f);
            return gguf_cargar_impl(ruta, 1, ctx);
        }
        if (probe_len == 8 && memcmp(probe, SER_CKPT_MAGIC, 8) == 0) {
            uint64_t jlen = 0;
            JsonVal* raiz = NULL;
            const JsonVal* jestado = NULL;
            SerTensorDesc* descs = NULL;
            size_t n_tensores = 0;
            leer_cabecera_checkpoint(f, file_size, ctx, &jlen, &raiz,
                                     &jestado, &descs, &n_tensores);
            fclose(f);
            ser_tensor_desc_limpiar(descs, n_tensores);
            LatValor res = json_a_latvalor(jestado);
            json_val_liberar(raiz);
            return res;
        }
    }

    uint64_t hlen = 0;
    JsonVal* raiz = NULL;
    SerTensorDesc* descs = NULL;
    size_t n_tensores = 0;
    const JsonVal* jmeta = NULL;
    leer_cabecera_safetensors(f, file_size, ctx, &hlen, &raiz, &descs,
                              &n_tensores, &jmeta);
    fclose(f);
    ser_tensor_desc_limpiar(descs, n_tensores);
    LatValor res = lat_dic_de_metadata_st(jmeta);
    json_val_liberar(raiz);
    return res;
}

LatValor lat_serializacion_guardar_safetensors(LatValor ruta_v, LatValor tensores_v,
                                               LatValor metadatos_v) {
    const char* ctx = "serializacion.guardar_safetensors";
    const char* ruta = ruta_de_valor(ruta_v, ctx);

    LatDic* meta_dic = NULL;
    if (metadatos_v.tipo == LAT_DICCIONARIO && metadatos_v.como.dic) {
        meta_dic = metadatos_v.como.dic;
    } else if (metadatos_v.tipo != LAT_NULO) {
        lat_lanzar_error("%s: 'metadatos' debe ser un diccionario o nulo", ctx);
        return lat_nulo();
    }

    SerWriteItem* items = NULL;
    size_t n_items = 0;
    validar_dic_tensores_salida(tensores_v, 1, &items, &n_items, ctx);

    StrBuf sb;
    sb_init(&sb, 512);
    sb_append_char(&sb, '{');
    int primero = 1;

    if (meta_dic && meta_dic->longitud > 0) {
        sb_append_cstr(&sb, "\"__metadata__\":{");
        for (size_t i = 0; i < meta_dic->longitud; i++) {
            if (i > 0) sb_append_char(&sb, ',');
            const char* mk = meta_dic->claves[i] ? meta_dic->claves[i] : "";
            LatValor mv = meta_dic->valores[i];
            sb_append_json_str(&sb, mk);
            sb_append_char(&sb, ':');
            if (mv.tipo == LAT_CADENA) {
                sb_append_json_str(&sb, mv.como.cadena ? mv.como.cadena : "");
            } else if (mv.tipo == LAT_NUMERO) {
                if (!isfinite(mv.como.numero)) {
                    sb_free(&sb);
                    free(items);
                    lat_lanzar_error("%s: metadatos['%s'] no puede ser NaN/Infinito", ctx, mk);
                    return lat_nulo();
                }
                char* s = lat_a_cadena(mv);
                sb_append_json_str(&sb, s ? s : "");
                free(s);
            } else if (mv.tipo == LAT_LOGICO) {
                sb_append_json_str(&sb, mv.como.logico ? "cierto" : "falso");
            } else {
                sb_free(&sb);
                free(items);
                lat_lanzar_error("%s: metadatos['%s'] debe ser cadena, número o lógico", ctx, mk);
                return lat_nulo();
            }
        }
        sb_append_char(&sb, '}');
        primero = 0;
    }

    for (size_t i = 0; i < n_items; i++) {
        if (!primero) sb_append_char(&sb, ',');
        sb_append_tensor_entry(&sb, &items[i]);
        primero = 0;
    }
    sb_append_char(&sb, '}');
    sb_pad_8bytes(&sb, 8);

    if (sb.error || (uint64_t)sb.len > SER_MAX_CABECERA_BYTES) {
        int err_mem = sb.error;
        sb_free(&sb);
        free(items);
        lat_lanzar_error("%s: %s", ctx,
                         err_mem ? "memoria insuficiente al serializar cabecera"
                                 : "la cabecera supera el límite permitido");
        return lat_nulo();
    }

    FILE* f = fopen(ruta, "wb");
    if (!f) {
        int e = errno;
        sb_free(&sb);
        free(items);
        lat_lanzar_error("%s: no se pudo abrir '%s' para escritura: %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }

    uint8_t hdr8[8];
    escribir_u64_le(hdr8, (uint64_t)sb.len);
    int ok = (fwrite(hdr8, 1, 8, f) == 8) &&
             (fwrite(sb.datos, 1, sb.len, f) == sb.len) &&
             escribir_payload_tensores(f, items, n_items);
    if (fclose(f) != 0) ok = 0;

    sb_free(&sb);
    free(items);
    if (!ok) {
        int e = errno;
        remove(ruta);
        lat_lanzar_error("%s: error al escribir '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    return lat_nulo();
}

LatValor lat_serializacion_guardar_checkpoint(LatValor ruta_v, LatValor tensores_v,
                                              LatValor estado_v) {
    const char* ctx = "serializacion.guardar_checkpoint";
    const char* ruta = ruta_de_valor(ruta_v, ctx);

    if (estado_v.tipo != LAT_NULO &&
        (estado_v.tipo != LAT_DICCIONARIO || !estado_v.como.dic)) {
        lat_lanzar_error("%s: 'estado' debe ser un diccionario o nulo", ctx);
        return lat_nulo();
    }

    SerWriteItem* items = NULL;
    size_t n_items = 0;
    validar_dic_tensores_salida(tensores_v, 0, &items, &n_items, ctx);

    StrBuf sb;
    sb_init(&sb, 512);
    sb_append_cstr(&sb, "{\"version\":1,\"estado\":");
    if (estado_v.tipo == LAT_NULO) {
        sb_append_cstr(&sb, "{}");
    } else {
        char err[256];
        err[0] = '\0';
        if (!sb_append_latvalor_json(&sb, estado_v, 0, err, sizeof(err))) {
            sb_free(&sb);
            free(items);
            lat_lanzar_error("%s: %s", ctx,
                             err[0] ? err : "memoria insuficiente al serializar estado");
            return lat_nulo();
        }
    }
    sb_append_cstr(&sb, ",\"tensores\":{");
    for (size_t i = 0; i < n_items; i++) {
        if (i > 0) sb_append_char(&sb, ',');
        sb_append_tensor_entry(&sb, &items[i]);
    }
    sb_append_cstr(&sb, "}}");
    sb_pad_8bytes(&sb, (size_t)SER_CKPT_HEADER_BYTES);

    if (sb.error || (uint64_t)sb.len > SER_MAX_CABECERA_BYTES) {
        int err_mem = sb.error;
        sb_free(&sb);
        free(items);
        lat_lanzar_error("%s: %s", ctx,
                         err_mem ? "memoria insuficiente al serializar cabecera"
                                 : "la cabecera supera el límite permitido");
        return lat_nulo();
    }

    FILE* f = fopen(ruta, "wb");
    if (!f) {
        int e = errno;
        sb_free(&sb);
        free(items);
        lat_lanzar_error("%s: no se pudo abrir '%s' para escritura: %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }

    uint8_t hdr[24];
    memcpy(hdr, SER_CKPT_MAGIC, 8);
    escribir_u32_le(hdr + 8, SER_CKPT_VERSION);
    escribir_u32_le(hdr + 12, 0U);
    escribir_u64_le(hdr + 16, (uint64_t)sb.len);

    int ok = (fwrite(hdr, 1, 24, f) == 24) &&
             (fwrite(sb.datos, 1, sb.len, f) == sb.len) &&
             escribir_payload_tensores(f, items, n_items);
    if (fclose(f) != 0) ok = 0;

    sb_free(&sb);
    free(items);
    if (!ok) {
        int e = errno;
        remove(ruta);
        lat_lanzar_error("%s: error al escribir '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    return lat_nulo();
}

LatValor lat_serializacion_cargar_checkpoint(LatValor ruta_v) {
    const char* ctx = "serializacion.cargar_checkpoint";
    const char* ruta = ruta_de_valor(ruta_v, ctx);
    uint64_t file_size = 0;
    FILE* f = abrir_y_medir_lectura(ruta, &file_size, ctx);

    uint64_t jlen = 0;
    JsonVal* raiz = NULL;
    const JsonVal* jestado = NULL;
    SerTensorDesc* descs = NULL;
    size_t n_tensores = 0;
    leer_cabecera_checkpoint(f, file_size, ctx, &jlen, &raiz,
                             &jestado, &descs, &n_tensores);

    leer_datos_tensores(f, SER_CKPT_HEADER_BYTES + jlen, descs, n_tensores, raiz, ctx);
    fclose(f);

    LatValor estado_lat = json_a_latvalor(jestado);
    json_val_liberar(raiz);

    LatValor tensores_lat = construir_dic_tensores(descs, n_tensores, ctx);

    LatValor pares[6];
    pares[0] = lat_cadena_desde_bytes("version", 7);
    pares[1] = lat_numero((double)SER_CKPT_VERSION);
    pares[2] = lat_cadena_desde_bytes("tensores", 8);
    pares[3] = tensores_lat;
    pares[4] = lat_cadena_desde_bytes("estado", 6);
    pares[5] = estado_lat;
    return lat_dic_de_args(3, pares);
}
