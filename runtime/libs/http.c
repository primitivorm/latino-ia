/* http.c — implementación nativa HTTP/1.1 mínima (input/PLAN_IA.md, IA11).
 *
 * Soporta sockets TCP en Windows (Winsock2) y Unix (POSIX), con una tabla
 * interna de identificadores enteros para no truncar handles de 64 bits ni
 * permitir cierres dobles.
 */

#define _CRT_SECURE_NO_WARNINGS
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "http.h"

#include <ctype.h>
#include <errno.h>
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
#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
typedef SOCKET lat_socket_t;
#define LAT_SOCKET_INVALIDO INVALID_SOCKET
#define lat_cerrar_socket(s) closesocket(s)
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
typedef int lat_socket_t;
#define LAT_SOCKET_INVALIDO (-1)
#define lat_cerrar_socket(s) close(s)
#endif

#define HTTP_MAX_CABECERA (64u * 1024u)
#define HTTP_MAX_CUERPO (16u * 1024u * 1024u)
#define HTTP_MAX_SOCKETS 256
#define HTTP_TAM_LECTURA 4096

typedef struct {
    int usado;
    int es_servidor;
    lat_socket_t sock;
} EntradaSocket;

static EntradaSocket g_sockets[HTTP_MAX_SOCKETS];
#ifdef _WIN32
static int g_wsa_iniciado = 0;
#endif

static void http_init_red(void) {
#ifdef _WIN32
    if (!g_wsa_iniciado) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            lat_lanzar_error("http: no se pudo inicializar Winsock");
        }
        g_wsa_iniciado = 1;
    }
#endif
}

static int socket_registrar(lat_socket_t s, int es_servidor) {
    for (int i = 0; i < HTTP_MAX_SOCKETS; i++) {
        if (!g_sockets[i].usado) {
            g_sockets[i].usado = 1;
            g_sockets[i].es_servidor = es_servidor;
            g_sockets[i].sock = s;
            return i + 1; /* IDs 1-based */
        }
    }
    return -1;
}

static EntradaSocket* socket_buscar(LatValor id_v, int exigir_servidor,
                                    const char* ctx) {
    size_t id = lat_numero_a_tamanio(id_v, ctx);
    if (id == 0 || id > HTTP_MAX_SOCKETS) {
        lat_lanzar_error("%s: identificador de socket invalido (%zu)", ctx, id);
        return NULL;
    }
    EntradaSocket* e = &g_sockets[id - 1];
    if (!e->usado) {
        lat_lanzar_error("%s: el socket %zu ya esta cerrado", ctx, id);
        return NULL;
    }
    if (exigir_servidor >= 0 && e->es_servidor != exigir_servidor) {
        lat_lanzar_error("%s: tipo de socket incompatible (%s esperado)",
                         ctx, exigir_servidor ? "servidor" : "cliente");
        return NULL;
    }
    return e;
}

static void socket_liberar_id(LatValor id_v, int exigir_servidor) {
    if (id_v.tipo != LAT_NUMERO || !isfinite(id_v.como.numero)) return;
    double d = id_v.como.numero;
    if (d < 1.0 || d > (double)HTTP_MAX_SOCKETS || floor(d) != d) return;
    size_t id = (size_t)d;
    EntradaSocket* e = &g_sockets[id - 1];
    if (!e->usado) return;
    if (exigir_servidor >= 0 && e->es_servidor != exigir_servidor) return;
    lat_cerrar_socket(e->sock);
    e->sock = LAT_SOCKET_INVALIDO;
    e->usado = 0;
    e->es_servidor = 0;
}

/* -------------------------------------------------------------------------
 * Helpers de buffer y cadenas
 * ---------------------------------------------------------------------- */

typedef struct {
    char* datos;
    size_t len;
    size_t cap;
} Buf;

static void buf_liberar(Buf* b) {
    free(b->datos);
    b->datos = NULL;
    b->len = 0;
    b->cap = 0;
}

static int buf_reservar(Buf* b, size_t extra) {
    size_t nec = b->len + extra + 1;
    if (nec <= b->cap) return 1;
    size_t nueva = b->cap ? b->cap * 2 : 256;
    while (nueva < nec) {
        if (nueva > (size_t)-1 / 2) {
            nueva = nec;
            break;
        }
        nueva *= 2;
    }
    char* p = (char*)realloc(b->datos, nueva);
    if (!p) return 0;
    b->datos = p;
    b->cap = nueva;
    return 1;
}

static int buf_agregar(Buf* b, const char* s, size_t n) {
    if (!buf_reservar(b, n)) return 0;
    if (n > 0) memcpy(b->datos + b->len, s, n);
    b->len += n;
    b->datos[b->len] = '\0';
    return 1;
}

static int buf_agregar_cstr(Buf* b, const char* s) {
    return buf_agregar(b, s, strlen(s));
}

static const char* texto_valor(LatValor v, const char* ctx) {
    if (v.tipo != LAT_CADENA || !v.como.cadena) {
        lat_lanzar_error("%s: se esperaba una cadena", ctx);
        return "";
    }
    return v.como.cadena;
}

static int enviar_todo(lat_socket_t s, const char* datos, size_t len) {
    size_t enviado = 0;
    while (enviado < len) {
        size_t chunk = len - enviado;
#ifdef _WIN32
        if (chunk > (size_t)INT_MAX) chunk = (size_t)INT_MAX;
        int n = send(s, datos + enviado, (int)chunk, 0);
#else
        ssize_t n = send(s, datos + enviado, chunk, 0);
#endif
        if (n <= 0) return 0;
        enviado += (size_t)n;
    }
    return 1;
}

static const char* buscar_fin_cabeceras(const char* datos, size_t len,
                                        size_t* pos_cuerpo) {
    for (size_t i = 0; i + 3 < len; i++) {
        if (datos[i] == '\r' && datos[i + 1] == '\n' &&
            datos[i + 2] == '\r' && datos[i + 3] == '\n') {
            *pos_cuerpo = i + 4;
            return datos + i;
        }
    }
    for (size_t i = 0; i + 1 < len; i++) {
        if (datos[i] == '\n' && datos[i + 1] == '\n') {
            *pos_cuerpo = i + 2;
            return datos + i;
        }
    }
    return NULL;
}

static char* duplicar_minusculas_trim(const char* s, size_t n) {
    size_t i = 0, j = n;
    while (i < j && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) i++;
    while (j > i && (s[j - 1] == ' ' || s[j - 1] == '\t' || s[j - 1] == '\r')) j--;
    size_t m = j - i;
    char* r = (char*)malloc(m + 1);
    if (!r) return NULL;
    for (size_t k = 0; k < m; k++)
        r[k] = (char)tolower((unsigned char)s[i + k]);
    r[m] = '\0';
    return r;
}

static char* duplicar_trim(const char* s, size_t n) {
    size_t i = 0, j = n;
    while (i < j && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) i++;
    while (j > i && (s[j - 1] == ' ' || s[j - 1] == '\t' || s[j - 1] == '\r')) j--;
    size_t m = j - i;
    char* r = (char*)malloc(m + 1);
    if (!r) return NULL;
    if (m > 0) memcpy(r, s + i, m);
    r[m] = '\0';
    return r;
}

static int parsear_content_length(const char* cab, size_t len, size_t* salida,
                                  int* encontrado) {
    *salida = 0;
    *encontrado = 0;
    size_t pos = 0;
    while (pos < len) {
        size_t fin = pos;
        while (fin < len && cab[fin] != '\n') fin++;
        size_t linea_len = fin - pos;
        if (linea_len > 0 && cab[pos + linea_len - 1] == '\r') linea_len--;
        const char* linea = cab + pos;
        const char* dos_puntos = (const char*)memchr(linea, ':', linea_len);
        if (dos_puntos) {
            size_t kn = (size_t)(dos_puntos - linea);
            char* k = duplicar_minusculas_trim(linea, kn);
            if (!k) return 0;
            if (strcmp(k, "content-length") == 0) {
                free(k);
                char* v = duplicar_trim(dos_puntos + 1, linea_len - kn - 1);
                if (!v) return 0;
                char* fin_num = NULL;
                errno = 0;
                unsigned long long cl = strtoull(v, &fin_num, 10);
                int ok = (errno == 0 && v[0] != '\0' && fin_num && *fin_num == '\0');
                free(v);
                if (!ok) return -1;
                *salida = (size_t)cl;
                *encontrado = 1;
                return 1;
            }
            free(k);
        }
        pos = (fin < len) ? fin + 1 : len;
    }
    return 1;
}

static const char* razon_estado(int estado) {
    switch (estado) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        default: return "OK";
    }
}

static int dic_tiene_clave_ci(LatValor dic_v, const char* clave_min) {
    if (dic_v.tipo != LAT_DICCIONARIO || !dic_v.como.dic) return 0;
    LatDic* d = dic_v.como.dic;
    for (size_t i = 0; i < d->longitud; i++) {
        const char* k = d->claves[i];
        if (!k) continue;
        char* km = duplicar_minusculas_trim(k, strlen(k));
        if (!km) continue;
        int igual = strcmp(km, clave_min) == 0;
        free(km);
        if (igual) return 1;
    }
    return 0;
}

static LatValor parsear_cabeceras_a_dic(const char* inicio, const char* fin) {
    size_t cap = 8, n = 0;
    LatValor* args = (LatValor*)malloc(cap * 2 * sizeof(LatValor));
    if (!args) {
        lat_lanzar_error("http: memoria insuficiente para cabeceras");
        return lat_nulo();
    }
    const char* p = inicio;
    while (p < fin) {
        const char* nl = (const char*)memchr(p, '\n', (size_t)(fin - p));
        size_t len = nl ? (size_t)(nl - p) : (size_t)(fin - p);
        size_t l = len;
        if (l > 0 && p[l - 1] == '\r') l--;
        if (l > 0) {
            const char* dp = (const char*)memchr(p, ':', l);
            if (dp) {
                char* k = duplicar_minusculas_trim(p, (size_t)(dp - p));
                char* v = duplicar_trim(dp + 1, l - (size_t)(dp - p) - 1);
                if (k && v) {
                    if (n == cap) {
                        size_t ncap = cap * 2;
                        LatValor* na = (LatValor*)realloc(args, ncap * 2 * sizeof(LatValor));
                        if (!na) {
                            free(k);
                            free(v);
                            free(args);
                            lat_lanzar_error("http: memoria insuficiente para cabeceras");
                            return lat_nulo();
                        }
                        args = na;
                        cap = ncap;
                    }
                    args[n * 2] = lat_cadena(k);
                    args[n * 2 + 1] = lat_cadena(v);
                    n++;
                }
                free(k);
                free(v);
            }
        }
        p = nl ? nl + 1 : fin;
    }
    LatValor cab = lat_dic_de_args(n, args);
    free(args);
    return cab;
}

static int parsear_peticion_impl(const char* datos, size_t len,
                                 const char* ctx, LatValor* out,
                                 char* err, size_t err_cap) {
    size_t pos_cuerpo = 0;
    const char* fin_cab = buscar_fin_cabeceras(datos, len, &pos_cuerpo);
    if (!fin_cab) {
        snprintf(err, err_cap,
                 "%s: peticion HTTP incompleta (sin separador de cabeceras)",
                 ctx);
        return 0;
    }
    const char* nl = (const char*)memchr(datos, '\n', (size_t)(fin_cab - datos));
    size_t primera_len = nl ? (size_t)(nl - datos) : (size_t)(fin_cab - datos);
    if (primera_len > 0 && datos[primera_len - 1] == '\r') primera_len--;

    const char* sp1 = (const char*)memchr(datos, ' ', primera_len);
    if (!sp1) {
        snprintf(err, err_cap, "%s: linea de peticion HTTP invalida", ctx);
        return 0;
    }
    size_t metodo_len = (size_t)(sp1 - datos);
    const char* resto = sp1 + 1;
    size_t resto_len = primera_len - metodo_len - 1;
    const char* sp2 = (const char*)memchr(resto, ' ', resto_len);
    if (!sp2) {
        snprintf(err, err_cap, "%s: linea de peticion HTTP invalida", ctx);
        return 0;
    }
    size_t target_len = (size_t)(sp2 - resto);
    const char* version_ptr = sp2 + 1;
    size_t version_len = resto_len - target_len - 1;

    const char* qm = (const char*)memchr(resto, '?', target_len);
    size_t ruta_len = qm ? (size_t)(qm - resto) : target_len;
    const char* consulta_ptr = qm ? qm + 1 : "";
    size_t consulta_len = qm ? (target_len - ruta_len - 1) : 0;

    LatValor metodo = lat_cadena_desde_bytes(datos, metodo_len);
    LatValor ruta = lat_cadena_desde_bytes(resto, ruta_len);
    LatValor consulta = lat_cadena_desde_bytes(consulta_ptr, consulta_len);
    LatValor version = lat_cadena_desde_bytes(version_ptr, version_len);
    LatValor cab = nl ? parsear_cabeceras_a_dic(nl + 1, fin_cab) : lat_dic_de_args(0, NULL);
    LatValor cuerpo = lat_cadena_desde_bytes(datos + pos_cuerpo, len - pos_cuerpo);

    LatValor pares[12];
    pares[0] = lat_cadena("metodo");    pares[1] = metodo;
    pares[2] = lat_cadena("ruta");      pares[3] = ruta;
    pares[4] = lat_cadena("consulta");  pares[5] = consulta;
    pares[6] = lat_cadena("version");   pares[7] = version;
    pares[8] = lat_cadena("cabeceras"); pares[9] = cab;
    pares[10] = lat_cadena("cuerpo");   pares[11] = cuerpo;
    *out = lat_dic_de_args(6, pares);
    return 1;
}

static int parsear_respuesta_impl(const char* datos, size_t len,
                                  const char* ctx, LatValor* out,
                                  char* err, size_t err_cap) {
    size_t pos_cuerpo = 0;
    const char* fin_cab = buscar_fin_cabeceras(datos, len, &pos_cuerpo);
    if (!fin_cab) {
        snprintf(err, err_cap,
                 "%s: respuesta HTTP incompleta (sin separador de cabeceras)",
                 ctx);
        return 0;
    }
    const char* nl = (const char*)memchr(datos, '\n', (size_t)(fin_cab - datos));
    size_t primera_len = nl ? (size_t)(nl - datos) : (size_t)(fin_cab - datos);
    if (primera_len > 0 && datos[primera_len - 1] == '\r') primera_len--;

    const char* sp1 = (const char*)memchr(datos, ' ', primera_len);
    if (!sp1) {
        snprintf(err, err_cap, "%s: linea de estado HTTP invalida", ctx);
        return 0;
    }
    size_t ver_len = (size_t)(sp1 - datos);
    const char* resto = sp1 + 1;
    size_t resto_len = primera_len - ver_len - 1;
    const char* sp2 = (const char*)memchr(resto, ' ', resto_len);
    size_t cod_len = sp2 ? (size_t)(sp2 - resto) : resto_len;
    const char* razon_ptr = sp2 ? sp2 + 1 : "";
    size_t razon_len = sp2 ? (resto_len - cod_len - 1) : 0;

    char cod_buf[32];
    if (cod_len == 0 || cod_len >= sizeof(cod_buf)) {
        snprintf(err, err_cap, "%s: codigo de estado HTTP invalido", ctx);
        return 0;
    }
    memcpy(cod_buf, resto, cod_len);
    cod_buf[cod_len] = '\0';
    char* fin_num = NULL;
    long estado = strtol(cod_buf, &fin_num, 10);
    if (!fin_num || *fin_num != '\0' || estado < 100 || estado > 999) {
        snprintf(err, err_cap, "%s: codigo de estado HTTP invalido: %s",
                 ctx, cod_buf);
        return 0;
    }

    LatValor version = lat_cadena_desde_bytes(datos, ver_len);
    LatValor razon = lat_cadena_desde_bytes(razon_ptr, razon_len);
    LatValor cab = nl ? parsear_cabeceras_a_dic(nl + 1, fin_cab) : lat_dic_de_args(0, NULL);
    LatValor cuerpo = lat_cadena_desde_bytes(datos + pos_cuerpo, len - pos_cuerpo);

    LatValor pares[10];
    pares[0] = lat_cadena("version");   pares[1] = version;
    pares[2] = lat_cadena("estado");    pares[3] = lat_numero((double)estado);
    pares[4] = lat_cadena("razon");     pares[5] = razon;
    pares[6] = lat_cadena("cabeceras"); pares[7] = cab;
    pares[8] = lat_cadena("cuerpo");    pares[9] = cuerpo;
    *out = lat_dic_de_args(5, pares);
    return 1;
}

static int formatear_respuesta_buf(Buf* out, int estado, const char* cuerpo,
                                   size_t cuerpo_len, LatValor cabeceras,
                                   const char* tipo_defecto,
                                   const char* ctx) {
    char linea[256];
    int n = snprintf(linea, sizeof(linea), "HTTP/1.1 %d %s\r\n",
                     estado, razon_estado(estado));
    if (n <= 0 || !buf_agregar(out, linea, (size_t)n)) return 0;

    int tiene_ct = 0;
    int tiene_cl = 0;
    int tiene_conn = 0;
    if (cabeceras.tipo == LAT_DICCIONARIO && cabeceras.como.dic) {
        LatDic* d = cabeceras.como.dic;
        for (size_t i = 0; i < d->longitud; i++) {
            const char* k = d->claves[i];
            LatValor v = d->valores[i];
            if (!k || v.tipo != LAT_CADENA || !v.como.cadena) {
                buf_liberar(out);
                lat_lanzar_error("%s: las cabeceras deben mapear cadena a cadena",
                                 ctx);
                return 0;
            }
            char* km = duplicar_minusculas_trim(k, strlen(k));
            if (km) {
                if (strcmp(km, "content-type") == 0) tiene_ct = 1;
                if (strcmp(km, "content-length") == 0) tiene_cl = 1;
                if (strcmp(km, "connection") == 0) tiene_conn = 1;
                free(km);
            }
            if (!buf_agregar_cstr(out, k) || !buf_agregar_cstr(out, ": ") ||
                !buf_agregar_cstr(out, v.como.cadena) ||
                !buf_agregar_cstr(out, "\r\n")) {
                return 0;
            }
        }
    } else if (cabeceras.tipo != LAT_NULO) {
        buf_liberar(out);
        lat_lanzar_error("%s: cabeceras debe ser diccionario o nulo", ctx);
        return 0;
    }

    if (!tiene_ct && tipo_defecto) {
        if (!buf_agregar_cstr(out, "Content-Type: ") ||
            !buf_agregar_cstr(out, tipo_defecto) ||
            !buf_agregar_cstr(out, "\r\n"))
            return 0;
    }
    if (!tiene_cl) {
        n = snprintf(linea, sizeof(linea), "Content-Length: %zu\r\n", cuerpo_len);
        if (n <= 0 || !buf_agregar(out, linea, (size_t)n)) return 0;
    }
    if (!tiene_conn) {
        if (!buf_agregar_cstr(out, "Connection: close\r\n")) return 0;
    }
    if (!buf_agregar_cstr(out, "\r\n")) return 0;
    if (cuerpo_len > 0 && !buf_agregar(out, cuerpo, cuerpo_len)) return 0;
    return 1;
}

static int leer_mensaje_http(lat_socket_t s, Buf* out, int hasta_eof,
                             const char* ctx) {
    char tmp[HTTP_TAM_LECTURA];
    size_t pos_cuerpo = 0;
    int cabeceras_listas = 0;
    size_t content_length = 0;
    int tiene_cl = 0;

    for (;;) {
        if (cabeceras_listas && !hasta_eof) {
            size_t cuerpo_actual = out->len - pos_cuerpo;
            if (cuerpo_actual >= content_length) break;
        } else if (cabeceras_listas && hasta_eof && tiene_cl) {
            size_t cuerpo_actual = out->len - pos_cuerpo;
            if (cuerpo_actual >= content_length) break;
        }

        int n = recv(s, tmp, HTTP_TAM_LECTURA, 0);
        if (n < 0) {
            return -1;
        }
        if (n == 0) {
            break;
        }
        if (!buf_agregar(out, tmp, (size_t)n)) {
            buf_liberar(out);
            lat_lanzar_error("%s: memoria insuficiente al leer HTTP", ctx);
            return -1;
        }
        if (!cabeceras_listas) {
            if (buscar_fin_cabeceras(out->datos, out->len, &pos_cuerpo)) {
                cabeceras_listas = 1;
                int pr = parsear_content_length(out->datos, pos_cuerpo,
                                                &content_length, &tiene_cl);
                if (pr < 0) {
                    buf_liberar(out);
                    lat_lanzar_error("%s: Content-Length invalido", ctx);
                    return -1;
                }
                if (pr == 0) {
                    buf_liberar(out);
                    lat_lanzar_error("%s: memoria insuficiente al analizar cabeceras",
                                     ctx);
                    return -1;
                }
                if (content_length > HTTP_MAX_CUERPO) {
                    buf_liberar(out);
                    lat_lanzar_error("%s: cuerpo HTTP excede el limite (%u bytes)",
                                     ctx, (unsigned)HTTP_MAX_CUERPO);
                    return -1;
                }
            } else if (out->len > HTTP_MAX_CABECERA) {
                buf_liberar(out);
                lat_lanzar_error("%s: cabeceras HTTP exceden el limite (%u bytes)",
                                 ctx, (unsigned)HTTP_MAX_CABECERA);
                return -1;
            }
        } else if (out->len - pos_cuerpo > HTTP_MAX_CUERPO) {
            buf_liberar(out);
            lat_lanzar_error("%s: cuerpo HTTP excede el limite (%u bytes)",
                             ctx, (unsigned)HTTP_MAX_CUERPO);
            return -1;
        }
    }
    return cabeceras_listas ? 1 : 0;
}

/* -------------------------------------------------------------------------
 * API pública
 * ---------------------------------------------------------------------- */

LatValor lat_http_parsear_peticion(LatValor texto_v) {
    const char* ctx = "http.parsear_peticion";
    const char* texto = texto_valor(texto_v, ctx);
    LatValor r = lat_nulo();
    char err[256];
    if (!parsear_peticion_impl(texto, strlen(texto), ctx, &r, err, sizeof(err))) {
        lat_lanzar_error("%s", err);
        return lat_nulo();
    }
    return r;
}

LatValor lat_http_parsear_respuesta(LatValor texto_v) {
    const char* ctx = "http.parsear_respuesta";
    const char* texto = texto_valor(texto_v, ctx);
    LatValor r = lat_nulo();
    char err[256];
    if (!parsear_respuesta_impl(texto, strlen(texto), ctx, &r, err, sizeof(err))) {
        lat_lanzar_error("%s", err);
        return lat_nulo();
    }
    return r;
}

LatValor lat_http_formatear_respuesta(LatValor estado_v, LatValor cuerpo_v,
                                      LatValor cabeceras_v) {
    const char* ctx = "http.formatear_respuesta";
    size_t estado = lat_numero_a_tamanio(estado_v, ctx);
    if (estado < 100 || estado > 999) {
        lat_lanzar_error("%s: codigo de estado fuera de rango (100..999): %zu",
                         ctx, estado);
        return lat_nulo();
    }
    const char* cuerpo = texto_valor(cuerpo_v, ctx);
    Buf out = {0};
    if (!formatear_respuesta_buf(&out, (int)estado, cuerpo, strlen(cuerpo),
                                 cabeceras_v, "text/plain; charset=utf-8", ctx)) {
        buf_liberar(&out);
        lat_lanzar_error("%s: memoria insuficiente al formatear respuesta", ctx);
        return lat_nulo();
    }
    LatValor r = lat_cadena_desde_bytes(out.datos, out.len);
    buf_liberar(&out);
    return r;
}

LatValor lat_http_escuchar(LatValor host_v, LatValor puerto_v) {
    const char* ctx = "http.escuchar";
    const char* host = texto_valor(host_v, ctx);
    size_t puerto = lat_numero_a_tamanio(puerto_v, ctx);
    if (puerto > 65535) {
        lat_lanzar_error("%s: puerto fuera de rango (0..65535): %zu", ctx, puerto);
        return lat_nulo();
    }
    http_init_red();

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    char puerto_str[16];
    snprintf(puerto_str, sizeof(puerto_str), "%zu", puerto);

    struct addrinfo* res = NULL;
    const char* host_arg = (host[0] == '\0') ? NULL : host;
    if (getaddrinfo(host_arg, puerto_str, &hints, &res) != 0 || !res) {
        lat_lanzar_error("%s: no se pudo resolver la direccion '%s:%s'",
                         ctx, host, puerto_str);
        return lat_nulo();
    }

    lat_socket_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == LAT_SOCKET_INVALIDO) {
        freeaddrinfo(res);
        lat_lanzar_error("%s: no se pudo crear el socket", ctx);
        return lat_nulo();
    }

    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));

    if (bind(s, res->ai_addr, (int)res->ai_addrlen) != 0) {
        freeaddrinfo(res);
        lat_cerrar_socket(s);
        lat_lanzar_error("%s: no se pudo vincular a '%s:%s'",
                         ctx, host, puerto_str);
        return lat_nulo();
    }
    freeaddrinfo(res);

    if (listen(s, 16) != 0) {
        lat_cerrar_socket(s);
        lat_lanzar_error("%s: no se pudo escuchar en '%s:%s'",
                         ctx, host, puerto_str);
        return lat_nulo();
    }

    int id = socket_registrar(s, 1);
    if (id < 0) {
        lat_cerrar_socket(s);
        lat_lanzar_error("http: limite de sockets abiertos alcanzado (%d)",
                         HTTP_MAX_SOCKETS);
        return lat_nulo();
    }
    return lat_numero((double)id);
}

LatValor lat_http_puerto(LatValor servidor_v) {
    const char* ctx = "http.puerto";
    EntradaSocket* e = socket_buscar(servidor_v, 1, ctx);
    if (!e) return lat_nulo();

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
#ifdef _WIN32
    int len = (int)sizeof(addr);
#else
    socklen_t len = (socklen_t)sizeof(addr);
#endif
    if (getsockname(e->sock, (struct sockaddr*)&addr, &len) != 0) {
        lat_lanzar_error("%s: no se pudo obtener el puerto del socket", ctx);
        return lat_nulo();
    }
    return lat_numero((double)ntohs(addr.sin_port));
}

LatValor lat_http_aceptar(LatValor servidor_v) {
    const char* ctx = "http.aceptar";
    EntradaSocket* e = socket_buscar(servidor_v, 1, ctx);
    if (!e) return lat_nulo();

    struct sockaddr_storage cli_addr;
#ifdef _WIN32
    int cli_len = (int)sizeof(cli_addr);
#else
    socklen_t cli_len = (socklen_t)sizeof(cli_addr);
#endif
    lat_socket_t cli = accept(e->sock, (struct sockaddr*)&cli_addr, &cli_len);
    if (cli == LAT_SOCKET_INVALIDO) {
        lat_lanzar_error("%s: fallo al aceptar conexion entrante", ctx);
        return lat_nulo();
    }

    Buf buf = {0};
    int lr = leer_mensaje_http(cli, &buf, 0, ctx);
    if (lr <= 0) {
        buf_liberar(&buf);
        lat_cerrar_socket(cli);
        lat_lanzar_error("%s: no se pudo leer una peticion HTTP valida", ctx);
        return lat_nulo();
    }

    /* Si parsear_peticion_impl falla, debemos cerrar `cli` antes de lanzar. */
    size_t pos_cuerpo = 0;
    if (!buscar_fin_cabeceras(buf.datos, buf.len, &pos_cuerpo)) {
        buf_liberar(&buf);
        lat_cerrar_socket(cli);
        lat_lanzar_error("%s: peticion HTTP sin fin de cabeceras", ctx);
        return lat_nulo();
    }

    /* Liberar `buf` antes de cualquier `longjmp` y registrar `cli` solo si el
     * parseo y la preparación de la respuesta tienen éxito. */
    LatValor req = lat_nulo();
    char err[256];
    int parse_ok = parsear_peticion_impl(buf.datos, buf.len, ctx, &req,
                                         err, sizeof(err));
    buf_liberar(&buf);
    if (!parse_ok) {
        lat_cerrar_socket(cli);
        lat_lanzar_error("%s", err);
        return lat_nulo();
    }

    int cli_id = socket_registrar(cli, 0);
    if (cli_id < 0) {
        lat_cerrar_socket(cli);
        lat_lanzar_error("http: limite de sockets abiertos alcanzado (%d)",
                         HTTP_MAX_SOCKETS);
        return lat_nulo();
    }
    if (req.tipo == LAT_DICCIONARIO && req.como.dic) {
        LatDic* d = req.como.dic;
        size_t n = d->longitud;
        LatValor* pares = (LatValor*)malloc((n + 1) * 2 * sizeof(LatValor));
        if (!pares) {
            socket_liberar_id(lat_numero((double)cli_id), 0);
            lat_lanzar_error("%s: memoria insuficiente", ctx);
            return lat_nulo();
        }
        for (size_t i = 0; i < n; i++) {
            pares[i * 2] = lat_cadena(d->claves[i]);
            pares[i * 2 + 1] = d->valores[i];
        }
        pares[n * 2] = lat_cadena("cliente");
        pares[n * 2 + 1] = lat_numero((double)cli_id);
        req = lat_dic_de_args(n + 1, pares);
        free(pares);
    }
    return req;
}

LatValor lat_http_responder(LatValor cliente_v, LatValor estado_v,
                            LatValor cuerpo_v, LatValor cabeceras_v) {
    const char* ctx = "http.responder";
    EntradaSocket* e = socket_buscar(cliente_v, 0, ctx);
    if (!e) return lat_nulo();
    size_t estado = lat_numero_a_tamanio(estado_v, ctx);
    if (estado < 100 || estado > 999) {
        lat_lanzar_error("%s: codigo de estado fuera de rango (100..999): %zu",
                         ctx, estado);
        return lat_nulo();
    }
    const char* cuerpo = texto_valor(cuerpo_v, ctx);

    Buf out = {0};
    if (!formatear_respuesta_buf(&out, (int)estado, cuerpo, strlen(cuerpo),
                                 cabeceras_v, "text/plain; charset=utf-8", ctx)) {
        buf_liberar(&out);
        lat_lanzar_error("%s: memoria insuficiente al preparar respuesta", ctx);
        return lat_nulo();
    }

    int ok = enviar_todo(e->sock, out.datos, out.len);
    buf_liberar(&out);
    socket_liberar_id(cliente_v, 0);
    if (!ok) {
        lat_lanzar_error("%s: fallo al enviar respuesta HTTP", ctx);
        return lat_nulo();
    }
    return lat_nulo();
}

LatValor lat_http_responder_json(LatValor cliente_v, LatValor estado_v,
                                 LatValor cuerpo_json_v) {
    LatValor pares[2];
    pares[0] = lat_cadena("Content-Type");
    pares[1] = lat_cadena("application/json; charset=utf-8");
    LatValor cab = lat_dic_de_args(1, pares);
    return lat_http_responder(cliente_v, estado_v, cuerpo_json_v, cab);
}

LatValor lat_http_cerrar(LatValor servidor_v) {
    socket_liberar_id(servidor_v, 1);
    return lat_nulo();
}

LatValor lat_http_cerrar_cliente(LatValor cliente_v) {
    socket_liberar_id(cliente_v, 0);
    return lat_nulo();
}

static int parsear_url_http(const char* url, char** host_out,
                            char** puerto_out, char** ruta_out) {
    const char* prefijo = "http://";
    size_t plen = strlen(prefijo);
    if (strncmp(url, prefijo, plen) != 0) return 0;
    const char* inicio = url + plen;
    const char* barra = strchr(inicio, '/');
    const char* host_fin = barra ? barra : (url + strlen(url));
    if (host_fin <= inicio) return 0;

    const char* dos_puntos = (const char*)memchr(inicio, ':', (size_t)(host_fin - inicio));
    size_t hlen = dos_puntos ? (size_t)(dos_puntos - inicio) : (size_t)(host_fin - inicio);
    if (hlen == 0) return 0;

    *host_out = (char*)malloc(hlen + 1);
    if (!*host_out) return 0;
    memcpy(*host_out, inicio, hlen);
    (*host_out)[hlen] = '\0';

    if (dos_puntos) {
        size_t portlen = (size_t)(host_fin - (dos_puntos + 1));
        if (portlen == 0) {
            free(*host_out);
            *host_out = NULL;
            return 0;
        }
        *puerto_out = (char*)malloc(portlen + 1);
        if (!*puerto_out) {
            free(*host_out);
            *host_out = NULL;
            return 0;
        }
        memcpy(*puerto_out, dos_puntos + 1, portlen);
        (*puerto_out)[portlen] = '\0';
    } else {
        *puerto_out = (char*)malloc(3);
        if (!*puerto_out) {
            free(*host_out);
            *host_out = NULL;
            return 0;
        }
        strcpy(*puerto_out, "80");
    }

    const char* ruta = barra ? barra : "/";
    size_t rlen = strlen(ruta);
    *ruta_out = (char*)malloc(rlen + 1);
    if (!*ruta_out) {
        free(*host_out);
        free(*puerto_out);
        *host_out = NULL;
        *puerto_out = NULL;
        return 0;
    }
    memcpy(*ruta_out, ruta, rlen + 1);
    return 1;
}

LatValor lat_http_peticion(LatValor metodo_v, LatValor url_v,
                           LatValor cuerpo_v, LatValor cabeceras_v) {
    const char* ctx = "http.peticion";
    const char* metodo = texto_valor(metodo_v, ctx);
    const char* url = texto_valor(url_v, ctx);
    const char* cuerpo = "";
    if (cuerpo_v.tipo == LAT_CADENA && cuerpo_v.como.cadena) {
        cuerpo = cuerpo_v.como.cadena;
    } else if (cuerpo_v.tipo != LAT_NULO) {
        lat_lanzar_error("%s: cuerpo debe ser cadena o nulo", ctx);
        return lat_nulo();
    }
    size_t cuerpo_len = strlen(cuerpo);

    char* host = NULL;
    char* puerto = NULL;
    char* ruta = NULL;
    if (!parsear_url_http(url, &host, &puerto, &ruta)) {
        lat_lanzar_error("%s: URL HTTP invalida (se esperaba http://host[:puerto]/ruta)",
                         ctx);
        return lat_nulo();
    }

    http_init_red();

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* res = NULL;
    if (getaddrinfo(host, puerto, &hints, &res) != 0 || !res) {
        free(host);
        free(puerto);
        free(ruta);
        lat_lanzar_error("%s: no se pudo resolver el host", ctx);
        return lat_nulo();
    }

    lat_socket_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == LAT_SOCKET_INVALIDO) {
        freeaddrinfo(res);
        free(host);
        free(puerto);
        free(ruta);
        lat_lanzar_error("%s: no se pudo crear el socket cliente", ctx);
        return lat_nulo();
    }

    if (connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) {
        lat_cerrar_socket(s);
        freeaddrinfo(res);
        free(host);
        free(puerto);
        free(ruta);
        lat_lanzar_error("%s: no se pudo conectar al servidor HTTP", ctx);
        return lat_nulo();
    }
    freeaddrinfo(res);

    Buf req = {0};
    int ok = buf_agregar_cstr(&req, metodo) && buf_agregar_cstr(&req, " ") &&
             buf_agregar_cstr(&req, ruta) &&
             buf_agregar_cstr(&req, " HTTP/1.1\r\nHost: ") &&
             buf_agregar_cstr(&req, host) && buf_agregar_cstr(&req, ":") &&
             buf_agregar_cstr(&req, puerto) && buf_agregar_cstr(&req, "\r\n");

    free(host);
    free(puerto);
    free(ruta);

    int tiene_cl = dic_tiene_clave_ci(cabeceras_v, "content-length");
    int tiene_conn = dic_tiene_clave_ci(cabeceras_v, "connection");
    if (ok && cabeceras_v.tipo == LAT_DICCIONARIO && cabeceras_v.como.dic) {
        LatDic* d = cabeceras_v.como.dic;
        for (size_t i = 0; ok && i < d->longitud; i++) {
            const char* k = d->claves[i];
            LatValor v = d->valores[i];
            if (!k || v.tipo != LAT_CADENA || !v.como.cadena) {
                buf_liberar(&req);
                lat_cerrar_socket(s);
                lat_lanzar_error("%s: cabeceras debe mapear cadena a cadena", ctx);
                return lat_nulo();
            }
            ok = buf_agregar_cstr(&req, k) && buf_agregar_cstr(&req, ": ") &&
                 buf_agregar_cstr(&req, v.como.cadena) &&
                 buf_agregar_cstr(&req, "\r\n");
        }
    } else if (ok && cabeceras_v.tipo != LAT_NULO) {
        buf_liberar(&req);
        lat_cerrar_socket(s);
        lat_lanzar_error("%s: cabeceras debe ser diccionario o nulo", ctx);
        return lat_nulo();
    }

    if (ok && !tiene_cl && cuerpo_len > 0) {
        char cl_buf[64];
        snprintf(cl_buf, sizeof(cl_buf), "Content-Length: %zu\r\n", cuerpo_len);
        ok = buf_agregar_cstr(&req, cl_buf);
    }
    if (ok && !tiene_conn) {
        ok = buf_agregar_cstr(&req, "Connection: close\r\n");
    }
    if (ok) ok = buf_agregar_cstr(&req, "\r\n");
    if (ok && cuerpo_len > 0) ok = buf_agregar(&req, cuerpo, cuerpo_len);

    if (!ok || !enviar_todo(s, req.datos, req.len)) {
        buf_liberar(&req);
        lat_cerrar_socket(s);
        lat_lanzar_error("%s: fallo al enviar la peticion HTTP", ctx);
        return lat_nulo();
    }
    buf_liberar(&req);

    Buf resp = {0};
    int lr = leer_mensaje_http(s, &resp, 1, ctx);
    lat_cerrar_socket(s);
    if (lr <= 0) {
        buf_liberar(&resp);
        lat_lanzar_error("%s: no se recibio una respuesta HTTP valida", ctx);
        return lat_nulo();
    }

    LatValor r = lat_nulo();
    char err[256];
    int parse_ok = parsear_respuesta_impl(resp.datos, resp.len, ctx, &r,
                                          err, sizeof(err));
    buf_liberar(&resp);
    if (!parse_ok) {
        lat_lanzar_error("%s", err);
        return lat_nulo();
    }
    return r;
}
