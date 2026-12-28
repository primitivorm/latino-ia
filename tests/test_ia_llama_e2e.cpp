// test_ia_llama_e2e.cpp - PLAN_IA.md (IA10): inferencia de un modelo Llama
// diminuto leido de un GGUF v3 (fixture versionado ejemplos/datos/llama_tiny.gguf)
// compilada y ejecutada de punta a punta con el binario 'latino' real (backend C
// y variante _llvm registrada por tests/CMakeLists.txt).
//
// Contrasta la carga de hiperparametros/pesos/vocabulario GGUF, los logits y la
// generacion greedy contra ejemplos/datos/llama_ref.txt (generado offline por
// tools/referencia_llama.py), la equivalencia de la cache KV incremental con el
// recalculo completo, la tokenizacion/detokenizacion SPM simplificada, el
// muestreo reproducible con ia.semilla y errores capturables con
// intentar/atrapar. Incluye un caso opcional con un modelo real si la variable
// de entorno LATINO_IA10_GGUF apunta a un GGUF compatible (nunca descarga nada).
//
// Uso: <suite> <compilador> <runtime_dir> <tmp_dir> <datos_dir> [c|llvm]

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "test_harness.h"

namespace {

namespace fs = std::filesystem;

std::string escaparRutaLat(const std::string& ruta) {
    std::string r;
    r.reserve(ruta.size() + 8);
    for (char c : ruta) {
        if (c == '\\') r += "\\\\";
        else r += c;
    }
    return r;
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

struct ReferenciaLlama {
    std::string archivo;
    std::string arquitectura;
    int version = 0;
    int alineacion = 0;
    int vocabulario = 0;
    int dimension = 0;
    int cabezas = 0;
    int cabezas_kv = 0;
    int capas = 0;
    int oculta = 0;
    int longitud_maxima = 0;
    int n_rot = 0;
    double base_rope = 0.0;
    double eps = 0.0;
    int bos = -1;
    int eos = -1;
    int greedy = 0;
    std::vector<int> tokens;
    std::vector<double> logits;
    std::vector<int> generacion;
    std::map<std::string, std::vector<int>> tokens_ejemplo;
};

bool leerReferencia(const fs::path& ruta, ReferenciaLlama* ref) {
    std::ifstream entrada(ruta);
    if (!entrada) return false;
    std::string linea;
    while (std::getline(entrada, linea)) {
        if (!linea.empty() && linea.back() == '\r') linea.pop_back();
        if (linea.empty()) continue;
        std::istringstream ss(linea);
        std::string clave;
        ss >> clave;
        if (clave == "modelo") ss >> ref->archivo;
        else if (clave == "version") ss >> ref->version;
        else if (clave == "alineacion") ss >> ref->alineacion;
        else if (clave == "arquitectura") ss >> ref->arquitectura;
        else if (clave == "vocabulario") ss >> ref->vocabulario;
        else if (clave == "dimension") ss >> ref->dimension;
        else if (clave == "cabezas") ss >> ref->cabezas;
        else if (clave == "cabezas_kv") ss >> ref->cabezas_kv;
        else if (clave == "capas") ss >> ref->capas;
        else if (clave == "oculta") ss >> ref->oculta;
        else if (clave == "longitud_maxima") ss >> ref->longitud_maxima;
        else if (clave == "n_rot") ss >> ref->n_rot;
        else if (clave == "base_rope") ss >> ref->base_rope;
        else if (clave == "eps") ss >> ref->eps;
        else if (clave == "bos") ss >> ref->bos;
        else if (clave == "eos") ss >> ref->eos;
        else if (clave == "greedy") ss >> ref->greedy;
        else if (clave == "tokens") {
            int t;
            while (ss >> t) ref->tokens.push_back(t);
        } else if (clave == "logits") {
            double v;
            while (ss >> v) ref->logits.push_back(v);
        } else if (clave == "generacion") {
            int t;
            while (ss >> t) ref->generacion.push_back(t);
        } else if (clave.rfind("token_", 0) == 0) {
            std::vector<int> ids;
            int t;
            while (ss >> t) ids.push_back(t);
            ref->tokens_ejemplo[clave] = ids;
        }
    }
    return true;
}

std::vector<uint8_t> leerBytes(const fs::path& ruta) {
    std::ifstream f(ruta, std::ios::binary | std::ios::ate);
    if (!f) return {};
    std::streamsize n = f.tellg();
    if (n < 0) return {};
    f.seekg(0);
    std::vector<uint8_t> datos((size_t)n);
    if (n > 0) f.read(reinterpret_cast<char*>(datos.data()), n);
    return datos;
}

bool escribirBytes(const fs::path& ruta, const std::vector<uint8_t>& datos) {
    std::ofstream f(ruta, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    if (!datos.empty())
        f.write(reinterpret_cast<const char*>(datos.data()),
                (std::streamsize)datos.size());
    return (bool)f;
}

size_t buscarBytes(const std::vector<uint8_t>& datos, const std::string& aguja) {
    auto it = std::search(datos.begin(), datos.end(), aguja.begin(), aguja.end());
    if (it == datos.end()) return datos.size();
    return (size_t)(it - datos.begin());
}

uint32_t leerU32(const std::vector<uint8_t>& datos, size_t pos) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++)
        v |= (uint32_t)datos[pos + i] << (8 * i);
    return v;
}

void escribirU32(std::vector<uint8_t>& datos, size_t pos, uint32_t v) {
    for (int i = 0; i < 4; i++)
        datos[pos + i] = (uint8_t)(v >> (8 * i));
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
    fs::path dirDatosAbs = fs::absolute(fs::path(argv[4]), ecRaiz);
    if (ecRaiz) dirDatosAbs = fs::path(argv[4]);
    const fs::path dirDatos = dirDatosAbs;
    const fs::path dirTmp = fs::absolute(fs::path(argv[3]));
    const fs::path raiz = dirDatos.parent_path().parent_path();

    const fs::path archivoGguf = dirDatos / "llama_tiny.gguf";
    ReferenciaLlama ref;
    if (!leerReferencia(dirDatos / "llama_ref.txt", &ref)) {
        std::cerr << "[FALLO] no se pudo leer el fixture llama_ref.txt\n";
        return 1;
    }
    if (ref.logits.empty() || (size_t)ref.vocabulario != ref.logits.size() ||
        ref.tokens.empty() || ref.generacion.empty()) {
        std::cerr << "[FALLO] fixture llama_ref.txt incompleto o incoherente\n";
        return 1;
    }

    // Fixtures GGUF malformados derivados del versionado, escritos en el
    // directorio temporal: nunca se modifica ejemplos/datos/llama_tiny.gguf.
    std::vector<uint8_t> bytesGguf = leerBytes(archivoGguf);
    if (bytesGguf.empty()) {
        std::cerr << "[FALLO] no se pudo leer " << archivoGguf << "\n";
        return 1;
    }
    const fs::path rutaGgufBasura = dirTmp / "_ia10_basura.gguf";
    const fs::path rutaGgufTruncado = dirTmp / "_ia10_truncado.gguf";
    const fs::path rutaGgufBadArch = dirTmp / "_ia10_bad_arch.gguf";
    const fs::path rutaGgufMissingMeta = dirTmp / "_ia10_missing_meta.gguf";
    const fs::path rutaGgufBadVocab = dirTmp / "_ia10_bad_vocab.gguf";
    const fs::path rutaGgufAusente = dirTmp / "_ia10_inexistente.gguf";
    {
        const std::string basura = "esto no es un archivo GGUF";
        std::vector<uint8_t> vb(basura.begin(), basura.end());
        if (!escribirBytes(rutaGgufBasura, vb)) return 1;
        std::vector<uint8_t> vt(bytesGguf.begin(),
                                bytesGguf.begin() + std::min<size_t>(bytesGguf.size(), 40));
        if (!escribirBytes(rutaGgufTruncado, vt)) return 1;

        std::vector<uint8_t> badArch = bytesGguf;
        size_t posArch = buscarBytes(badArch, "general.architecture");
        if (posArch == badArch.size() || posArch + 32 + 5 > badArch.size() ||
            leerU32(badArch, posArch + 20) != 8 ||
            buscarBytes(badArch, "llama") == badArch.size()) {
            std::cerr << "[FALLO] no se pudo localizar general.architecture en el fixture\n";
            return 1;
        }
        // Clave (20 bytes) + tipo u32 (4) + largo u64 (8) + "llama" (5).
        size_t posValorArch = buscarBytes(badArch, "general.architecture") + 32;
        if (std::string(badArch.begin() + posValorArch,
                        badArch.begin() + posValorArch + 5) != "llama") {
            std::cerr << "[FALLO] valor inesperado de general.architecture\n";
            return 1;
        }
        const char* otra = "gpt2x";
        for (int i = 0; i < 5; i++) badArch[posValorArch + i] = (uint8_t)otra[i];
        if (!escribirBytes(rutaGgufBadArch, badArch)) return 1;

        std::vector<uint8_t> missingMeta = bytesGguf;
        size_t posVocabKey = buscarBytes(missingMeta, "llama.vocab_size");
        if (posVocabKey == missingMeta.size() || posVocabKey + 16 + 8 > missingMeta.size()) {
            std::cerr << "[FALLO] no se pudo localizar llama.vocab_size en el fixture\n";
            return 1;
        }
        missingMeta[posVocabKey] = (uint8_t)'x';
        if (!escribirBytes(rutaGgufMissingMeta, missingMeta)) return 1;

        std::vector<uint8_t> badVocab = bytesGguf;
        if (leerU32(badVocab, posVocabKey + 16) != 4 ||
            leerU32(badVocab, posVocabKey + 20) != (uint32_t)ref.vocabulario) {
            std::cerr << "[FALLO] formato inesperado de llama.vocab_size\n";
            return 1;
        }
        escribirU32(badVocab, posVocabKey + 20, (uint32_t)ref.vocabulario - 1);
        if (!escribirBytes(rutaGgufBadVocab, badVocab)) return 1;
    }

    const std::string rutaGguf = escaparRutaLat(archivoGguf.string());
    const std::string rutaLlama =
        escaparRutaLat((raiz / "biblioteca" / "ia" / "llama.lat").string());

    const std::string cabeceraComun =
        "incluir \"tensor\"\n"
        "incluir \"ia\"\n"
        "incluir \"mate\"\n"
        "incluir \"dic\"\n"
        "incluir \"lista\"\n"
        "incluir \"archivo\"\n"
        "incluir \"serializacion\"\n"
        "incluir \"" + rutaLlama + "\"\n"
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
        "    es_tensor = tipo(esperado) == \"tensor\"\n"
        "    largo_e = 0\n"
        "    si es_tensor\n"
        "        fe = tensor.forma(esperado)\n"
        "        si fe.longitud() != 1 || f.longitud() != 1 || f[0] != fe[0]\n"
        "            retornar falso\n"
        "        fin\n"
        "        largo_e = fe[0]\n"
        "    sino\n"
        "        si f.longitud() != 1 || f[0] != esperado.longitud()\n"
        "            retornar falso\n"
        "        fin\n"
        "        largo_e = esperado.longitud()\n"
        "    fin\n"
        "    desde (i = 0; i < largo_e; i++)\n"
        "        ev = nulo\n"
        "        si es_tensor\n"
        "            ev = tensor.leer(esperado, [i])\n"
        "        sino\n"
        "            ev = esperado[i]\n"
        "        fin\n"
        "        dif = tensor.leer(real, [i]) - ev\n"
        "        si dif > tol || dif < -tol\n"
        "            retornar falso\n"
        "        fin\n"
        "    fin\n"
        "    retornar cierto\n"
        "fin\n"
        "\n"
        "funcion listas_iguales(a, b)\n"
        "    si tipo(a) != \"lista\" || tipo(b) != \"lista\"\n"
        "        retornar falso\n"
        "    fin\n"
        "    si a.longitud() != b.longitud()\n"
        "        retornar falso\n"
        "    fin\n"
        "    desde (i = 0; i < a.longitud(); i++)\n"
        "        si a[i] != b[i]\n"
        "            retornar falso\n"
        "        fin\n"
        "    fin\n"
        "    retornar cierto\n"
        "fin\n"
        "\n";

    // 1. Carga GGUF, hiperparametros, pesos/cuantizaciones, logits contra la
    //    referencia, cache KV incremental vs recalculo y generacion greedy.
    {
        const std::string codigo =
            cabeceraComun +
            "ruta = \"" + rutaGguf + "\"\n"
            "m = llama_cargar(ruta)\n"
            "c = m[\"config\"]\n"
            "comprobar(c[\"arquitectura\"] == \"llama\", \"arquitectura\")\n"
            "comprobar(c[\"vocabulario\"] == " + std::to_string(ref.vocabulario) + ", \"vocabulario\")\n"
            "comprobar(c[\"dimension\"] == " + std::to_string(ref.dimension) + ", \"dimension\")\n"
            "comprobar(c[\"cabezas\"] == " + std::to_string(ref.cabezas) + ", \"cabezas\")\n"
            "comprobar(c[\"cabezas_kv\"] == " + std::to_string(ref.cabezas_kv) + ", \"cabezas_kv\")\n"
            "comprobar(c[\"dimension_cabeza\"] == " + std::to_string(ref.dimension / ref.cabezas) + ", \"dim_cabeza\")\n"
            "comprobar(c[\"dimension_kv\"] == " + std::to_string(ref.cabezas_kv * (ref.dimension / ref.cabezas)) + ", \"dim_kv\")\n"
            "comprobar(c[\"capas\"] == " + std::to_string(ref.capas) + ", \"capas\")\n"
            "comprobar(c[\"oculta\"] == " + std::to_string(ref.oculta) + ", \"oculta\")\n"
            "comprobar(c[\"longitud_maxima\"] == " + std::to_string(ref.longitud_maxima) + ", \"longitud_maxima\")\n"
            "comprobar(c[\"n_rot\"] == " + std::to_string(ref.n_rot) + ", \"n_rot\")\n"
            "comprobar(c[\"base_rope\"] == " + std::to_string(ref.base_rope) + ", \"base_rope\")\n"
            "comprobar(mate.abs(c[\"eps\"] - " + std::to_string(ref.eps) + ") < 0.000000001, \"eps\")\n"
            "comprobar(c[\"bos\"] == " + std::to_string(ref.bos) + ", \"bos\")\n"
            "comprobar(c[\"eos\"] == " + std::to_string(ref.eos) + ", \"eos\")\n"
            "comprobar(m[\"posicion\"] == 0, \"posicion_inicial\")\n"
            "comprobar(m[\"cache\"].longitud() == " + std::to_string(ref.capas) + ", \"cache_inicial\")\n"
            "comprobar(m[\"cuantizacion\"].longitud() == " + std::to_string(3 + 9 * ref.capas) + ", \"cuantizacion_longitud\")\n"
            "comprobar(m[\"cuantizacion\"][\"token_embd.weight\"] == \"F16\", \"cuant_embd\")\n"
            "comprobar(m[\"cuantizacion\"][\"output.weight\"] == \"Q8_0\", \"cuant_output\")\n"
            "comprobar(m[\"cuantizacion\"][\"blk.0.attn_q.weight\"] == \"Q4_0\", \"cuant_q4\")\n"
            "comprobar(m[\"cuantizacion\"][\"blk.0.attn_output.weight\"] == \"F32\", \"cuant_f32\")\n"
            "comprobar(m[\"cuantizacion\"][\"blk.0.attn_v.weight\"] == \"F16\", \"cuant_f16\")\n"
            "comprobar(m[\"cuantizacion\"][\"blk.1.attn_output.weight\"] == \"Q4_0\", \"cuant_q4_b1\")\n"
            "comprobar(tensor.tipo(m[\"pesos\"][\"token_embd.weight\"]) == \"f32\", \"peso_f32\")\n"
            "forma_e = tensor.forma(m[\"pesos\"][\"token_embd.weight\"])\n"
            "comprobar(forma_e[0] == " + std::to_string(ref.vocabulario) + " && forma_e[1] == " + std::to_string(ref.dimension) + ", \"forma_embd\")\n"
            "forma_k = tensor.forma(m[\"pesos\"][\"blk.0.attn_k.weight\"])\n"
            "comprobar(forma_k[0] == " + std::to_string(ref.cabezas_kv * (ref.dimension / ref.cabezas)) + " && forma_k[1] == " + std::to_string(ref.dimension) + ", \"forma_k\")\n"
            "forma_d = tensor.forma(m[\"pesos\"][\"blk.1.ffn_down.weight\"])\n"
            "comprobar(forma_d[0] == " + std::to_string(ref.dimension) + " && forma_d[1] == " + std::to_string(ref.oculta) + ", \"forma_down\")\n"
            "\n"
            "g = serializacion.cargar_gguf(ruta)\n"
            "comprobar(g[\"version\"] == " + std::to_string(ref.version) + " && g[\"alineacion\"] == " + std::to_string(ref.alineacion) + ", \"gguf_cabecera\")\n"
            "comprobar(g[\"metadatos\"][\"general.architecture\"] == \"llama\", \"gguf_meta_arq\")\n"
            "comprobar(g[\"metadatos\"][\"tokenizer.ggml.tokens\"].longitud() == " + std::to_string(ref.vocabulario) + ", \"gguf_meta_tokens\")\n"
            "comprobar(g[\"tensores\"].longitud() == " + std::to_string(3 + 9 * ref.capas) + ", \"gguf_tensores_total\")\n"
            "\n"
            "prompt = " + listaCodigo(ref.tokens) + "\n"
            "esperados = " + listaCodigo(ref.logits) + "\n"
            "logits = llama_forward(m, prompt)\n"
            "comprobar(tipo(logits) == \"tensor\" && tensor.tipo(logits) == \"f32\", \"logits_tensor_f32\")\n"
            "formaL = tensor.forma(logits)\n"
            "comprobar(formaL.longitud() == 1 && formaL[0] == " + std::to_string(ref.vocabulario) + ", \"logits_forma\")\n"
            "comprobar(logits_cercanos(logits, esperados, 0.0001), \"logits_ref\")\n"
            "comprobar(tensor.argmax(logits) == " + std::to_string(ref.greedy) + ", \"greedy_ref\")\n"
            "comprobar(m[\"posicion\"] == 0, \"forward_sin_cache_no_mueve_posicion\")\n"
            "comprobar(m[\"cache\"].longitud() == " + std::to_string(ref.capas) + ", \"forward_sin_cache_cache_intacta\")\n"
            "\n"
            "logitsTensor = llama_forward(m, tensor.desde_lista(prompt, \"i32\"), falso)\n"
            "comprobar(logits_cercanos(logitsTensor, logits, 0.000000001), \"tokens_tensor_i32\")\n"
            "\n"
            "llama_reiniciar_cache(m)\n"
            "comprobar(m[\"posicion\"] == 0, \"reset_posicion\")\n"
            "llama_forward(m, [1], cierto)\n"
            "llama_forward(m, [262], cierto)\n"
            "l3 = llama_forward(m, [261], cierto)\n"
            "comprobar(m[\"posicion\"] == 3, \"posicion_cache\")\n"
            "comprobar(logits_cercanos(l3, logits, 0.000001), \"cache_equivalente_full\")\n"
            "\n"
            "llama_reiniciar_cache(m)\n"
            "llama_forward(m, [1, 262], cierto)\n"
            "comprobar(m[\"posicion\"] == 2, \"posicion_parcial\")\n"
            "lf = llama_forward(m, prompt, falso)\n"
            "comprobar(m[\"posicion\"] == 2, \"sin_cache_conserva_posicion\")\n"
            "comprobar(logits_cercanos(lf, logits, 0.000000001), \"sin_cache_logits\")\n"
            "l3b = llama_forward(m, [261], cierto)\n"
            "comprobar(m[\"posicion\"] == 3 && logits_cercanos(l3b, logits, 0.000001), \"cache_tras_sin_cache\")\n"
            "\n"
            "llama_reiniciar_cache(m)\n"
            "treinta = []\n"
            "desde (i = 0; i < 30; i++)\n"
            "    lista.agregar(treinta, 0)\n"
            "fin\n"
            "llama_forward(m, treinta, cierto)\n"
            "comprobar(m[\"posicion\"] == 30, \"posicion_30\")\n"
            "intentar\n"
            "    llama_forward(m, [0, 0, 0], cierto)\n"
            "atrapar (e)\n"
            "    escribir(\"error_capacidad\")\n"
            "fin\n"
            "comprobar(m[\"posicion\"] == 30, \"posicion_tras_error_capacidad\")\n"
            "llama_reiniciar_cache(m)\n"
            "\n"
            "gen = llama_generar(m, prompt, 6)\n"
            "comprobar(listas_iguales(gen, " + listaCodigo(ref.generacion) + "), \"generacion_greedy_ref\")\n"
            "comprobar(m[\"posicion\"] == " + std::to_string(ref.generacion.size() - 1) + ", \"posicion_tras_generar\")\n"
            "cero = llama_generar(m, prompt, 0)\n"
            "comprobar(listas_iguales(cero, prompt), \"generar_cero\")\n"
            "larga = llama_generar(m, prompt, 100)\n"
            "comprobar(larga.longitud() == " + std::to_string(ref.longitud_maxima) + ", \"generar_limita_lmax\")\n"
            "comprobar(larga[0] == 1 && larga[1] == 262 && larga[2] == 261, \"generar_larga_prefijo\")\n"
            "r = llama_reiniciar_cache(m)\n"
            "comprobar(tipo(r) == \"dic\" && m[\"posicion\"] == 0, \"reiniciar_devuelve_modelo\")\n";

        const std::string esperado =
            "ok_arquitectura ok_vocabulario ok_dimension ok_cabezas ok_cabezas_kv "
            "ok_dim_cabeza ok_dim_kv ok_capas ok_oculta ok_longitud_maxima "
            "ok_n_rot ok_base_rope ok_eps ok_bos ok_eos ok_posicion_inicial "
            "ok_cache_inicial ok_cuantizacion_longitud ok_cuant_embd ok_cuant_output "
            "ok_cuant_q4 ok_cuant_f32 ok_cuant_f16 ok_cuant_q4_b1 ok_peso_f32 "
            "ok_forma_embd ok_forma_k ok_forma_down ok_gguf_cabecera "
            "ok_gguf_meta_arq ok_gguf_meta_tokens ok_gguf_tensores_total "
            "ok_logits_tensor_f32 ok_logits_forma ok_logits_ref ok_greedy_ref "
            "ok_forward_sin_cache_no_mueve_posicion ok_forward_sin_cache_cache_intacta "
            "ok_tokens_tensor_i32 ok_reset_posicion ok_posicion_cache "
            "ok_cache_equivalente_full ok_posicion_parcial ok_sin_cache_conserva_posicion "
            "ok_sin_cache_logits ok_cache_tras_sin_cache ok_posicion_30 "
            "error_capacidad ok_posicion_tras_error_capacidad ok_generacion_greedy_ref "
            "ok_posicion_tras_generar ok_generar_cero ok_generar_limita_lmax "
            "ok_generar_larga_prefijo ok_reiniciar_devuelve_modelo";

        const harness::CasoTest caso{"ia10_llama_carga_forward_cache",
                                     codigo.c_str(), esperado.c_str()};
        h.ejecutar(caso);
    }

    // 2. Generacion con muestreo reproducible (ia.semilla), top_k/top_p/
    //    penalizacion, limite por longitud_maxima y errores capturables.
    {
        const std::string codigo =
            cabeceraComun +
            "ruta = \"" + rutaGguf + "\"\n"
            "m = llama_cargar(ruta)\n"
            "prompt = " + listaCodigo(ref.tokens) + "\n"
            "gen = llama_generar(m, prompt, 6)\n"
            "comprobar(listas_iguales(gen, " + listaCodigo(ref.generacion) + "), \"generacion_greedy\")\n"
            "\n"
            "ia.semilla(20261010)\n"
            "s1 = llama_generar(m, [1], 10, 0.8, 5, 0.9, 1.1)\n"
            "ia.semilla(20261010)\n"
            "s2 = llama_generar(m, [1], 10, 0.8, 5, 0.9, 1.1)\n"
            "comprobar(listas_iguales(s1, s2), \"muestreo_reproducible\")\n"
            "comprobar(s1.longitud() == 11 && s1[0] == 1, \"muestreo_longitud\")\n"
            "rango = cierto\n"
            "desde (i = 1; i < s1.longitud(); i++)\n"
            "    si s1[i] < 0 || s1[i] >= " + std::to_string(ref.vocabulario) + "\n"
            "        rango = falso\n"
            "    fin\n"
            "fin\n"
            "comprobar(rango, \"muestreo_rango\")\n"
            "ia.semilla(20261010)\n"
            "s3 = llama_generar(m, [1], 10, 0.8, 5, 0.9, 1.1)\n"
            "comprobar(listas_iguales(s1, s3), \"semilla_reinicia\")\n"
            "\n"
            "ia.semilla(7)\n"
            "s4 = llama_generar(m, [1], 10, 0.8, 5, 0.9, 1.1)\n"
            "comprobar(s4.longitud() == 11 && s4[0] == 1, \"otra_semilla_valida\")\n"
            "\n"
            "k1 = llama_generar(m, prompt, 4, 0.9, 1, 1.0, 1.0)\n"
            "g4 = llama_generar(m, prompt, 4, 0.0)\n"
            "comprobar(listas_iguales(k1, g4), \"top_k_uno_greedy\")\n"
            "comprobar(g4.longitud() == 7 && g4[3] == " + std::to_string(ref.greedy) + ", \"greedy_tras_prompt\")\n"
            "\n"
            "ia.semilla(42)\n"
            "p = llama_generar(m, prompt, 4, 1.0, 0, 0.5, 1.5)\n"
            "comprobar(p.longitud() == 7 && p[0] == 1 && p[1] == 262 && p[2] == 261, \"top_p_prompts\")\n"
            "gpen1 = llama_generar(m, prompt, 4, 0.0, 0, 1.0, 5.0)\n"
            "gpen2 = llama_generar(m, prompt, 4, 0.0, 0, 1.0, 5.0)\n"
            "comprobar(listas_iguales(gpen1, gpen2), \"penalizacion_determinista\")\n"
            "comprobar(gpen1.longitud() == 7, \"penalizacion_longitud\")\n"
            "\n"
            "larga = llama_generar(m, [1], 1000, 0.0)\n"
            "comprobar(larga.longitud() == " + std::to_string(ref.longitud_maxima) + ", \"generacion_limita_lmax\")\n"
            "\n"
            "intentar\n"
            "    llama_generar(m, [], 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_generar_vacio\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(m, [264], 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_generar_token\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(m, prompt, -1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_max_negativo\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(m, prompt, 1.5)\n"
            "atrapar (e)\n"
            "    escribir(\"error_max_no_entero\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(m, prompt, 1, -0.1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_temperatura_negativa\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(m, prompt, 1, 0.0, -1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_top_k_negativo\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(m, prompt, 1, 0.0, 1.5)\n"
            "atrapar (e)\n"
            "    escribir(\"error_top_k_no_entero\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(m, prompt, 1, 0.0, 0, 0.0)\n"
            "atrapar (e)\n"
            "    escribir(\"error_top_p_cero\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(m, prompt, 1, 0.0, 0, 1.5)\n"
            "atrapar (e)\n"
            "    escribir(\"error_top_p_mayor\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(m, prompt, 1, 0.0, 0, 1.0, 0.0)\n"
            "atrapar (e)\n"
            "    escribir(\"error_penalizacion\")\n"
            "fin\n"
            "intentar\n"
            "    llama_generar(nulo, prompt, 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_modelo_generar\")\n"
            "fin\n"
            "intentar\n"
            "    grande = []\n"
            "    desde (i = 0; i < " + std::to_string(ref.longitud_maxima + 1) + "; i++)\n"
            "        lista.agregar(grande, 0)\n"
            "    fin\n"
            "    llama_generar(m, grande, 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_generar_lmax\")\n"
            "fin\n"
            "comprobar(cierto, \"fin_generacion\")\n";

        const std::string esperado =
            "ok_generacion_greedy ok_muestreo_reproducible ok_muestreo_longitud "
            "ok_muestreo_rango ok_semilla_reinicia ok_otra_semilla_valida "
            "ok_top_k_uno_greedy ok_greedy_tras_prompt ok_top_p_prompts "
            "ok_penalizacion_determinista ok_penalizacion_longitud "
            "ok_generacion_limita_lmax error_generar_vacio error_generar_token "
            "error_max_negativo error_max_no_entero error_temperatura_negativa "
            "error_top_k_negativo error_top_k_no_entero error_top_p_cero "
            "error_top_p_mayor error_penalizacion error_modelo_generar "
            "error_generar_lmax ok_fin_generacion";

        const harness::CasoTest caso{"ia10_llama_generacion_muestreo",
                                     codigo.c_str(), esperado.c_str()};
        h.ejecutar(caso);
    }

    // 3. Tokenizador SPM simplificado, errores de argumentos/estado y GGUF
    //    malformados derivados del fixture.
    {
        auto tok = [&](const char* clave) {
            auto it = ref.tokens_ejemplo.find(clave);
            if (it == ref.tokens_ejemplo.end()) return std::string("[]");
            return listaCodigo(it->second);
        };
        const std::string codigo =
            cabeceraComun +
            "ruta = \"" + rutaGguf + "\"\n"
            "m = llama_cargar(ruta)\n"
            "comprobar(listas_iguales(llama_tokenizar(m, \"hola mundo\"), " + tok("token_hola") + "), \"token_hola\")\n"
            "comprobar(listas_iguales(llama_tokenizar(m, \"mundo hola\"), " + tok("token_mundo") + "), \"token_mundo\")\n"
            "comprobar(listas_iguales(llama_tokenizar(m, \"hola  mundo\"), " + tok("token_doble") + "), \"token_doble\")\n"
            "comprobar(listas_iguales(llama_tokenizar(m, \"hola!\"), " + tok("token_bytes") + "), \"token_bytes\")\n"
            "comprobar(listas_iguales(llama_tokenizar(m, \" hola\"), " + tok("token_espacio") + "), \"token_espacio\")\n"
            "comprobar(listas_iguales(llama_tokenizar(m, \"caf\xC3\xA9\"), " + tok("token_cafe") + "), \"token_cafe\")\n"
            "comprobar(listas_iguales(llama_tokenizar(m, \"\"), []), \"token_vacio\")\n"
            "\n"
            "comprobar(llama_detokenizar(m, " + tok("token_hola") + ") == \"hola mundo\", \"detok_hola\")\n"
            "comprobar(llama_detokenizar(m, " + tok("token_mundo") + ") == \"mundo hola\", \"detok_mundo\")\n"
            "comprobar(llama_detokenizar(m, " + tok("token_doble") + ") == \"hola  mundo\", \"detok_doble\")\n"
            "comprobar(llama_detokenizar(m, " + tok("token_bytes") + ") == \"hola!\", \"detok_bytes\")\n"
            "comprobar(llama_detokenizar(m, " + tok("token_espacio") + ") == \" hola\", \"detok_espacio\")\n"
            "comprobar(llama_detokenizar(m, " + tok("token_cafe") + ") == \"caf\xC3\xA9\", \"detok_cafe\")\n"
            "comprobar(llama_detokenizar(m, []) == \"\", \"detok_vacio\")\n"
            "comprobar(llama_detokenizar(m, [259]) == \" \", \"detok_espacio_solo\")\n"
            "comprobar(llama_detokenizar(m, [36]) == \"!\", \"detok_byte\")\n"
            "comprobar(llama_detokenizar(m, tensor.desde_lista(" + tok("token_hola") + ", \"i32\")) == \"hola mundo\", \"detok_tensor\")\n"
            "\n"
            "intentar\n"
            "    llama_tokenizar(m, 5)\n"
            "atrapar (e)\n"
            "    escribir(\"error_tokenizar_texto\")\n"
            "fin\n"
            "intentar\n"
            "    llama_tokenizar(nulo, \"hola\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_tokenizar_modelo\")\n"
            "fin\n"
            "intentar\n"
            "    llama_detokenizar(m, [" + std::to_string(ref.vocabulario) + "])\n"
            "atrapar (e)\n"
            "    escribir(\"error_detokenizar_fuera\")\n"
            "fin\n"
            "intentar\n"
            "    llama_detokenizar(m, [3])\n"
            "atrapar (e)\n"
            "    escribir(\"error_detokenizar_nul\")\n"
            "fin\n"
            "intentar\n"
            "    llama_detokenizar(m, [258])\n"
            "atrapar (e)\n"
            "    escribir(\"error_detokenizar_utf8\")\n"
            "fin\n"
            "intentar\n"
            "    llama_detokenizar(nulo, [1])\n"
            "atrapar (e)\n"
            "    escribir(\"error_detokenizar_modelo\")\n"
            "fin\n"
            "\n"
            "intentar\n"
            "    llama_reiniciar_cache(nulo)\n"
            "atrapar (e)\n"
            "    escribir(\"error_reiniciar_modelo\")\n"
            "fin\n"
            "intentar\n"
            "    llama_forward(nulo, [1], falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_forward_modelo\")\n"
            "fin\n"
            "intentar\n"
            "    llama_forward({\"config\": m[\"config\"]}, [1], falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_forward_sin_pesos\")\n"
            "fin\n"
            "intentar\n"
            "    llama_forward(m, [], falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_forward_vacio\")\n"
            "fin\n"
            "intentar\n"
            "    llama_forward(m, [-1], falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_forward_negativo\")\n"
            "fin\n"
            "intentar\n"
            "    llama_forward(m, [" + std::to_string(ref.vocabulario) + "], falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_forward_fuera\")\n"
            "fin\n"
            "intentar\n"
            "    llama_forward(m, [1.5], falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_forward_no_entero\")\n"
            "fin\n"
            "intentar\n"
            "    llama_forward(m, \"hola\", falso)\n"
            "atrapar (e)\n"
            "    escribir(\"error_forward_tipo\")\n"
            "fin\n"
            "m2 = llama_cargar(ruta)\n"
            "m2[\"cache\"] = []\n"
            "intentar\n"
            "    llama_forward(m2, [1], cierto)\n"
            "atrapar (e)\n"
            "    escribir(\"error_cache_capas\")\n"
            "fin\n"
            "m3 = llama_cargar(ruta)\n"
            "m3[\"posicion\"] = -1\n"
            "intentar\n"
            "    llama_forward(m3, [1], cierto)\n"
            "atrapar (e)\n"
            "    escribir(\"error_posicion_invalida\")\n"
            "fin\n"
            "\n"
            "intentar\n"
            "    llama_cargar(\"" + escaparRutaLat(rutaGgufAusente.string()) + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_cargar_ausente\")\n"
            "fin\n"
            "intentar\n"
            "    llama_cargar(\"" + escaparRutaLat(rutaGgufBasura.string()) + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_cargar_basura\")\n"
            "fin\n"
            "intentar\n"
            "    llama_cargar(\"" + escaparRutaLat(rutaGgufTruncado.string()) + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_cargar_truncado\")\n"
            "fin\n"
            "intentar\n"
            "    llama_cargar(\"" + escaparRutaLat(rutaGgufBadArch.string()) + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_cargar_arquitectura\")\n"
            "fin\n"
            "intentar\n"
            "    llama_cargar(\"" + escaparRutaLat(rutaGgufMissingMeta.string()) + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_cargar_meta_falta\")\n"
            "fin\n"
            "intentar\n"
            "    llama_cargar(\"" + escaparRutaLat(rutaGgufBadVocab.string()) + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_cargar_vocab\")\n"
            "fin\n"
            "intentar\n"
            "    llama_cargar(nulo)\n"
            "atrapar (e)\n"
            "    escribir(\"error_cargar_ruta\")\n"
            "fin\n";

        const std::string esperado =
            "ok_token_hola ok_token_mundo ok_token_doble ok_token_bytes "
            "ok_token_espacio ok_token_cafe ok_token_vacio ok_detok_hola "
            "ok_detok_mundo ok_detok_doble ok_detok_bytes ok_detok_espacio "
            "ok_detok_cafe ok_detok_vacio ok_detok_espacio_solo ok_detok_byte "
            "ok_detok_tensor error_tokenizar_texto error_tokenizar_modelo "
            "error_detokenizar_fuera error_detokenizar_nul error_detokenizar_utf8 "
            "error_detokenizar_modelo error_reiniciar_modelo error_forward_modelo "
            "error_forward_sin_pesos error_forward_vacio error_forward_negativo "
            "error_forward_fuera error_forward_no_entero error_forward_tipo "
            "error_cache_capas error_posicion_invalida error_cargar_ausente "
            "error_cargar_basura error_cargar_truncado error_cargar_arquitectura "
            "error_cargar_meta_falta error_cargar_vocab error_cargar_ruta";

        const harness::CasoTest caso{"ia10_llama_tokenizador_errores",
                                     codigo.c_str(), esperado.c_str()};
        h.ejecutar(caso);
    }

    // 4. Opcional: modelo real apuntado por LATINO_IA10_GGUF (nunca se
    //    descarga nada; en CI la variable no esta definida y se omite).
    {
        const char* rutaEnv = std::getenv("LATINO_IA10_GGUF");
        if (rutaEnv && rutaEnv[0] != '\0') {
            const fs::path rutaReal(rutaEnv);
            if (!fs::exists(rutaReal)) {
                std::cerr << "[FALLO] LATINO_IA10_GGUF no existe: " << rutaReal << "\n";
                return 1;
            }
            const std::string codigo =
                cabeceraComun +
                "m = llama_cargar(\"" + escaparRutaLat(rutaReal.string()) + "\")\n"
                "c = m[\"config\"]\n"
                "comprobar(c[\"vocabulario\"] >= 1 && c[\"dimension\"] >= 1 && c[\"capas\"] >= 1, \"real_config\")\n"
                "comprobar(tensor.tipo(m[\"pesos\"][\"token_embd.weight\"]) == \"f32\", \"real_pesos_f32\")\n"
                "comprobar(m[\"cuantizacion\"].longitud() == m[\"pesos\"].longitud(), \"real_cuantizacion\")\n"
                "tok = 0\n"
                "si c[\"bos\"] != nulo\n"
                "    tok = c[\"bos\"]\n"
                "fin\n"
                "logits = llama_forward(m, [tok], falso)\n"
                "comprobar(tensor.forma(logits).longitud() == 1 && tensor.forma(logits)[0] == c[\"vocabulario\"], \"real_forward_forma\")\n"
                "g1 = llama_generar(m, [tok], 2, 0.0)\n"
                "g2 = llama_generar(m, [tok], 2, 0.0)\n"
                "comprobar(listas_iguales(g1, g2) && g1.longitud() == 3, \"real_generacion_determinista\")\n";
            const std::string esperado =
                "ok_real_config ok_real_pesos_f32 ok_real_cuantizacion "
                "ok_real_forward_forma ok_real_generacion_determinista";
            std::cout << "[INFO] LATINO_IA10_GGUF definido: ejecutando caso opcional con "
                      << rutaReal << "\n";
            const harness::CasoTest casoOpcional{"ia10_llama_modelo_real",
                                                 codigo.c_str(), esperado.c_str()};
            h.ejecutar(casoOpcional);
        } else {
            std::cout << "[OMITIDO] caso opcional LATINO_IA10_GGUF no definido\n";
        }
    }

    return h.resumen();
}
