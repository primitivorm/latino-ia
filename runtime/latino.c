/* latino.c — implementación del runtime de Latino. Ver latino.h. */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L  /* clock_gettime(), pthread_*, nanosleep */
#endif

#include "latino.h"
#include "libs/dic.h"
#include "libs/lista.h"
#include "libs/paquete.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <malloc.h>
#include <windows.h>
#else
#include <errno.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#endif

/* ================================================================
 * Fase 18 — Motor de expresiones regulares (ERE, subconjunto).
 * Soporta: . * + ? ^ $ [clase] [^clase] \d \w \s y variantes en
 * mayúscula (\D \W \S).  Búsqueda sin ancla intenta en cada posición.
 * ================================================================ */

static int rx_meta(char e, unsigned char c) {
    switch (e) {
        case 'd': return isdigit(c);
        case 'D': return !isdigit(c);
        case 'w': return (isalnum(c) || c == '_');
        case 'W': return !(isalnum(c) || c == '_');
        case 's': return isspace(c);
        case 'S': return !isspace(c);
        default:  return (c == (unsigned char)e);
    }
}

static int rx_clase(const char *re, unsigned char c) {
    int neg = 0;
    if (*re == '^') { neg = 1; re++; }
    int enc = 0;
    while (*re && *re != ']') {
        if (*re == '\\') {
            re++;
            if (*re) { enc |= rx_meta(*re, c); re++; }
        } else if (re[1] == '-' && re[2] != ']' && re[2] != '\0') {
            if (c >= (unsigned char)re[0] && c <= (unsigned char)re[2]) enc = 1;
            re += 3;
        } else {
            if ((unsigned char)*re == c) enc = 1;
            re++;
        }
    }
    return neg ? !enc : enc;
}

static int rx_uno(const char *re, unsigned char c) {
    if (*re == '[') return rx_clase(re + 1, c);
    if (*re == '\\') return rx_meta(re[1], c);
    if (*re == '.') return (c != '\0');
    return ((unsigned char)*re == c);
}

static const char *rx_siguiente(const char *re) {
    if (*re == '\\' && re[1] != '\0') return re + 2;
    if (*re == '[') {
        re++;
        if (*re == '^') re++;
        while (*re && *re != ']') {
            if (*re == '\\' && re[1] != '\0') re++;
            re++;
        }
        if (*re == ']') re++;
        return re;
    }
    return re + 1;
}

static int rx_len(const char *re, const char *txt);

static int rx_star(const char *atom, const char *rest, const char *txt, int plus) {
    int n = 0;
    while (txt[n] != '\0' && rx_uno(atom, (unsigned char)txt[n])) n++;
    if (plus && n == 0) return -1;
    for (int i = n; i >= (plus ? 1 : 0); i--) {
        int r = rx_len(rest, txt + i);
        if (r >= 0) return i + r;
    }
    return -1;
}

static int rx_len(const char *re, const char *txt) {
    if (*re == '\0') return 0;
    if (*re == '$') return (*txt == '\0') ? 0 : -1;
    const char *ae = rx_siguiente(re);
    char q = *ae;
    if (q == '*' || q == '+') return rx_star(re, ae + 1, txt, q == '+');
    if (q == '?') {
        if (*txt != '\0' && rx_uno(re, (unsigned char)*txt)) {
            int r = rx_len(ae + 1, txt + 1);
            if (r >= 0) return r + 1;
        }
        return rx_len(ae + 1, txt);
    }
    if (*txt == '\0' || !rx_uno(re, (unsigned char)*txt)) return -1;
    int r = rx_len(ae, txt + 1);
    return (r >= 0) ? r + 1 : -1;
}

static int rx_match(const char *str, const char *re) {
    int anchored = (*re == '^');
    if (anchored) re++;
    do {
        if (rx_len(re, str) >= 0) return 1;
        if (anchored) break;
    } while (*str++ != '\0');
    return 0;
}

/* ================================================================
 * Fase 19 — Bloque de cadena con contador de referencias.
 * v.como.cadena apunta a datos[0]; el encabezado está justo antes.
 * ================================================================ */
typedef struct {
    size_t refs;
    char   datos[]; /* array flexible — C99 */
} LatCadenaBloque;

/* PLAN_IA.md (IA1): helper común para reservar un bloque nuevo registrado en
 * el GC. Se deja junto a los bloques del runtime para que las librerías de IA
 * no dupliquen el patrón malloc + lat_registro_registrar. */
void* lat_bloque_nuevo(size_t bytes, LatBloqueTipo tipo) {
    if (bytes == 0) bytes = 1;
    void* ptr = calloc(1, bytes);
    if (!ptr) return NULL;
    lat_registro_registrar(ptr, tipo);
    return ptr;
}

/* Crea un bloque a partir de un buffer ya procesado de longitud len. */
static LatCadenaBloque* cadena_bloque_nuevo(const char* buf, size_t len) {
    if (len > (size_t)-1 - sizeof(LatCadenaBloque) - 1) return NULL;
    LatCadenaBloque* b = (LatCadenaBloque*)lat_bloque_nuevo(
        sizeof(LatCadenaBloque) + len + 1, LAT_BLOQUE_CADENA);
    if (!b) return NULL;
    b->refs = 1;
    if (len > 0 && buf) memcpy(b->datos, buf, len);
    b->datos[len] = '\0';
    return b;
}

/* Obtiene el encabezado desde el puntero almacenado en LatValor. */
static LatCadenaBloque* cadena_encabezado(const char* p) {
    return (LatCadenaBloque*)p - 1;
}

/* ------------------------------------------------------------------ */
/* Utilidades internas                                                */
/* ------------------------------------------------------------------ */
static char* dup_cadena(const char* s) {
    size_t n = strlen(s);
    char* p = (char*)malloc(n + 1);
    memcpy(p, s, n + 1);
    return p;
}

static void abortar(const char* mensaje) {
    /* PLAN_REPL.md: con una barrera activa recupera y la sesión continúa;
     * sin ella, imprime el mismo mensaje y termina con exit(1). */
    lat_fatal(mensaje);
}

/* Advertencia: imprime un mensaje en stderr sin terminar el programa */
static void advertir(const char* mensaje) {
    fprintf(stderr, "Advertencia: %s\n", mensaje);
}

/* ------------------------------------------------------------------ */
/* Constructores                                                      */
/* ------------------------------------------------------------------ */
LatValor lat_nulo(void) {
    LatValor v;
    v.tipo = LAT_NULO;
    v.como.numero = 0;
    return v;
}

LatValor lat_logico(int b) {
    LatValor v;
    v.tipo = LAT_LOGICO;
    v.como.logico = b ? 1 : 0;
    return v;
}

LatValor lat_numero(double n) {
    LatValor v;
    v.tipo = LAT_NUMERO;
    v.como.numero = n;
    return v;
}

LatValor lat_cadena(const char* s) {
    LatValor v;
    v.tipo = LAT_CADENA;

    size_t len = strlen(s);
    /* Procesar secuencias de escape en buffer temporal */
    char* tmp = (char*)malloc(len + 1);
    if (!tmp) { v.como.cadena = NULL; return v; }
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\\' && i + 1 < len) {
            i++;
            switch (s[i]) {
                case 'n':  tmp[j++] = '\n'; break;
                case 't':  tmp[j++] = '\t'; break;
                case 'r':  tmp[j++] = '\r'; break;
                case '\\': tmp[j++] = '\\'; break;
                case '"':  tmp[j++] = '"';  break;
                case '\'': tmp[j++] = '\''; break;
                default:
                    tmp[j++] = '\\';
                    tmp[j++] = s[i];
                    break;
            }
        } else {
            tmp[j++] = s[i];
        }
    }
    tmp[j] = '\0';
    LatCadenaBloque* b = cadena_bloque_nuevo(tmp, j);
    free(tmp);
    v.como.cadena = b ? b->datos : NULL;
    return v;
}

/* PLAN_IA.md (IA2): cadena literal a partir de bytes crudos, sin interpretar
 * escapes (necesaria para binario.a_cadena). El bloque copia exactamente
 * `largo` bytes y añade un NUL al final. */
LatValor lat_cadena_desde_bytes(const void* datos, size_t largo) {
    LatValor v;
    v.tipo = LAT_CADENA;
    LatCadenaBloque* b = cadena_bloque_nuevo((const char*)datos, largo);
    v.como.cadena = b ? b->datos : NULL;
    return v;
}

/* PLAN_FFI.md (F3): ver comentario de lat_puntero en latino.h. */
LatValor lat_puntero(void* p) {
    LatValor v;
    v.tipo = LAT_PUNTERO;
    v.como.puntero = p;
    return v;
}

static LatRango rango_de_valor(LatValor valor) {
    if (valor.tipo != LAT_RANGO)
        abortar("se esperaba un valor rango");
    return valor.como.rango;
}

static void validar_argumento_rango(LatValor valor, size_t indice) {
    if (valor.tipo != LAT_NUMERO)
        abortar("los argumentos de rango deben ser números enteros");
    if (!isfinite(valor.como.numero))
        abortar("los argumentos de rango deben ser finitos");
    if (trunc(valor.como.numero) != valor.como.numero)
        abortar("los argumentos de rango deben ser números enteros");
    (void)indice;
}

LatValor lat_rango(size_t nargs, const LatValor* args) {
    if (nargs < 1 || nargs > 3)
        abortar("rango espera entre 1 y 3 argumentos");
    if (!args)
        abortar("rango recibió argumentos inválidos");
    for (size_t i = 0; i < nargs; ++i)
        validar_argumento_rango(args[i], i + 1);

    double inicio = nargs == 1 ? 0.0 : args[0].como.numero;
    double fin = args[nargs == 1 ? 0 : 1].como.numero;
    double paso = nargs == 3 ? args[2].como.numero : 1.0;
    if (paso == 0.0)
        abortar("el paso de rango no puede ser cero");

    LatValor resultado;
    resultado.tipo = LAT_RANGO;
    resultado.como.rango.inicio = inicio;
    resultado.como.rango.fin = fin;
    resultado.como.rango.paso = paso;
    return resultado;
}

LatValor lat_rango_inicio(LatValor valor) {
    return lat_numero(rango_de_valor(valor).inicio);
}

int lat_rango_contiene(LatValor valor, LatValor actual) {
    LatRango rango = rango_de_valor(valor);
    if (actual.tipo != LAT_NUMERO)
        abortar("el iterador de rango debe ser numérico");
    return rango.paso > 0
               ? actual.como.numero < rango.fin
               : actual.como.numero > rango.fin;
}

LatValor lat_rango_siguiente(LatValor valor, LatValor actual) {
    LatRango rango = rango_de_valor(valor);
    if (actual.tipo != LAT_NUMERO)
        abortar("el iterador de rango debe ser numérico");
    double siguiente = actual.como.numero + rango.paso;
    if (siguiente == actual.como.numero)
        abortar("el paso de rango no puede avanzar con esta magnitud");
    return lat_numero(siguiente);
}

static LatLista* lista_nueva(size_t capacidad) {
    LatLista* l = (LatLista*)malloc(sizeof(LatLista));
    l->refs = 1;
    l->longitud = 0;
    l->capacidad = capacidad ? capacidad : 4;
    l->datos = (LatValor*)malloc(sizeof(LatValor) * l->capacidad);
    lat_registro_registrar(l, LAT_BLOQUE_LISTA);
    return l;
}

static void lista_agregar(LatLista* l, LatValor v) {
    if (l->longitud == l->capacidad) {
        l->capacidad *= 2;
        l->datos = (LatValor*)realloc(l->datos, sizeof(LatValor) * l->capacidad);
    }
    l->datos[l->longitud++] = v;
}

LatValor lat_lista_de(size_t n, ...) {
    LatValor* args = (LatValor*)malloc(sizeof(LatValor) * n);
    va_list ap;
    va_start(ap, n);
    for (size_t i = 0; i < n; i++) args[i] = va_arg(ap, LatValor);
    va_end(ap);
    LatValor v = lat_lista_de_args(n, args);
    free(args);
    return v;
}

LatValor lat_lista_de_args(size_t n, const LatValor* args) {
    LatValor v;
    LatLista* l = lista_nueva(n);
    for (size_t i = 0; i < n; i++) lista_agregar(l, args[i]);
    v.tipo = LAT_LISTA;
    v.como.lista = l;
    return v;
}


static LatDic* dic_nuevo(size_t capacidad) {
    LatDic* d = (LatDic*)malloc(sizeof(LatDic));
    d->refs = 1;
    d->longitud = 0;
    d->capacidad = capacidad ? capacidad : 4;
    d->claves = (char**)malloc(sizeof(char*) * d->capacidad);
    d->valores = (LatValor*)malloc(sizeof(LatValor) * d->capacidad);
    lat_registro_registrar(d, LAT_BLOQUE_DIC);
    return d;
}

static void dic_poner(LatDic* d, const char* clave, LatValor valor) {
    size_t i;
    for (i = 0; i < d->longitud; i++) {
        if (strcmp(d->claves[i], clave) == 0) {
            d->valores[i] = valor;
            return;
        }
    }
    if (d->longitud == d->capacidad) {
        d->capacidad *= 2;
        d->claves = (char**)realloc(d->claves, sizeof(char*) * d->capacidad);
        d->valores = (LatValor*)realloc(d->valores, sizeof(LatValor) * d->capacidad);
    }
    d->claves[d->longitud] = dup_cadena(clave);
    d->valores[d->longitud] = valor;
    d->longitud++;
}

LatValor lat_dic_de(size_t n, ...) {
    LatValor* args = (LatValor*)malloc(sizeof(LatValor) * n * 2);
    va_list ap;
    va_start(ap, n);
    for (size_t i = 0; i < n * 2; i++) args[i] = va_arg(ap, LatValor);
    va_end(ap);
    LatValor v = lat_dic_de_args(n, args);
    free(args);
    return v;
}

LatValor lat_dic_de_args(size_t n, const LatValor* args) {
    LatValor v;
    LatDic* d = dic_nuevo(n);
    for (size_t i = 0; i < n; i++) {
        LatValor clave = args[i * 2];
        LatValor valor = args[i * 2 + 1];
        char* k = lat_a_cadena(clave);
        dic_poner(d, k, valor);
        free(k);
    }
    v.tipo = LAT_DICCIONARIO;
    v.como.dic = d;
    return v;
}

/* ------------------------------------------------------------------ */
/* Utilitarios para dic y objetos (POO)                                */
/* ------------------------------------------------------------------ */

static LatValor dic_obtener(LatDic* d, const char* clave) {
    if (!d) return lat_nulo();
    size_t i;
    for (i = 0; i < d->longitud; i++) {
        if (strcmp(d->claves[i], clave) == 0) {
            return d->valores[i];
        }
    }
    return lat_nulo();
}

static void liberar_dic(LatDic* d) {
    if (!d) return;
    lat_registro_dar_de_baja(d);
    for (size_t i = 0; i < d->longitud; i++) {
        free(d->claves[i]);
        lat_valor_liberar(d->valores[i]);
    }
    free(d->claves);
    free(d->valores);
    free(d);
}

/* Representación mínima de objetos en runtime. Cada objeto contiene un
 * nombre de clase y dos diccionarios: campos y metodos. Los metodos son
 * almacenados como LatValor (por ahora, el compilador decidirá la forma).
 */
struct LatObjeto {
    size_t refs;
    char* clase;          /* alias (no propietario) a ascendencia[n_ascendencia - 1] */
    char** ascendencia;   /* nombres de clase desde la base hasta la más derivada */
    size_t n_ascendencia;
    LatDic* campos;   /* diccionario de valores */
    LatDic* metodos;  /* diccionario de "callables" (LatValor) */
};

/* ================================================================
 * PLAN_PERF — Registro global de bloques y recolección por raíces.
 *
 * Cada constructor registra su bloque aquí. El código generado publica sus
 * PLAN_HILOS: el registro, la pila de raíces y los temporales son estado
 * global compartido por todos los hilos Latino; se protegen con un mutex
 * recursivo (`g_gc_mutex`). Cada marco guarda un puntero al array de celdas
 * que el código generado mantiene vivo mientras la función está en la pila.
 * celdas vivas con lat_raices_empujar() y barre al final de cada sentencia.
 * PLAN_HILOS: la pila de raices y los temporales son Thread-Local Storage --
 * cada hilo tiene su propia pila (sus celdas viven en su propia pila nativa).
 * Un contador GLOBAL de marcos activos impide barrer mientras otro hilo tenga
 * un marco publicado, porque el registro de bloques sí es compartido.
 * El barrido es shallow: libera cada bloque una sola vez sin dereferenciar
 * hijos ya liberados, por lo que tolera ciclos y aliases.
 * ================================================================ */
#ifdef _WIN32
#define LAT_THREAD_LOCAL __declspec(thread)
#else
#define LAT_THREAD_LOCAL __thread
#endif
typedef struct EntradaRegistro {
    void* ptr;
    LatBloqueTipo tipo;
    int marcado;
    struct EntradaRegistro* sig;
    struct EntradaRegistro* ant;
    struct EntradaRegistro* hashSig;
} EntradaRegistro;

typedef struct MarcoRaices {
    LatValor** raices;
    size_t cantidad;
    size_t baseTemporales;
    struct MarcoRaices* sig;
} MarcoRaices;

static EntradaRegistro* g_registro = NULL;
/* Índice hash por puntero de g_registro: entrada_de/registrar/dar_de_baja en
 * O(1), imprescindible cuando un bucle largo (p.ej. entrenamiento IA9) crea
 * miles de bloques sin volver al statement de nivel superior que barre. */
static EntradaRegistro** g_registroTabla = NULL;
static size_t g_registroCap = 0;
static size_t g_registroTam = 0;
#define REGISTRO_TABLA_INICIAL 1024u
static LAT_THREAD_LOCAL MarcoRaices* g_raices = NULL;
static LAT_THREAD_LOCAL LatValor** g_temporales = NULL;
static LAT_THREAD_LOCAL size_t g_numTemporales = 0;
static LAT_THREAD_LOCAL size_t g_capTemporales = 0;
static size_t g_marcosActivos = 0;  /* global, protegido por g_gcMutex */
static int g_registroInicializado = 0;
static int g_limpiando = 0;

static void gc_bloquear(void);
static void gc_desbloquear(void);

/* ================================================================
 * Excepciones (input/PLAN_EXCEPCIONES.md)
 *
 * Mecanismo de salto no local para lanzar/atrapar. Todas las excepciones
 * son unchecked: el compilador no exige intentar/atrapar.
 *
 * g_excepcion_buf: pila de contextos setjmp para intentos anidados.
 * g_excepcion_valor: valor de excepción pendiente (establecido por lat_lanzar).
 * ================================================================ */
#define LAT_MAX_INTENTOS 32
jmp_buf g_excepcion_buf[LAT_MAX_INTENTOS];
int g_excepcion_tope = -1;
LatValor g_excepcion_valor;  /* valor lanzado, válido tras longjmp */
static MarcoRaices* g_excepcion_raices[LAT_MAX_INTENTOS];
static size_t g_excepcion_temporales[LAT_MAX_INTENTOS];

/* Empuja un contexto de salto (incrementa el tope) y retorna el índice.
 * El código generado debe llamar a setjmp(g_excepcion_buf[idx]) directamente. */
int lat_intentar_push(void) {
    if (g_excepcion_tope + 1 >= LAT_MAX_INTENTOS) {
        fprintf(stderr, "Error de ejecución: demasiados bloques intentar anidados\n");
        lat_repl_recuperar();
        return -1;
    }
    g_excepcion_tope++;
    g_excepcion_raices[g_excepcion_tope] = g_raices;
    g_excepcion_temporales[g_excepcion_tope] = g_numTemporales;
    return g_excepcion_tope;
}

/* Saca el contexto de salto del tope de la pila. */
void lat_intentar_pop(void) {
    if (g_excepcion_tope >= 0) {
        g_excepcion_valor = lat_nulo();  /* evitar referencia colgada */
        g_excepcion_tope--;
    }
}

/* Obtiene el valor de excepción lanzado por lat_lanzar(). */
LatValor lat_obtener_excepcion(void) {
    return g_excepcion_valor;
}

static void lat_desenrollar_hasta(MarcoRaices* objetivo, size_t temporales);

static void lat_excepcion_desenrollar_raices(int indice) {
    lat_desenrollar_hasta(g_excepcion_raices[indice],
                          g_excepcion_temporales[indice]);
}

/* ================================================================
 * PLAN_REPL.md (D5): barrera de recuperación de errores fatales.
 *
 * El REPL instala una barrera antes de ejecutar cada celda. Los caminos que
 * hoy terminan el proceso con exit(1) llaman a lat_repl_recuperar(), que hace
 * longjmp al marco del host (donde se hizo setjmp sobre lat_repl_buffer()).
 * El estado es TLS: solo el hilo que ejecuta la celda se recupera; un error
 * dentro de un `hilo` de usuario sigue terminando el proceso (limitación de
 * v1, ver el plan).
 * ================================================================ */
static LAT_THREAD_LOCAL int g_replActiva = 0;
static LAT_THREAD_LOCAL jmp_buf g_replBuffer;
#ifdef _WIN32
static LAT_THREAD_LOCAL void* g_replFibraHost = NULL;
#endif
static LAT_THREAD_LOCAL MarcoRaices* g_replRaices = NULL;
static LAT_THREAD_LOCAL size_t g_replTemporales = 0;
static LAT_THREAD_LOCAL int g_replExcepcionTope = -1;
static LAT_THREAD_LOCAL LatValor g_replExcepcionValor;
static LAT_THREAD_LOCAL int g_replProfundidad = 0;

/* Desenrolla marcos de raíces hasta 'objetivo' y deja g_numTemporales en
 * 'temporales' -- mismo desenrollado que usaba el camino de excepciones,
 * ahora compartido con lat_repl_restaurar(). */
static void lat_desenrollar_hasta(MarcoRaices* objetivo, size_t temporales) {
    while (g_raices != objetivo) {
        MarcoRaices* marco = g_raices;
        if (!marco) {
            fprintf(stderr, "Error interno: pila de raices inconsistente al recuperar\n");
            exit(1);
        }
        g_raices = marco->sig;
        g_numTemporales = marco->baseTemporales;
        gc_bloquear();
        if (g_marcosActivos > 0) g_marcosActivos--;
        gc_desbloquear();
        free(marco);
    }
    g_numTemporales = temporales;
}

void lat_repl_entrar(void) {
    g_replRaices = g_raices;
    g_replTemporales = g_numTemporales;
    g_replExcepcionTope = g_excepcion_tope;
    g_replExcepcionValor = g_excepcion_valor;
    g_replActiva = 1;
    g_replProfundidad++;
}

jmp_buf *lat_repl_buffer(void) {
    return &g_replBuffer;
}

#ifdef _WIN32
void lat_repl_instalar_fibra(void* fibraHost) {
    g_replFibraHost = fibraHost;
}
#endif

void lat_repl_salir(void) {
    g_replActiva = 0;
    if (g_replProfundidad > 0) g_replProfundidad--;
}

void lat_repl_restaurar(void) {
    /* La barrera se desactiva SIEMPRE antes de desenrollar: si el propio
     * desenrollado encontrara otra inconsistencia, debe terminar el proceso
     * (no volver a saltar al mismo marco ya abandonado). */
    g_replActiva = 0;
    if (g_replProfundidad > 0) g_replProfundidad--;
    fflush(stdout);
    lat_desenrollar_hasta(g_replRaices, g_replTemporales);
    g_excepcion_tope = g_replExcepcionTope;
    g_excepcion_valor = g_replExcepcionValor;
}

int lat_repl_activo(void) {
    return g_replActiva;
}

void lat_repl_recuperar(void) {
    if (g_replActiva) {
        /* Igual que lat_lanzar: vaciar stdout antes del longjmp para no
         * perder lo escrito por el programa del usuario. */
        fflush(stdout);
#ifdef _WIN32
        if (g_replFibraHost) {
            SwitchToFiber(g_replFibraHost);
        }
        longjmp(g_replBuffer, 1);
#else
        longjmp(g_replBuffer, 1);
#endif
    }
    exit(1);
}

void lat_fatal(const char *mensaje) {
    fprintf(stderr, "Error de ejecución: %s\n", mensaje);
    lat_repl_recuperar();
}

/* Lanza una excepción: guarda el valor y salta al contexto de intento más
 * reciente. Si no hay intento activo, termina el programa. */
#pragma optimize("", off)
void lat_lanzar(LatValor valor) {
    g_excepcion_valor = valor;
    if (g_excepcion_tope < 0) {
        char* s = lat_a_cadena(valor);
        fprintf(stderr, "Excepción no capturada: %s\n", s);
        free(s);
        lat_repl_recuperar();
        return;
    }
    /* Vaciar stdout antes del longjmp para que los mensajes escritos
     * con escribir/imprimir antes del lanzar no se pierdan. */
    fflush(stdout);
    int indice = g_excepcion_tope;
    lat_excepcion_desenrollar_raices(indice);
    longjmp(g_excepcion_buf[indice], 1);
}
#pragma optimize("", on)

/* PLAN_IA.md (IA1): errores recuperables y validación de tamaños/índices.
 * Los mensajes se construyen con vsnprintf y se copian a un bloque cadena
 * normal del GC (sin interpretar escapes como lat_cadena). El buffer temporal
 * de formato se libera antes de llamar a lat_lanzar para no dejarlo pendiente
 * si longjmp abandona esta función. */
void lat_lanzar_error(const char *formato, ...) {
    if (!formato) formato = "error nativo";

    va_list args;
    va_start(args, formato);
    va_list copia;
    va_copy(copia, args);
    int n = vsnprintf(NULL, 0, formato, copia);
    va_end(copia);
    if (n < 0) {
        va_end(args);
        lat_fatal("no se pudo formatear un mensaje de error nativo");
        return;
    }

    size_t len = (size_t)n;
    char* mensaje = (char*)malloc(len + 1);
    if (!mensaje) {
        va_end(args);
        lat_fatal("memoria insuficiente al construir un mensaje de error nativo");
        return;
    }
    vsnprintf(mensaje, len + 1, formato, args);
    va_end(args);

    LatCadenaBloque* b = cadena_bloque_nuevo(mensaje, len);
    free(mensaje);
    if (!b) {
        lat_fatal("memoria insuficiente al registrar un mensaje de error nativo");
        return;
    }

    LatValor valor;
    valor.tipo = LAT_CADENA;
    valor.como.cadena = b->datos;
    lat_lanzar(valor);
}

size_t lat_numero_a_tamanio(LatValor v, const char *contexto) {
    const char* ctx = (contexto && *contexto) ? contexto : "tamaño";
    if (v.tipo != LAT_NUMERO) {
        lat_lanzar_error("%s: se esperaba un número entero no negativo", ctx);
        return 0;
    }
    double n = v.como.numero;
    if (!isfinite(n)) {
        lat_lanzar_error("%s: se esperaba un número finito", ctx);
        return 0;
    }
    if (n < 0.0) {
        lat_lanzar_error("%s: no se admiten valores negativos", ctx);
        return 0;
    }
    if (trunc(n) != n) {
        lat_lanzar_error("%s: se esperaba un número entero", ctx);
        return 0;
    }
    /* El mayor entero exacto representable en size_t es 2^bits - 1. Como
     * `n` ya es un entero exacto en double, basta comprobar n < 2^bits
     * (ldexp evita redondeos al comparar con SIZE_MAX en plataformas de 64). */
    double limite = ldexp(1.0, (int)(sizeof(size_t) * CHAR_BIT));
    if (!(n < limite)) {
        lat_lanzar_error("%s: el valor es demasiado grande para un tamaño nativo", ctx);
        return 0;
    }
    return (size_t)n;
}

size_t lat_tamanio_multiplicar(size_t a, size_t b, const char *contexto) {
    const char* ctx = (contexto && *contexto) ? contexto : "tamaño";
    if (a != 0 && b > ((size_t)-1) / a) {
        lat_lanzar_error("%s: el tamaño solicitado desborda size_t", ctx);
        return 0;
    }
    return a * b;
}

void* lat_memoria_alineada_reservar(size_t bytes) {
    if (bytes == 0) bytes = 1;
#ifdef _WIN32
    return _aligned_malloc(bytes, LAT_ALINEACION_MEMORIA);
#else
    void* ptr = NULL;
    if (posix_memalign(&ptr, LAT_ALINEACION_MEMORIA, bytes) != 0)
        return NULL;
    return ptr;
#endif
}

void lat_memoria_alineada_liberar(void* ptr) {
    if (!ptr) return;
#ifdef _WIN32
    _aligned_free(ptr);
#else
    free(ptr);
#endif
}

/* PLAN_HILOS: el GC es global; todas las API públicas que lo tocan adquieren
 * este mutex. Las funciones que lo toman no se anidan entre sí (lat_recoger
 * marca y libera sin volver a llamar a ninguna API de raíces), así que basta
 * con una SRWLOCK en Windows y un mutex normal en Unix. */
#ifdef _WIN32
static SRWLOCK g_gcMutex = SRWLOCK_INIT;
static void gc_bloquear(void)   { AcquireSRWLockExclusive(&g_gcMutex); }
static void gc_desbloquear(void) { ReleaseSRWLockExclusive(&g_gcMutex); }
#else
static pthread_mutex_t g_gcMutex;
static pthread_once_t g_gcMutexOnce = PTHREAD_ONCE_INIT;
static void gc_inicializar_mutex(void) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_gcMutex, &a);
    pthread_mutexattr_destroy(&a);
}
static void gc_bloquear(void)   { pthread_once(&g_gcMutexOnce, gc_inicializar_mutex); pthread_mutex_lock(&g_gcMutex); }
static void gc_desbloquear(void) { pthread_mutex_unlock(&g_gcMutex); }
#endif

static size_t registro_hash(void* ptr) {
    uintptr_t x = (uintptr_t)ptr;
    x ^= x >> 16;
#if UINTPTR_MAX > 0xffffffffu
    x ^= x >> 32;
#endif
    x *= (uintptr_t)0x9e3779b97f4a7c15ULL;
    x ^= x >> 23;
    return (size_t)x;
}

/* Reconstruye la tabla a partir de g_registro (bajo g_gcMutex). Si falla la
 * asignación, desactiva el índice y entrada_de cae al recorrido lineal. */
static void registro_tabla_reconstruir(size_t cap) {
    EntradaRegistro** tabla = (EntradaRegistro**)calloc(cap, sizeof(EntradaRegistro*));
    if (!tabla) {
        free(g_registroTabla);
        g_registroTabla = NULL;
        g_registroCap = 0;
        return;
    }
    for (EntradaRegistro* e = g_registro; e; e = e->sig) {
        size_t slot = registro_hash(e->ptr) & (cap - 1);
        e->hashSig = tabla[slot];
        tabla[slot] = e;
    }
    free(g_registroTabla);
    g_registroTabla = tabla;
    g_registroCap = cap;
}

static void registro_tabla_quitar(EntradaRegistro* e) {
    if (!g_registroTabla || g_registroCap == 0) return;
    EntradaRegistro** p = &g_registroTabla[registro_hash(e->ptr) & (g_registroCap - 1)];
    while (*p) {
        if (*p == e) {
            *p = e->hashSig;
            e->hashSig = NULL;
            return;
        }
        p = &(*p)->hashSig;
    }
}

static EntradaRegistro* entrada_de(void* ptr) {
    if (!ptr) return NULL;
    if (g_registroTabla && g_registroCap) {
        EntradaRegistro* e = g_registroTabla[registro_hash(ptr) & (g_registroCap - 1)];
        while (e) {
            if (e->ptr == ptr) return e;
            e = e->hashSig;
        }
        return NULL;
    }
    for (EntradaRegistro* e = g_registro; e; e = e->sig)
        if (e->ptr == ptr) return e;
    return NULL;
}

/* PLAN_IA.md (IA2): libera solo el buffer crudo propiedad del LatBytes (la
 * memoria alineada o la vista mmap/MapViewOfFile). Las vistas no liberan
 * datos ajenos. */
static void bytes_liberar_buffer(LatBytes* b) {
    if (!b) return;
    if (b->propietario == LAT_BYTES_MALLOC && b->datos) {
        lat_memoria_alineada_liberar(b->datos);
    } else if (b->propietario == LAT_BYTES_MMAP && b->mapeo) {
#ifdef _WIN32
        UnmapViewOfFile(b->mapeo);
#else
        munmap(b->mapeo, b->longitud_mapeo);
#endif
    }
    b->datos = NULL;
    b->mapeo = NULL;
    b->longitud = 0;
    b->longitud_mapeo = 0;
}

static void liberar_bloque_shallow(void* ptr, LatBloqueTipo tipo) {
    if (!ptr) return;
    switch (tipo) {
        case LAT_BLOQUE_CADENA:
            free(ptr);  /* se registró el encabezado, no b->datos */
            break;
        case LAT_BLOQUE_LISTA: {
            LatLista* l = (LatLista*)ptr;
            free(l->datos);
            free(l);
            break;
        }
        case LAT_BLOQUE_ARREGLO: {
            LatArreglo* a = (LatArreglo*)ptr;
            free(a->datos);
            free(a->clase_elemento);
            free(a);
            break;
        }
        case LAT_BLOQUE_DIC: {
            LatDic* d = (LatDic*)ptr;
            for (size_t i = 0; i < d->longitud; i++) free(d->claves[i]);
            free(d->claves);
            free(d->valores);
            free(d);
            break;
        }
        case LAT_BLOQUE_OBJETO: {
            LatObjeto* o = (LatObjeto*)ptr;
            for (size_t i = 0; i < o->n_ascendencia; i++) free(o->ascendencia[i]);
            free(o->ascendencia);
            /* campos/metodos tienen entrada propia en el registro: no se
             * liberan aquí para no liberar dos veces un diccionario vivo. */
            free(o);
            break;
        }
        case LAT_BLOQUE_MODULO:
            /* No se cierra el handle dlopen/LoadLibrary: el módulo podría
             * seguir ejecutando código durante el atexit. */
            free(ptr);
            break;
        case LAT_BLOQUE_BYTES: {
            LatBytes* b = (LatBytes*)ptr;
            bytes_liberar_buffer(b);
            free(b);
            break;
        }
        case LAT_BLOQUE_TENSOR: {
            /* PLAN_IA.md (IA3): solo el propietario libera el buffer crudo;
             * una vista nunca libera datos ajenos. */
            LatTensor* t = (LatTensor*)ptr;
            free(t->forma);
            free(t->pasos);
            if (t->propietario)
                lat_memoria_alineada_liberar(t->propietario);
            free(t);
            break;
        }
    }
}

static void marcar_valor(LatValor v);

/* Recorre los valores de un diccionario ya marcado por marcar_valor().
 * No vuelve a comprobar la marca: hacerlo convertía cada diccionario en
 * una hoja y liberaba prematuramente las cadenas/objetos guardados en él. */
static void marcar_dic(LatDic* d) {
    if (!d) return;
    for (size_t i = 0; i < d->longitud; i++) marcar_valor(d->valores[i]);
}

static void marcar_valor(LatValor v) {
    EntradaRegistro* e = NULL;
    switch (v.tipo) {
        case LAT_CADENA:
            if (v.como.cadena) e = entrada_de(cadena_encabezado(v.como.cadena));
            break;
        case LAT_LISTA:
            e = entrada_de(v.como.lista);
            break;
        case LAT_ARREGLO:
            e = entrada_de(v.como.arreglo);
            break;
        case LAT_DICCIONARIO:
            e = entrada_de(v.como.dic);
            break;
        case LAT_OBJETO:
            e = entrada_de(v.como.objeto);
            break;
        case LAT_MODULO:
            /* paquete.cargar registra el struct LatModulo: sin este caso el
             * barrido lo liberaba aunque la variable del módulo siguiera viva
             * y paquete.llamar desreferenciaba un handle colgante. */
            e = entrada_de(v.como.modulo);
            break;
        case LAT_BYTES:
            e = entrada_de(v.como.bytes);
            break;
        case LAT_TENSOR:
            e = entrada_de(v.como.tensor);
            break;
        default:
            return;  /* LAT_RANGO, LAT_FUNCION, LAT_PUNTERO y escalares */
    }
    if (!e || e->marcado) return;
    e->marcado = 1;

    switch (e->tipo) {
        case LAT_BLOQUE_LISTA: {
            LatLista* l = (LatLista*)e->ptr;
            for (size_t i = 0; i < l->longitud; i++) marcar_valor(l->datos[i]);
            break;
        }
        case LAT_BLOQUE_ARREGLO: {
            LatArreglo* a = (LatArreglo*)e->ptr;
            for (size_t i = 0; i < a->longitud; i++) marcar_valor(a->datos[i]);
            break;
        }
        case LAT_BLOQUE_DIC:
            marcar_dic((LatDic*)e->ptr);
            break;
        case LAT_BLOQUE_OBJETO: {
            LatObjeto* o = (LatObjeto*)e->ptr;
            LatValor campos;
            campos.tipo = LAT_DICCIONARIO;
            campos.como.dic = o->campos;
            marcar_valor(campos);
            campos.como.dic = o->metodos;
            marcar_valor(campos);
            break;
        }
        case LAT_BLOQUE_BYTES: {
            LatBytes* b = (LatBytes*)e->ptr;
            if (b && b->origen) {
                LatValor origen;
                origen.tipo = LAT_BYTES;
                origen.como.bytes = b->origen;
                marcar_valor(origen);
            }
            break;
        }
        case LAT_BLOQUE_TENSOR: {
            /* Una vista mantiene vivo a su tensor dueño (cadena recursiva). */
            LatTensor* t = (LatTensor*)e->ptr;
            if (t && t->base) {
                LatValor base;
                base.tipo = LAT_TENSOR;
                base.como.tensor = t->base;
                marcar_valor(base);
            }
            break;
        }
        default:
            break;
    }
}

void lat_registro_registrar(void* ptr, LatBloqueTipo tipo) {
    if (!ptr) return;
    gc_bloquear();
    if (g_limpiando) { gc_desbloquear(); return; }
    if (!g_registroInicializado) {
        atexit(lat_liberar_todo);
        g_registroInicializado = 1;
    }
    if (entrada_de(ptr)) { gc_desbloquear(); return; }
    EntradaRegistro* e = (EntradaRegistro*)malloc(sizeof(EntradaRegistro));
    if (!e) { gc_desbloquear(); return; }
    e->ptr = ptr;
    e->tipo = tipo;
    e->marcado = 0;
    e->ant = NULL;
    e->hashSig = NULL;
    e->sig = g_registro;
    if (g_registro) g_registro->ant = e;
    g_registro = e;
    g_registroTam++;
    if (g_registroTabla) {
        if (g_registroTam > g_registroCap)
            registro_tabla_reconstruir(g_registroCap * 2);
        else {
            size_t slot = registro_hash(ptr) & (g_registroCap - 1);
            e->hashSig = g_registroTabla[slot];
            g_registroTabla[slot] = e;
        }
    } else if (g_registroCap == 0 && g_registroTam >= REGISTRO_TABLA_INICIAL) {
        registro_tabla_reconstruir(REGISTRO_TABLA_INICIAL);
    }
    gc_desbloquear();
}

void lat_registro_dar_de_baja(void* ptr) {
    if (!ptr) return;
    gc_bloquear();
    EntradaRegistro* e = entrada_de(ptr);
    if (e) {
        registro_tabla_quitar(e);
        if (e->ant) e->ant->sig = e->sig;
        else g_registro = e->sig;
        if (e->sig) e->sig->ant = e->ant;
        free(e);
        if (g_registroTam > 0) g_registroTam--;
    }
    gc_desbloquear();
}

size_t lat_registro_cantidad(void) {
    size_t n = 0;
    gc_bloquear();
    for (EntradaRegistro* e = g_registro; e; e = e->sig) n++;
    gc_desbloquear();
    return n;
}

void lat_raices_empujar(LatValor** raices, size_t cantidad) {
    MarcoRaices* m = (MarcoRaices*)malloc(sizeof(MarcoRaices));
    if (!m) return;
    gc_bloquear();
    m->raices = raices;
    m->cantidad = cantidad;
    m->baseTemporales = g_numTemporales;
    m->sig = g_raices;
    g_raices = m;
    g_marcosActivos++;
    gc_desbloquear();
}

void lat_raices_empujar_temporal(LatValor* celda) {
    if (!celda) return;
    gc_bloquear();
    if (g_numTemporales == g_capTemporales) {
        size_t nueva = g_capTemporales ? g_capTemporales * 2 : 16;
        LatValor** tmp = (LatValor**)realloc(g_temporales, nueva * sizeof(LatValor*));
        if (!tmp) { gc_desbloquear(); return; }
        g_temporales = tmp;
        g_capTemporales = nueva;
    }
    g_temporales[g_numTemporales++] = celda;
    gc_desbloquear();
}

void lat_raices_sacar_temporal(void) {
    gc_bloquear();
    if (g_numTemporales > 0) g_numTemporales--;
    gc_desbloquear();
}

void lat_raices_sacar(void) {
    gc_bloquear();
    MarcoRaices* m = g_raices;
    if (!m) { gc_desbloquear(); return; }
    g_raices = m->sig;
    g_numTemporales = m->baseTemporales;
    if (g_marcosActivos > 0) g_marcosActivos--;
    free(m);
    gc_desbloquear();
}

void lat_recoger(LatValor extra) {
    gc_bloquear();
    if (g_limpiando) { gc_desbloquear(); return; }
    /* Un barrido dentro de una llamada anidada no puede liberar temporales
     * del llamador: p.ej. en f(g(), lat_cadena("x")) la cadena ya está
     * evaluada pero no es raíz de ningún marco. Solo el marco más externo
     * (main / sentencia de nivel superior) barre, y lo hace también en
     * nombre de todos los marcos internos. */
    /* PLAN_HILOS: solo barre el hilo que es dueno del unico marco activo;
     * si otro hilo Latino esta ejecutando, sus raices (TLS) no son visibles
     * aca y barrer podria liberar valores que todavia usa. */
    if (!g_raices || g_raices->sig || g_marcosActivos != 1) { gc_desbloquear(); return; }
    for (EntradaRegistro* e = g_registro; e; e = e->sig) e->marcado = 0;

    for (MarcoRaices* m = g_raices; m; m = m->sig)
        for (size_t i = 0; i < m->cantidad; i++)
            if (m->raices[i]) marcar_valor(*m->raices[i]);

    for (size_t i = 0; i < g_numTemporales; i++)
        if (g_temporales[i]) marcar_valor(*g_temporales[i]);

    marcar_valor(extra);

    EntradaRegistro* supervivientes = NULL;
    EntradaRegistro** cola = &supervivientes;
    EntradaRegistro* e = g_registro;
    size_t sobrevivientes_tam = 0;
    while (e) {
        EntradaRegistro* sig = e->sig;
        if (e->marcado) {
            e->ant = supervivientes;
            *cola = e;
            cola = &e->sig;
            sobrevivientes_tam++;
        } else {
            liberar_bloque_shallow(e->ptr, e->tipo);
            free(e);
        }
        e = sig;
    }
    *cola = NULL;
    g_registro = supervivientes;
    g_registroTam = sobrevivientes_tam;
    if (g_registroTabla) {
        size_t nueva_cap = g_registroCap;
        while (nueva_cap > REGISTRO_TABLA_INICIAL && sobrevivientes_tam * 4 < nueva_cap)
            nueva_cap /= 2;
        registro_tabla_reconstruir(nueva_cap);
    }
    gc_desbloquear();
}

/* Declaración forward: lat_enum_liberar_registro se define más abajo. */
void lat_enum_liberar_registro(void);

void lat_liberar_todo(void) {
    gc_bloquear();
    if (g_limpiando) { gc_desbloquear(); return; }
    g_limpiando = 1;
    /* Descolgar todo el registro antes de liberar: ninguna cascada puede
     * reinsertar entradas y los ciclos no producen recursión infinita. */
    EntradaRegistro* snapshot = g_registro;
    g_registro = NULL;
    g_registroTam = 0;
    free(g_registroTabla);
    g_registroTabla = NULL;
    g_registroCap = 0;
    while (snapshot) {
        EntradaRegistro* e = snapshot;
        snapshot = e->sig;
        liberar_bloque_shallow(e->ptr, e->tipo);
        free(e);
    }

    MarcoRaices* m = g_raices;
    while (m) {
        MarcoRaices* sig = m->sig;
        free(m);
        m = sig;
    }
    g_raices = NULL;
    free(g_temporales);
    g_temporales = NULL;
    g_numTemporales = g_capTemporales = 0;
    /* PLAN_REPL.md: los marcos se liberaron arriba; el contador global debe
     * volver a cero para que una sesión nueva (:reiniciar) vuelva a barrer. */
    g_marcosActivos = 0;
    /* PLAN_REPL.md: ninguna barrera debe quedar apuntando a marcos ya
     * liberados tras un reinicio/cierre de sesión. */
    g_replActiva = 0;
    g_replRaices = NULL;
    g_replTemporales = 0;
    g_replExcepcionTope = -1;
    g_replExcepcionValor = lat_nulo();
    g_replProfundidad = 0;
    lat_enum_liberar_registro();
    g_limpiando = 0;
    gc_desbloquear();
}

/* ================================================================
 * PLAN_HILOS — hilos estilo C# sobre pthreads/Win32.
 * El manejar de un hilo es un LAT_PUNTERO opaco con una pequeña struct
 * cabecera. No se registra en el GC (es memoria nativa sin ref-conteo),
 * pero lat_hilo_esperar() lo libera automáticamente al hacer join, igual
 * que Thread.Join() deja el objeto listo para liberarse en C#.
 * ================================================================ */
#ifdef _WIN32
typedef HANDLE LatHiloNativo;
typedef CRITICAL_SECTION LatCerrojoNativo;
#define LAT_HILO_NULO NULL
static void lat_hilo_nativo_iniciar(LatHiloNativo* h, LatFnHilo fn, void* arg) {
    *h = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)fn, arg, 0, NULL);
}
static void lat_hilo_nativo_esperar(LatHiloNativo h) {
    if (h == LAT_HILO_NULO) return;
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
}
static void lat_cerrojo_inicializar(LatCerrojoNativo* c) { InitializeCriticalSection(c); }
static void lat_cerrojo_entrar(LatCerrojoNativo* c) { EnterCriticalSection(c); }
static void lat_cerrojo_salir(LatCerrojoNativo* c) { LeaveCriticalSection(c); }
static void lat_cerrojo_destruir(LatCerrojoNativo* c) { DeleteCriticalSection(c); }
#else
typedef pthread_t LatHiloNativo;
typedef pthread_mutex_t LatCerrojoNativo;
#define LAT_HILO_NULO ((pthread_t)0)
static void lat_hilo_nativo_iniciar(LatHiloNativo* h, LatFnHilo fn, void* arg) {
    pthread_create(h, NULL, fn, arg);
}
static void lat_hilo_nativo_esperar(LatHiloNativo h) {
    if (h != LAT_HILO_NULO) pthread_join(h, NULL);
}
static void lat_cerrojo_inicializar(LatCerrojoNativo* c) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(c, &a);
    pthread_mutexattr_destroy(&a);
}
static void lat_cerrojo_entrar(LatCerrojoNativo* c) { pthread_mutex_lock(c); }
static void lat_cerrojo_salir(LatCerrojoNativo* c) { pthread_mutex_unlock(c); }
static void lat_cerrojo_destruir(LatCerrojoNativo* c) { pthread_mutex_destroy(c); }
#endif

typedef struct {
    LatHiloNativo nativo;
    LatFnHilo fn;
    LatHiloArgs args;       /* copia profunda de args y args.args */
    LatValor* argsCopia;
    int iniciado;
    int esperado;
    int contabilizadoGC;  // mantiene g_marcosActivos alto hasta el join
} LatHilo;

typedef struct {
    LatCerrojoNativo nativo;
    int destruido;
} LatCerrojo;

static LatValor lat_hilo_error(const char* mensaje) {
    fprintf(stderr, "Error de hilo: %s\n", mensaje);
    lat_repl_recuperar();
    return lat_nulo();
}

LatValor lat_hilo_crear(LatFnHilo fn, LatHiloArgs args) {
    if (!fn) lat_hilo_error("se intentó crear un hilo sin función");
    LatHilo* h = (LatHilo*)calloc(1, sizeof(LatHilo));
    if (!h) lat_hilo_error("sin memoria para crear el hilo");
    h->fn = fn;
    h->args = args;
    h->nativo = LAT_HILO_NULO;
    if (args.nargs > 0) {
        h->argsCopia = (LatValor*)malloc(args.nargs * sizeof(LatValor));
        if (!h->argsCopia) lat_hilo_error("sin memoria para los argumentos del hilo");
        memcpy(h->argsCopia, args.args, args.nargs * sizeof(LatValor));
        h->args.args = h->argsCopia;
    }
    return lat_puntero(h);
}

/* Arranca el hilo con la copia de argumentos ya hecha. Separar crear/iniciar
 * permite al generador publicar el manejar como raíz antes de que el hilo
 * empiece a ejecutar código (y por tanto a tocar el GC). */
void lat_hilo_iniciar(LatValor v) {
    if (v.tipo != LAT_PUNTERO || !v.como.puntero) return;
    LatHilo* h = (LatHilo*)v.como.puntero;
    if (h->iniciado) return;
    h->iniciado = 1;
    /* El hilo puede empezar a usar argumentos capturados ANTES de publicar
     * su propio marco de raíces. Contarlo desde aquí evita que el creador
     * barra esos valores mientras tanto. */
    gc_bloquear();
    g_marcosActivos++;
    h->contabilizadoGC = 1;
    gc_desbloquear();
    lat_hilo_nativo_iniciar(&h->nativo, h->fn, &h->args);
}

void lat_hilo_esperar(LatValor v) {
    if (v.tipo != LAT_PUNTERO || !v.como.puntero) {
        lat_hilo_error("esperar necesita un manejar de hilo");
        return;
    }
    LatHilo* h = (LatHilo*)v.como.puntero;
    if (h->esperado) return;
    h->esperado = 1;
    if (h->iniciado) lat_hilo_nativo_esperar(h->nativo);
    if (h->contabilizadoGC) {
        gc_bloquear();
        if (g_marcosActivos > 0) g_marcosActivos--;
        h->contabilizadoGC = 0;
        gc_desbloquear();
    }
    free(h->argsCopia);
    free(h);
}

void lat_hilo_liberar_recursos(void) {
    /* El arreglo de temporales es TLS y se realloca bajo demanda. Al terminar
     * un hilo, ese puntero desaparece con su TLS: sin liberarlo aquí, cada
     * hilo que use temporales deja escapar su bloque. No hace falta mutex
     * porque solo se toca el estado del hilo que llama. */
    free(g_temporales);
    g_temporales = NULL;
    g_numTemporales = 0;
    g_capTemporales = 0;
}

void lat_hilo_dormir(double segundos) {
    if (segundos <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)(segundos * 1000.0));
#else
    struct timespec ts;
    ts.tv_sec = (time_t)segundos;
    ts.tv_nsec = (long)((segundos - (double)ts.tv_sec) * 1e9);
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) { }
#endif
}

LatValor lat_hilo_cerrojo(void) {
    LatCerrojo* c = (LatCerrojo*)calloc(1, sizeof(LatCerrojo));
    if (!c) lat_hilo_error("sin memoria para crear el cerrojo");
    lat_cerrojo_inicializar(&c->nativo);
    return lat_puntero(c);
}

void lat_hilo_entrar(LatValor v) {
    if (v.tipo != LAT_PUNTERO || !v.como.puntero) {
        lat_hilo_error("bloquear necesita un cerrojo de hilos");
        return;
    }
    LatCerrojo* c = (LatCerrojo*)v.como.puntero;
    if (c->destruido) lat_hilo_error("el cerrojo ya fue liberado");
    lat_cerrojo_entrar(&c->nativo);
}

void lat_hilo_salir(LatValor v) {
    if (v.tipo != LAT_PUNTERO || !v.como.puntero) return;
    LatCerrojo* c = (LatCerrojo*)v.como.puntero;
    if (c->destruido) return;
    lat_cerrojo_salir(&c->nativo);
}

void lat_hilo_cerrojo_liberar(LatValor v) {
    if (v.tipo != LAT_PUNTERO || !v.como.puntero) return;
    LatCerrojo* c = (LatCerrojo*)v.como.puntero;
    if (c->destruido) return;
    c->destruido = 1;
    lat_cerrojo_destruir(&c->nativo);
    free(c);
}

LatValor lat_obj_nuevo(const char* clase) {
    LatObjeto* o = (LatObjeto*)malloc(sizeof(LatObjeto));
    if (!o) return lat_nulo();
    o->refs = 1;
    o->ascendencia = (char**)malloc(sizeof(char*));
    o->ascendencia[0] = dup_cadena(clase ? clase : "");
    o->n_ascendencia = 1;
    o->clase = o->ascendencia[0];
    o->campos = dic_nuevo(0);
    o->metodos = dic_nuevo(0);
    lat_registro_registrar(o, LAT_BLOQUE_OBJETO);
    LatValor v;
    v.tipo = LAT_OBJETO;
    v.como.objeto = o;
    return v;
}

LatValor lat_obj_get(LatValor objeto, const char* nombre) {
    if (objeto.tipo != LAT_OBJETO || !objeto.como.objeto) return lat_nulo();
    LatValor val = dic_obtener(objeto.como.objeto->campos, nombre);
    return val;
}

LatValor lat_obj_get_seguro(LatValor objeto, const char* nombre) {
    /* Igual que lat_obj_get; API por compatibilidad futura */
    return lat_obj_get(objeto, nombre);
}

void lat_obj_set(LatValor objeto, const char* nombre, LatValor valor) {
    if (objeto.tipo != LAT_OBJETO || !objeto.como.objeto) return;
    dic_poner(objeto.como.objeto->campos, nombre, valor);
}

void lat_obj_set_metodo(LatValor objeto, const char* nombre, LatValor fn) {
    if (objeto.tipo != LAT_OBJETO || !objeto.como.objeto) return;
    dic_poner(objeto.como.objeto->metodos, nombre, fn);
}

static LatValor lat_llamar_valor_funcion(LatValor fn, int nargs, const LatValor* valores) {
    if (fn.tipo != LAT_FUNCION || !fn.como.funcion) return lat_nulo();
    if (nargs <= 0) {
        LatValor resultado = fn.como.funcion(0, NULL);
        return resultado;
    }
    LatValor* args = (LatValor*)malloc(sizeof(LatValor) * (size_t)nargs);
    if (!args) return lat_nulo();
    for (int i = 0; i < nargs; i++) args[i] = valores[i];
    LatValor resultado = fn.como.funcion(nargs, args);
    free(args);
    return resultado;
}

LatValor lat_obj_llamar_metodo_args(LatValor objeto, const char* nombre, int nargs,
                                    const LatValor* valores) {
    if (objeto.tipo == LAT_LISTA) {
        if (strcmp(nombre, "longitud") == 0) return lat_lista_longitud(objeto);
        fprintf(stderr, "lista: el miembro '%s' no es invocable\n", nombre);
        return lat_nulo();
    }
    if (objeto.tipo == LAT_ARREGLO) {
        if (strcmp(nombre, "longitud") == 0) return lat_numero((double)objeto.como.arreglo->longitud);
        fprintf(stderr, "arreglo: el miembro '%s' no es invocable\n", nombre);
        return lat_nulo();
    }

    if (objeto.tipo == LAT_DICCIONARIO) {
        LatValor miembro = dic_obtener(objeto.como.dic, nombre);
        if (miembro.tipo == LAT_NULO) {
            if (strcmp(nombre, "longitud") == 0)
                return lat_dic_longitud(objeto);
            fprintf(stderr, "diccionario: el miembro '%s' no existe\n", nombre);
            return lat_nulo();
        }
        if (miembro.tipo != LAT_FUNCION) {
            fprintf(stderr, "diccionario: el miembro '%s' no es invocable\n", nombre);
            return lat_nulo();
        }
        return lat_llamar_valor_funcion(miembro, nargs, valores);
    }

    if (objeto.tipo == LAT_OBJETO) {
        if (!objeto.como.objeto) return lat_nulo();
        LatValor metodo = dic_obtener(objeto.como.objeto->metodos, nombre);
        if (metodo.tipo == LAT_NULO) {
            LatValor campo = lat_obj_get(objeto, nombre);
            if (campo.tipo == LAT_FUNCION) return lat_llamar_valor_funcion(campo, nargs, valores);
            fprintf(stderr, "objeto: método '%s' no encontrado en la clase '%s'\n",
                    nombre, objeto.como.objeto->clase);
            return lat_nulo();
        }
        if (metodo.tipo != LAT_FUNCION) {
            fprintf(stderr, "objeto: el miembro '%s' de la clase '%s' no es invocable\n",
                    nombre, objeto.como.objeto->clase);
            return lat_nulo();
        }

        LatValor* args = (LatValor*)malloc(sizeof(LatValor) * (size_t)(nargs + 1));
        if (!args) return lat_nulo();
        args[0] = objeto;

        for (int i = 0; i < nargs; i++) args[i + 1] = valores[i];

        LatFnModulo fn = metodo.como.funcion;
        LatValor resultado = fn(nargs + 1, args);
        free(args);
        return resultado;
    }

    if (objeto.tipo == LAT_MODULO) {
        LatValor nombreCad = lat_cadena(nombre);
        LatValor* args = (LatValor*)malloc(sizeof(LatValor) * (size_t)nargs);
        if (!args) {
            lat_valor_liberar(nombreCad);
            return lat_nulo();
        }
        for (int i = 0; i < nargs; i++) args[i] = valores[i];
        LatValor resultado = lat_paquete_llamar_args(objeto, nombreCad, nargs, args);
        free(args);
        lat_valor_liberar(nombreCad);
        return resultado;
    }

    fprintf(stderr, "objeto: invocar métodos sólo es compatible con objetos, diccionarios, listas y módulos\n");
    return lat_nulo();
}

LatValor lat_obj_llamar_metodo_llvm_args(LatValor objeto, const char* nombre, int nargs,
                                         const LatValor* valores) {
    if (objeto.tipo == LAT_LISTA) {
        if (strcmp(nombre, "longitud") == 0) return lat_lista_longitud(objeto);
        return lat_nulo();
    }
    if (objeto.tipo == LAT_ARREGLO) {
        if (strcmp(nombre, "longitud") == 0) return lat_numero((double)objeto.como.arreglo->longitud);
        return lat_nulo();
    }
    if (objeto.tipo == LAT_DICCIONARIO) {
        LatValor miembro = dic_obtener(objeto.como.dic, nombre);
        if (miembro.tipo == LAT_NULO) {
            if (strcmp(nombre, "longitud") == 0) return lat_dic_longitud(objeto);
            return lat_nulo();
        }
        if (miembro.tipo != LAT_FUNCION) return lat_nulo();
        LatValor* args = (LatValor*)malloc(sizeof(LatValor) * (size_t)nargs);
        if (!args) return lat_nulo();
        for (int i = 0; i < nargs; i++) args[i] = valores[i];
        LatValor resultado = lat_nulo();
        LatFnLLVM fn = (LatFnLLVM)(void*)miembro.como.funcion;
        fn(&resultado, nargs, args);
        free(args);
        return resultado;
    }
    if (objeto.tipo != LAT_OBJETO) {
        return lat_obj_llamar_metodo_args(objeto, nombre, nargs, valores);
    }
    if (!objeto.como.objeto) return lat_nulo();
    LatValor metodo = dic_obtener(objeto.como.objeto->metodos, nombre);
    if (metodo.tipo == LAT_NULO) {
        LatValor campo = lat_obj_get(objeto, nombre);
        if (campo.tipo == LAT_FUNCION) {
            LatValor* args = (LatValor*)malloc(sizeof(LatValor) * (size_t)nargs);
            if (!args) return lat_nulo();
            for (int i = 0; i < nargs; i++) args[i] = valores[i];
            LatValor resultado = lat_nulo();
            LatFnLLVM fn = (LatFnLLVM)(void*)campo.como.funcion;
            fn(&resultado, nargs, args);
            free(args);
            return resultado;
        }
        return lat_nulo();
    }
    if (metodo.tipo != LAT_FUNCION) return lat_nulo();

    LatValor* args = (LatValor*)malloc(sizeof(LatValor) * (size_t)(nargs + 1));
    if (!args) return lat_nulo();
    args[0] = objeto;
    for (int i = 0; i < nargs; i++) args[i + 1] = valores[i];

    LatValor resultado = lat_nulo();
    LatFnLLVM fn = (LatFnLLVM)(void*)metodo.como.funcion;
    fn(&resultado, nargs + 1, args);
    free(args);
    return resultado;
}

LatValor lat_obj_llamar_metodo(LatValor objeto, const char* nombre, int nargs, ...) {
    LatValor* args = (LatValor*)malloc(sizeof(LatValor) * (size_t)nargs);
    va_list ap;
    va_start(ap, nargs);
    for (int i = 0; i < nargs; i++) args[i] = va_arg(ap, LatValor);
    va_end(ap);
    LatValor resultado = lat_obj_llamar_metodo_args(objeto, nombre, nargs, args);
    free(args);
    return resultado;
}

LatValor lat_funcion_nueva(LatFnModulo fn) {
    LatValor v;
    v.tipo = LAT_FUNCION;
    v.como.funcion = fn;
    return v;
}

LatValor lat_funcion_nueva_llvm(LatFnLLVM fn) {
    LatValor v;
    v.tipo = LAT_FUNCION;
    v.como.funcion = (LatFnModulo)(void*)fn;
    return v;
}

LatValor lat_llamar_funcion_llvm_args(LatValor fn, int nargs, LatValor* args) {
    LatValor resultado = lat_nulo();
    if (fn.tipo != LAT_FUNCION || !fn.como.funcion) return resultado;
    ((LatFnLLVM)(void*)fn.como.funcion)(&resultado, nargs, args);
    return resultado;
}

LatValor lat_llamar_funcion(LatValor fn, int nargs, LatValor* args) {
    if (fn.tipo != LAT_FUNCION || !fn.como.funcion)
        return lat_nulo();
    return fn.como.funcion(nargs, args);
}

void lat_obj_set_clase(LatValor objeto, const char* clase) {
    if (objeto.tipo != LAT_OBJETO || !objeto.como.objeto) return;
    LatObjeto* o = objeto.como.objeto;
    /* Reclasificar añade la nueva clase a la cadena de ascendencia en vez de
     * reemplazarla, para que 'es' siga reconociendo a los ancestros tras
     * varios niveles de herencia (A <- B <- C). */
    char** nueva = (char**)realloc(o->ascendencia, sizeof(char*) * (o->n_ascendencia + 1));
    if (!nueva) return;
    o->ascendencia = nueva;
    o->ascendencia[o->n_ascendencia] = dup_cadena(clase ? clase : "");
    o->n_ascendencia++;
    o->clase = o->ascendencia[o->n_ascendencia - 1];
}

int lat_obj_es_instancia(LatValor objeto, const char* clase) {
    if (objeto.tipo != LAT_OBJETO || !objeto.como.objeto) return 0;
    LatObjeto* o = objeto.como.objeto;
    for (size_t i = 0; i < o->n_ascendencia; i++)
        if (strcmp(o->ascendencia[i], clase) == 0) return 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Aritmética                                                         */
/* ------------------------------------------------------------------ */
static double num(LatValor v) {
    if (v.tipo == LAT_NUMERO) return v.como.numero;
    if (v.tipo == LAT_LOGICO) return v.como.logico;
    if (v.tipo == LAT_ENUM) return v.como.enu->valor;
    if (v.tipo == LAT_CADENA) {
        advertir("Operación aritmética con cadena: se convierte a 0");
    } else if (v.tipo == LAT_LISTA) {
        advertir("Operación aritmética con lista: se convierte a 0");
    } else if (v.tipo == LAT_ARREGLO) {
        advertir("Operación aritmética con arreglo: se convierte a 0");
    } else if (v.tipo == LAT_DICCIONARIO) {
        advertir("Operación aritmética con diccionario: se convierte a 0");
    } else if (v.tipo == LAT_OBJETO) {
        advertir("Operación aritmética con objeto: se convierte a 0");
    } else if (v.tipo == LAT_NULO) {
        advertir("Operación aritmética con nulo: se convierte a 0");
    }
    return 0;
}

LatValor lat_sumar(LatValor a, LatValor b)       { return lat_numero(num(a) + num(b)); }
LatValor lat_restar(LatValor a, LatValor b)      { return lat_numero(num(a) - num(b)); }
LatValor lat_multiplicar(LatValor a, LatValor b) { return lat_numero(num(a) * num(b)); }

LatValor lat_dividir(LatValor a, LatValor b) {
    double d = num(b);
    if (d == 0) abortar("división entre cero");
    return lat_numero(num(a) / d);
}

LatValor lat_modulo(LatValor a, LatValor b) {
    double d = num(b);
    if (d == 0) abortar("módulo entre cero");
    return lat_numero(fmod(num(a), d));
}

LatValor lat_potencia(LatValor a, LatValor b) { return lat_numero(pow(num(a), num(b))); }
LatValor lat_negar(LatValor a)                { return lat_numero(-num(a)); }

/* ------------------------------------------------------------------ */
/* Concatenación                                                      */
/* ------------------------------------------------------------------ */
LatValor lat_concatenar(LatValor a, LatValor b) {
    char* sa = lat_a_cadena(a);
    char* sb = lat_a_cadena(b);
    size_t na = strlen(sa), nb = strlen(sb);
    LatCadenaBloque* bloque = (LatCadenaBloque*)malloc(
        sizeof(LatCadenaBloque) + na + nb + 1);
    if (!bloque) { free(sa); free(sb); return lat_nulo(); }
    bloque->refs = 1;
    lat_registro_registrar(bloque, LAT_BLOQUE_CADENA);
    memcpy(bloque->datos, sa, na);
    memcpy(bloque->datos + na, sb, nb + 1);
    free(sa);
    free(sb);
    {
        LatValor v;
        v.tipo = LAT_CADENA;
        v.como.cadena = bloque->datos;
        return v;
    }
}

/* ------------------------------------------------------------------ */
/* Relacionales y lógicos                                             */
/* ------------------------------------------------------------------ */
/* Compara: -1, 0, 1. Sólo números entre sí y cadenas entre sí. */
static int comparar(LatValor a, LatValor b) {
    if (a.tipo == LAT_CADENA && b.tipo == LAT_CADENA)
        return strcmp(a.como.cadena, b.como.cadena);
    {
        double x = num(a), y = num(b);
        if (x < y) return -1;
        if (x > y) return 1;
        return 0;
    }
}

static int son_iguales(LatValor a, LatValor b) {
    if (a.tipo == LAT_NULO || b.tipo == LAT_NULO) {
        /* PLAN_FFI.md (F3): un LAT_PUNTERO con valor NULL se compara como
         * equivalente a "nulo" (p == nulo debe dar cierto cuando el puntero
         * nativo es NULL, igual que en C) -- no se usa el operador "es"
         * para esto, ver "Sintaxis propuesta" del plan. */
        if (a.tipo == LAT_PUNTERO) return a.como.puntero == NULL;
        if (b.tipo == LAT_PUNTERO) return b.como.puntero == NULL;
        return a.tipo == b.tipo;
    }
    if (a.tipo == LAT_CADENA && b.tipo == LAT_CADENA)
        return strcmp(a.como.cadena, b.como.cadena) == 0;
    if ((a.tipo == LAT_NUMERO || a.tipo == LAT_LOGICO) &&
        (b.tipo == LAT_NUMERO || b.tipo == LAT_LOGICO))
        return num(a) == num(b);
    if (a.tipo == LAT_OBJETO && b.tipo == LAT_OBJETO)
        return a.como.objeto == b.como.objeto; /* igualdad por identidad */
    if (a.tipo == LAT_PUNTERO && b.tipo == LAT_PUNTERO)
        return a.como.puntero == b.como.puntero; /* igualdad por identidad */
    if (a.tipo == LAT_ENUM && b.tipo == LAT_ENUM)
        return strcmp(a.como.enu->tipo, b.como.enu->tipo) == 0 &&
               strcmp(a.como.enu->miembro, b.como.enu->miembro) == 0;
    return 0;
}

LatValor lat_igual(LatValor a, LatValor b)        { return lat_logico(son_iguales(a, b)); }
LatValor lat_distinto(LatValor a, LatValor b)     { return lat_logico(!son_iguales(a, b)); }
LatValor lat_menor(LatValor a, LatValor b)        { return lat_logico(comparar(a, b) < 0); }
LatValor lat_mayor(LatValor a, LatValor b)        { return lat_logico(comparar(a, b) > 0); }
LatValor lat_menor_igual(LatValor a, LatValor b)  { return lat_logico(comparar(a, b) <= 0); }
LatValor lat_mayor_igual(LatValor a, LatValor b)  { return lat_logico(comparar(a, b) >= 0); }

int lat_es_verdadero(LatValor v) {
    switch (v.tipo) {
        case LAT_NULO:        return 0;
        case LAT_LOGICO:      return v.como.logico;
        case LAT_NUMERO:      return v.como.numero != 0;
        case LAT_CADENA:      return v.como.cadena[0] != '\0';
        case LAT_LISTA:       return v.como.lista->longitud > 0;
        case LAT_ARREGLO:     return v.como.arreglo->longitud > 0;
        case LAT_DICCIONARIO: return v.como.dic->longitud > 0;
        case LAT_BYTES:        return v.como.bytes && v.como.bytes->longitud > 0;
        case LAT_TENSOR: {
            if (!v.como.tensor) return 0;
            for (size_t i = 0; i < v.como.tensor->grado; i++)
                if (v.como.tensor->forma[i] == 0) return 0;
            return 1;
        }
        case LAT_RANGO:       return v.como.rango.paso > 0
                                     ? v.como.rango.inicio < v.como.rango.fin
                                     : v.como.rango.inicio > v.como.rango.fin;
        case LAT_OBJETO:      return v.como.objeto != NULL; /* objetos son truthy */
        case LAT_MODULO:      return v.como.modulo != NULL;
        case LAT_PUNTERO:     return v.como.puntero != NULL;
        case LAT_ENUM:        return 1; /* un valor de enumerador es siempre verdad */
    }
    return 0;
}

LatValor lat_y(LatValor a, LatValor b) {
    return lat_logico(lat_es_verdadero(a) && lat_es_verdadero(b));
}
LatValor lat_o(LatValor a, LatValor b) {
    return lat_logico(lat_es_verdadero(a) || lat_es_verdadero(b));
}
LatValor lat_coincide(LatValor a, LatValor b) {
    if (a.tipo == LAT_CADENA && b.tipo == LAT_CADENA)
        return lat_logico(rx_match(a.como.cadena, b.como.cadena));
    return lat_logico(son_iguales(a, b));
}

/* ------------------------------------------------------------------ */
/* Indexación / acceso                                                */
/* ------------------------------------------------------------------ */
static size_t indice_lista(LatLista* l, LatValor indice) {
    long i;
    if (indice.tipo != LAT_NUMERO) abortar("índice de lista no numérico");
    i = (long)indice.como.numero;
    if (i < 0) i += (long)l->longitud;  /* índice negativo desde el final */
    if (i < 0 || (size_t)i >= l->longitud) abortar("índice de lista fuera de rango");
    return (size_t)i;
}

/* Una cadena es un arreglo de caracteres: mismo manejo de índice negativo
 * y límites que indice_lista, pero contra su longitud en caracteres UTF-8
 * (no en bytes), para que p.ej. "año"[1] devuelva "ñ" y no un byte suelto
 * de su secuencia multibyte. */
static size_t indice_cadena(size_t len, LatValor indice) {
    long i;
    if (indice.tipo != LAT_NUMERO) abortar("índice de cadena no numérico");
    i = (long)indice.como.numero;
    if (i < 0) i += (long)len;
    if (i < 0 || (size_t)i >= len) abortar("índice de cadena fuera de rango");
    return (size_t)i;
}

/* Tamaño en bytes del carácter UTF-8 cuyo primer byte es b. Un byte de
 * continuación suelto o inválido se trata como un carácter de 1 byte. */
static size_t utf8_tamano_caracter(unsigned char b) {
    if ((b & 0x80) == 0x00) return 1;
    if ((b & 0xE0) == 0xC0) return 2;
    if ((b & 0xF0) == 0xE0) return 3;
    if ((b & 0xF8) == 0xF0) return 4;
    return 1;
}

/* Cuenta caracteres (no bytes) de una cadena UTF-8 terminada en NUL. */
static size_t cadena_contar_caracteres(const char* s) {
    size_t n = 0;
    const unsigned char* p = (const unsigned char*)s;
    while (*p) {
        p += utf8_tamano_caracter(*p);
        n++;
    }
    return n;
}

/* Ubica el carácter número char_index (ya resuelto/validado) de s: su
 * offset en bytes desde el inicio y su tamaño en bytes. */
static void cadena_ubicar_caracter(const char* s, size_t char_index, size_t* offset, size_t* tam) {
    const unsigned char* p = (const unsigned char*)s;
    size_t i = 0;
    while (i < char_index) {
        p += utf8_tamano_caracter(*p);
        i++;
    }
    *offset = (const char*)p - s;
    *tam = utf8_tamano_caracter(*p);
}

static void verificar_elemento_arreglo(LatValor elem, int tipo_esperado,
                                       const char* clase_esperada, size_t indice);

LatValor lat_obtener_indice(LatValor cont, LatValor indice) {
    if (cont.tipo == LAT_LISTA) {
        return cont.como.lista->datos[indice_lista(cont.como.lista, indice)];
    }
    if (cont.tipo == LAT_ARREGLO) {
        LatArreglo* a = cont.como.arreglo;
        long i;
        if (indice.tipo != LAT_NUMERO) abortar("índice de arreglo no numérico");
        i = (long)indice.como.numero;
        if (i < 0) i += (long)a->longitud;
        if (i < 0 || (size_t)i >= a->longitud) abortar("índice de arreglo fuera de rango");
        return a->datos[i];
    }
    if (cont.tipo == LAT_DICCIONARIO) {
        char* k = lat_a_cadena(indice);
        size_t i;
        LatDic* d = cont.como.dic;
        for (i = 0; i < d->longitud; i++) {
            if (strcmp(d->claves[i], k) == 0) {
                free(k);
                return d->valores[i];
            }
        }
        {
            char msg[512];
            snprintf(msg, sizeof msg, "No se encontró la llave '%s' en el diccionario.", k);
            free(k);
            abortar(msg);
        }
        return lat_nulo();
    }
    if (cont.tipo == LAT_OBJETO) {
        char* k = lat_a_cadena(indice);
        LatValor val = lat_obj_get(cont, k);
        free(k);
        return val;
    }
    if (cont.tipo == LAT_CADENA) {
        size_t n = cadena_contar_caracteres(cont.como.cadena);
        size_t ci = indice_cadena(n, indice);
        size_t offset, tam;
        cadena_ubicar_caracter(cont.como.cadena, ci, &offset, &tam);
        char buf[5];
        memcpy(buf, cont.como.cadena + offset, tam);
        buf[tam] = '\0';
        return lat_cadena(buf);
    }
    abortar("el valor no admite indexación");
    return lat_nulo();
}

/* Acceso por punto (d.llave): una llave ausente en un diccionario da "". */
LatValor lat_obtener_miembro(LatValor cont, LatValor indice) {
    if (cont.tipo == LAT_DICCIONARIO) {
        char* k = lat_a_cadena(indice);
        size_t i;
        LatDic* d = cont.como.dic;
        for (i = 0; i < d->longitud; i++) {
            if (strcmp(d->claves[i], k) == 0) {
                free(k);
                return d->valores[i];
            }
        }
        free(k);
        return lat_cadena("");
    }
    if (cont.tipo == LAT_LISTA) {
        char* k = lat_a_cadena(indice);
        if (strcmp(k, "longitud") == 0) {
            free(k);
            return lat_lista_longitud(cont);
        }
        free(k);
    }
    if (cont.tipo == LAT_ARREGLO) {
        char* k = lat_a_cadena(indice);
        if (strcmp(k, "longitud") == 0) {
            free(k);
            return lat_numero((double)cont.como.arreglo->longitud);
        }
        free(k);
    }
    return lat_obtener_indice(cont, indice);
}

void lat_asignar_indice(LatValor cont, LatValor indice, LatValor valor) {
    if (cont.tipo == LAT_LISTA) {
        LatLista* l = cont.como.lista;
        long i;
        if (indice.tipo != LAT_NUMERO) abortar("índice de lista no numérico");
        i = (long)indice.como.numero;
        if (i < 0) i += (long)l->longitud;
        if (i == (long)l->longitud) { lista_agregar(l, valor); return; }
        if (i < 0 || (size_t)i >= l->longitud) abortar("índice de lista fuera de rango");
        l->datos[i] = valor;
        return;
    }
    if (cont.tipo == LAT_ARREGLO) {
        LatArreglo* a = cont.como.arreglo;
        long i;
        if (indice.tipo != LAT_NUMERO) abortar("índice de arreglo no numérico");
        i = (long)indice.como.numero;
        if (i < 0) i += (long)a->longitud;
        if (i < 0 || (size_t)i >= a->longitud) abortar("índice de arreglo fuera de rango");
        verificar_elemento_arreglo(valor, a->tipo_elemento, a->clase_elemento, (size_t)i);
        a->datos[i] = valor;
        return;
    }
    if (cont.tipo == LAT_DICCIONARIO) {
        char* k = lat_a_cadena(indice);
        dic_poner(cont.como.dic, k, valor);
        free(k);
        return;
    }
    if (cont.tipo == LAT_OBJETO) {
        char* k = lat_a_cadena(indice);
        lat_obj_set(cont, k, valor);
        free(k);
        return;
    }
    if (cont.tipo == LAT_CADENA) {
        size_t n = cadena_contar_caracteres(cont.como.cadena);
        size_t ci = indice_cadena(n, indice);
        size_t offset, tam;
        cadena_ubicar_caracter(cont.como.cadena, ci, &offset, &tam);
        if (valor.tipo != LAT_CADENA || cadena_contar_caracteres(valor.como.cadena) != 1)
            abortar("el valor asignado a un índice de cadena debe ser una cadena de un solo carácter");
        /* El bloque de la cadena tiene tamaño fijo (ver LatCadenaBloque):
         * no se puede redimensionar in-place, así que el carácter nuevo
         * debe ocupar exactamente los mismos bytes que el reemplazado. */
        if (utf8_tamano_caracter((unsigned char)valor.como.cadena[0]) != tam)
            abortar("el carácter asignado debe ocupar el mismo número de bytes que el carácter reemplazado");
        memcpy(cont.como.cadena + offset, valor.como.cadena, tam);
        return;
    }
    abortar("el valor no admite asignación por índice");
}

/* Desempaqueta el i-ésimo valor de retorno de una función (estilo Go).
 * Si 'resultado' es una lista, devuelve datos[indice] (o lat_nulo si está
 * fuera de rango). Si no es lista, devuelve resultado cuando indice == 0 y
 * lat_nulo en cualquier otro índice. */
LatValor lat_desempaquetar_elem(LatValor resultado, size_t indice) {
    if (resultado.tipo == LAT_LISTA) {
        LatLista* l = resultado.como.lista;
        if (l && indice < l->longitud) return l->datos[indice];
        return lat_nulo();
    }
    if (indice == 0) return resultado;
    return lat_nulo();
}

/* ------------------------------------------------------------------ */
/* Conversión a cadena                                                */
/* ------------------------------------------------------------------ */
char* lat_a_cadena(LatValor v) {
    switch (v.tipo) {
        case LAT_NULO:
            return dup_cadena("nulo");
        case LAT_LOGICO:
            return dup_cadena(v.como.logico ? "cierto" : "falso");
        case LAT_NUMERO: {
            char buf[64];
            snprintf(buf, sizeof(buf), "%.15g", v.como.numero);
            return dup_cadena(buf);
        }
        case LAT_CADENA:
            return dup_cadena(v.como.cadena);
        case LAT_LISTA: {
            LatLista* l = v.como.lista;
            size_t i;
            /* "[a, b, c]" */
            size_t cap = 2, len = 0;
            char* r = (char*)malloc(cap);
            r[0] = '\0';
            #define APPEND(str)                                              \
                do {                                                         \
                    const char* _s = (str);                                 \
                    size_t _n = strlen(_s);                                  \
                    while (len + _n + 1 > cap) { cap *= 2; r = (char*)realloc(r, cap); } \
                    memcpy(r + len, _s, _n + 1);                            \
                    len += _n;                                               \
                } while (0)
            APPEND("[");
            for (i = 0; i < l->longitud; i++) {
                char* e = lat_a_cadena(l->datos[i]);
                if (i) APPEND(", ");
                if (l->datos[i].tipo == LAT_CADENA) {
                    APPEND("\"");
                    for (const char* p = e; *p; p++) {
                        switch (*p) {
                            case '\\': APPEND("\\\\"); break;
                            case '"':  APPEND("\\\""); break;
                            case '\n': APPEND("\\n"); break;
                            case '\r': APPEND("\\r"); break;
                            case '\t': APPEND("\\t"); break;
                            default: {
                                char caracter[2] = {*p, '\0'};
                                APPEND(caracter);
                                break;
                            }
                        }
                    }
                    APPEND("\"");
                } else {
                    APPEND(e);
                }
                free(e);
            }
            APPEND("]");
            return r;
        }
        case LAT_ARREGLO: {
            LatArreglo* a = v.como.arreglo;
            size_t i;
            size_t cap = 2, len = 0;
            char* r = (char*)malloc(cap);
            r[0] = '\0';
            #ifndef APPEND
            #define APPEND(str)                                              \
                do {                                                         \
                    const char* _s = (str);                                 \
                    size_t _n = strlen(_s);                                  \
                    while (len + _n + 1 > cap) { cap *= 2; r = (char*)realloc(r, cap); } \
                    memcpy(r + len, _s, _n + 1);                            \
                    len += _n;                                               \
                } while (0)
            #endif
            APPEND("[");
            for (i = 0; i < a->longitud; i++) {
                char* e = lat_a_cadena(a->datos[i]);
                if (i) APPEND(", ");
                if (a->datos[i].tipo == LAT_CADENA) {
                    APPEND("\"");
                    for (const char* p = e; *p; p++) {
                        switch (*p) {
                            case '\\': APPEND("\\\\"); break;
                            case '"':  APPEND("\\\""); break;
                            case '\n': APPEND("\\n"); break;
                            case '\r': APPEND("\\r"); break;
                            case '\t': APPEND("\\t"); break;
                            default: { char c[2] = {*p, '\0'}; APPEND(c); break; }
                        }
                    }
                    APPEND("\"");
                } else {
                    APPEND(e);
                }
                free(e);
            }
            APPEND("]");
            return r;
        }
        case LAT_DICCIONARIO: {
            LatDic* d = v.como.dic;
            size_t i;
            size_t cap = 2, len = 0;
            char* r = (char*)malloc(cap);
            r[0] = '\0';
            APPEND("{");
            for (i = 0; i < d->longitud; i++) {
                char* val = lat_a_cadena(d->valores[i]);
                if (i) APPEND(", ");
                APPEND(d->claves[i]);
                APPEND(": ");
                APPEND(val);
                free(val);
            }
            APPEND("}");
            return r;
            #undef APPEND
        }
        case LAT_OBJETO: {
            LatObjeto* o = v.como.objeto;
            const char* cname = (o && o->clase) ? o->clase : "<anon>";
            size_t need = strlen(cname) + 16;
            char* r = (char*)malloc(need);
            if (!r) return dup_cadena("");
            snprintf(r, need, "<obj %s>", cname);
            return r;
        }
        case LAT_FUNCION:
            return dup_cadena("<funcion>");
        case LAT_MODULO:
            return dup_cadena("<modulo>");
        case LAT_PUNTERO:
            return dup_cadena("<puntero>");
        case LAT_RANGO:
            return dup_cadena("<rango>");
        case LAT_BYTES: {
            char buf[64];
            size_t n = (v.como.bytes) ? v.como.bytes->longitud : 0;
            snprintf(buf, sizeof(buf), "<bytes %zu>", n);
            return dup_cadena(buf);
        }
        case LAT_TENSOR: {
            LatTensor* t = v.como.tensor;
            if (!t) return dup_cadena("<tensor>");
            const char* nt = "f32";
            switch (t->tipo) {
                case LAT_TENSOR_F32: nt = "f32"; break;
                case LAT_TENSOR_F64: nt = "f64"; break;
                case LAT_TENSOR_I32: nt = "i32"; break;
                case LAT_TENSOR_I64: nt = "i64"; break;
            }
            /* Resumen compacto sin volcar los elementos: "<tensor f32 [2, 3]>". */
            size_t cap = 64 + t->grado * 24;
            char* r = (char*)malloc(cap);
            if (!r) return dup_cadena("<tensor>");
            size_t n = (size_t)snprintf(r, cap, "<tensor %s [", nt);
            for (size_t i = 0; i < t->grado && n < cap; i++)
                n += (size_t)snprintf(r + n, cap - n, "%s%zu",
                                      i ? ", " : "", t->forma[i]);
            if (n < cap) snprintf(r + n, cap - n, "]>");
            return r;
        }
        case LAT_ENUM:
            return dup_cadena(v.como.enu->miembro);
    }
    return dup_cadena("");
}

/* ------------------------------------------------------------------ */
/* Funciones incorporadas                                             */
/* ------------------------------------------------------------------ */
LatValor lat_escribir(LatValor v) {
    char* s = lat_a_cadena(v);
    fputs(s, stdout);
    fputc('\n', stdout);
    free(s);
    return lat_nulo();
}

LatValor lat_imprimir(LatValor v) {
    return lat_escribir(v);
}

LatValor lat_acadena(LatValor v) {
    char* s = lat_a_cadena(v);
    LatValor r = lat_cadena(s);
    free(s);
    return r;
}

LatValor lat_alogico(LatValor v) {
    return lat_logico(lat_es_verdadero(v));
}

LatValor lat_anumero(LatValor v) {
    if (v.tipo == LAT_NUMERO) {
        return v;
    }
    if (v.tipo == LAT_LOGICO) {
        return lat_numero(v.como.logico ? 1.0 : 0.0);
    }
    if (v.tipo == LAT_ENUM) {
        return lat_numero(v.como.enu->valor);
    }
    if (v.tipo == LAT_CADENA) {
        double d = strtod(v.como.cadena, NULL);
        return lat_numero(d);
    }
    return lat_numero(0.0);
}

LatValor lat_leer(void) {
    size_t cap = 256;
    size_t len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) return lat_nulo();
    int c;
    while ((c = getchar()) != EOF && c != '\n') {
        if (len + 1 >= cap) {
            cap *= 2;
            char* temp = (char*)realloc(buf, cap);
            if (!temp) {
                free(buf);
                return lat_nulo();
            }
            buf = temp;
        }
        buf[len++] = (char)c;
    }
    buf[len] = '\0';
    if (len > 0 && buf[len - 1] == '\r') {
        buf[len - 1] = '\0';
    }
    LatValor r = lat_cadena(buf);
    free(buf);
    return r;
}

LatValor lat_tipo(LatValor v) {
    switch (v.tipo) {
        case LAT_NULO:        return lat_cadena("nulo");
        case LAT_LOGICO:      return lat_cadena("logico");
        case LAT_NUMERO:      return lat_cadena("numero");
        case LAT_CADENA:      return lat_cadena("cadena");
        case LAT_LISTA:       return lat_cadena("lista");
        case LAT_DICCIONARIO: return lat_cadena("dic");
        case LAT_RANGO:       return lat_cadena("rango");
        case LAT_ARREGLO:     return lat_cadena("arreglo");
        case LAT_BYTES:       return lat_cadena("bytes");
        case LAT_TENSOR:      return lat_cadena("tensor");
        case LAT_OBJETO:      return lat_cadena(v.como.objeto && v.como.objeto->clase ? v.como.objeto->clase : "objeto");
        case LAT_FUNCION:     return lat_cadena("funcion");
        case LAT_MODULO:      return lat_cadena("modulo");
        case LAT_PUNTERO:     return lat_cadena("puntero");
        case LAT_ENUM:        return lat_cadena("enum");
    }
    return lat_cadena("desconocido");
}

/* ------------------------------------------------------------------ */
/* Enumeradores                                                       */
/* ------------------------------------------------------------------ */

/* Un valor de enumerador (LAT_ENUM) apunta a un miembro de un registro
 * estatico. Las cadenas tipo/miembro son literales del programa generado
 * (o del registro), nunca se liberan, por lo que LAT_ENUM no requiere
 * rastreo del recolector de bloques. */

typedef struct {
    const char* tipo;     /* nombre del enumerador (literal estatico) */
    LatEnum* miembros;
    size_t n;
} TipoEnumRegistro;

static TipoEnumRegistro* g_tiposEnum = NULL;
static size_t g_numTiposEnum = 0;

static TipoEnumRegistro* registro_buscar_o_crear(const char* tipo) {
    for (size_t i = 0; i < g_numTiposEnum; i++)
        if (strcmp(g_tiposEnum[i].tipo, tipo) == 0) return &g_tiposEnum[i];
    TipoEnumRegistro* tmp = (TipoEnumRegistro*)realloc(g_tiposEnum,
        (g_numTiposEnum + 1) * sizeof(TipoEnumRegistro));
    if (!tmp) return NULL;
    g_tiposEnum = tmp;
    TipoEnumRegistro* t = &g_tiposEnum[g_numTiposEnum++];
    t->tipo = tipo;
    t->miembros = NULL;
    t->n = 0;
    return t;
}

static const struct LatEnum* enum_buscar_miembro(const char* tipo, const char* miembro) {
    for (size_t i = 0; i < g_numTiposEnum; i++) {
        if (strcmp(g_tiposEnum[i].tipo, tipo) != 0) continue;
        if (miembro != NULL) {
            for (size_t j = 0; j < g_tiposEnum[i].n; j++)
                if (strcmp(g_tiposEnum[i].miembros[j].miembro, miembro) == 0)
                    return &g_tiposEnum[i].miembros[j];
        } else {
            if (g_tiposEnum[i].n > 0) return &g_tiposEnum[i].miembros[0];
        }
    }
    return NULL;
}

static size_t enum_contar_miembros(const char* tipo) {
    for (size_t i = 0; i < g_numTiposEnum; i++)
        if (strcmp(g_tiposEnum[i].tipo, tipo) == 0) return g_tiposEnum[i].n;
    return 0;
}

LatValor lat_enum_agregar_miembro(const char* tipo, const char* miembro, double valor) {
    if (!tipo || !miembro) {
        abortar("enum: tipo y miembro deben ser cadenas");
        return lat_nulo();
    }
    TipoEnumRegistro* t = registro_buscar_o_crear(tipo);
    if (!t) return lat_nulo();
    struct LatEnum* tmp = (struct LatEnum*)realloc(t->miembros,
        (t->n + 1) * sizeof(struct LatEnum));
    if (!tmp) return lat_nulo();
    t->miembros = tmp;
    t->miembros[t->n].tipo = t->tipo;
    t->miembros[t->n].miembro = miembro; /* literal estatico */
    t->miembros[t->n].valor = valor;
    t->n++;
    return lat_nulo();
}

LatValor lat_enum_obtener(const char* tipo, const char* miembro) {
    if (!tipo || !miembro) return lat_nulo();
    const struct LatEnum* m = enum_buscar_miembro(tipo, miembro);
    if (!m) return lat_nulo();
    LatValor r;
    r.tipo = LAT_ENUM;
    r.como.enu = (struct LatEnum*)m; /* apunta al registro estatico */
    return r;
}

LatValor lat_enum_valores(const char* tipo) {
    if (!tipo) return lat_nulo();
    size_t n = enum_contar_miembros(tipo);
    if (n == 0) return lat_nulo();
    LatValor* args = (LatValor*)malloc(sizeof(LatValor) * n);
    if (!args) return lat_nulo();
    size_t idx = 0;
    for (size_t i = 0; i < g_numTiposEnum && idx < n; i++) {
        if (strcmp(g_tiposEnum[i].tipo, tipo) != 0) continue;
        for (size_t j = 0; j < g_tiposEnum[i].n; j++) {
            args[idx].tipo = LAT_ENUM;
            args[idx].como.enu = (struct LatEnum*)&g_tiposEnum[i].miembros[j];
            idx++;
        }
        break;
    }
    LatValor r = lat_lista_de_args(n, args);
    free(args);
    return r;
}

int lat_es_enum(LatValor v) {
    return v.tipo == LAT_ENUM;
}

void lat_enum_liberar_registro(void) {
    for (size_t i = 0; i < g_numTiposEnum; i++)
        free(g_tiposEnum[i].miembros);
    free(g_tiposEnum);
    g_tiposEnum = NULL;
    g_numTiposEnum = 0;
}

void lat_imprimirf_args(size_t n, const LatValor* args) {
    if (n == 0) return;
    LatValor fmtVal = args[0];
    if (fmtVal.tipo != LAT_CADENA) {
        return;
    }
    const char* fmt = fmtVal.como.cadena;
    size_t argIdx = 1;
    
    while (*fmt) {
        if (*fmt == '%' && *(fmt + 1) != '\0') {
            fmt++;
            if (*fmt == '%') {
                putchar('%');
                fmt++;
                continue;
            }
            
            char spec[64];
            size_t specLen = 0;
            spec[specLen++] = '%';
            
            while (*fmt && strchr("diufegsScxpX", *fmt) == NULL && specLen < 62) {
                spec[specLen++] = *fmt++;
            }
            if (*fmt) {
                spec[specLen++] = *fmt;
            }
            spec[specLen] = '\0';
            
            char typeChar = *fmt;
            if (*fmt) fmt++;
            
            if (argIdx < n) {
                LatValor arg = args[argIdx];
                argIdx++;
                
                if (typeChar == 's' || typeChar == 'S') {
                    char* str = lat_a_cadena(arg);
                    printf(spec, str);
                    free(str);
                } else if (strchr("diouxX", typeChar)) {
                    double val = 0;
                    if (arg.tipo == LAT_NUMERO) val = arg.como.numero;
                    else if (arg.tipo == LAT_LOGICO) val = arg.como.logico;
                    printf(spec, (long long)val);
                } else if (strchr("fegEG", typeChar)) {
                    double val = 0;
                    if (arg.tipo == LAT_NUMERO) val = arg.como.numero;
                    else if (arg.tipo == LAT_LOGICO) val = arg.como.logico;
                    printf(spec, val);
                } else {
                    char* str = lat_a_cadena(arg);
                    fputs(str, stdout);
                    free(str);
                }
            } else {
                fputs(spec, stdout);
            }
        } else {
            putchar(*fmt);
            fmt++;
        }
    }
}

void lat_imprimirf(size_t n, ...) {
    LatValor* args = (LatValor*)malloc(sizeof(LatValor) * n);
    va_list ap;
    va_start(ap, n);
    for (size_t i = 0; i < n; i++) args[i] = va_arg(ap, LatValor);
    va_end(ap);
    lat_imprimirf_args(n, args);
    free(args);
}

LatValor lat_limpiar(void) {
#ifdef _WIN32
    system("cls");
#else
    system("clear");
#endif
    return lat_nulo();
}

LatValor lat_error(LatValor v) {
    char* s = lat_a_cadena(v);
    fprintf(stderr, "%s\n", s);
    free(s);
    lat_repl_recuperar();
    return lat_nulo();
}

LatValor lat_incluir(LatValor v) {
    (void)v;
    return lat_nulo();
}

/* PLAN_MACROS.md: reloj monotónico de alta resolución para la macro @time.
 * Se devuelve como LAT_NUMERO (double); el conteo de nanosegundos pierde
 * precisión después de ~104 días, más que suficiente para medir una expresión. */
LatValor lat_tiempo_ns(void) {
    LatValor v;
    v.tipo = LAT_NUMERO;
#ifdef _WIN32
    {
        static LARGE_INTEGER frecuencia = {0};
        LARGE_INTEGER contador;
        if (frecuencia.QuadPart == 0) QueryPerformanceFrequency(&frecuencia);
        QueryPerformanceCounter(&contador);
        v.como.numero = frecuencia.QuadPart
                            ? (double)contador.QuadPart * 1000000000.0 /
                                  (double)frecuencia.QuadPart
                            : 0.0;
    }
#else
    {
        struct timespec ts;
#ifdef CLOCK_MONOTONIC
        clock_gettime(CLOCK_MONOTONIC, &ts);
#else
        clock_gettime(CLOCK_REALTIME, &ts);
#endif
        v.como.numero = (double)ts.tv_sec * 1000000000.0 + (double)ts.tv_nsec;
    }
#endif
    return v;
}

/* ================================================================
 * Fase 19 — Gestión de memoria por conteo de referencias
 * ================================================================ */

LatValor lat_valor_retener(LatValor v) {
    switch (v.tipo) {
        case LAT_CADENA:
            if (v.como.cadena)
                cadena_encabezado(v.como.cadena)->refs++;
            break;
        case LAT_LISTA:
            if (v.como.lista)
                v.como.lista->refs++;
            break;
        case LAT_DICCIONARIO:
            if (v.como.dic)
                v.como.dic->refs++;
            break;
        case LAT_OBJETO:
            if (v.como.objeto)
                v.como.objeto->refs++;
            break;
        case LAT_BYTES:
            if (v.como.bytes)
                v.como.bytes->refs++;
            break;
        case LAT_TENSOR:
            if (v.como.tensor)
                v.como.tensor->refs++;
            break;
        case LAT_FUNCION:
            break;
        default:
            break;
    }
    return v;
}

void lat_valor_liberar(LatValor v) {
    switch (v.tipo) {
        case LAT_CADENA: {
            if (!v.como.cadena) break;
            LatCadenaBloque* b = cadena_encabezado(v.como.cadena);
            if (b->refs > 0) b->refs--;
            if (b->refs == 0) {
                lat_registro_dar_de_baja(b);
                free(b);
            }
            break;
        }
        case LAT_LISTA: {
            LatLista* l = v.como.lista;
            if (!l) break;
            if (l->refs > 0) l->refs--;
            if (l->refs == 0) {
                for (size_t i = 0; i < l->longitud; i++)
                    lat_valor_liberar(l->datos[i]);
                lat_registro_dar_de_baja(l);
                free(l->datos);
                free(l);
            }
            break;
        }
        case LAT_DICCIONARIO: {
            LatDic* d = v.como.dic;
            if (!d) break;
            if (d->refs > 0) d->refs--;
            if (d->refs == 0) {
                for (size_t i = 0; i < d->longitud; i++) {
                    free(d->claves[i]);
                    lat_valor_liberar(d->valores[i]);
                }
                lat_registro_dar_de_baja(d);
                free(d->claves);
                free(d->valores);
                free(d);
            }
            break;
        }
        case LAT_OBJETO: {
            LatObjeto* o = v.como.objeto;
            if (!o) break;
            if (o->refs > 0) o->refs--;
            if (o->refs == 0) {
                for (size_t i = 0; i < o->n_ascendencia; i++)
                    free(o->ascendencia[i]);
                free(o->ascendencia);
                liberar_dic(o->campos);
                liberar_dic(o->metodos);
                lat_registro_dar_de_baja(o);
                free(o);
            }
            break;
        }
        case LAT_FUNCION:
            break;
        case LAT_BYTES: {
            LatBytes* b = v.como.bytes;
            if (!b) break;
            if (b->refs > 0) b->refs--;
            if (b->refs == 0) {
                bytes_liberar_buffer(b);
                lat_registro_dar_de_baja(b);
                free(b);
            }
            break;
        }
        case LAT_TENSOR: {
            LatTensor* t = v.como.tensor;
            if (!t) break;
            if (t->refs > 0) t->refs--;
            if (t->refs == 0) {
                free(t->forma);
                free(t->pasos);
                if (t->propietario) lat_memoria_alineada_liberar(t->propietario);
                lat_registro_dar_de_baja(t);
                free(t);
            }
            break;
        }
        case LAT_MODULO: {
            LatModulo* mod = v.como.modulo;
            if (!mod) break;
            lat_registro_dar_de_baja(mod);
            /* El handle dlopen/LoadLibrary no se cierra: descargar código que
             * todavía puede ejecutarse durante el atexit es inseguro. */
            free(mod);
            break;
        }
        default:
            break;
    }
}

/* --- Fase 26: argumentos de línea de comandos --- */
int   lat_argc = 0;
char **lat_argv = NULL;

void lat_set_args(int argc, char **argv) {
    lat_argc = argc;
    lat_argv = argv;
}

/* --- Tipado gradual: verificación de tipo --- */
static const char *_nombre_latipo(LatTipo t) {
    switch (t) {
        case LAT_NULO:        return "nulo";
        case LAT_LOGICO:      return "logico";
        case LAT_NUMERO:      return "numero";
        case LAT_CADENA:      return "cadena";
        case LAT_LISTA:       return "lista";
        case LAT_DICCIONARIO: return "dic";
        case LAT_OBJETO:      return "objeto";
        case LAT_MODULO:      return "modulo";
        case LAT_PUNTERO:     return "puntero";
        case LAT_RANGO:       return "rango";
        case LAT_ARREGLO:     return "arreglo";
        case LAT_BYTES:       return "bytes";
        case LAT_TENSOR:      return "tensor";
        default:              return "desconocido";
    }
}


/* --- Arreglos fijos tipados (estilo C#) --- */

static LatValor valor_defecto_arreglo(int tipo_elemento) {
    switch ((LatTipo)tipo_elemento) {
        case LAT_NUMERO: return lat_numero(0.0);
        case LAT_LOGICO: return lat_logico(0);
        case LAT_CADENA: return lat_cadena("");
        case LAT_LISTA:  return lat_lista_de(0);
        case LAT_DICCIONARIO: return lat_dic_de(0);
        default: return lat_nulo();
    }
}

static void verificar_elemento_arreglo(LatValor elem, int tipo_esperado,
                                       const char* clase_esperada, size_t indice) {
    if (elem.tipo != (LatTipo)tipo_esperado) {
        fprintf(stderr,
                "Error de tipo: el elemento %zu del arreglo se esperaba de tipo '%s' "
                "pero recibió '%s'\n",
                indice, _nombre_latipo((LatTipo)tipo_esperado), _nombre_latipo(elem.tipo));
        lat_repl_recuperar();
    }
    if (tipo_esperado == LAT_OBJETO && clase_esperada && clase_esperada[0]) {
        if (elem.tipo != LAT_OBJETO || !lat_obj_es_instancia(elem, clase_esperada)) {
            const char* got = (elem.tipo == LAT_OBJETO && elem.como.objeto && elem.como.objeto->clase)
                                  ? elem.como.objeto->clase
                                  : _nombre_latipo(elem.tipo);
            fprintf(stderr,
                    "Error de tipo: el elemento %zu del arreglo se esperaba de tipo '%s' "
                    "pero recibió '%s'\n",
                    indice, clase_esperada, got);
            lat_repl_recuperar();
        }
    }
}

LatValor lat_arreglo_nuevo(size_t longitud, int tipo_elemento, const char* clase_elemento) {
    LatArreglo* a = (LatArreglo*)malloc(sizeof(LatArreglo));
    if (!a) return lat_nulo();
    a->refs = 1;
    a->longitud = longitud;
    a->tipo_elemento = tipo_elemento;
    a->clase_elemento = dup_cadena(clase_elemento ? clase_elemento : "");
    a->datos = (LatValor*)malloc(sizeof(LatValor) * (longitud ? longitud : 1));
    for (size_t i = 0; i < longitud; i++) a->datos[i] = valor_defecto_arreglo(tipo_elemento);
    lat_registro_registrar(a, LAT_BLOQUE_ARREGLO);
    LatValor v;
    v.tipo = LAT_ARREGLO;
    v.como.arreglo = a;
    return v;
}

LatValor lat_arreglo_de_args(size_t n, int tipo_elemento, const char* clase_elemento,
                             const LatValor* args) {
    LatValor arr = lat_arreglo_nuevo(n, tipo_elemento, clase_elemento);
    if (arr.tipo != LAT_ARREGLO || !arr.como.arreglo) return arr;
    for (size_t i = 0; i < n; i++) {
        verificar_elemento_arreglo(args[i], tipo_elemento, clase_elemento, i);
        arr.como.arreglo->datos[i] = args[i];
    }
    return arr;
}

LatValor lat_arreglo_de(size_t n, int tipo_elemento, const char* clase_elemento, ...) {
    LatValor* args = (LatValor*)malloc(sizeof(LatValor) * (n ? n : 1));
    va_list ap;
    va_start(ap, clase_elemento);
    for (size_t i = 0; i < n; i++) args[i] = va_arg(ap, LatValor);
    va_end(ap);
    LatValor v = lat_arreglo_de_args(n, tipo_elemento, clase_elemento, args);
    free(args);
    return v;
}

LatValor lat_arreglo_nuevo_multi(size_t ndims, const size_t* dims, int tipo_elemento_hoja,
                                 const char* clase_elemento_hoja) {
    if (ndims == 0) return lat_nulo();
    if (ndims == 1)
        return lat_arreglo_nuevo(dims[0], tipo_elemento_hoja, clase_elemento_hoja);
    LatValor arr = lat_arreglo_nuevo(dims[0], LAT_ARREGLO, NULL);
    LatArreglo* a = arr.como.arreglo;
    for (size_t i = 0; i < dims[0]; i++) {
        LatValor sub = lat_arreglo_nuevo_multi(ndims - 1, dims + 1, tipo_elemento_hoja, clase_elemento_hoja);
        a->datos[i] = sub;
        lat_valor_retener(sub);
    }
    return arr;
}

LatValor lat_longitud(LatValor v) {
    if (v.tipo == LAT_LISTA) return lat_numero((double)v.como.lista->longitud);
    if (v.tipo == LAT_ARREGLO) return lat_numero((double)v.como.arreglo->longitud);
    if (v.tipo == LAT_DICCIONARIO) return lat_numero((double)v.como.dic->longitud);
    if (v.tipo == LAT_CADENA) return lat_numero((double)cadena_contar_caracteres(v.como.cadena));
    if (v.tipo == LAT_BYTES) return lat_numero((double)(v.como.bytes ? v.como.bytes->longitud : 0));
    if (v.tipo == LAT_TENSOR) {
        LatTensor* t = v.como.tensor;
        if (!t) return lat_numero(0);
        double total = 1;
        for (size_t i = 0; i < t->grado; i++) total *= (double)t->forma[i];
        return lat_numero(total);
    }
    return lat_numero(0);
}

LatValor lat_verificar_tipo(LatValor v, int tipo_esperado,
                             const char *nombre_var, int linea) {
    if (v.tipo != (LatTipo)tipo_esperado) {
        fprintf(stderr,
                "Error de tipo en línea %d: la variable '%s' se declaró como '%s' "
                "pero recibió un valor de tipo '%s'\n",
                linea, nombre_var,
                _nombre_latipo((LatTipo)tipo_esperado),
                _nombre_latipo(v.tipo));
        lat_repl_recuperar();
    }
    return v;
}

/* --- FFI con C (PLAN_FFI.md): verificación dinámica de marshalling --- */
LatValor lat_ffi_verificar_tipo(LatValor v, int tipo_esperado,
                                 const char *nombre_fn, int indice_arg) {
    if (v.tipo != (LatTipo)tipo_esperado) {
        fprintf(stderr,
                "ffi: se esperaba '%s' para el argumento %d de '%s', se "
                "recibió '%s'\n",
                _nombre_latipo((LatTipo)tipo_esperado), indice_arg, nombre_fn,
                _nombre_latipo(v.tipo));
        lat_repl_recuperar();
    }
    return v;
}

/* --- Backend LLVM: verificación de ABI (Fase L2 de input/PLAN_LLVM.md) --- */
void lat_abi_verificar(size_t tam_esperado, size_t alineacion_esperada,
                        size_t offset_tipo_esperado) {
    if (sizeof(LatValor) != tam_esperado ||
        _Alignof(LatValor) != alineacion_esperada ||
        offsetof(LatValor, tipo) != offset_tipo_esperado) {
        fprintf(stderr,
                "Error interno: el ABI de LatValor derivado por Clang "
                "(generated/runtime_abi.ll) no coincide con el que usó el "
                "compilador de C que construyó este runtime. Regenerar "
                "runtime_abi.ll y recompilar latino.\n"
                "  esperado (Clang): tam=%zu alineacion=%zu offset_tipo=%zu\n"
                "  real (este runtime): tam=%zu alineacion=%zu offset_tipo=%zu\n",
                tam_esperado, alineacion_esperada, offset_tipo_esperado,
                sizeof(LatValor), _Alignof(LatValor), offsetof(LatValor, tipo));
        lat_repl_recuperar();
    }
}
