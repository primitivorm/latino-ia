// test_ia_entrenamiento_e2e.cpp - PLAN_IA.md (IA9): entrenamiento de punta a
// punta de un transformer pequeno compilado y ejecutado con el binario
// 'latino' real (backend C y variante _llvm registrada por tests/CMakeLists.txt).
//
// Cubre el Gate G3: perdida inicial reproducible > perdida final, checkpoint
// reanudable con la misma semilla y estado del optimizador, generacion no
// vacia y determinista; ademas comprueba con diferencias finitas que la
// retropropagacion de atencion/embedding/normalizacion coincide con la
// derivada numerica de la perdida.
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

    std::error_code ec;
    std::filesystem::path dirDatos =
        std::filesystem::absolute(std::filesystem::path(argv[4]), ec);
    if (ec) {
        ec.clear();
        dirDatos = argv[4];
    }
    std::filesystem::path dirTmp =
        std::filesystem::absolute(std::filesystem::path(argv[3]), ec);
    if (ec) {
        ec.clear();
        dirTmp = argv[3];
    }
    const std::filesystem::path raiz = dirDatos.parent_path().parent_path();

    const std::string rutaEntrenamiento = escaparRutaLat(
        (raiz / "biblioteca" / "ia" / "entrenamiento.lat").string());
    const std::string rutaCorpusIa9 =
        escaparRutaLat((dirDatos / "corpus_ia9.txt").string());
    const std::string rutaCorpusEs =
        escaparRutaLat((dirDatos / "corpus_es.txt").string());
    const std::string rutaCkpt =
        escaparRutaLat((dirTmp / "_ia9_e2e.ckpt").string());
    const std::string rutaSinExtra =
        escaparRutaLat((dirTmp / "_ia9_sin_extra.ckpt").string());
    const std::string rutaEstadoMalo =
        escaparRutaLat((dirTmp / "_ia9_estado_malo.ckpt").string());
    const std::string rutaTinyCorpus =
        escaparRutaLat((dirTmp / "_ia9_tiny_corpus.txt").string());
    const std::string rutaAusenteCkpt =
        escaparRutaLat((dirTmp / "_ia9_ausente.ckpt").string());
    const std::string rutaAusenteCorpus =
        escaparRutaLat((dirTmp / "_ia9_ausente_corpus.txt").string());

    const std::string cabecera =
        "incluir \"tensor\"\n"
        "incluir \"ia\"\n"
        "incluir \"mate\"\n"
        "incluir \"dic\"\n"
        "incluir \"lista\"\n"
        "incluir \"archivo\"\n"
        "incluir \"serializacion\"\n"
        "incluir \"" + rutaEntrenamiento + "\"\n"
        "\n"
        "funcion comprobar(cond, etiqueta)\n"
        "    si cond\n"
        "        escribir(\"ok_\" .. etiqueta)\n"
        "    sino\n"
        "        escribir(\"fallo_\" .. etiqueta)\n"
        "    fin\n"
        "fin\n"
        "\n";

    // 1. Gate G3 completo: reproducibilidad, descenso de perdida, checkpoint
    //    reanudable (con estado del optimizador), generacion no vacia y
    //    errores capturables de la API de entrenamiento.
    {
        const std::string codigo =
            cabecera +
            "config = {\n"
            "    \"vocabulario\": 300,\n"
            "    \"dimension\": 8,\n"
            "    \"cabezas\": 2,\n"
            "    \"capas\": 1,\n"
            "    \"oculta\": 16,\n"
            "    \"longitud_maxima\": 6,\n"
            "    \"normalizacion\": \"rmsnorm\",\n"
            "    \"activacion\": \"tanh\",\n"
            "    \"tipo\": \"f32\"\n"
            "}\n"
            "s = entrenamiento_preparar(\"" + rutaCorpusIa9 + "\", config, 1234, 0.1, 0.9)\n"
            "s2 = entrenamiento_preparar(\"" + rutaCorpusIa9 + "\", config, 1234, 0.1, 0.9)\n"
            "v0 = entrenamiento_validar(s[\"modelo\"], s[\"parametros\"], s[\"validacion\"])\n"
            "v0b = entrenamiento_validar(s2[\"modelo\"], s2[\"parametros\"], s2[\"validacion\"])\n"
            "comprobar(v0 == v0b, \"inicial_reproducible\")\n"
            "e0 = entrenamiento_epoca(s[\"modelo\"], s[\"parametros\"], s[\"entrenamiento\"], s[\"opciones\"], 0)\n"
            "e0b = entrenamiento_epoca(s2[\"modelo\"], s2[\"parametros\"], s2[\"entrenamiento\"], s2[\"opciones\"], 0)\n"
            "comprobar(e0 == e0b, \"epoca_reproducible\")\n"
            "entrenamiento_epoca(s[\"modelo\"], s[\"parametros\"], s[\"entrenamiento\"], s[\"opciones\"], 1)\n"
            "v1 = entrenamiento_validar(s[\"modelo\"], s[\"parametros\"], s[\"validacion\"])\n"
            "comprobar(v0 > v1, \"perdida_disminuye\")\n"
            "\n"
            "entrenamiento_guardar(s[\"modelo\"], \"" + rutaCkpt + "\", s[\"opciones\"])\n"
            "comprobar(archivo.existe(\"" + rutaCkpt + "\"), \"checkpoint_escrito\")\n"
            "ck = serializacion.cargar_checkpoint(\"" + rutaCkpt + "\")\n"
            "comprobar(ck[\"estado\"][\"extra\"][\"epoca\"] == 2, \"checkpoint_epoca\")\n"
            "comprobar(dic.contiene(ck[\"tensores\"], \"__opt.m.embedding.tokens\"), \"checkpoint_optimizador\")\n"
            "r = entrenamiento_reanudar(\"" + rutaCkpt + "\", \"" + rutaCorpusIa9 + "\")\n"
            "vr = entrenamiento_validar(r[\"modelo\"], r[\"parametros\"], r[\"validacion\"])\n"
            "comprobar(vr == v1, \"reanudacion_reproducible\")\n"
            "comprobar(r[\"opciones\"][\"epoca\"] == 2, \"reanudacion_epoca\")\n"
            "comprobar(r[\"opciones\"][\"paso\"] == s[\"opciones\"][\"paso\"], \"reanudacion_paso\")\n"
            "p_res = entrenamiento_epoca(r[\"modelo\"], r[\"parametros\"], r[\"entrenamiento\"], r[\"opciones\"], 2)\n"
            "p_orig = entrenamiento_epoca(s[\"modelo\"], s[\"parametros\"], s[\"entrenamiento\"], s[\"opciones\"], 2)\n"
            "comprobar(p_res == p_orig, \"continuacion_igual\")\n"
            "comprobar(r[\"opciones\"][\"epoca\"] == 3 && r[\"opciones\"][\"paso\"] == 3 * r[\"entrenamiento\"][\"n\"], \"opciones_avanzan\")\n"
            "comprobar(entrenamiento_validar(r[\"modelo\"], r[\"parametros\"], r[\"validacion\"]) == entrenamiento_validar(s[\"modelo\"], s[\"parametros\"], s[\"validacion\"]), \"validacion_final_igual\")\n"
            "\n"
            "crudo = tokenizador.codificar(r[\"tok\"], \"la luna \")\n"
            "inicio = []\n"
            "desde (i = 0; i < tensor.tamanio(crudo); i++)\n"
            "    lista.agregar(inicio, tensor.leer(crudo, [i]))\n"
            "fin\n"
            "g1 = entrenamiento_generar(r[\"modelo\"], r[\"tok\"], inicio, 8, 0, 0)\n"
            "g2 = entrenamiento_generar(r[\"modelo\"], r[\"tok\"], inicio, 8, 0, 0)\n"
            "comprobar(g1[\"ids\"].longitud() == inicio.longitud() + 8, \"generacion_longitud\")\n"
            "comprobar(g1[\"texto\"] != \"\", \"generacion_texto\")\n"
            "ok_rango = cierto\n"
            "desde (i = inicio.longitud(); i < g1[\"ids\"].longitud(); i++)\n"
            "    v = g1[\"ids\"][i]\n"
            "    si v < 0 || v >= tokenizador.vocabulario(r[\"tok\"])\n"
            "        ok_rango = falso\n"
            "    fin\n"
            "fin\n"
            "comprobar(ok_rango, \"generacion_rango\")\n"
            "comprobar(acadena(g1[\"ids\"]) == acadena(g2[\"ids\"]), \"generacion_determinista\")\n"
            "m1 = entrenamiento_generar(r[\"modelo\"], r[\"tok\"], inicio, 5, 42, 1.0)\n"
            "m2 = entrenamiento_generar(r[\"modelo\"], r[\"tok\"], inicio, 5, 42, 1.0)\n"
            "comprobar(acadena(m1[\"ids\"]) == acadena(m2[\"ids\"]), \"muestreo_determinista\")\n"
            "g3 = entrenamiento_generar(r[\"modelo\"], r[\"tok\"], [255], 2, 0, 0)\n"
            "comprobar(g3[\"ids\"].longitud() == 3 && tipo(g3[\"texto\"]) == \"cadena\", \"generacion_bytes_crudos\")\n"
            "g4 = entrenamiento_generar(r[\"modelo\"], r[\"tok\"], [32, 33, 34, 35, 36, 37, 38, 39], 3, 0, 0)\n"
            "comprobar(g4[\"ids\"].longitud() == 11, \"generacion_contexto_largo\")\n"
            "\n"
            "intentar\n"
            "    entrenamiento_reanudar(\"" + rutaAusenteCkpt + "\", \"" + rutaCorpusIa9 + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_ckpt_ausente\")\n"
            "fin\n"
            "serializacion.guardar_checkpoint(\"" + rutaEstadoMalo + "\", r[\"modelo\"][\"pesos\"], {\"otro\": 1})\n"
            "intentar\n"
            "    entrenamiento_cargar(\"" + rutaEstadoMalo + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_estado_sin_config\")\n"
            "fin\n"
            "transformer_guardar_checkpoint(r[\"modelo\"], \"" + rutaSinExtra + "\")\n"
            "intentar\n"
            "    entrenamiento_reanudar(\"" + rutaSinExtra + "\", \"" + rutaCorpusIa9 + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_extra_ausente\")\n"
            "fin\n"
            "archivo.escribir(\"" + rutaTinyCorpus + "\", \"abc\")\n"
            "intentar\n"
            "    entrenamiento_reanudar(\"" + rutaCkpt + "\", \"" + rutaTinyCorpus + "\")\n"
            "atrapar (e)\n"
            "    escribir(\"error_corpus_distinto\")\n"
            "fin\n"
            "archivo.borrar(\"" + rutaTinyCorpus + "\")\n"
            "intentar\n"
            "    entrenamiento_preparar(\"" + rutaAusenteCorpus + "\", config, 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_corpus_ausente\")\n"
            "fin\n"
            "intentar\n"
            "    entrenamiento_preparar(\"" + rutaCorpusIa9 + "\", {\"vocabulario\": 300}, 1)\n"
            "atrapar (e)\n"
            "    escribir(\"error_config_invalida\")\n"
            "fin\n"
            "intentar\n"
            "    entrenamiento_generar(r[\"modelo\"], r[\"tok\"], [], 3, 0, 0)\n"
            "atrapar (e)\n"
            "    escribir(\"error_generar_vacio\")\n"
            "fin\n"
            "intentar\n"
            "    entrenamiento_forward(r[\"modelo\"], r[\"parametros\"], [32, 33, 34, 35, 36, 37, 38], tensor.desde_lista([32, 33, 34, 35, 36, 37], \"i32\"))\n"
            "atrapar (e)\n"
            "    escribir(\"error_forward_largo\")\n"
            "fin\n"
            "intentar\n"
            "    entrenamiento_guardar(5, \"" + rutaEstadoMalo + "\", r[\"opciones\"])\n"
            "atrapar (e)\n"
            "    escribir(\"error_guardar_modelo\")\n"
            "fin\n"
            "archivo.borrar(\"" + rutaCkpt + "\")\n"
            "archivo.borrar(\"" + rutaSinExtra + "\")\n"
            "archivo.borrar(\"" + rutaEstadoMalo + "\")\n";

        const std::string esperado =
            "ok_inicial_reproducible ok_epoca_reproducible ok_perdida_disminuye "
            "ok_checkpoint_escrito ok_checkpoint_epoca ok_checkpoint_optimizador "
            "ok_reanudacion_reproducible ok_reanudacion_epoca ok_reanudacion_paso "
            "ok_continuacion_igual ok_opciones_avanzan ok_validacion_final_igual "
            "ok_generacion_longitud ok_generacion_texto ok_generacion_rango "
            "ok_generacion_determinista ok_muestreo_determinista "
            "ok_generacion_bytes_crudos ok_generacion_contexto_largo "
            "error_ckpt_ausente error_estado_sin_config error_extra_ausente "
            "error_corpus_distinto error_corpus_ausente error_config_invalida "
            "error_generar_vacio error_forward_largo error_guardar_modelo";

        const harness::CasoTest caso{"ia9_entrenamiento_g3", codigo.c_str(),
                                     esperado.c_str()};
        h.ejecutar(caso);
    }

    // 2. Retropropagacion a traves de embeddings, atencion, LayerNorm afines
    //    y MLP: todos los parametros reciben gradiente y varios de ellos
    //    coinciden con diferencias finitas centrales de la perdida (f64).
    {
        const std::string codigo =
            cabecera +
            "funcion verificar_grad(modelo, parametros, lote, clave, indices, eps, tol)\n"
            "    p = parametros[\"variables\"][clave]\n"
            "    g = p[\"gradiente\"]\n"
            "    si g == nulo\n"
            "        retornar falso\n"
            "    fin\n"
            "    real = tensor.leer(g, indices)\n"
            "    t = modelo[\"pesos\"][clave]\n"
            "    orig = tensor.leer(t, indices)\n"
            "    tensor.escribir(t, indices, orig + eps)\n"
            "    lp = entrenamiento_perdida(modelo, parametros, lote)\n"
            "    tensor.escribir(t, indices, orig - eps)\n"
            "    lm = entrenamiento_perdida(modelo, parametros, lote)\n"
            "    tensor.escribir(t, indices, orig)\n"
            "    num = (lp - lm) / (2 * eps)\n"
            "    retornar mate.abs(real - num) <= tol * (mate.abs(real) + mate.abs(num)) + 0.000000000001\n"
            "fin\n"
            "\n"
            "config = {\n"
            "    \"vocabulario\": 300,\n"
            "    \"dimension\": 4,\n"
            "    \"cabezas\": 2,\n"
            "    \"capas\": 1,\n"
            "    \"oculta\": 8,\n"
            "    \"longitud_maxima\": 4,\n"
            "    \"normalizacion\": \"layernorm\",\n"
            "    \"activacion\": \"tanh\",\n"
            "    \"tipo\": \"f64\"\n"
            "}\n"
            "s = entrenamiento_preparar(\"" + rutaCorpusEs + "\", config, 7, 0.1, 0)\n"
            "lote = datos_lote(s[\"entrenamiento\"], [0])\n"
            "tokens = []\n"
            "desde (j = 0; j < lote[\"longitud\"]; j++)\n"
            "    lista.agregar(tokens, tensor.leer(lote[\"x\"], [0, j]))\n"
            "fin\n"
            "objetivos = tensor.remodelar(tensor.rebanar(lote[\"y\"], 0, 0, 1), [lote[\"longitud\"]])\n"
            "salida = entrenamiento_forward(s[\"modelo\"], s[\"parametros\"], tokens, objetivos)\n"
            "loss0 = tensor.leer(salida[\"perdida\"][\"valor\"], [0])\n"
            "comprobar(tipo(loss0) == \"numero\" && loss0 > 0, \"perdida_escalar_finita\")\n"
            "retropropagar(salida[\"perdida\"])\n"
            "vars = s[\"parametros\"][\"variables\"]\n"
            "claves_p = dic.llaves(vars)\n"
            "todos = cierto\n"
            "desde (i = 0; i < claves_p.longitud(); i++)\n"
            "    si vars[claves_p[i]][\"gradiente\"] == nulo\n"
            "        todos = falso\n"
            "    fin\n"
            "fin\n"
            "comprobar(todos, \"gradientes_todos_parametros\")\n"
            "comprobar(verificar_grad(s[\"modelo\"], s[\"parametros\"], lote, \"embedding.tokens\", [tokens[0], 0], 0.000001, 0.0001), \"grad_embedding_tokens\")\n"
            "comprobar(verificar_grad(s[\"modelo\"], s[\"parametros\"], lote, \"embedding.posicion\", [1, 0], 0.000001, 0.0001), \"grad_embedding_posicion\")\n"
            "comprobar(verificar_grad(s[\"modelo\"], s[\"parametros\"], lote, \"capas.0.norm1.peso\", [0], 0.000001, 0.0001), \"grad_norm1_peso\")\n"
            "comprobar(verificar_grad(s[\"modelo\"], s[\"parametros\"], lote, \"capas.0.atencion.q\", [1, 0], 0.000001, 0.0001), \"grad_atencion_q\")\n"
            "comprobar(verificar_grad(s[\"modelo\"], s[\"parametros\"], lote, \"capas.0.mlp.w1\", [1, 2], 0.000001, 0.0001), \"grad_mlp_w1\")\n"
            "comprobar(verificar_grad(s[\"modelo\"], s[\"parametros\"], lote, \"cabeza.peso\", [0, 0], 0.000001, 0.0001), \"grad_cabeza\")\n";

        const std::string esperado =
            "ok_perdida_escalar_finita ok_gradientes_todos_parametros "
            "ok_grad_embedding_tokens ok_grad_embedding_posicion "
            "ok_grad_norm1_peso ok_grad_atencion_q ok_grad_mlp_w1 "
            "ok_grad_cabeza";

        const harness::CasoTest caso{"ia9_gradientes_autodif", codigo.c_str(),
                                     esperado.c_str()};
        h.ejecutar(caso);
    }

    return h.resumen();
}
