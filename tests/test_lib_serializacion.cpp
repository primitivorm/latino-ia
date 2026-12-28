// test_lib_serializacion.cpp — PLAN_IA.md (IA5).
//
// Pruebas directas del runtime y de la librería nativa `serializacion`:
//   - Carga del fixture binario versionado en ejemplos/datos/pesos_ejemplo.safetensors
//     (incluyendo F32, F64, I32, I64, F16->F32 y __metadata__).
//   - Round-trip safetensors para todos los dtypes, tensores 0-D y vacíos,
//     vistas no contiguas (transpuestas y rebanadas), UTF-8 y escapes JSON,
//     metadatos nulo y metadatos escalares.
//   - Round-trip checkpoint ("LATCKPT\0", versión 1) con metadatos JSON
//     anidados (paso, semilla, hiperparámetros, listas, lógicos, nulo) y
//     consulta vía serializacion.metadatos().
//   - Errores capturables (lat_lanzar_error) ante archivos inexistentes,
//     truncados, cabeceras gigantes/cero, UTF-8/NUL inválido, JSON roto o con
//     claves duplicadas, dtype desconocido, shape/offsets desbordados o fuera
//     de rango, y payloads truncados.
//   - Conservación en GC de los tensores cargados tras lat_recoger.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

extern "C" {
#include "latino.h"
#include "libs/serializacion.h"
#include "libs/tensor.h"
}

namespace fs = std::filesystem;

static int g_fallos = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_fallos;                                                        \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                      \
    } while (0)

static bool g_capturado = false;
static std::string g_mensaje;

static void capturar(const std::function<void()>& accion) {
    g_capturado = false;
    g_mensaje.clear();
    int indice = lat_intentar_push();
    if (indice < 0) {
        CHECK(false, "no se pudo empujar un contexto de intento");
        return;
    }
    if (setjmp(g_excepcion_buf[indice]) == 0) {
        accion();
    } else {
        g_capturado = true;
        char* s = lat_a_cadena(lat_obtener_excepcion());
        if (s) {
            g_mensaje = s;
            std::free(s);
        }
    }
    lat_intentar_pop();
}

static void probar_error(const std::function<void()>& accion,
                         const char* fragmento, const char* descripcion) {
    capturar(accion);
    CHECK(g_capturado, descripcion << ": debe lanzar una excepcion capturable");
    if (g_capturado) {
        CHECK(g_mensaje.find(fragmento) != std::string::npos,
              descripcion << ": mensaje inesperado '" << g_mensaje
                          << "' (se esperaba fragmento '" << fragmento << "')");
    }
}

static void limpiar() {
    lat_liberar_todo();
    g_capturado = false;
    g_mensaje.clear();
}

static LatValor dic_buscar(LatValor dv, const char* clave) {
    if (dv.tipo != LAT_DICCIONARIO || !dv.como.dic) return lat_nulo();
    LatDic* d = dv.como.dic;
    for (size_t i = 0; i < d->longitud; i++) {
        if (d->claves[i] && std::strcmp(d->claves[i], clave) == 0)
            return d->valores[i];
    }
    return lat_nulo();
}

static std::string como_cadena(LatValor v) {
    if (v.tipo != LAT_CADENA || !v.como.cadena) return "<no-cadena>";
    return std::string(v.como.cadena);
}

static double leer1d(LatValor t, size_t i) {
    LatValor idx = lat_lista_de(1, lat_numero((double)i));
    return lat_tensor_leer(t, idx).como.numero;
}

static double leer2d(LatValor t, size_t i, size_t j) {
    LatValor idx = lat_lista_de(2, lat_numero((double)i), lat_numero((double)j));
    return lat_tensor_leer(t, idx).como.numero;
}

static void escribir_archivo_bytes(const char* ruta, const std::vector<uint8_t>& data) {
    FILE* f = std::fopen(ruta, "wb");
    if (!f) return;
    if (!data.empty()) std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
}

static void escribir_safetensors_crudo(const char* ruta, const std::string& json,
                                       const std::vector<uint8_t>& payload,
                                       uint64_t override_hlen = UINT64_MAX) {
    std::vector<uint8_t> out;
    uint64_t hlen = (override_hlen == UINT64_MAX) ? (uint64_t)json.size() : override_hlen;
    for (int i = 0; i < 8; i++) out.push_back((uint8_t)(hlen >> (8 * i)));
    out.insert(out.end(), json.begin(), json.end());
    out.insert(out.end(), payload.begin(), payload.end());
    escribir_archivo_bytes(ruta, out);
}

// --- Utilidades para construir archivos GGUF sinteticos (IA10) -------------

static void gguf_put_u8(std::vector<uint8_t>& b, uint8_t v) { b.push_back(v); }

static void gguf_put_u16(std::vector<uint8_t>& b, uint16_t v) {
    for (int i = 0; i < 2; i++) b.push_back((uint8_t)(v >> (8 * i)));
}

static void gguf_put_u32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i)));
}

static void gguf_put_u64(std::vector<uint8_t>& b, uint64_t v) {
    for (int i = 0; i < 8; i++) b.push_back((uint8_t)(v >> (8 * i)));
}

static void gguf_put_f32(std::vector<uint8_t>& b, float v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    gguf_put_u32(b, u);
}

static void gguf_put_f64(std::vector<uint8_t>& b, double v) {
    uint64_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    gguf_put_u64(b, u);
}

static void gguf_put_str(std::vector<uint8_t>& b, const std::string& s) {
    gguf_put_u64(b, (uint64_t)s.size());
    b.insert(b.end(), s.begin(), s.end());
}

static void gguf_cabecera(std::vector<uint8_t>& b, uint32_t version,
                          uint64_t n_tens, uint64_t n_meta,
                          const char* magic = "GGUF") {
    b.insert(b.end(), magic, magic + 4);
    gguf_put_u32(b, version);
    gguf_put_u64(b, n_tens);
    gguf_put_u64(b, n_meta);
}

static void gguf_kv_clave(std::vector<uint8_t>& b, const std::string& clave,
                          uint32_t tipo) {
    gguf_put_str(b, clave);
    gguf_put_u32(b, tipo);
}

static void gguf_kv_u32(std::vector<uint8_t>& b, const std::string& clave,
                        uint32_t valor) {
    gguf_kv_clave(b, clave, 4);
    gguf_put_u32(b, valor);
}

static void gguf_desc_tensor(std::vector<uint8_t>& b, const std::string& nombre,
                             const std::vector<uint64_t>& ne, uint32_t gtype,
                             uint64_t offset) {
    gguf_put_str(b, nombre);
    gguf_put_u32(b, (uint32_t)ne.size());
    for (uint64_t d : ne) gguf_put_u64(b, d);
    gguf_put_u32(b, gtype);
    gguf_put_u64(b, offset);
}

static void gguf_agregar_relleno(std::vector<uint8_t>& b, size_t n) {
    b.insert(b.end(), n, 0);
}

static void gguf_alinear(std::vector<uint8_t>& b, size_t alineacion) {
    while (b.size() % alineacion != 0) b.push_back(0);
}

static bool gguf_cercano(double real, double esperado, double tol = 1e-7) {
    return std::fabs(real - esperado) <= tol;
}

// ---------------------------------------------------------------------------
// 1. Fixture binario versionado en ejemplos/datos/pesos_ejemplo.safetensors
// ---------------------------------------------------------------------------
static void prueba_fixture_versionado(const std::string& ruta_fixture) {
    limpiar();
    CHECK(fs::exists(ruta_fixture), "existe el fixture versionado: " << ruta_fixture);

    LatValor meta = lat_serializacion_metadatos(lat_cadena(ruta_fixture.c_str()));
    CHECK(meta.tipo == LAT_DICCIONARIO && meta.como.dic->longitud == 3,
          "fixture tiene 3 claves en __metadata__");
    CHECK(como_cadena(dic_buscar(meta, "autor")) == "latino-ia", "meta autor");
    CHECK(como_cadena(dic_buscar(meta, "formato")) == "safetensors", "meta formato");
    CHECK(como_cadena(dic_buscar(meta, "version")) == "1", "meta version");

    LatValor pesos = lat_serializacion_cargar_safetensors(lat_cadena(ruta_fixture.c_str()));
    CHECK(pesos.tipo == LAT_DICCIONARIO && pesos.como.dic->longitud == 5,
          "fixture contiene 5 tensores");

    LatValor w = dic_buscar(pesos, "capa1.peso");
    CHECK(w.tipo == LAT_TENSOR && w.como.tensor->tipo == LAT_TENSOR_F32, "peso F32");
    CHECK(w.como.tensor->grado == 2 && w.como.tensor->forma[0] == 2 &&
          w.como.tensor->forma[1] == 3, "peso forma [2, 3]");
    CHECK((reinterpret_cast<uintptr_t>(w.como.tensor->datos) % LAT_ALINEACION_MEMORIA) == 0,
          "peso alineado a 64 bytes");
    CHECK(leer2d(w, 0, 0) == 1.0 && leer2d(w, 0, 1) == -2.5 &&
          leer2d(w, 0, 2) == 3.25 && leer2d(w, 1, 0) == 0.0 &&
          leer2d(w, 1, 1) == 4.5 && leer2d(w, 1, 2) == -1.25,
          "valores F32 exactos");

    LatValor b = dic_buscar(pesos, "capa1.sesgo");
    CHECK(b.tipo == LAT_TENSOR && b.como.tensor->tipo == LAT_TENSOR_F64, "sesgo F64");
    CHECK(leer1d(b, 0) == 0.5 && leer1d(b, 1) == -1.5 && leer1d(b, 2) == 2.0,
          "valores F64 exactos");

    LatValor tok = dic_buscar(pesos, "tokens");
    CHECK(tok.tipo == LAT_TENSOR && tok.como.tensor->tipo == LAT_TENSOR_I32, "tokens I32");
    CHECK(leer1d(tok, 0) == 10.0 && leer1d(tok, 1) == 20.0 &&
          leer1d(tok, 2) == -30.0 && leer1d(tok, 3) == 40.0,
          "valores I32 exactos");

    LatValor pos = dic_buscar(pesos, "posiciones");
    CHECK(pos.tipo == LAT_TENSOR && pos.como.tensor->tipo == LAT_TENSOR_I64, "posiciones I64");
    CHECK(leer1d(pos, 0) == 10000000000.0 && leer1d(pos, 1) == -10000000000.0,
          "valores I64 > 32 bits exactos");

    LatValor f16 = dic_buscar(pesos, "media_f16");
    CHECK(f16.tipo == LAT_TENSOR && f16.como.tensor->tipo == LAT_TENSOR_F32,
          "F16 convertido a F32 en carga");
    CHECK(leer1d(f16, 0) == 1.0 && leer1d(f16, 1) == -2.0 && leer1d(f16, 2) == 1.5,
          "valores F16 -> F32 exactos");

    limpiar();
}

// ---------------------------------------------------------------------------
// 2. Round-trip safetensors: dtypes, escalar, vacio, vistas, UTF-8 y metadatos
// ---------------------------------------------------------------------------
static void prueba_safetensors_roundtrip() {
    limpiar();
    const char* ruta = "_ser_unit_rt.safetensors";

    LatValor f32 = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(2, lat_numero(1.25), lat_numero(-3.5)),
                     lat_lista_de(2, lat_numero(0.0), lat_numero(7.75))),
        lat_cadena("f32"));
    LatValor f64 = lat_tensor_desde_lista(
        lat_lista_de(2, lat_numero(3.141592653589793), lat_numero(-2.718281828459045)),
        lat_cadena("f64"));
    LatValor i32 = lat_tensor_desde_lista(
        lat_lista_de(3, lat_numero(-2147483648.0), lat_numero(0), lat_numero(2147483647.0)),
        lat_cadena("i32"));
    LatValor i64 = lat_tensor_desde_lista(
        lat_lista_de(2, lat_numero(9007199254740991.0), lat_numero(-9007199254740991.0)),
        lat_cadena("i64"));
    // Escalar 0-D y tensor vacio [0, 3].
    LatValor escalar = lat_tensor_llena(lat_lista_de(0), lat_cadena("f64"), lat_numero(42.5));
    LatValor vacio = lat_tensor_ceros(lat_lista_de(2, lat_numero(0), lat_numero(3)),
                                      lat_cadena("f32"));
    // Vista no contigua (transpuesta) y vista con desplazamiento (rebanada).
    LatValor mat = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(3, lat_numero(1), lat_numero(2), lat_numero(3)),
                     lat_lista_de(3, lat_numero(4), lat_numero(5), lat_numero(6))),
        lat_cadena("f64"));
    LatValor transp = lat_tensor_transponer(mat);
    LatValor reb = lat_tensor_rebanar(mat, lat_numero(1), lat_numero(1), lat_numero(3));

    LatValor tensores = lat_dic_de(
        8,
        lat_cadena("t_f32"), f32,
        lat_cadena("t_f64"), f64,
        lat_cadena("t_i32"), i32,
        lat_cadena("t_i64"), i64,
        lat_cadena("escalar"), escalar,
        lat_cadena("vacio"), vacio,
        lat_cadena("transp"), transp,
        lat_cadena("rebanada"), reb);

    // Clave y valor con escapes JSON y UTF-8 literal.
    LatValor meta = lat_dic_de(
        3,
        lat_cadena("descripci\xC3\xB3n"), lat_cadena_desde_bytes("linea1\n\"cita\"\\fin", 17),
        lat_cadena("paso"), lat_numero(12),
        lat_cadena("activo"), lat_logico(1));

    lat_serializacion_guardar_safetensors(lat_cadena(ruta), tensores, meta);

    LatValor meta2 = lat_serializacion_metadatos(lat_cadena(ruta));
    CHECK(como_cadena(dic_buscar(meta2, "descripci\xC3\xB3n")) == "linea1\n\"cita\"\\fin",
          "metadatos conserva UTF-8 y escapes");
    CHECK(como_cadena(dic_buscar(meta2, "paso")) == "12", "numero en meta -> cadena");
    CHECK(como_cadena(dic_buscar(meta2, "activo")) == "cierto", "logico en meta -> cadena");

    LatValor cargados = lat_serializacion_cargar_safetensors(lat_cadena(ruta));
    CHECK(cargados.como.dic->longitud == 8, "8 tensores recargados");

    LatValor c_f32 = dic_buscar(cargados, "t_f32");
    CHECK(c_f32.como.tensor->tipo == LAT_TENSOR_F32 &&
          leer2d(c_f32, 1, 1) == 7.75 && leer2d(c_f32, 0, 1) == -3.5,
          "f32 round-trip");

    LatValor c_f64 = dic_buscar(cargados, "t_f64");
    CHECK(c_f64.como.tensor->tipo == LAT_TENSOR_F64 &&
          leer1d(c_f64, 0) == 3.141592653589793 &&
          leer1d(c_f64, 1) == -2.718281828459045,
          "f64 round-trip sin perdida");

    LatValor c_i32 = dic_buscar(cargados, "t_i32");
    CHECK(c_i32.como.tensor->tipo == LAT_TENSOR_I32 &&
          leer1d(c_i32, 0) == -2147483648.0 && leer1d(c_i32, 2) == 2147483647.0,
          "i32 extremos round-trip");

    LatValor c_i64 = dic_buscar(cargados, "t_i64");
    CHECK(c_i64.como.tensor->tipo == LAT_TENSOR_I64 &&
          leer1d(c_i64, 0) == 9007199254740991.0 &&
          leer1d(c_i64, 1) == -9007199254740991.0,
          "i64 exacto 53 bits round-trip");

    LatValor c_esc = dic_buscar(cargados, "escalar");
    CHECK(c_esc.como.tensor->grado == 0 &&
          lat_tensor_leer(c_esc, lat_lista_de(0)).como.numero == 42.5,
          "tensor escalar 0-D round-trip");

    LatValor c_vac = dic_buscar(cargados, "vacio");
    CHECK(c_vac.como.tensor->grado == 2 && c_vac.como.tensor->forma[0] == 0 &&
          c_vac.como.tensor->forma[1] == 3 &&
          lat_tensor_tamanio(c_vac).como.numero == 0.0,
          "tensor vacio [0, 3] round-trip");

    LatValor c_tr = dic_buscar(cargados, "transp");
    CHECK(c_tr.como.tensor->forma[0] == 3 && c_tr.como.tensor->forma[1] == 2 &&
          lat_tensor_es_contiguo(c_tr).como.logico == 1 &&
          leer2d(c_tr, 0, 1) == 4.0 && leer2d(c_tr, 2, 0) == 3.0,
          "vista transpuesta serializada en orden logico");

    LatValor c_reb = dic_buscar(cargados, "rebanada");
    CHECK(c_reb.como.tensor->forma[0] == 2 && c_reb.como.tensor->forma[1] == 2 &&
          leer2d(c_reb, 0, 0) == 2.0 && leer2d(c_reb, 1, 1) == 6.0,
          "vista rebanada no contigua serializada en orden logico");

    // Guardar sin metadatos (nulo) devuelve {} en metadatos().
    lat_serializacion_guardar_safetensors(
        lat_cadena(ruta), lat_dic_de(1, lat_cadena("x"), f32), lat_nulo());
    LatValor meta_vacia = lat_serializacion_metadatos(lat_cadena(ruta));
    CHECK(meta_vacia.tipo == LAT_DICCIONARIO && meta_vacia.como.dic->longitud == 0,
          "metadatos nulo -> diccionario vacio al leer");

    std::remove(ruta);
    limpiar();
}

// ---------------------------------------------------------------------------
// 3. Round-trip checkpoints con JSON anidado + GC
// ---------------------------------------------------------------------------
static void prueba_checkpoint_y_gc() {
    limpiar();
    const char* ruta = "_ser_unit_ckpt.ckpt";

    LatValor w = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(2, lat_numero(0.25), lat_numero(-0.5)),
                     lat_lista_de(2, lat_numero(1.75), lat_numero(2.0))),
        lat_cadena("f32"));
    LatValor tensores = lat_dic_de(1, lat_cadena("w"), w);
    LatValor hp = lat_dic_de(
        4,
        lat_cadena("lr"), lat_numero(0.001),
        lat_cadena("capas"), lat_lista_de(3, lat_numero(4), lat_numero(8), lat_numero(2)),
        lat_cadena("dropout"), lat_logico(0),
        lat_cadena("nota"), lat_nulo());
    LatValor estado = lat_dic_de(
        3,
        lat_cadena("paso"), lat_numero(42),
        lat_cadena("semilla"), lat_numero(9876),
        lat_cadena("hiperparametros"), hp);

    lat_serializacion_guardar_checkpoint(lat_cadena(ruta), tensores, estado);

    // Verificar serializacion.metadatos sobre checkpoint.
    LatValor meta = lat_serializacion_metadatos(lat_cadena(ruta));
    CHECK(dic_buscar(meta, "paso").como.numero == 42.0 &&
          dic_buscar(meta, "semilla").como.numero == 9876.0,
          "metadatos(ckpt) devuelve estado");

    LatValor ckpt = lat_serializacion_cargar_checkpoint(lat_cadena(ruta));
    CHECK(ckpt.tipo == LAT_DICCIONARIO, "cargar_checkpoint devuelve dic");
    CHECK(dic_buscar(ckpt, "version").como.numero == 1.0, "version == 1");

    LatValor est = dic_buscar(ckpt, "estado");
    CHECK(dic_buscar(est, "paso").como.numero == 42.0, "estado.paso");
    CHECK(dic_buscar(est, "semilla").como.numero == 9876.0, "estado.semilla");
    LatValor est_hp = dic_buscar(est, "hiperparametros");
    CHECK(dic_buscar(est_hp, "lr").como.numero == 0.001, "hp.lr");
    LatValor capas = dic_buscar(est_hp, "capas");
    CHECK(capas.tipo == LAT_LISTA && capas.como.lista->longitud == 3 &&
          capas.como.lista->datos[1].como.numero == 8.0, "hp.capas");
    CHECK(dic_buscar(est_hp, "dropout").tipo == LAT_LOGICO &&
          dic_buscar(est_hp, "dropout").como.logico == 0, "hp.dropout");
    CHECK(dic_buscar(est_hp, "nota").tipo == LAT_NULO, "hp.nota");

    LatValor wt = dic_buscar(dic_buscar(ckpt, "tensores"), "w");
    CHECK(wt.tipo == LAT_TENSOR && leer2d(wt, 1, 0) == 1.75, "tensor w recargado");

    // GC: si enraizamos ckpt y barremos, el tensor cargado sigue vivo y válido.
    LatValor* raices[1] = { &ckpt };
    lat_raices_empujar(raices, 1);
    lat_recoger(lat_nulo());
    lat_raices_sacar();
    CHECK(leer2d(dic_buscar(dic_buscar(ckpt, "tensores"), "w"), 0, 1) == -0.5,
          "tensor recargado sobrevive a lat_recoger cuando esta enraizado");

    // Checkpoint con estado nulo y tensores vacios.
    lat_serializacion_guardar_checkpoint(lat_cadena(ruta), lat_dic_de(0), lat_nulo());
    LatValor ckpt2 = lat_serializacion_cargar_checkpoint(lat_cadena(ruta));
    CHECK(dic_buscar(ckpt2, "tensores").como.dic->longitud == 0 &&
          dic_buscar(ckpt2, "estado").como.dic->longitud == 0,
          "checkpoint vacio round-trip");

    std::remove(ruta);
    limpiar();
}

// ---------------------------------------------------------------------------
// 4. Errores de formato, corrupción, truncamiento y argumentos inválidos
// ---------------------------------------------------------------------------
static void prueba_errores_corrupcion() {
    limpiar();
    const char* ruta = "_ser_unit_corrupto.bin";

    // Inexistente / tipos de argumento
    probar_error([] {
        (void)lat_serializacion_cargar_safetensors(lat_cadena("_no_existe_ser_98765.safetensors"));
    }, "serializacion.cargar_safetensors", "archivo inexistente");
    probar_error([] { (void)lat_serializacion_cargar_safetensors(lat_numero(1)); },
                 "serializacion.cargar_safetensors", "ruta no cadena");
    probar_error([] { (void)lat_serializacion_metadatos(lat_numero(1)); },
                 "serializacion.metadatos", "ruta no cadena en metadatos");
    probar_error([] { (void)lat_serializacion_cargar_checkpoint(lat_numero(1)); },
                 "serializacion.cargar_checkpoint", "ruta no cadena en checkpoint");

    // < 8 bytes
    escribir_archivo_bytes(ruta, {1, 2, 3});
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "truncado", "safetensors menor a 8 bytes");
    probar_error([&] { (void)lat_serializacion_metadatos(lat_cadena(ruta)); },
                 "truncado", "metadatos menor a 8 bytes");

    // header_len = 0 y header_len > file_size
    escribir_safetensors_crudo(ruta, "{}", {}, 0);
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "cabecera safetensors", "header_len == 0");

    escribir_safetensors_crudo(ruta, "{}", {}, 99999);
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "cabecera safetensors", "header_len > file_size");

    // Cabecera gigante (100 MiB + 1)
    escribir_safetensors_crudo(ruta, "{}", {}, 200ULL * 1024ULL * 1024ULL);
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "cabecera safetensors", "header_len > limite");

    // JSON roto, basura al final, UTF-8 inválido, NUL interno, clave duplicada
    escribir_safetensors_crudo(ruta, "{roto", {});
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "serializacion.cargar_safetensors", "JSON roto");

    escribir_safetensors_crudo(ruta, "{} basurita", {});
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "inesperados", "basura tras objeto raiz");

    escribir_safetensors_crudo(ruta, std::string("{\"\xFF\":\"x\"}"), {});
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "UTF-8", "UTF-8 invalido en cabecera");

    {
        std::string conNul = "{\"a\":\"b\"}";
        conNul[4] = '\0';
        escribir_safetensors_crudo(ruta, conNul, {});
        probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                     "UTF-8", "NUL interno en cabecera");
    }

    escribir_safetensors_crudo(
        ruta,
        "{\"a\":{\"dtype\":\"F32\",\"shape\":[1],\"data_offsets\":[0,4]},"
        "\"a\":{\"dtype\":\"F32\",\"shape\":[1],\"data_offsets\":[0,4]}}",
        {0, 0, 0, 0});
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "duplicada", "clave duplicada en cabecera");

    // __metadata__ inválido (no objeto / valor numérico)
    escribir_safetensors_crudo(ruta, "{\"__metadata__\":{\"x\":1}}", {});
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "cadena", "__metadata__ con valor no-cadena");

    // dtype no soportado
    escribir_safetensors_crudo(
        ruta, "{\"a\":{\"dtype\":\"BF16\",\"shape\":[1],\"data_offsets\":[0,2]}}",
        {0, 0});
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "no soportado", "dtype BF16 no soportado");

    // data_offsets truncados / inconsistentes / fuera de rango
    escribir_safetensors_crudo(
        ruta, "{\"a\":{\"dtype\":\"F32\",\"shape\":[2],\"data_offsets\":[0,8]}}",
        {0, 0, 0, 0}); // faltan 4 bytes
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "fuera de la", "payload truncado");

    escribir_safetensors_crudo(
        ruta, "{\"a\":{\"dtype\":\"F32\",\"shape\":[2],\"data_offsets\":[0,4]}}",
        {0, 0, 0, 0}); // [0,4] no coincide con 2*4=8
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "no coincide", "data_offsets no coincide con forma/dtype");

    escribir_safetensors_crudo(
        ruta, "{\"a\":{\"dtype\":\"F32\",\"shape\":[1],\"data_offsets\":[4,0]}}",
        {0, 0, 0, 0});
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "fuera de la", "begin > end");

    // Desborde de forma
    escribir_safetensors_crudo(
        ruta,
        "{\"a\":{\"dtype\":\"F32\",\"shape\":[4294967296,4294967296],\"data_offsets\":[0,0]}}",
        {});
    probar_error([&] { (void)lat_serializacion_cargar_safetensors(lat_cadena(ruta)); },
                 "desborda", "desborde de producto de forma");

    // Errores de guardar_safetensors
    LatValor t1 = lat_tensor_ceros(lat_lista_de(1, lat_numero(2)), lat_cadena("f32"));
    probar_error([&] {
        (void)lat_serializacion_guardar_safetensors(
            lat_cadena(ruta),
            lat_dic_de(1, lat_cadena("__metadata__"), t1),
            lat_nulo());
    }, "reservada", "clave __metadata__ reservada en tensores");
    probar_error([&] {
        (void)lat_serializacion_guardar_safetensors(
            lat_cadena(ruta),
            lat_dic_de(1, lat_cadena("x"), lat_numero(5)),
            lat_nulo());
    }, "tensor", "valor no-tensor en tensores");
    probar_error([&] {
        (void)lat_serializacion_guardar_safetensors(
            lat_cadena(ruta),
            lat_dic_de(1, lat_cadena("x"), t1),
            lat_dic_de(1, lat_cadena("bad"), lat_lista_de(1, lat_numero(1))));
    }, "metadatos", "lista en metadatos de safetensors");

    // Checkpoint corrupto / versión mala / estado con tensor o NaN
    std::vector<uint8_t> bad_ckpt(24, 0);
    std::memcpy(bad_ckpt.data(), "BADMAGIC", 8);
    escribir_archivo_bytes(ruta, bad_ckpt);
    probar_error([&] { (void)lat_serializacion_cargar_checkpoint(lat_cadena(ruta)); },
                 "firma", "checkpoint con firma magica invalida");

    std::memcpy(bad_ckpt.data(), "LATCKPT\0", 8);
    bad_ckpt[8] = 99; // version 99
    escribir_archivo_bytes(ruta, bad_ckpt);
    probar_error([&] { (void)lat_serializacion_cargar_checkpoint(lat_cadena(ruta)); },
                 "99", "checkpoint con version no soportada");

    probar_error([&] {
        (void)lat_serializacion_guardar_checkpoint(
            lat_cadena(ruta),
            lat_dic_de(1, lat_cadena("w"), t1),
            lat_dic_de(1, lat_cadena("bad"), t1));
    }, "JSON", "tensor dentro de estado JSON");

    probar_error([&] {
        (void)lat_serializacion_guardar_checkpoint(
            lat_cadena(ruta),
            lat_dic_de(1, lat_cadena("w"), t1),
            lat_dic_de(1, lat_cadena("nan"),
                       lat_numero(std::numeric_limits<double>::quiet_NaN())));
    }, "NaN", "NaN dentro de estado JSON");

    std::remove(ruta);
    limpiar();
}

// ---------------------------------------------------------------------------
// 5. Fixture GGUF versionado (IA10): metadatos, cuantizaciones y valores
// ---------------------------------------------------------------------------
static void prueba_gguf_fixture(const std::string& ruta_fixture) {
    limpiar();
    CHECK(fs::exists(ruta_fixture), "existe el fixture GGUF: " << ruta_fixture);

    // serializacion.metadatos() detecta la firma GGUF y devuelve solo metadatos.
    LatValor meta = lat_serializacion_metadatos(lat_cadena(ruta_fixture.c_str()));
    CHECK(meta.tipo == LAT_DICCIONARIO && meta.como.dic->longitud == 19,
          "GGUF metadatos: 19 claves");
    CHECK(como_cadena(dic_buscar(meta, "general.architecture")) == "llama",
          "GGUF meta arquitectura");
    CHECK(como_cadena(dic_buscar(meta, "general.name")) == "latino-ia10-llama-tiny",
          "GGUF meta nombre");
    CHECK(dic_buscar(meta, "general.alignment").tipo == LAT_NUMERO &&
          dic_buscar(meta, "general.alignment").como.numero == 32.0,
          "GGUF meta alineacion");
    CHECK(dic_buscar(meta, "llama.vocab_size").como.numero == 264.0,
          "GGUF meta vocab_size");
    CHECK(dic_buscar(meta, "llama.embedding_length").como.numero == 64.0,
          "GGUF meta embedding_length");
    CHECK(dic_buscar(meta, "llama.block_count").como.numero == 2.0,
          "GGUF meta block_count");
    CHECK(dic_buscar(meta, "llama.attention.head_count").como.numero == 4.0,
          "GGUF meta head_count");
    CHECK(dic_buscar(meta, "llama.attention.head_count_kv").como.numero == 2.0,
          "GGUF meta head_count_kv");
    CHECK(dic_buscar(meta, "llama.feed_forward_length").como.numero == 128.0,
          "GGUF meta feed_forward_length");
    CHECK(dic_buscar(meta, "llama.context_length").como.numero == 32.0,
          "GGUF meta context_length");
    CHECK(gguf_cercano(dic_buscar(meta, "llama.attention.layer_norm_rms_epsilon").como.numero,
                       1e-5, 1e-9), "GGUF meta eps");
    CHECK(dic_buscar(meta, "llama.rope.dimension_count").como.numero == 16.0,
          "GGUF meta rope dim");
    CHECK(dic_buscar(meta, "llama.rope.freq_base").como.numero == 10000.0,
          "GGUF meta rope base");
    CHECK(como_cadena(dic_buscar(meta, "tokenizer.ggml.model")) == "llama",
          "GGUF meta tokenizer model");
    CHECK(dic_buscar(meta, "tokenizer.ggml.bos_token_id").como.numero == 1.0,
          "GGUF meta bos");
    CHECK(dic_buscar(meta, "tokenizer.ggml.eos_token_id").como.numero == 2.0,
          "GGUF meta eos");
    LatValor add_bos = dic_buscar(meta, "tokenizer.ggml.add_bos_token");
    CHECK(add_bos.tipo == LAT_LOGICO && add_bos.como.logico == 1,
          "GGUF meta add_bos logico");
    LatValor tokens = dic_buscar(meta, "tokenizer.ggml.tokens");
    CHECK(tokens.tipo == LAT_LISTA && tokens.como.lista->longitud == 264,
          "GGUF meta tokens longitud");
    CHECK(como_cadena(tokens.como.lista->datos[0]) == "<unk>" &&
          como_cadena(tokens.como.lista->datos[3]) == "<0x00>" &&
          como_cadena(tokens.como.lista->datos[258]) == "<0xff>" &&
          como_cadena(tokens.como.lista->datos[259]) == "\xE2\x96\x81" &&
          como_cadena(tokens.como.lista->datos[260]) == "\xE2\x96\x81hola" &&
          como_cadena(tokens.como.lista->datos[261]) == "\xE2\x96\x81mundo" &&
          como_cadena(tokens.como.lista->datos[262]) == "hola" &&
          como_cadena(tokens.como.lista->datos[263]) == "mundo",
          "GGUF meta tokens contenido");
    LatValor scores = dic_buscar(meta, "tokenizer.ggml.scores");
    CHECK(scores.tipo == LAT_LISTA && scores.como.lista->longitud == 264 &&
          scores.como.lista->datos[0].tipo == LAT_NUMERO &&
          scores.como.lista->datos[0].como.numero == 0.0,
          "GGUF meta scores");

    // Carga completa del fixture.
    LatValor gguf = lat_serializacion_cargar_gguf(lat_cadena(ruta_fixture.c_str()));
    CHECK(gguf.tipo == LAT_DICCIONARIO && gguf.como.dic->longitud == 5,
          "GGUF carga: 5 claves de resultado");
    CHECK(dic_buscar(gguf, "version").como.numero == 3.0, "GGUF version 3");
    CHECK(dic_buscar(gguf, "alineacion").como.numero == 32.0, "GGUF alineacion 32");
    LatValor m2 = dic_buscar(gguf, "metadatos");
    CHECK(m2.tipo == LAT_DICCIONARIO && m2.como.dic->longitud == 19,
          "GGUF resultado: metadatos completos");

    LatValor tensores = dic_buscar(gguf, "tensores");
    LatValor cuant = dic_buscar(gguf, "cuantizacion");
    CHECK(tensores.tipo == LAT_DICCIONARIO && tensores.como.dic->longitud == 21,
          "GGUF 21 tensores");
    CHECK(cuant.tipo == LAT_DICCIONARIO && cuant.como.dic->longitud == 21,
          "GGUF 21 cuantizaciones");
    if (tensores.tipo == LAT_DICCIONARIO) {
        bool todos_f32 = true;
        for (size_t i = 0; i < tensores.como.dic->longitud; i++) {
            LatValor tv = tensores.como.dic->valores[i];
            if (tv.tipo != LAT_TENSOR || tv.como.tensor->tipo != LAT_TENSOR_F32)
                todos_f32 = false;
        }
        CHECK(todos_f32, "GGUF todos los tensores cargados como f32");
    }

    auto cuant_de = [&](const char* nombre) {
        return como_cadena(dic_buscar(cuant, nombre));
    };
    CHECK(cuant_de("token_embd.weight") == "F16", "cuantizacion token_embd F16");
    CHECK(cuant_de("output_norm.weight") == "F32", "cuantizacion output_norm F32");
    CHECK(cuant_de("output.weight") == "Q8_0", "cuantizacion output Q8_0");
    CHECK(cuant_de("blk.0.attn_norm.weight") == "F32", "cuantizacion blk0 attn_norm F32");
    CHECK(cuant_de("blk.0.ffn_norm.weight") == "F32", "cuantizacion blk0 ffn_norm F32");
    CHECK(cuant_de("blk.0.attn_q.weight") == "Q4_0", "cuantizacion blk0 attn_q Q4_0");
    CHECK(cuant_de("blk.0.attn_k.weight") == "Q8_0", "cuantizacion blk0 attn_k Q8_0");
    CHECK(cuant_de("blk.0.attn_v.weight") == "F16", "cuantizacion blk0 attn_v F16");
    CHECK(cuant_de("blk.0.attn_output.weight") == "F32", "cuantizacion blk0 attn_output F32");
    CHECK(cuant_de("blk.0.ffn_gate.weight") == "Q8_0", "cuantizacion blk0 ffn_gate Q8_0");
    CHECK(cuant_de("blk.0.ffn_up.weight") == "Q4_0", "cuantizacion blk0 ffn_up Q4_0");
    CHECK(cuant_de("blk.0.ffn_down.weight") == "F16", "cuantizacion blk0 ffn_down F16");
    CHECK(cuant_de("blk.1.attn_norm.weight") == "F32", "cuantizacion blk1 attn_norm F32");
    CHECK(cuant_de("blk.1.ffn_norm.weight") == "F32", "cuantizacion blk1 ffn_norm F32");
    CHECK(cuant_de("blk.1.attn_q.weight") == "Q8_0", "cuantizacion blk1 attn_q Q8_0");
    CHECK(cuant_de("blk.1.attn_k.weight") == "Q8_0", "cuantizacion blk1 attn_k Q8_0");
    CHECK(cuant_de("blk.1.attn_v.weight") == "Q8_0", "cuantizacion blk1 attn_v Q8_0");
    CHECK(cuant_de("blk.1.attn_output.weight") == "Q4_0", "cuantizacion blk1 attn_output Q4_0");
    CHECK(cuant_de("blk.1.ffn_gate.weight") == "Q4_0", "cuantizacion blk1 ffn_gate Q4_0");
    CHECK(cuant_de("blk.1.ffn_up.weight") == "Q8_0", "cuantizacion blk1 ffn_up Q8_0");
    CHECK(cuant_de("blk.1.ffn_down.weight") == "Q8_0", "cuantizacion blk1 ffn_down Q8_0");

    // Formas invertidas de `ne` a row-major.
    LatValor emb = dic_buscar(tensores, "token_embd.weight");
    CHECK(emb.tipo == LAT_TENSOR && emb.como.tensor->grado == 2 &&
          emb.como.tensor->forma[0] == 264 && emb.como.tensor->forma[1] == 64,
          "forma token_embd [264, 64]");
    CHECK(emb.tipo == LAT_TENSOR &&
          (reinterpret_cast<uintptr_t>(emb.como.tensor->datos) % LAT_ALINEACION_MEMORIA) == 0,
          "tensor GGUF alineado a 64 bytes");
    LatValor onorm = dic_buscar(tensores, "output_norm.weight");
    CHECK(onorm.tipo == LAT_TENSOR && onorm.como.tensor->grado == 1 &&
          onorm.como.tensor->forma[0] == 64, "forma output_norm [64]");
    LatValor wk = dic_buscar(tensores, "blk.0.attn_k.weight");
    CHECK(wk.tipo == LAT_TENSOR && wk.como.tensor->grado == 2 &&
          wk.como.tensor->forma[0] == 32 && wk.como.tensor->forma[1] == 64,
          "forma blk.0.attn_k [32, 64]");
    LatValor wdown = dic_buscar(tensores, "blk.1.ffn_down.weight");
    CHECK(wdown.tipo == LAT_TENSOR && wdown.como.tensor->grado == 2 &&
          wdown.como.tensor->forma[0] == 64 && wdown.como.tensor->forma[1] == 128,
          "forma blk.1.ffn_down [64, 128]");

    // Valores exactos contrastados con tools/referencia_llama.py.
    if (emb.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(emb, 0, 0), -0.0599365234375) &&
              gguf_cercano(leer2d(emb, 0, 1), 0.0648193359375) &&
              gguf_cercano(leer2d(emb, 0, 63), -0.09490966796875) &&
              gguf_cercano(leer2d(emb, 1, 0), 0.18603515625) &&
              gguf_cercano(leer2d(emb, 263, 63), 0.05908203125),
              "valores F16 -> F32 de token_embd");
    }
    if (onorm.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer1d(onorm, 0), 0.9538130164146423, 1e-12) &&
              gguf_cercano(leer1d(onorm, 1), 0.8878200054168701, 1e-12) &&
              gguf_cercano(leer1d(onorm, 63), 1.0230740308761597, 1e-12),
              "valores F32 de output_norm");
    }
    LatValor out = dic_buscar(tensores, "output.weight");
    if (out.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(out, 0, 0), -0.09788894653320312) &&
              gguf_cercano(leer2d(out, 0, 1), -0.07012939453125) &&
              gguf_cercano(leer2d(out, 0, 63), 0.09853363037109375) &&
              gguf_cercano(leer2d(out, 1, 0), -0.09378433227539062) &&
              gguf_cercano(leer2d(out, 263, 63), -0.1959667205810547),
              "decuantizacion Q8_0 de output");
    }
    LatValor wq = dic_buscar(tensores, "blk.0.attn_q.weight");
    if (wq.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(wq, 0, 0), 0.05560302734375) &&
              gguf_cercano(leer2d(wq, 0, 1), 0.05560302734375) &&
              gguf_cercano(leer2d(wq, 0, 31), 0.0) &&
              gguf_cercano(leer2d(wq, 0, 32), -0.053314208984375) &&
              gguf_cercano(leer2d(wq, 1, 0), 0.055328369140625) &&
              gguf_cercano(leer2d(wq, 63, 63), -0.055755615234375),
              "decuantizacion Q4_0 de blk.0.attn_q");
    }
    if (wk.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(wk, 0, 0), -0.17381858825683594) &&
              gguf_cercano(leer2d(wk, 0, 1), -0.009395599365234375) &&
              gguf_cercano(leer2d(wk, 0, 31), -0.0626373291015625) &&
              gguf_cercano(leer2d(wk, 0, 32), 0.1287975311279297) &&
              gguf_cercano(leer2d(wk, 1, 0), -0.14267349243164062) &&
              gguf_cercano(leer2d(wk, 31, 63), 0.0970315933227539),
              "decuantizacion Q8_0 de blk.0.attn_k");
    }
    LatValor wv = dic_buscar(tensores, "blk.0.attn_v.weight");
    if (wv.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(wv, 0, 0), 0.0888671875) &&
              gguf_cercano(leer2d(wv, 0, 1), -0.12152099609375) &&
              gguf_cercano(leer2d(wv, 0, 31), -0.057952880859375) &&
              gguf_cercano(leer2d(wv, 0, 32), -0.1011962890625) &&
              gguf_cercano(leer2d(wv, 1, 0), -0.09912109375) &&
              gguf_cercano(leer2d(wv, 31, 63), 0.0704345703125),
              "valores F16 -> F32 de blk.0.attn_v");
    }
    LatValor wo = dic_buscar(tensores, "blk.0.attn_output.weight");
    if (wo.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(wo, 0, 0), -0.19068700075149536, 1e-12) &&
              gguf_cercano(leer2d(wo, 0, 1), -0.15376000106334686, 1e-12) &&
              gguf_cercano(leer2d(wo, 63, 63), 0.0838090032339096, 1e-12),
              "valores F32 de blk.0.attn_output");
    }
    LatValor wup = dic_buscar(tensores, "blk.0.ffn_up.weight");
    if (wup.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(wup, 0, 1), 0.0) &&
              gguf_cercano(leer2d(wup, 127, 63), -0.11328125),
              "decuantizacion Q4_0 de blk.0.ffn_up");
    }
    LatValor wq1 = dic_buscar(tensores, "blk.1.attn_q.weight");
    if (wq1.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(wq1, 0, 0), -0.029607772827148438) &&
              gguf_cercano(leer2d(wq1, 0, 1), -0.08259010314941406) &&
              gguf_cercano(leer2d(wq1, 63, 63), -0.06683349609375),
              "decuantizacion Q8_0 de blk.1.attn_q");
    }
    LatValor wo1 = dic_buscar(tensores, "blk.1.attn_output.weight");
    if (wo1.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(wo1, 0, 0), 0.0) &&
              gguf_cercano(leer2d(wo1, 0, 1), -0.055755615234375) &&
              gguf_cercano(leer2d(wo1, 63, 63), -0.19439697265625),
              "decuantizacion Q4_0 de blk.1.attn_output");
    }
    if (wdown.tipo == LAT_TENSOR) {
        CHECK(gguf_cercano(leer2d(wdown, 0, 0), -0.13707637786865234) &&
              gguf_cercano(leer2d(wdown, 0, 1), -0.13245582580566406) &&
              gguf_cercano(leer2d(wdown, 63, 127), 0.14270496368408203),
              "decuantizacion Q8_0 de blk.1.ffn_down");
    }

    limpiar();
}

// ---------------------------------------------------------------------------
// 6. GGUF sintetico: todos los tipos de metadato, alineacion, formas 3-D,
//    F32/F16/Q4_0/Q8_0 exactos y alineacion por defecto.
// ---------------------------------------------------------------------------
static void prueba_gguf_formatos_y_metadatos() {
    limpiar();
    const char* ruta = "_ser_unit_gguf_tipos.gguf";

    std::vector<uint8_t> b;
    gguf_cabecera(b, 3, 5, 15);
    gguf_kv_clave(b, "m0", 0); gguf_put_u8(b, 255);
    gguf_kv_clave(b, "m1", 1); gguf_put_u8(b, (uint8_t)(int8_t)-5);
    gguf_kv_clave(b, "m2", 2); gguf_put_u16(b, 65535);
    gguf_kv_clave(b, "m3", 3); gguf_put_u16(b, (uint16_t)(int16_t)-1234);
    gguf_kv_clave(b, "m4", 4); gguf_put_u32(b, 4000000000U);
    gguf_kv_clave(b, "m5", 5); gguf_put_u32(b, (uint32_t)(int32_t)-2000000000);
    gguf_kv_clave(b, "m6", 6); gguf_put_f32(b, 1.5f);
    gguf_kv_clave(b, "m7", 7); gguf_put_u8(b, 1);
    gguf_kv_clave(b, "m8", 8); gguf_put_str(b, "hola");
    gguf_kv_clave(b, "m9_u32", 9);
    gguf_put_u32(b, 4);
    gguf_put_u64(b, 3);
    gguf_put_u32(b, 1); gguf_put_u32(b, 2); gguf_put_u32(b, 3);
    gguf_kv_clave(b, "m9_str", 9);
    gguf_put_u32(b, 8);
    gguf_put_u64(b, 2);
    gguf_put_str(b, "a"); gguf_put_str(b, "bb");
    gguf_kv_clave(b, "m10", 10); gguf_put_u64(b, 9007199254740991ULL);
    gguf_kv_clave(b, "m11", 11);
    gguf_put_u64(b, (uint64_t)(int64_t)-9007199254740991LL);
    gguf_kv_clave(b, "m12", 12); gguf_put_f64(b, 3.141592653589793);
    gguf_kv_u32(b, "general.alignment", 64);

    gguf_desc_tensor(b, "f32", {2}, 0, 0);
    gguf_desc_tensor(b, "f16", {3}, 1, 64);
    gguf_desc_tensor(b, "q4", {32}, 2, 128);
    gguf_desc_tensor(b, "q8", {32}, 8, 192);
    gguf_desc_tensor(b, "tres", {2, 3, 4}, 0, 256);
    gguf_alinear(b, 64);

    std::vector<uint8_t> datos(384, 0);
    {
        std::vector<uint8_t> tmp;
        gguf_put_f32(tmp, 0.1f);
        gguf_put_f32(tmp, -3.25f);
        std::memcpy(datos.data() + 0, tmp.data(), tmp.size());
    }
    {
        std::vector<uint8_t> tmp;
        gguf_put_u16(tmp, 0x3C00);  // 1.0
        gguf_put_u16(tmp, 0xC000);  // -2.0
        gguf_put_u16(tmp, 0x3E00);  // 1.5
        std::memcpy(datos.data() + 64, tmp.data(), tmp.size());
    }
    {
        // Q4_0: escala fp16 0.25 (0x3400); qs[0]=0xF0 -> low 0 (-8), high 15 (7);
        // qs[1]=0x08 -> low 8 (0), high 0 (-8); resto 0 -> -8 en ambos nibbles.
        std::vector<uint8_t> tmp;
        gguf_put_u16(tmp, 0x3400);
        tmp.push_back(0xF0);
        tmp.push_back(0x08);
        for (int i = 2; i < 16; i++) tmp.push_back(0x00);
        std::memcpy(datos.data() + 128, tmp.data(), tmp.size());
    }
    {
        // Q8_0: escala fp16 0.5 (0x3800); int8 [127, -128, 1, 0, ...].
        std::vector<uint8_t> tmp;
        gguf_put_u16(tmp, 0x3800);
        tmp.push_back(127);
        tmp.push_back((uint8_t)(int8_t)-128);
        tmp.push_back(1);
        for (int i = 3; i < 32; i++) tmp.push_back(0);
        std::memcpy(datos.data() + 192, tmp.data(), tmp.size());
    }
    {
        std::vector<uint8_t> tmp;
        for (int i = 0; i < 24; i++) gguf_put_f32(tmp, (float)i);
        std::memcpy(datos.data() + 256, tmp.data(), tmp.size());
    }
    b.insert(b.end(), datos.begin(), datos.end());
    escribir_archivo_bytes(ruta, b);

    LatValor gguf = lat_serializacion_cargar_gguf(lat_cadena(ruta));
    CHECK(dic_buscar(gguf, "version").como.numero == 3.0, "GGUF sintetico version 3");
    CHECK(dic_buscar(gguf, "alineacion").como.numero == 64.0,
          "GGUF sintetico alineacion 64");
    LatValor meta = dic_buscar(gguf, "metadatos");
    CHECK(meta.tipo == LAT_DICCIONARIO && meta.como.dic->longitud == 15,
          "GGUF sintetico 15 metadatos");
    CHECK(dic_buscar(meta, "m0").como.numero == 255.0, "meta uint8");
    CHECK(dic_buscar(meta, "m1").como.numero == -5.0, "meta int8");
    CHECK(dic_buscar(meta, "m2").como.numero == 65535.0, "meta uint16");
    CHECK(dic_buscar(meta, "m3").como.numero == -1234.0, "meta int16");
    CHECK(dic_buscar(meta, "m4").como.numero == 4000000000.0, "meta uint32");
    CHECK(dic_buscar(meta, "m5").como.numero == -2000000000.0, "meta int32");
    CHECK(dic_buscar(meta, "m6").como.numero == 1.5, "meta float32");
    LatValor m7 = dic_buscar(meta, "m7");
    CHECK(m7.tipo == LAT_LOGICO && m7.como.logico == 1, "meta bool");
    CHECK(como_cadena(dic_buscar(meta, "m8")) == "hola", "meta string");
    LatValor m9u = dic_buscar(meta, "m9_u32");
    CHECK(m9u.tipo == LAT_LISTA && m9u.como.lista->longitud == 3 &&
          m9u.como.lista->datos[0].como.numero == 1.0 &&
          m9u.como.lista->datos[1].como.numero == 2.0 &&
          m9u.como.lista->datos[2].como.numero == 3.0,
          "meta array uint32");
    LatValor m9s = dic_buscar(meta, "m9_str");
    CHECK(m9s.tipo == LAT_LISTA && m9s.como.lista->longitud == 2 &&
          como_cadena(m9s.como.lista->datos[0]) == "a" &&
          como_cadena(m9s.como.lista->datos[1]) == "bb",
          "meta array string");
    CHECK(dic_buscar(meta, "m10").como.numero == 9007199254740991.0, "meta uint64");
    CHECK(dic_buscar(meta, "m11").como.numero == -9007199254740991.0, "meta int64");
    CHECK(dic_buscar(meta, "m12").como.numero == 3.141592653589793, "meta float64");
    CHECK(dic_buscar(meta, "general.alignment").como.numero == 64.0,
          "meta general.alignment");

    LatValor tensores = dic_buscar(gguf, "tensores");
    LatValor cuant = dic_buscar(gguf, "cuantizacion");
    CHECK(tensores.tipo == LAT_DICCIONARIO && tensores.como.dic->longitud == 5,
          "GGUF sintetico 5 tensores");
    CHECK(como_cadena(dic_buscar(cuant, "f32")) == "F32" &&
          como_cadena(dic_buscar(cuant, "f16")) == "F16" &&
          como_cadena(dic_buscar(cuant, "q4")) == "Q4_0" &&
          como_cadena(dic_buscar(cuant, "q8")) == "Q8_0" &&
          como_cadena(dic_buscar(cuant, "tres")) == "F32",
          "GGUF sintetico cuantizaciones");

    LatValor f32 = dic_buscar(tensores, "f32");
    CHECK(f32.tipo == LAT_TENSOR && f32.como.tensor->tipo == LAT_TENSOR_F32 &&
          f32.como.tensor->grado == 1 && f32.como.tensor->forma[0] == 2 &&
          leer1d(f32, 0) == (double)0.1f && leer1d(f32, 1) == -3.25,
          "tensor F32 exacto");

    LatValor f16 = dic_buscar(tensores, "f16");
    CHECK(f16.tipo == LAT_TENSOR && f16.como.tensor->grado == 1 &&
          f16.como.tensor->forma[0] == 3 && leer1d(f16, 0) == 1.0 &&
          leer1d(f16, 1) == -2.0 && leer1d(f16, 2) == 1.5,
          "tensor F16 -> F32 exacto");

    LatValor q4 = dic_buscar(tensores, "q4");
    CHECK(q4.tipo == LAT_TENSOR && q4.como.tensor->forma[0] == 32,
          "tensor Q4_0 forma [32]");
    if (q4.tipo == LAT_TENSOR) {
        CHECK(leer1d(q4, 0) == -2.0 && leer1d(q4, 1) == 0.0 &&
              leer1d(q4, 15) == -2.0 && leer1d(q4, 16) == 1.75 &&
              leer1d(q4, 17) == -2.0 && leer1d(q4, 31) == -2.0,
              "decuantizacion Q4_0 exacta (nibbles bajos/altos)");
    }

    LatValor q8 = dic_buscar(tensores, "q8");
    CHECK(q8.tipo == LAT_TENSOR && q8.como.tensor->forma[0] == 32,
          "tensor Q8_0 forma [32]");
    if (q8.tipo == LAT_TENSOR) {
        CHECK(leer1d(q8, 0) == 63.5 && leer1d(q8, 1) == -64.0 &&
              leer1d(q8, 2) == 0.5 && leer1d(q8, 3) == 0.0 &&
              leer1d(q8, 31) == 0.0,
              "decuantizacion Q8_0 exacta (int8)");
    }

    LatValor tres = dic_buscar(tensores, "tres");
    CHECK(tres.tipo == LAT_TENSOR && tres.como.tensor->grado == 3 &&
          tres.como.tensor->forma[0] == 4 && tres.como.tensor->forma[1] == 3 &&
          tres.como.tensor->forma[2] == 2,
          "tensor 3-D: ne [2,3,4] invertida a forma [4,3,2]");
    if (tres.tipo == LAT_TENSOR) {
        CHECK(lat_tensor_leer(tres, lat_lista_de(3, lat_numero(0), lat_numero(0),
                                                lat_numero(0))).como.numero == 0.0 &&
              lat_tensor_leer(tres, lat_lista_de(3, lat_numero(1), lat_numero(2),
                                                lat_numero(0))).como.numero == 10.0 &&
              lat_tensor_leer(tres, lat_lista_de(3, lat_numero(3), lat_numero(2),
                                                lat_numero(1))).como.numero == 23.0,
              "tensor 3-D valores en orden row-major");
    }

    // metadatos() sobre GGUF sintetico devuelve solo el diccionario.
    LatValor solo_meta = lat_serializacion_metadatos(lat_cadena(ruta));
    CHECK(solo_meta.tipo == LAT_DICCIONARIO && solo_meta.como.dic->longitud == 15 &&
          como_cadena(dic_buscar(solo_meta, "m8")) == "hola",
          "metadatos() sobre GGUF sintetico");
    std::remove(ruta);
    limpiar();

    // GGUF minimo sin general.alignment: alineacion por defecto 32.
    const char* ruta_def = "_ser_unit_gguf_defecto.gguf";
    std::vector<uint8_t> d;
    gguf_cabecera(d, 3, 1, 0);
    gguf_desc_tensor(d, "x", {1}, 0, 0);
    gguf_alinear(d, 32);
    gguf_put_f32(d, 1.5f);
    escribir_archivo_bytes(ruta_def, d);

    LatValor gdef = lat_serializacion_cargar_gguf(lat_cadena(ruta_def));
    CHECK(dic_buscar(gdef, "version").como.numero == 3.0 &&
          dic_buscar(gdef, "alineacion").como.numero == 32.0,
          "GGUF por defecto: version 3 y alineacion 32");
    LatValor mdef = dic_buscar(gdef, "metadatos");
    CHECK(mdef.tipo == LAT_DICCIONARIO && mdef.como.dic->longitud == 0,
          "GGUF por defecto: metadatos vacios");
    LatValor tx = dic_buscar(dic_buscar(gdef, "tensores"), "x");
    CHECK(tx.tipo == LAT_TENSOR && leer1d(tx, 0) == 1.5,
          "GGUF por defecto: tensor x");
    std::remove(ruta_def);
    limpiar();
}

// ---------------------------------------------------------------------------
// 7. Errores capturables del lector GGUF
// ---------------------------------------------------------------------------
static void prueba_gguf_errores() {
    limpiar();
    const char* ruta = "_ser_unit_gguf_bad.gguf";

    auto cargar = [&] { (void)lat_serializacion_cargar_gguf(lat_cadena(ruta)); };
    auto escribir = [&](const std::vector<uint8_t>& b) { escribir_archivo_bytes(ruta, b); };

    probar_error([] {
        (void)lat_serializacion_cargar_gguf(lat_cadena("_no_existe_gguf_98765.gguf"));
    }, "serializacion.cargar_gguf", "GGUF inexistente");
    probar_error([] {
        (void)lat_serializacion_metadatos(lat_cadena("_no_existe_gguf_98765.gguf"));
    }, "serializacion.metadatos", "metadatos GGUF inexistente");
    probar_error([] {
        (void)lat_serializacion_cargar_gguf(lat_numero(1));
    }, "serializacion.cargar_gguf", "ruta GGUF no es cadena");

    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 0, "GGUX");
        escribir(b);
        probar_error(cargar, "serializacion.cargar_gguf: firma magica invalida",
                     "firma magica invalida");
    }
    {
        std::vector<uint8_t> b = {'G', 'G', 'U'};
        escribir(b);
        probar_error(cargar, "archivo truncado", "archivo menor que la cabecera");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 2, 0, 0);
        escribir(b);
        probar_error(cargar, "version GGUF 2 no soportada", "version GGUF no soportada");
        probar_error([&] { (void)lat_serializacion_metadatos(lat_cadena(ruta)); },
                     "serializacion.metadatos: ", "metadatos valida version GGUF");
    }
    {
        std::vector<uint8_t> b = {'G', 'G', 'U', 'F'};
        gguf_put_u32(b, 3);
        escribir(b);
        probar_error(cargar, "archivo truncado", "cabecera truncada tras version");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1000001);
        escribir(b);
        probar_error(cargar, "cantidad de metadatos excesiva",
                     "conteo de metadatos excesivo");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1000);
        escribir(b);
        probar_error(cargar, "supera el tamano del archivo",
                     "conteo de metadatos supera el archivo");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_put_u64(b, 256ULL * 1024ULL * 1024ULL + 1ULL);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "cadena demasiado larga", "cadena GGUF gigante");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_put_u64(b, 100);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "cadena truncada (100 bytes)", "cadena GGUF truncada");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_put_u64(b, 1);
        gguf_put_u8(b, 0xFF);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "UTF-8 invalido o con NUL", "UTF-8 invalido en clave");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_clave(b, "k", 8);
        gguf_put_u64(b, 3);
        gguf_put_u8(b, 'a'); gguf_put_u8(b, 0); gguf_put_u8(b, 'b');
        escribir(b);
        probar_error(cargar, "UTF-8 invalido o con NUL", "NUL en cadena de metadato");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_put_str(b, "");
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "clave de metadato vacia", "clave de metadato vacia");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 2);
        gguf_kv_u32(b, "k", 1);
        gguf_kv_u32(b, "k", 2);
        escribir(b);
        probar_error(cargar, "metadato duplicado 'k'", "clave de metadato duplicada");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_clave(b, "k", 99);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "tipo 99 no soportado", "tipo de metadato desconocido");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_clave(b, "k", 6);
        gguf_put_f32(b, std::numeric_limits<float>::quiet_NaN());
        escribir(b);
        probar_error(cargar, "flotante f32 no finito", "metadato float32 NaN");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_clave(b, "k", 12);
        gguf_put_f64(b, std::numeric_limits<double>::infinity());
        escribir(b);
        probar_error(cargar, "flotante f64 no finito", "metadato float64 infinito");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_clave(b, "k", 7);
        gguf_put_u8(b, 2);
        escribir(b);
        probar_error(cargar, "booleano invalido", "metadato bool fuera de {0,1}");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_u32(b, "general.alignment", 30);
        escribir(b);
        probar_error(cargar, "potencia de dos", "alineacion no potencia de dos");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_u32(b, "general.alignment", 0);
        escribir(b);
        probar_error(cargar, "general.alignment invalido", "alineacion cero");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_clave(b, "general.alignment", 8);
        gguf_put_str(b, "64");
        escribir(b);
        probar_error(cargar, "general.alignment invalido", "alineacion no numerica");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_clave(b, "k", 9);
        gguf_put_u32(b, 99);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "tipo de elemento 99 no soportado",
                     "array con tipo de elemento desconocido");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_clave(b, "k", 9);
        gguf_put_u32(b, 0);
        gguf_put_u64(b, 1000000000ULL);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "lista invalida (largo 1000000000)",
                     "array con largo absurdo");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 0, 1);
        gguf_kv_clave(b, "k", 9);
        for (int i = 0; i < 16; i++) {
            gguf_put_u32(b, 9);
            gguf_put_u64(b, 1);
        }
        gguf_agregar_relleno(b, 32);
        escribir(b);
        probar_error(cargar, "listas anidadas demasiado profundas",
                     "arrays anidados mas alla de la profundidad maxima");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1000001, 0);
        escribir(b);
        probar_error(cargar, "cantidad de tensores excesiva",
                     "conteo de tensores excesivo");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 500, 0);
        escribir(b);
        probar_error(cargar, "supera el tamano del archivo",
                     "conteo de tensores supera el archivo");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_put_str(b, "");
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "nombre de tensor vacio", "nombre de tensor vacio");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 2, 0);
        gguf_desc_tensor(b, "t", {1}, 0, 0);
        gguf_desc_tensor(b, "t", {1}, 0, 0);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "tensor duplicado 't'", "tensor duplicado");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_put_str(b, "t");
        gguf_put_u32(b, 0);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "cantidad de dimensiones 0 no soportada",
                     "tensor con ndim 0");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_put_str(b, "t");
        gguf_put_u32(b, 5);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "cantidad de dimensiones 5 no soportada",
                     "tensor con ndim 5");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_put_str(b, "t");
        gguf_put_u32(b, 1);
        gguf_put_u64(b, 0);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "dimension 0 igual a cero", "tensor con dimension 0");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_desc_tensor(b, "t", {0x4000000000000000ULL, 4}, 0, 0);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "numero de elementos desborda",
                     "desborde de numero de elementos");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_desc_tensor(b, "t", {0x4000000000000000ULL}, 0, 0);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "tamano en bytes desborda", "desborde de bytes f32");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_desc_tensor(b, "t", {1}, 3, 0);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "tipo ggml 3 no soportado", "tipo ggml no soportado");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_desc_tensor(b, "t", {16}, 8, 0);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "multiplo de 32", "Q8_0 con numel no multiplo de 32");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_desc_tensor(b, "t", {31}, 2, 0);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "multiplo de 32", "Q4_0 con numel no multiplo de 32");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_desc_tensor(b, "t", {1}, 0, 1);
        gguf_alinear(b, 32);
        gguf_agregar_relleno(b, 64);
        escribir(b);
        probar_error(cargar, "desplazamiento 1 no alineado a 32",
                     "offset de tensor desalineado");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_desc_tensor(b, "t", {1}, 0, 0);
        escribir(b);
        probar_error(cargar, "archivo truncado antes de la seccion de datos",
                     "archivo cortado antes de la seccion de datos");
    }
    {
        std::vector<uint8_t> b;
        gguf_cabecera(b, 3, 1, 0);
        gguf_desc_tensor(b, "t", {8}, 0, 0);
        gguf_alinear(b, 32);
        gguf_agregar_relleno(b, 16);
        escribir(b);
        probar_error(cargar, "datos truncados", "datos de tensor truncados");
    }

    std::remove(ruta);
    limpiar();
}

int main(int argc, char* argv[]) {
    std::string ruta_fixture = "ejemplos/datos/pesos_ejemplo.safetensors";
    std::string dir_datos = "ejemplos/datos";
    if (argc >= 2 && argv[1][0] != '\0') {
        dir_datos = argv[1];
        ruta_fixture = (fs::path(argv[1]) / "pesos_ejemplo.safetensors").string();
    }
    const std::string ruta_gguf = (fs::path(dir_datos) / "llama_tiny.gguf").string();

    prueba_fixture_versionado(ruta_fixture);
    prueba_safetensors_roundtrip();
    prueba_checkpoint_y_gc();
    prueba_errores_corrupcion();
    prueba_gguf_fixture(ruta_gguf);
    prueba_gguf_formatos_y_metadatos();
    prueba_gguf_errores();

    std::cout << "\nResultado: " << g_checks << " comprobaciones, "
              << g_fallos << " fallos.\n";
    return g_fallos == 0 ? 0 : 1;
}
