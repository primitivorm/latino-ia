// test_ia_transformer_e2e.cpp - PLAN_IA.md (IA8): transformer propio y
// muestreo compilados y ejecutados de punta a punta con el binario 'latino'
// real (backend C y variante _llvm registrada por tests/CMakeLists.txt).
//
// Contrasta los logits contra el fixture versionado
// ejemplos/datos/ia_transformer_ref.txt (generado offline por
// tools/referencia_transformer.py), comprueba la equivalencia cache KV vs
// recalculo completo, round-trip de checkpoint, determinismo del muestreo y
// errores capturables con intentar/atrapar.
//
// Uso: <suite> <compilador> <runtime_dir> <tmp_dir> <datos_dir> [c|llvm]

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "test_harness.h"

namespace {

std::string escaparRutaLat(const std::string& ruta) {
    std::string r;
    r.reserve(ruta.size() + 8);
    for (char c : ruta) {
        if (c == '\\') r += "\\\\";
        else r += c;
    }
    return r;
}

struct ReferenciaModelo {
    std::string archivo;
    std::vector<int> tokens;
    int greedy = 0;
    std::vector<double> logits;
};

std::vector<ReferenciaModelo> leerReferencia(const std::filesystem::path& ruta) {
    std::vector<ReferenciaModelo> modelos;
    std::ifstream entrada(ruta);
    std::string linea;
    while (std::getline(entrada, linea)) {
        if (!linea.empty() && linea.back() == '\r') linea.pop_back();
        std::istringstream ss(linea);
        std::string clave;
        ss >> clave;
        if (clave == "modelo") {
            ReferenciaModelo m;
            ss >> m.archivo;
            modelos.push_back(m);
        } else if (clave == "tokens" && !modelos.empty()) {
            int t;
            while (ss >> t) modelos.back().tokens.push_back(t);
        } else if (clave == "greedy" && !modelos.empty()) {
            ss >> modelos.back().greedy;
        } else if (clave == "logits" && !modelos.empty()) {
            double v;
            while (ss >> v) modelos.back().logits.push_back(v);
        }
    }
    return modelos;
}

std::string listaCodigo(const std::vector<int>& valores) {
    std::ostringstream ss;
    ss << "[";
    for (size_t i = 0; i < valores.size(); i++) {
        if (i) ss << ", ";
        ss << valores[i];
    }
    ss << "]";
    return ss.str();
}

std::string listaCodigo(const std::vector<double>& valores) {
    std::ostringstream ss;
    ss << std::setprecision(17) << "[";
    for (size_t i = 0; i < valores.size(); i++) {
        if (i) ss << ", ";
        ss << valores[i];
    }
    ss << "]";
    return ss.str();
}

const ReferenciaModelo& buscarModelo(const std::vector<ReferenciaModelo>& modelos,
                                     const std::string& archivo) {
    for (const auto& m : modelos) {
        if (m.archivo == archivo) return m;
    }
    static ReferenciaModelo vacio;
    return vacio;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 6) {
        std::cerr << "Uso: " << argv[0]
                  << " <compilador> <runtime_dir> <tmp_dir> <datos_dir> [backend c|llvm]\n";
        return 2;
    }
    const char* backend = (argc >= 7) ? argv[6] : "c";
    harness::Harness h(argv[1], argv[2], argv[3], backend);

    std::error_code ecRaiz;
    std::filesystem::path dirDatosAbs =
        std::filesystem::absolute(std::filesystem::path(argv[4]), ecRaiz);
    if (ecRaiz) dirDatosAbs = std::filesystem::path(argv[4]);
    const std::filesystem::path dirDatos = dirDatosAbs;
    const std::filesystem::path dirTmp =
        std::filesystem::absolute(std::filesystem::path(argv[3]));
    const std::filesystem::path raiz = dirDatos.parent_path().parent_path();

    const std::string rutaTransformer = escaparRutaLat(
        (raiz / "biblioteca" / "ia" / "transformer.lat").string());
    const std::string rutaMuestreo = escaparRutaLat(
        (raiz / "biblioteca" / "ia" / "muestreo.lat").string());
    const std::string rutaCkptA = escaparRutaLat(
        (dirDatos / "ia_transformer.ckpt").string());
    const std::string rutaCkptB = escaparRutaLat(
        (dirDatos / "ia_transformer_rmsnorm.ckpt").string());
    const std::string rutaCkptAusente = escaparRutaLat(
        (dirTmp / "_ia8_inexistente.ckpt").string());
    const std::string rutaRoundtrip = escaparRutaLat(
        (dirTmp / "_ia8_roundtrip.ckpt").string());
    const std::string rutaRoundtripA = escaparRutaLat(
        (dirTmp / "_ia8_roundtrip_a.ckpt").string());

    const auto ref = leerReferencia(dirDatos / "ia_transformer_ref.txt");
    const ReferenciaModelo& refA = buscarModelo(ref, "ia_transformer.ckpt");
    const ReferenciaModelo& refB = buscarModelo(ref, "ia_transformer_rmsnorm.ckpt");
    if (refA.logits.empty() || refB.logits.empty()) {
        std::cerr << "[FALLO] no se pudo leer el fixture ia_transformer_ref.txt\n";
        return 1;
    }

    const std::string cabeceraComun =
        "incluir \"tensor\"\n"
        "incluir \"ia\"\n"
        "incluir \"mate\"\n"
        "incluir \"dic\"\n"
        "incluir \"lista\"\n"
        "incluir \"archivo\"\n"
        "incluir \"serializacion\"\n"
        "incluir \"" + rutaTransformer + "\"\n"
        "incluir \"" + rutaMuestreo + "\"\n"
        "\n"
        "funcion comprobar(cond, etiqueta)\n"
        "    si cond\n"
        "        escribir(\"ok_\" .. etiqueta)\n"
        "    sino\n"
        "        escribir(\"fallo_\" .. etiqueta)\n"
        "    fin\n"
        "fin\n"
        "\n"
        "funcion logits_cercanos(real, esperado, tol)\n"
        "    si tipo(real) != \"tensor\"\n"
        "        retornar falso\n"
        "    fin\n"
        "    f = tensor.forma(real)\n"
        "    si f.longitud() != 1 || f[0] != esperado.longitud()\n"
        "        retornar falso\n"
        "    fin\n"
        "    desde (i = 0; i < esperado.longitud(); i++)\n"
        "        dif = tensor.leer(real, [i]) - esperado[i]\n"
        "        si dif > tol || dif < -tol\n"
        "            retornar falso\n"
        "        fin\n"
        "    fin\n"
        "    retornar cierto\n"
        "fin\n"
        "\n";

    // 1. Fixture de logits, cache KV vs recalculo completo, modelos f64/f32,
    //    creacion con ceros y round-trip de checkpoint.
    {
        const std::string codigo =
            cabeceraComun +
            "esperadosA = " + listaCodigo(refA.logits) + "\n"
            "esperadosB = " + listaCodigo(refB.logits) + "\n"
            "\n"
            "mA = transformer_cargar_checkpoint(\"" + rutaCkptA + "\")\n"
            "lA = transformer_forward(mA, " + listaCodigo(refA.tokens) + ")\n"
            "comprobar(tensor.forma(lA).longitud() == 1 && tensor.forma(lA)[0] == 12, \"forma_a\")\n"
            "comprobar(tensor.tipo(lA) == \"f64\", \"tipo_a\")\n"
            "comprobar(logits_cercanos(lA, esperadosA, 0.000001), \"logits_a\")\n"
            "comprobar(avaricioso(lA) == " + std::to_string(refA.greedy) + ", \"greedy_a\")\n"
            "\n"
            "transformer_reiniciar_cache(mA)\n"
            "comprobar(mA[\"posicion\"] == 0, \"reset_posicion\")\n"
            "c1 = transformer_forward(mA, [1, 4], cierto)\n"
            "c2 = transformer_forward(mA, [2, 7], cierto)\n"
            "c3 = transformer_forward(mA, [0], cierto)\n"
            "c4 = transformer_forward(mA, [3], cierto)\n"
            "comprobar(mA[\"posicion\"] == 6, \"posicion_cache\")\n"
            "comprobar(logits_cercanos(c4, esperadosA, 0.000000001), \"cache_equivale_full\")\n"
            "full = transformer_forward(mA, " + listaCodigo(refA.tokens) + ", falso)\n"
            "comprobar(logits_cercanos(full, esperadosA, 0.000000001), \"forward_sin_cache\")\n"
            "comprobar(mA[\"posicion\"] == 6, \"sin_cache_no_mueve_posicion\")\n"
            "intentar\n"
            "    transformer_forward(mA, [1, 2, 3], cierto)\n"
            "atrapar (e)\n"
            "    escribir(\"error_capacidad\")\n"
            "fin\n"
            "comprobar(mA[\"posicion\"] == 6, \"posicion_tras_error\")\n"
            "transformer_reiniciar_cache(mA)\n"
            "\n"
            "mB = transformer_cargar_checkpoint(\"" + rutaCkptB + "\")\n"
            "lB = transformer_forward(mB, " + listaCodigo(refB.tokens) + ")\n"
            "comprobar(tensor.tipo(lB) == \"f32\" && tensor.forma(lB)[0] == 8, \"forma_tipo_b\")\n"
            "comprobar(logits_cercanos(lB, esperadosB, 0.0001), \"logits_b\")\n"
            "comprobar(avaricioso(lB) == " + std::to_string(refB.greedy) + ", \"greedy_b\")\n"
            "\n"
            "z = transformer_crear({\"vocabulario\": 4, \"dimension\": 2, \"cabezas\": 1, \"capas\": 1, \"oculta\": 3, \"longitud_maxima\": 3})\n"
            "lz = transformer_forward(z, [1])\n"
            "comprobar(tensor.tipo(lz) == \"f64\" && tensor.forma(lz)[0] == 4, \"forma_crear\")\n"
            "comprobar(tensor.leer(lz, [0]) == 0 && tensor.leer(lz, [3]) == 0, \"crear_ceros\")\n"
            "transformer_guardar_checkpoint(z, \"" + rutaRoundtrip + "\", {\"paso\": 9})\n"
            "rz = transformer_cargar_checkpoint(\"" + rutaRoundtrip + "\")\n"
            "comprobar(rz[\"posicion\"] == 0, \"recarga_posicion_cero\")\n"
            "lrz = transformer_forward(rz, [1])\n"
            "comprobar(logits_cercanos(lrz, [0, 0, 0, 0], 0.000000001), \"recarga_ceros\")\n"
            "ck = serializacion.cargar_checkpoint(\"" + rutaRoundtrip + "\")\n"
            "comprobar(ck[\"estado\"][\"extra\"][\"paso\"] == 9, \"checkpoint_extra\")\n"
            "comprobar(ck[\"estado\"][\"config\"][\"normalizacion\"] == \"layernorm\", \"checkpoint_config\")\n"
            "comprobar(tensor.leer(ck[\"tensores\"][\"final.norm.peso\"], [0]) == 1, \"checkpoint_peso_norm\")\n"
            "archivo.borrar(\"" + rutaRoundtrip + "\")\n"
            "\n"
            "transformer_guardar_checkpoint(mA, \"" + rutaRoundtripA + "\")\n"
            "rA = transformer_cargar_checkpoint(\"" + rutaRoundtripA + "\")\n"
            "lrA = transformer_forward(rA, " + listaCodigo(refA.tokens) + ")\n"
            "comprobar(logits_cercanos(lrA, esperadosA, 0.000000001), \"roundtrip_a\")\n"
            "archivo.borrar(\"" + rutaRoundtripA + "\")\n";

        const std::string esperado =
            "ok_forma_a ok_tipo_a ok_logits_a ok_greedy_a ok_reset_posicion "
            "ok_posicion_cache ok_cache_equivale_full ok_forward_sin_cache "
            "ok_sin_cache_no_mueve_posicion error_capacidad "
            "ok_posicion_tras_error ok_forma_tipo_b ok_logits_b ok_greedy_b "
            "ok_forma_crear ok_crear_ceros ok_recarga_posicion_cero "
            "ok_recarga_ceros ok_checkpoint_extra ok_checkpoint_config "
            "ok_checkpoint_peso_norm ok_roundtrip_a";

        const harness::CasoTest caso{"ia_transformer_fixture_cache",
                                     codigo.c_str(), esperado.c_str()};
        h.ejecutar(caso);
    }

    // 2. Muestreo determinista (temperatura, top-k, top-p, penalizacion) y
    //    errores capturables sin perder el proceso.
    {
        const std::string codigo =
            cabeceraComun +
            "m = transformer_cargar_checkpoint(\"" + rutaCkptA + "\")\n"
            "logits = transformer_forward(m, " + listaCodigo(refA.tokens) + ")\n"
            "comprobar(m[\"posicion\"] == 0, \"posicion_inicial\")\n"
            "\n"
            "ia.semilla(20260924)\n"
            "s1 = []\n"
            "desde (i = 0; i < 40; i++)\n"
            "    lista.agregar(s1, muestrear(logits, 1.0, 3, 0.95, 1.2, [1, 4, 2]))\n"
            "fin\n"
            "ia.semilla(20260924)\n"
            "iguales = cierto\n"
            "diversos = falso\n"
            "rango = cierto\n"
            "desde (i = 0; i < 40; i++)\n"
            "    v = muestrear(logits, 1.0, 3, 0.95, 1.2, [1, 4, 2])\n"
            "    si v != s1[i]\n"
            "        iguales = falso\n"
            "    fin\n"
            "    si v < 0 || v >= 12\n"
            "        rango = falso\n"
            "    fin\n"
            "    si v != s1[0]\n"
            "        diversos = cierto\n"
            "    fin\n"
            "fin\n"
            "comprobar(iguales, \"determinista\")\n"
            "comprobar(rango, \"rango_tokens\")\n"
            "comprobar(diversos, \"diversidad\")\n"
            "\n"
            "comprobar(avaricioso(logits) == " + std::to_string(refA.greedy) + ", \"avaricioso\")\n"
            "comprobar(por_temperatura(logits, 0.0) == " + std::to_string(refA.greedy) + ", \"por_temperatura_cero\")\n"
            "comprobar(top_k(logits, 1, 1.0) == " + std::to_string(refA.greedy) + ", \"top_k_uno\")\n"
            "comprobar(top_p(logits, 0.0001, 1.0) == " + std::to_string(refA.greedy) + ", \"top_p_minimo\")\n"
            "\n"
            "pen = tensor.desde_lista([5.0, 4.0], \"f64\")\n"
            "comprobar(con_penalizacion(pen, 1.2, [0], 0.0) == 0, \"penalizacion_una_vez\")\n"
            "comprobar(con_penalizacion(pen, 1.2, [0, 0], 0.0) == 0, \"penalizacion_duplicados\")\n"
            "comprobar(con_penalizacion(pen, 3.0, [0], 0.0) == 1, \"penalizacion_fuerte\")\n"
            "comprobar(muestrear(pen, 0.0, 0, 1.0, 1.0, []) == 0, \"sin_penalizacion\")\n"
            "\n"
            "intentar\n"
            "    transformer_forward(m, [], falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_tokens_vacios\")\n"
            "fin\n"
            "intentar\n"
            "    transformer_forward(m, [99], falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_token_fuera\")\n"
            "fin\n"
            "intentar\n"
            "    transformer_forward({\"config\": m[\"config\"]}, [1], falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_modelo_sin_pesos\")\n"
            "fin\n"
            "intentar\n"
            "    transformer_crear({\"vocabulario\": 4})\n"
            "atrapar (e)\n"
            "    escribir(\"error_config_falta\")\n"
            "fin\n"
            "intentar\n"
            "    transformer_crear({\"vocabulario\": 4, \"dimension\": 5, \"cabezas\": 2, \"capas\": 1, \"oculta\": 3, \"longitud_maxima\": 4})\n"
            "atrapar (e)\n"
            "    escribir(\"error_config_cabezas\")\n"
            "fin\n"
            "intentar\n"
            "    transformer_crear({\"vocabulario\": 4, \"dimension\": 4, \"cabezas\": 2, \"capas\": 1, \"oculta\": 3, \"longitud_maxima\": 4, \"normalizacion\": \"otra\"})\n"
            "atrapar (e)\n"
            "    escribir(\"error_config_norm\")\n"
            "fin\n"
            "intentar\n"
            "    transformer_cargar_checkpoint(\"" + rutaCkptAusente + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_ckpt_ausente\")\n"
            "fin\n"
            "intentar\n"
            "    transformer_guardar_checkpoint(m, \"" + rutaRoundtrip + "\", 5)\n"
            "atrapar (e)\n"
            "    escribir(\"error_extra\")\n"
            "fin\n"
            "intentar\n"
            "    transformer_guardar_checkpoint(nulo, \"" + rutaRoundtrip + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_modelo_guardar\")\n"
            "fin\n"
            "intentar\n"
            "    muestrear(logits, -1.0)\n"
            "atrapar (e)\n"
            "    escribir(\"error_temperatura\")\n"
            "fin\n"
            "intentar\n"
            "    top_k(logits, -2)\n"
            "atrapar (e)\n"
            "    escribir(\"error_top_k\")\n"
            "fin\n"
            "intentar\n"
            "    top_p(logits, 0.0)\n"
            "atrapar (e)\n"
            "    escribir(\"error_top_p\")\n"
            "fin\n"
            "intentar\n"
            "    muestrear(logits, 1.0, 0, 1.0, 0.0, [])\n"
            "atrapar (e)\n"
            "    escribir(\"error_penalizacion\")\n"
            "fin\n"
            "intentar\n"
            "    muestrear(logits, 1.0, 0, 1.0, 1.0, [99])\n"
            "atrapar (e)\n"
            "    escribir(\"error_historial\")\n"
            "fin\n"
            "comprobar(m[\"posicion\"] == 0, \"posicion_intacta\")\n"
            "archivo.borrar(\"" + rutaRoundtrip + "\")\n";

        const std::string esperado =
            "ok_posicion_inicial ok_determinista ok_rango_tokens ok_diversidad "
            "ok_avaricioso ok_por_temperatura_cero ok_top_k_uno ok_top_p_minimo "
            "ok_penalizacion_una_vez ok_penalizacion_duplicados "
            "ok_penalizacion_fuerte ok_sin_penalizacion error_tokens_vacios "
            "error_token_fuera error_modelo_sin_pesos error_config_falta "
            "error_config_cabezas error_config_norm error_ckpt_ausente "
            "error_extra error_modelo_guardar error_temperatura error_top_k "
            "error_top_p error_penalizacion error_historial ok_posicion_intacta";

        const harness::CasoTest caso{"ia_transformer_muestreo_errores",
                                     codigo.c_str(), esperado.c_str()};
        h.ejecutar(caso);
    }

    return h.resumen();
}
