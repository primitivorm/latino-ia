// test_ia_datos_e2e.cpp — PLAN_IA.md (IA7): datos.lat + tokenizador nativo
// compilados y ejecutados de punta a punta con el binario 'latino' real
// (backend C y variante _llvm registrada por tests/CMakeLists.txt).
//
// Uso: <suite> <compilador> <runtime_dir> <tmp_dir> <datos_dir> [c|llvm]

#include <filesystem>
#include <iostream>
#include <string>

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

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 6) {
        std::cerr << "Uso: " << argv[0]
                  << " <compilador> <runtime_dir> <tmp_dir> <datos_dir> [backend c|llvm]\n";
        return 2;
    }
    const char* backend = (argc >= 7) ? argv[6] : "c";
    harness::Harness h(argv[1], argv[2], argv[3], backend);

    const std::filesystem::path dirDatos(argv[4]);
    const std::filesystem::path dirTmp(argv[3]);
    const std::filesystem::path raiz = dirDatos.parent_path().parent_path();
    const std::string rutaDatosLat =
        escaparRutaLat((raiz / "biblioteca" / "ia" / "datos.lat").string());
    const std::string rutaCorpus =
        escaparRutaLat((dirDatos / "corpus_es.txt").string());
    const std::string rutaTok =
        escaparRutaLat((dirTmp / "_ia7_e2e.ltok").string());
    const std::string rutaTokAusente =
        escaparRutaLat((dirTmp / "_ia7_e2e_ausente.ltok").string());
    const std::string rutaCorpusAusente =
        escaparRutaLat((dirTmp / "_ia7_e2e_sin_corpus.txt").string());

    // 1. Flujo completo con el corpus UTF-8 versionado (acentos/emoji):
    //    entrenar, codificar/decodificar, guardar/cargar, especial, NUL,
    //    ventanas (x, y), lote, barajado determinista, división y estadísticas;
    //    además errores capturables con intentar/atrapar.
    {
        const std::string codigo =
            "incluir \"cadena\"\n"
            "incluir \"tensor\"\n"
            "incluir \"ia\"\n"
            "incluir \"mate\"\n"
            "incluir \"binario\"\n"
            "incluir \"archivo\"\n"
            "incluir \"tokenizador\"\n"
            "incluir \"" + rutaDatosLat + "\"\n"
            "\n"
            "funcion comprobar(cond, etiqueta)\n"
            "    si cond\n"
            "        escribir(\"ok_\" .. etiqueta)\n"
            "    sino\n"
            "        escribir(\"fallo_\" .. etiqueta)\n"
            "    fin\n"
            "fin\n"
            "\n"
            "corpus = datos_leer_corpus(\"" + rutaCorpus + "\")\n"
            "comprobar(cadena.longitud(corpus) > 50, \"corpus\")\n"
            "tok = tokenizador.entrenar(corpus, 300)\n"
            "v = tokenizador.vocabulario(tok)\n"
            "comprobar(v > 256 && v <= 300, \"entrenar\")\n"
            "ids = datos_tokenizar(tok, corpus)\n"
            "comprobar(tensor.tipo(ids) == \"i32\" && tensor.grado(ids) == 1, \"ids\")\n"
            "comprobar(tensor.tamanio(ids) < cadena.longitud(corpus), \"compresion\")\n"
            "comprobar(tokenizador.decodificar(tok, ids) == corpus, \"roundtrip\")\n"
            "\n"
            "ruta = \"" + rutaTok + "\"\n"
            "tokenizador.guardar(tok, ruta)\n"
            "recargado = tokenizador.cargar(ruta)\n"
            "comprobar(tokenizador.vocabulario(recargado) == v, \"recarga\")\n"
            "ids_rec = tokenizador.codificar(recargado, corpus)\n"
            "comprobar(tokenizador.decodificar(recargado, ids_rec) == corpus, \"roundtrip_recarga\")\n"
            "tok2 = tokenizador.agregar_especial(recargado, \"<eos>\")\n"
            "comprobar(tokenizador.vocabulario(tok2) == v + 1, \"especial_vocab\")\n"
            "comprobar(tokenizador.tokens_especiales(tok2).longitud() == 1, \"especial_lista\")\n"
            "con_esp = tokenizador.codificar(tok2, \"hola <eos> mundo\")\n"
            "comprobar(tokenizador.decodificar(tok2, con_esp) == \"hola <eos> mundo\", \"especial_roundtrip\")\n"
            "\n"
            "raw = binario.crear(6)\n"
            "binario.escribir_u8(raw, 0, 104)\n"
            "binario.escribir_u8(raw, 2, 195)\n"
            "binario.escribir_u8(raw, 3, 169)\n"
            "binario.escribir_u8(raw, 4, 122)\n"
            "idsb = tokenizador.codificar_bytes(recargado, raw)\n"
            "decb = tokenizador.decodificar_bytes(recargado, idsb)\n"
            "iguales = binario.tamanio(decb) == 6\n"
            "si iguales\n"
            "    desde (i = 0; i < 6; i++)\n"
            "        si binario.leer_u8(decb, i) != binario.leer_u8(raw, i)\n"
            "            iguales = falso\n"
            "        fin\n"
            "    fin\n"
            "fin\n"
            "comprobar(iguales, \"bytes_nul\")\n"
            "\n"
            "ds = datos_ventanas(ids, 4)\n"
            "n = tensor.tamanio(ids) - 4\n"
            "comprobar(ds[\"n\"] == n && ds[\"longitud\"] == 4, \"ventanas_ds\")\n"
            "fx = tensor.forma(ds[\"x\"])\n"
            "fy = tensor.forma(ds[\"y\"])\n"
            "comprobar(fx[0] == n && fx[1] == 4 && fy[0] == n && fy[1] == 4, \"ventanas_formas\")\n"
            "comprobar(tensor.leer(ds[\"x\"], [0, 0]) == tensor.leer(ids, [0]), \"ventanas_x\")\n"
            "comprobar(tensor.leer(ds[\"y\"], [0, 0]) == tensor.leer(ids, [1]), \"ventanas_y\")\n"
            "comprobar(tensor.leer(ds[\"x\"], [0, 1]) == tensor.leer(ds[\"y\"], [0, 0]), \"ventanas_desplazamiento\")\n"
            "\n"
            "ult = ds[\"n\"] - 1\n"
            "lote = datos_lote(ds, [ult, 0])\n"
            "fl = tensor.forma(lote[\"x\"])\n"
            "comprobar(lote[\"n\"] == 2 && fl[0] == 2 && fl[1] == 4, \"lote_forma\")\n"
            "comprobar(tensor.leer(lote[\"x\"], [0, 3]) == tensor.leer(ds[\"x\"], [ult, 3]) && tensor.leer(lote[\"y\"], [1, 2]) == tensor.leer(ds[\"y\"], [0, 2]), \"lote_valores\")\n"
            "\n"
            "b1 = datos_barajar(ds, 42)\n"
            "b2 = datos_barajar(ds, 42)\n"
            "o1 = b1[\"orden\"]\n"
            "o2 = b2[\"orden\"]\n"
            "comprobar(o1.longitud() == ds[\"n\"] && o1[0] == o2[0] && o1[1] == o2[1] && o1[o1.longitud() - 1] == o2[o2.longitud() - 1], \"barajar_determinista\")\n"
            "comprobar(tensor.leer(b1[\"x\"], [0, 0]) == tensor.leer(ds[\"x\"], [o1[0], 0]), \"barajar_filas\")\n"
            "\n"
            "div = datos_dividir(ds, 0.7, 7)\n"
            "n_ent = mate.piso(ds[\"n\"] * 0.7)\n"
            "comprobar(div[\"n_entrenamiento\"] == n_ent && div[\"n_validacion\"] == ds[\"n\"] - n_ent, \"dividir_conteos\")\n"
            "fe = tensor.forma(div[\"entrenamiento\"][\"x\"])\n"
            "fv = tensor.forma(div[\"validacion\"][\"x\"])\n"
            "comprobar(fe[0] == n_ent && fe[1] == 4 && fv[0] == ds[\"n\"] - n_ent && fv[1] == 4, \"dividir_formas\")\n"
            "comprobar(tensor.leer(div[\"entrenamiento\"][\"x\"], [0, 0]) == tensor.leer(ds[\"x\"], [div[\"orden\"][0], 0]), \"dividir_filas\")\n"
            "comprobar(tensor.leer(div[\"validacion\"][\"x\"], [0, 3]) == tensor.leer(ds[\"x\"], [div[\"orden\"][n_ent], 3]), \"dividir_val\")\n"
            "\n"
            "est = datos_estadisticas(ds)\n"
            "comprobar(est[\"ejemplos\"] == ds[\"n\"] && est[\"longitud\"] == 4 && est[\"tokens\"] == ds[\"n\"] * 4 && est[\"min\"] <= est[\"media\"] && est[\"media\"] <= est[\"max\"] && est[\"vocabulario\"] >= 1, \"estadisticas\")\n"
            "\n"
            "intentar\n"
            "    datos_ventanas([1, 2], 3)\n"
            "atrapar (e)\n"
            "    escribir(\"error_ventanas\")\n"
            "fin\n"
            "intentar\n"
            "    datos_lote(ds, [ds[\"n\"]])\n"
            "atrapar (e)\n"
            "    escribir(\"error_lote\")\n"
            "fin\n"
            "intentar\n"
            "    datos_dividir(ds, 1.5, 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_dividir\")\n"
            "fin\n"
            "intentar\n"
            "    datos_barajar(123, 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_barajar\")\n"
            "fin\n"
            "intentar\n"
            "    datos_leer_corpus(\"" + rutaCorpusAusente + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_corpus\")\n"
            "fin\n"
            "intentar\n"
            "    tokenizador.decodificar(recargado, [999999])\n"
            "atrapar (e)\n"
            "    escribir(\"error_decodificar\")\n"
            "fin\n"
            "intentar\n"
            "    tokenizador.cargar(\"" + rutaTokAusente + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_cargar\")\n"
            "fin\n"
            "intentar\n"
            "    tokenizador.codificar(recargado, 5)\n"
            "atrapar (e)\n"
            "    escribir(\"error_codificar\")\n"
            "fin\n"
            "archivo.borrar(ruta)\n";

        const std::string esperado =
            "ok_corpus ok_entrenar ok_ids ok_compresion ok_roundtrip "
            "ok_recarga ok_roundtrip_recarga ok_especial_vocab "
            "ok_especial_lista ok_especial_roundtrip ok_bytes_nul "
            "ok_ventanas_ds ok_ventanas_formas ok_ventanas_x ok_ventanas_y "
            "ok_ventanas_desplazamiento ok_lote_forma ok_lote_valores "
            "ok_barajar_determinista ok_barajar_filas ok_dividir_conteos "
            "ok_dividir_formas ok_dividir_filas ok_dividir_val "
            "ok_estadisticas error_ventanas error_lote error_dividir "
            "error_barajar error_corpus error_decodificar error_cargar "
            "error_codificar";

        const harness::CasoTest caso{"ia_datos_flujo_corpus", codigo.c_str(),
                                     esperado.c_str()};
        h.ejecutar(caso);
    }

    // 2. Ventanas, lote, barajado, división y estadísticas exactas sobre una
    //    secuencia explícita, más validaciones capturables.
    {
        const std::string codigo =
            "incluir \"tensor\"\n"
            "incluir \"ia\"\n"
            "incluir \"mate\"\n"
            "incluir \"binario\"\n"
            "incluir \"tokenizador\"\n"
            "incluir \"" + rutaDatosLat + "\"\n"
            "\n"
            "funcion comprobar(cond, etiqueta)\n"
            "    si cond\n"
            "        escribir(\"ok_\" .. etiqueta)\n"
            "    sino\n"
            "        escribir(\"fallo_\" .. etiqueta)\n"
            "    fin\n"
            "fin\n"
            "\n"
            "ds = datos_ventanas([10, 11, 12, 13, 14, 15], 3)\n"
            "comprobar(ds[\"n\"] == 3 && ds[\"longitud\"] == 3, \"ventanas_ds\")\n"
            "fx = tensor.forma(ds[\"x\"])\n"
            "fy = tensor.forma(ds[\"y\"])\n"
            "comprobar(fx[0] == 3 && fx[1] == 3 && fy[0] == 3 && fy[1] == 3, \"formas\")\n"
            "comprobar(tensor.leer(ds[\"x\"], [0, 0]) == 10 && tensor.leer(ds[\"x\"], [0, 1]) == 11 && tensor.leer(ds[\"x\"], [0, 2]) == 12, \"x0\")\n"
            "comprobar(tensor.leer(ds[\"y\"], [0, 0]) == 11 && tensor.leer(ds[\"y\"], [0, 1]) == 12 && tensor.leer(ds[\"y\"], [0, 2]) == 13, \"y0\")\n"
            "comprobar(tensor.leer(ds[\"x\"], [2, 0]) == 12 && tensor.leer(ds[\"y\"], [2, 2]) == 15, \"ultima\")\n"
            "\n"
            "lote = datos_lote(ds, [2, 0])\n"
            "fl = tensor.forma(lote[\"x\"])\n"
            "comprobar(fl[0] == 2 && fl[1] == 3, \"lote_forma\")\n"
            "comprobar(tensor.leer(lote[\"x\"], [0, 2]) == 14 && tensor.leer(lote[\"x\"], [1, 0]) == 10 && tensor.leer(lote[\"y\"], [1, 2]) == 13, \"lote_valores\")\n"
            "\n"
            "b1 = datos_barajar(ds, 42)\n"
            "b2 = datos_barajar(ds, 42)\n"
            "o = b1[\"orden\"]\n"
            "o2 = b2[\"orden\"]\n"
            "comprobar(o.longitud() == 3 && o[0] == o2[0] && o[1] == o2[1] && o[2] == o2[2], \"barajar_determinista\")\n"
            "comprobar(o[0] >= 0 && o[0] < 3 && o[1] >= 0 && o[1] < 3 && o[2] >= 0 && o[2] < 3 && o[0] != o[1] && o[0] != o[2] && o[1] != o[2], \"barajar_permutacion\")\n"
            "comprobar(tensor.leer(b1[\"x\"], [0, 0]) == tensor.leer(ds[\"x\"], [o[0], 0]), \"barajar_filas\")\n"
            "\n"
            "div = datos_dividir(ds, 0.67, 7)\n"
            "comprobar(div[\"n_entrenamiento\"] == 2 && div[\"n_validacion\"] == 1, \"dividir_conteos\")\n"
            "fe = tensor.forma(div[\"entrenamiento\"][\"x\"])\n"
            "fv = tensor.forma(div[\"validacion\"][\"x\"])\n"
            "comprobar(fe[0] == 2 && fe[1] == 3 && fv[0] == 1 && fv[1] == 3, \"dividir_formas\")\n"
            "comprobar(tensor.leer(div[\"entrenamiento\"][\"x\"], [1, 2]) == tensor.leer(ds[\"x\"], [div[\"orden\"][1], 2]), \"dividir_filas\")\n"
            "\n"
            "est = datos_estadisticas(ds)\n"
            "comprobar(est[\"ejemplos\"] == 3 && est[\"longitud\"] == 3 && est[\"tokens\"] == 9 && est[\"min\"] == 10 && est[\"max\"] == 14 && est[\"media\"] == 12 && est[\"vocabulario\"] == 5, \"estadisticas\")\n"
            "\n"
            "intentar\n"
            "    datos_ventanas([1, 2], 3)\n"
            "atrapar (e)\n"
            "    escribir(\"error_ventanas_cortas\")\n"
            "fin\n"
            "intentar\n"
            "    datos_ventanas(\"abc\", 3)\n"
            "atrapar (e)\n"
            "    escribir(\"error_ventanas_tipo\")\n"
            "fin\n"
            "intentar\n"
            "    datos_lote(ds, [3])\n"
            "atrapar (e)\n"
            "    escribir(\"error_lote_rango\")\n"
            "fin\n"
            "intentar\n"
            "    datos_dividir(ds, 1.5, 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_dividir_proporcion\")\n"
            "fin\n"
            "intentar\n"
            "    datos_dividir(ds, mate.nan(), 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_dividir_nan\")\n"
            "fin\n"
            "intentar\n"
            "    datos_estadisticas({\"x\": tensor.crear([0], \"i32\"), \"n\": 0, \"longitud\": 0})\n"
            "atrapar (e)\n"
            "    escribir(\"error_estadisticas_vacio\")\n"
            "fin\n";

        const std::string esperado =
            "ok_ventanas_ds ok_formas ok_x0 ok_y0 ok_ultima ok_lote_forma "
            "ok_lote_valores ok_barajar_determinista ok_barajar_permutacion "
            "ok_barajar_filas ok_dividir_conteos ok_dividir_formas "
            "ok_dividir_filas ok_estadisticas error_ventanas_cortas "
            "error_ventanas_tipo error_lote_rango error_dividir_proporcion "
            "error_dividir_nan error_estadisticas_vacio";

        const harness::CasoTest caso{"ia_datos_ventanas_exactas",
                                     codigo.c_str(), esperado.c_str()};
        h.ejecutar(caso);
    }

    return h.resumen();
}
