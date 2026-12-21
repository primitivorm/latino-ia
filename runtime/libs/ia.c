/* ia.c — librería de infraestructura de IA (PLAN_IA.md, IA1 + IA3).
 *
 * RNG determinista xoshiro256** con estado local por hilo. `ia.semilla(n)`
 * guarda la semilla global y reinicia el estado del hilo actual; cualquier
 * otro hilo inicializa su propio estado (copiado de la semilla global) la
 * primera vez que pide un número, así que el estado nunca se comparte entre
 * hilos trabajadores y no se toca el GC ni LatValor desde ellos.
 */

#include "ia.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#if defined(_MSC_VER)
#define LAT_HILO_LOCAL __declspec(thread)
#else
#define LAT_HILO_LOCAL _Thread_local
#endif

typedef struct {
    uint64_t s[4];
    uint64_t semilla;
    int inicializado;
} EstadoRng;

static uint64_t g_iaSemilla = 0;
static size_t g_iaHilos = 0;
static LAT_HILO_LOCAL EstadoRng g_rng;

static uint64_t splitmix64(uint64_t* x) {
    uint64_t z = (*x += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static void rng_inicializar(EstadoRng* e, uint64_t semilla) {
    uint64_t x = semilla;
    for (int i = 0; i < 4; i++) e->s[i] = splitmix64(&x);
    e->semilla = semilla;
    e->inicializado = 1;
}

static uint64_t rotl64(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

static uint64_t rng_siguiente(EstadoRng* e) {
    const uint64_t resultado = rotl64(e->s[1] * 5, 7) * 9;
    const uint64_t t = e->s[1] << 17;
    e->s[2] ^= e->s[0];
    e->s[3] ^= e->s[1];
    e->s[1] ^= e->s[2];
    e->s[0] ^= e->s[3];
    e->s[2] ^= t;
    e->s[3] = rotl64(e->s[3], 45);
    return resultado;
}

static void rng_sincronizar(void) {
    if (!g_rng.inicializado || g_rng.semilla != g_iaSemilla)
        rng_inicializar(&g_rng, g_iaSemilla);
}

uint64_t lat_ia_rng_u64(void) {
    rng_sincronizar();
    return rng_siguiente(&g_rng);
}

double lat_ia_rng_uniforme(void) {
    /* 53 bits -> [0, 1) sin redondeos a 1.0. */
    return (double)(lat_ia_rng_u64() >> 11) * (1.0 / 9007199254740992.0);
}

LatValor lat_ia_semilla(LatValor n) {
    size_t semilla = lat_numero_a_tamanio(n, "ia.semilla");
    g_iaSemilla = (uint64_t)semilla;
    /* Invalida el estado local del hilo actual para que se re-inicialice con
     * la nueva semilla en la próxima extracción. */
    g_rng.inicializado = 0;
    return lat_nulo();
}

LatValor lat_ia_aleatorio(void) {
    return lat_numero(lat_ia_rng_uniforme());
}

LatValor lat_ia_aleatorio_normal(LatValor media_v, LatValor desv_v) {
    if (media_v.tipo != LAT_NUMERO || !isfinite(media_v.como.numero)) {
        lat_lanzar_error("ia.aleatorio_normal: la media debe ser un número finito");
        return lat_nulo();
    }
    if (desv_v.tipo != LAT_NUMERO || !isfinite(desv_v.como.numero) ||
        desv_v.como.numero < 0.0) {
        lat_lanzar_error("ia.aleatorio_normal: la desviación debe ser un número finito no negativo");
        return lat_nulo();
    }
    if (desv_v.como.numero == 0.0) return lat_numero(media_v.como.numero);
    double u1 = lat_ia_rng_uniforme();
    while (u1 <= 0.0) u1 = lat_ia_rng_uniforme();
    double u2 = lat_ia_rng_uniforme();
    double z = sqrt(-2.0 * log(u1)) * cos(6.283185307179586476925286766559 * u2);
    return lat_numero(media_v.como.numero + desv_v.como.numero * z);
}

LatValor lat_ia_permutacion(LatValor n_v) {
    size_t n = lat_numero_a_tamanio(n_v, "ia.permutacion");
    /* La lista resultante guarda un LatValor por elemento: validar el tamaño
     * antes de reservar la estructura. */
    size_t bytes = lat_tamanio_multiplicar(n, sizeof(LatValor), "ia.permutacion");
    LatLista* l = (LatLista*)malloc(sizeof(LatLista));
    if (!l) {
        lat_lanzar_error("ia.permutacion: memoria insuficiente para %zu elementos", n);
        return lat_nulo();
    }
    l->refs = 1;
    l->longitud = n;
    l->capacidad = n ? n : 1;
    l->datos = (LatValor*)malloc(bytes ? bytes : sizeof(LatValor));
    if (!l->datos) {
        free(l);
        lat_lanzar_error("ia.permutacion: memoria insuficiente para %zu elementos", n);
        return lat_nulo();
    }
    lat_registro_registrar(l, LAT_BLOQUE_LISTA);
    for (size_t i = 0; i < n; i++) l->datos[i] = lat_numero((double)i);
    /* Fisher-Yates determinista. */
    for (size_t i = n; i-- > 1;) {
        size_t j = (size_t)(lat_ia_rng_u64() % (uint64_t)(i + 1));
        LatValor tmp = l->datos[i];
        l->datos[i] = l->datos[j];
        l->datos[j] = tmp;
    }
    LatValor r;
    r.tipo = LAT_LISTA;
    r.como.lista = l;
    return r;
}

LatValor lat_ia_configurar_hilos(LatValor n_v) {
    size_t n = lat_numero_a_tamanio(n_v, "ia.configurar_hilos");
    g_iaHilos = n;
    return lat_nulo();
}

size_t lat_ia_hilos_configurados(void) {
    return g_iaHilos;
}
