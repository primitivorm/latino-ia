/* binario.c — implementación de la librería nativa de bytes, archivos
 * binarios y mmap (input/PLAN_IA.md, IA2). */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#define _CRT_SECURE_NO_WARNINGS

#include "binario.h"

#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <sys/mman.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

/* -------------------------------------------------------------------------
 * Utilidades internas
 * ---------------------------------------------------------------------- */

static LatValor envolver_bytes(LatBytes* b) {
    LatValor v;
    v.tipo = LAT_BYTES;
    v.como.bytes = b;
    return v;
}

static LatBytes* bytes_de_valor(LatValor v, const char* ctx) {
    if (v.tipo != LAT_BYTES || !v.como.bytes) {
        lat_lanzar_error("%s: se esperaba un valor bytes", ctx);
        return NULL;
    }
    return v.como.bytes;
}

static const char* ruta_de_valor(LatValor v, const char* ctx) {
    if (v.tipo != LAT_CADENA || !v.como.cadena) {
        lat_lanzar_error("%s: se esperaba una cadena con la ruta del archivo", ctx);
        return NULL;
    }
    return v.como.cadena;
}

/* Reserva un LatBytes dueño con buffer alineado a 64 bytes. El buffer no se
 * inicializa (cada constructor escribe/llena lo suyo). Si falla la reserva del
 * struct libera el buffer antes de lanzar. */
static LatBytes* bytes_propios_reservar(size_t n, const char* ctx) {
    uint8_t* buf = (uint8_t*)lat_memoria_alineada_reservar(n);
    if (!buf) {
        lat_lanzar_error("%s: memoria insuficiente para %zu bytes", ctx, n);
        return NULL;
    }
    LatBytes* b = (LatBytes*)lat_bloque_nuevo(sizeof(LatBytes), LAT_BLOQUE_BYTES);
    if (!b) {
        lat_memoria_alineada_liberar(buf);
        lat_lanzar_error("%s: memoria insuficiente para %zu bytes", ctx, n);
        return NULL;
    }
    b->refs = 1;
    b->datos = buf;
    b->longitud = n;
    b->propietario = LAT_BYTES_MALLOC;
    b->origen = NULL;
    b->mapeo = NULL;
    b->longitud_mapeo = 0;
    return b;
}

/* Descarta un LatBytes dueño recién creado que no llegó a entregarse (error
 * de E/S): quita su entrada del GC, libera el buffer y el struct. */
static void bytes_propios_descartar(LatBytes* b) {
    if (!b) return;
    lat_registro_dar_de_baja(b);
    if (b->datos) lat_memoria_alineada_liberar(b->datos);
    free(b);
}

/* Valida inicio y largo contra la longitud de `b`, sin desbordar size_t. */
static void validar_rango(const LatBytes* b, LatValor inicio_v, LatValor largo_v,
                          const char* ctx, size_t* inicio_out, size_t* largo_out) {
    size_t inicio = lat_numero_a_tamanio(inicio_v, ctx);
    size_t largo = lat_numero_a_tamanio(largo_v, ctx);
    if (inicio > b->longitud || largo > b->longitud - inicio) {
        lat_lanzar_error("%s: rango (inicio=%zu, largo=%zu) fuera de los %zu bytes",
                         ctx, inicio, largo, b->longitud);
        return;
    }
    if (inicio_out) *inicio_out = inicio;
    if (largo_out) *largo_out = largo;
}

static uint8_t* ptr_acceso(LatValor b_v, LatValor offset_v, size_t ancho,
                           const char* ctx) {
    LatBytes* b = bytes_de_valor(b_v, ctx);
    size_t off = lat_numero_a_tamanio(offset_v, ctx);
    if (off > b->longitud || ancho > b->longitud - off) {
        lat_lanzar_error("%s: acceso de %zu bytes en el desplazamiento %zu fuera de los %zu bytes",
                         ctx, ancho, off, b->longitud);
        return NULL;
    }
    return b->datos + off;
}

static double numero_entero(LatValor v, const char* ctx) {
    if (v.tipo != LAT_NUMERO) {
        lat_lanzar_error("%s: se esperaba un número entero", ctx);
        return 0.0;
    }
    double n = v.como.numero;
    if (!isfinite(n)) {
        lat_lanzar_error("%s: se esperaba un número finito", ctx);
        return 0.0;
    }
    if (trunc(n) != n) {
        lat_lanzar_error("%s: se esperaba un número entero", ctx);
        return 0.0;
    }
    return n;
}

static uint64_t valor_sin_signo(LatValor v, int bits, const char* ctx) {
    double n = numero_entero(v, ctx);
    if (n < 0.0) {
        lat_lanzar_error("%s: no se admiten valores negativos", ctx);
        return 0;
    }
    if (bits < 64) {
        double maximo = ldexp(1.0, bits) - 1.0;
        if (n > maximo) {
            lat_lanzar_error("%s: valor fuera del rango de %d bits sin signo", ctx, bits);
            return 0;
        }
    } else if (!(n < ldexp(1.0, 64))) {
        lat_lanzar_error("%s: valor fuera del rango de 64 bits sin signo", ctx);
        return 0;
    }
    return (uint64_t)n;
}

static int64_t valor_con_signo(LatValor v, int bits, const char* ctx) {
    double n = numero_entero(v, ctx);
    double limite = ldexp(1.0, bits - 1);
    if (n < -limite || n >= limite) {
        lat_lanzar_error("%s: valor fuera del rango de %d bits con signo", ctx, bits);
        return 0;
    }
    return (int64_t)n;
}

static uint64_t leer_le(const uint8_t* p, size_t n) {
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++)
        v |= ((uint64_t)p[i]) << (8 * i);
    return v;
}

static void escribir_le(uint8_t* p, uint64_t v, size_t n) {
    for (size_t i = 0; i < n; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

/* -------------------------------------------------------------------------
 * Archivos binarios
 * ---------------------------------------------------------------------- */

#if defined(_WIN32)
#  define BIN_FSEEK _fseeki64
#  define BIN_FTELL _ftelli64
typedef __int64 BinOff;
#else
#  define BIN_FSEEK fseeko
#  define BIN_FTELL ftello
typedef off_t BinOff;
#endif

LatValor lat_binario_leer(LatValor ruta_v) {
    const char* ctx = "binario.leer";
    const char* ruta = ruta_de_valor(ruta_v, ctx);
    FILE* f = fopen(ruta, "rb");
    if (!f) {
        int e = errno;
        lat_lanzar_error("%s: no se pudo abrir '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    if (BIN_FSEEK(f, 0, SEEK_END) != 0) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo posicionar en '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    BinOff tam = BIN_FTELL(f);
    if (tam < 0) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo consultar el tamaño de '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    uint64_t utam = (uint64_t)tam;
    if (utam > (uint64_t)((size_t)-1)) {
        fclose(f);
        lat_lanzar_error("%s: el archivo '%s' es demasiado grande", ctx, ruta);
        return lat_nulo();
    }
    if (BIN_FSEEK(f, 0, SEEK_SET) != 0) {
        int e = errno;
        fclose(f);
        lat_lanzar_error("%s: no se pudo rebobinar '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    size_t n = (size_t)utam;
    LatBytes* b = bytes_propios_reservar(n, ctx);
    if (n > 0) {
        size_t leidos = fread(b->datos, 1, n, f);
        if (leidos != n) {
            int e = errno;
            int fallo = ferror(f);
            fclose(f);
            bytes_propios_descartar(b);
            lat_lanzar_error("%s: error al leer '%s': %s", ctx, ruta,
                             fallo ? (e ? strerror(e) : "lectura incompleta")
                                   : "fin de archivo inesperado");
            return lat_nulo();
        }
    }
    fclose(f);
    return envolver_bytes(b);
}

LatValor lat_binario_escribir(LatValor ruta_v, LatValor b_v) {
    const char* ctx = "binario.escribir";
    const char* ruta = ruta_de_valor(ruta_v, ctx);
    LatBytes* b = bytes_de_valor(b_v, ctx);
    FILE* f = fopen(ruta, "wb");
    if (!f) {
        int e = errno;
        lat_lanzar_error("%s: no se pudo abrir '%s' para escritura: %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    if (b->longitud > 0) {
        size_t escritos = fwrite(b->datos, 1, b->longitud, f);
        if (escritos != b->longitud) {
            int e = errno;
            fclose(f);
            lat_lanzar_error("%s: error al escribir %zu bytes en '%s': %s", ctx,
                             b->longitud, ruta,
                             e ? strerror(e) : "escritura incompleta");
            return lat_nulo();
        }
    }
    if (fclose(f) != 0) {
        int e = errno;
        lat_lanzar_error("%s: error al cerrar '%s': %s", ctx, ruta,
                         e ? strerror(e) : "error de E/S");
        return lat_nulo();
    }
    return lat_nulo();
}

/* Intenta mapear el archivo en solo lectura. Devuelve NULL sin lanzar si no
 * se puede mapear (el llamador cae a lectura copiada). Solo lanza si el mapeo
 * tuvo éxito y falló la reserva del struct LatBytes (desmapeando antes). */
static LatBytes* intentar_mapear(const char* ruta) {
#ifdef _WIN32
    HANDLE hArchivo = CreateFileA(ruta, GENERIC_READ, FILE_SHARE_READ, NULL,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hArchivo == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER tam;
    if (!GetFileSizeEx(hArchivo, &tam) || tam.QuadPart <= 0 ||
        (uint64_t)tam.QuadPart > (uint64_t)((size_t)-1)) {
        CloseHandle(hArchivo);
        return NULL;
    }
    HANDLE hMapa = CreateFileMappingA(hArchivo, NULL, PAGE_READONLY, 0, 0, NULL);
    CloseHandle(hArchivo);
    if (!hMapa) return NULL;
    void* base = MapViewOfFile(hMapa, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(hMapa);
    if (!base) return NULL;
    LatBytes* b = (LatBytes*)lat_bloque_nuevo(sizeof(LatBytes), LAT_BLOQUE_BYTES);
    if (!b) {
        UnmapViewOfFile(base);
        lat_lanzar_error("binario.mapear: memoria insuficiente");
        return NULL;
    }
    size_t n = (size_t)tam.QuadPart;
    b->refs = 1;
    b->datos = (uint8_t*)base;
    b->longitud = n;
    b->propietario = LAT_BYTES_MMAP;
    b->origen = NULL;
    b->mapeo = base;
    b->longitud_mapeo = n;
    return b;
#else
    int fd = open(ruta, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0 ||
        (uint64_t)st.st_size > (uint64_t)((size_t)-1)) {
        close(fd);
        return NULL;
    }
    size_t n = (size_t)st.st_size;
    void* base = mmap(NULL, n, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (base == MAP_FAILED) return NULL;
    LatBytes* b = (LatBytes*)lat_bloque_nuevo(sizeof(LatBytes), LAT_BLOQUE_BYTES);
    if (!b) {
        munmap(base, n);
        lat_lanzar_error("binario.mapear: memoria insuficiente");
        return NULL;
    }
    b->refs = 1;
    b->datos = (uint8_t*)base;
    b->longitud = n;
    b->propietario = LAT_BYTES_MMAP;
    b->origen = NULL;
    b->mapeo = base;
    b->longitud_mapeo = n;
    return b;
#endif
}

LatValor lat_binario_mapear(LatValor ruta_v) {
    const char* ctx = "binario.mapear";
    const char* ruta = ruta_de_valor(ruta_v, ctx);
    LatBytes* b = intentar_mapear(ruta);
    if (b) return envolver_bytes(b);
    /* Fallback a lectura copiada: si el archivo no existe o no se puede leer,
     * lat_binario_leer lanza el error claro y capturable. */
    return lat_binario_leer(ruta_v);
}

/* -------------------------------------------------------------------------
 * Construcción, inspección y vistas
 * ---------------------------------------------------------------------- */

LatValor lat_binario_crear(LatValor n_v) {
    const char* ctx = "binario.crear";
    size_t n = lat_numero_a_tamanio(n_v, ctx);
    LatBytes* b = bytes_propios_reservar(n, ctx);
    if (n > 0) memset(b->datos, 0, n);
    return envolver_bytes(b);
}

LatValor lat_binario_desde_cadena(LatValor s_v) {
    const char* ctx = "binario.desde_cadena";
    if (s_v.tipo != LAT_CADENA || !s_v.como.cadena) {
        lat_lanzar_error("%s: se esperaba una cadena", ctx);
        return lat_nulo();
    }
    size_t n = strlen(s_v.como.cadena);
    LatBytes* b = bytes_propios_reservar(n, ctx);
    if (n > 0) memcpy(b->datos, s_v.como.cadena, n);
    return envolver_bytes(b);
}

LatValor lat_binario_tamanio(LatValor b_v) {
    LatBytes* b = bytes_de_valor(b_v, "binario.tamanio");
    return lat_numero((double)b->longitud);
}

LatValor lat_binario_copiar(LatValor b_v) {
    const char* ctx = "binario.copiar";
    LatBytes* origen = bytes_de_valor(b_v, ctx);
    LatBytes* copia = bytes_propios_reservar(origen->longitud, ctx);
    if (origen->longitud > 0)
        memcpy(copia->datos, origen->datos, origen->longitud);
    return envolver_bytes(copia);
}

LatValor lat_binario_rebanar(LatValor b_v, LatValor inicio_v, LatValor largo_v) {
    const char* ctx = "binario.rebanar";
    LatBytes* base = bytes_de_valor(b_v, ctx);
    size_t inicio = 0, largo = 0;
    validar_rango(base, inicio_v, largo_v, ctx, &inicio, &largo);
    LatBytes* vista = (LatBytes*)lat_bloque_nuevo(sizeof(LatBytes), LAT_BLOQUE_BYTES);
    if (!vista) {
        lat_lanzar_error("%s: memoria insuficiente", ctx);
        return lat_nulo();
    }
    vista->refs = 1;
    vista->datos = base->datos + inicio;
    vista->longitud = largo;
    vista->propietario = LAT_BYTES_PRESTADO;
    vista->origen = base->origen ? base->origen : base;
    vista->mapeo = NULL;
    vista->longitud_mapeo = 0;
    return envolver_bytes(vista);
}

LatValor lat_binario_direccion(LatValor b_v) {
    LatBytes* b = bytes_de_valor(b_v, "binario.direccion");
    return lat_puntero((void*)b->datos);
}

/* -------------------------------------------------------------------------
 * Lectura / escritura little-endian
 * ---------------------------------------------------------------------- */

#define CTX_LECTURA(nombre) ("binario." nombre)
#define CTX_ESCRITURA(nombre) ("binario." nombre)

LatValor lat_binario_leer_u8(LatValor b, LatValor offset) {
    uint8_t* p = ptr_acceso(b, offset, 1, CTX_LECTURA("leer_u8"));
    return lat_numero((double)p[0]);
}

LatValor lat_binario_leer_u16(LatValor b, LatValor offset) {
    uint8_t* p = ptr_acceso(b, offset, 2, CTX_LECTURA("leer_u16"));
    return lat_numero((double)leer_le(p, 2));
}

LatValor lat_binario_leer_u32(LatValor b, LatValor offset) {
    uint8_t* p = ptr_acceso(b, offset, 4, CTX_LECTURA("leer_u32"));
    return lat_numero((double)leer_le(p, 4));
}

LatValor lat_binario_leer_u64(LatValor b, LatValor offset) {
    uint8_t* p = ptr_acceso(b, offset, 8, CTX_LECTURA("leer_u64"));
    return lat_numero((double)leer_le(p, 8));
}

LatValor lat_binario_leer_i32(LatValor b, LatValor offset) {
    uint8_t* p = ptr_acceso(b, offset, 4, CTX_LECTURA("leer_i32"));
    int32_t v = (int32_t)(uint32_t)leer_le(p, 4);
    return lat_numero((double)v);
}

LatValor lat_binario_leer_i64(LatValor b, LatValor offset) {
    uint8_t* p = ptr_acceso(b, offset, 8, CTX_LECTURA("leer_i64"));
    int64_t v = (int64_t)leer_le(p, 8);
    return lat_numero((double)v);
}

LatValor lat_binario_leer_f32(LatValor b, LatValor offset) {
    uint8_t* p = ptr_acceso(b, offset, 4, CTX_LECTURA("leer_f32"));
    uint32_t bits = (uint32_t)leer_le(p, 4);
    float f;
    memcpy(&f, &bits, sizeof(f));
    return lat_numero((double)f);
}

LatValor lat_binario_leer_f64(LatValor b, LatValor offset) {
    uint8_t* p = ptr_acceso(b, offset, 8, CTX_LECTURA("leer_f64"));
    uint64_t bits = leer_le(p, 8);
    double d;
    memcpy(&d, &bits, sizeof(d));
    return lat_numero(d);
}

LatValor lat_binario_escribir_u8(LatValor b, LatValor offset, LatValor valor) {
    const char* ctx = CTX_ESCRITURA("escribir_u8");
    uint8_t* p = ptr_acceso(b, offset, 1, ctx);
    uint64_t v = valor_sin_signo(valor, 8, ctx);
    p[0] = (uint8_t)v;
    return lat_nulo();
}

LatValor lat_binario_escribir_u16(LatValor b, LatValor offset, LatValor valor) {
    const char* ctx = CTX_ESCRITURA("escribir_u16");
    uint8_t* p = ptr_acceso(b, offset, 2, ctx);
    uint64_t v = valor_sin_signo(valor, 16, ctx);
    escribir_le(p, v, 2);
    return lat_nulo();
}

LatValor lat_binario_escribir_u32(LatValor b, LatValor offset, LatValor valor) {
    const char* ctx = CTX_ESCRITURA("escribir_u32");
    uint8_t* p = ptr_acceso(b, offset, 4, ctx);
    uint64_t v = valor_sin_signo(valor, 32, ctx);
    escribir_le(p, v, 4);
    return lat_nulo();
}

LatValor lat_binario_escribir_u64(LatValor b, LatValor offset, LatValor valor) {
    const char* ctx = CTX_ESCRITURA("escribir_u64");
    uint8_t* p = ptr_acceso(b, offset, 8, ctx);
    uint64_t v = valor_sin_signo(valor, 64, ctx);
    escribir_le(p, v, 8);
    return lat_nulo();
}

LatValor lat_binario_escribir_i32(LatValor b, LatValor offset, LatValor valor) {
    const char* ctx = CTX_ESCRITURA("escribir_i32");
    uint8_t* p = ptr_acceso(b, offset, 4, ctx);
    int64_t v = valor_con_signo(valor, 32, ctx);
    escribir_le(p, (uint64_t)(uint32_t)(int32_t)v, 4);
    return lat_nulo();
}

LatValor lat_binario_escribir_i64(LatValor b, LatValor offset, LatValor valor) {
    const char* ctx = CTX_ESCRITURA("escribir_i64");
    uint8_t* p = ptr_acceso(b, offset, 8, ctx);
    int64_t v = valor_con_signo(valor, 64, ctx);
    escribir_le(p, (uint64_t)v, 8);
    return lat_nulo();
}

LatValor lat_binario_escribir_f32(LatValor b, LatValor offset, LatValor valor) {
    const char* ctx = CTX_ESCRITURA("escribir_f32");
    uint8_t* p = ptr_acceso(b, offset, 4, ctx);
    if (valor.tipo != LAT_NUMERO) {
        lat_lanzar_error("%s: se esperaba un número", ctx);
        return lat_nulo();
    }
    double d = valor.como.numero;
    if (isfinite(d) && fabs(d) > (double)FLT_MAX) {
        lat_lanzar_error("%s: valor fuera del rango de f32", ctx);
        return lat_nulo();
    }
    float f = (float)d;
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    escribir_le(p, (uint64_t)bits, 4);
    return lat_nulo();
}

LatValor lat_binario_escribir_f64(LatValor b, LatValor offset, LatValor valor) {
    const char* ctx = CTX_ESCRITURA("escribir_f64");
    uint8_t* p = ptr_acceso(b, offset, 8, ctx);
    if (valor.tipo != LAT_NUMERO) {
        lat_lanzar_error("%s: se esperaba un número", ctx);
        return lat_nulo();
    }
    double d = valor.como.numero;
    uint64_t bits;
    memcpy(&bits, &d, sizeof(bits));
    escribir_le(p, bits, 8);
    return lat_nulo();
}

/* -------------------------------------------------------------------------
 * Texto UTF-8
 * ---------------------------------------------------------------------- */

/* Devuelve (size_t)-1 si el rango es UTF-8 bien formado; si no, el índice
 * relativo del primer byte inválido. Rechaza sobrelongos, sustitutos y
 * puntos de código > U+10FFFF. */
static size_t utf8_error_en(const uint8_t* d, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t c = d[i];
        if (c < 0x80) { i++; continue; }
        size_t extra;
        uint32_t cp;
        if ((c & 0xE0) == 0xC0) {
            extra = 1;
            cp = (uint32_t)(c & 0x1F);
            if (cp < 2) return i; /* 0xC0/0xC1: sobrelongo */
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
            cp = (uint32_t)(c & 0x0F);
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
            cp = (uint32_t)(c & 0x07);
            if (cp > 4) return i;
        } else {
            return i;
        }
        if (extra > n - 1 - i) return i;
        for (size_t k = 1; k <= extra; k++) {
            uint8_t cc = d[i + k];
            if ((cc & 0xC0) != 0x80) return i;
            cp = (cp << 6) | (uint32_t)(cc & 0x3F);
        }
        if (extra == 2 && cp < 0x800) return i;
        if (extra == 3 && cp < 0x10000) return i;
        if (cp > 0x10FFFF) return i;
        if (cp >= 0xD800 && cp <= 0xDFFF) return i;
        i += extra + 1;
    }
    return (size_t)-1;
}

LatValor lat_binario_a_cadena(LatValor b_v, LatValor inicio_v, LatValor largo_v) {
    const char* ctx = "binario.a_cadena";
    LatBytes* b = bytes_de_valor(b_v, ctx);
    size_t inicio = 0, largo = 0;
    validar_rango(b, inicio_v, largo_v, ctx, &inicio, &largo);
    const uint8_t* p = b->datos + inicio;
    for (size_t i = 0; i < largo; i++) {
        if (p[i] == 0) {
            lat_lanzar_error("%s: el rango contiene un byte NUL en el desplazamiento %zu",
                             ctx, inicio + i);
            return lat_nulo();
        }
    }
    size_t malo = utf8_error_en(p, largo);
    if (malo != (size_t)-1) {
        lat_lanzar_error("%s: secuencia UTF-8 inválida en el desplazamiento %zu",
                         ctx, inicio + malo);
        return lat_nulo();
    }
    return lat_cadena_desde_bytes(p, largo);
}
