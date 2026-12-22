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

int main(int argc, char* argv[]) {
    std::string ruta_fixture = "ejemplos/datos/pesos_ejemplo.safetensors";
    if (argc >= 2 && argv[1][0] != '\0')
        ruta_fixture = (fs::path(argv[1]) / "pesos_ejemplo.safetensors").string();

    prueba_fixture_versionado(ruta_fixture);
    prueba_safetensors_roundtrip();
    prueba_checkpoint_y_gc();
    prueba_errores_corrupcion();

    std::cout << "\nResultado: " << g_checks << " comprobaciones, "
              << g_fallos << " fallos.\n";
    return g_fallos == 0 ? 0 : 1;
}
