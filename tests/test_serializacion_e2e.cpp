// test_serializacion_e2e.cpp — PLAN_IA.md (IA5): librería nativa
// `serializacion` compilada y ejecutada de punta a punta con el binario
// 'latino' real (backend C y variante _llvm registrada por tests/CMakeLists.txt).

#include <iostream>
#include <string>

#include "test_harness.h"

namespace {

std::string escaparRutaLat(const std::string& ruta) {
    std::string r;
    for (char c : ruta) {
        if (c == '\\') r += "\\\\";
        else r += c;
    }
    return r;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 5) {
        std::cerr << "Uso: " << argv[0]
                  << " <compilador> <runtime_dir> <tmp_dir> <datos_dir> [backend c|llvm]\n";
        return 2;
    }
    const char* backend = (argc >= 6) ? argv[5] : "c";
    harness::Harness h(argv[1], argv[2], argv[3], backend);
    const std::string rutaFixture =
        escaparRutaLat(argv[4]) + "/pesos_ejemplo.safetensors";

    // 1. Cargar fixture versionado con F32/F64/I32/I64/F16 y __metadata__.
    {
        std::string codigo =
            "incluir \"serializacion\"\n"
            "incluir \"tensor\"\n"
            "ruta = \"" + rutaFixture + "\"\n"
            "meta = serializacion.metadatos(ruta)\n"
            "p = serializacion.cargar_safetensors(ruta)\n"
            "escribir(meta[\"autor\"])\n"
            "escribir(tensor.leer(p[\"capa1.peso\"], [0, 1]))\n"
            "escribir(tensor.leer(p[\"capa1.sesgo\"], [2]))\n"
            "escribir(tensor.leer(p[\"tokens\"], [2]))\n"
            "escribir(tensor.leer(p[\"posiciones\"], [0]))\n"
            "escribir(tensor.tipo(p[\"media_f16\"]))\n"
            "escribir(tensor.leer(p[\"media_f16\"], [2]))\n";
        harness::CasoTest caso{
            "serializacion_fixture_versionado",
            codigo.c_str(),
            "latino-ia -2.5 2 -30 10000000000 f32 1.5",
        };
        h.ejecutar(caso);
    }

    // 2. Round-trip safetensors de todos los dtypes + vistas no contiguas.
    {
        static const harness::CasoTest caso{
            "serializacion_safetensors_dtypes_y_vistas",
            "incluir \"serializacion\"\n"
            "incluir \"tensor\"\n"
            "incluir \"archivo\"\n"
            "a = tensor.desde_lista([[1, 2, 3], [4, 5, 6]], \"f32\")\n"
            "pesos = {\n"
            "    \"f32\": a,\n"
            "    \"f64\": tensor.desde_lista([1.5, -2.25], \"f64\"),\n"
            "    \"i32\": tensor.desde_lista([-7, 42], \"i32\"),\n"
            "    \"i64\": tensor.desde_lista([5000000000, -5000000000], \"i64\"),\n"
            "    \"transp\": tensor.transponer(a)\n"
            "}\n"
            "serializacion.guardar_safetensors(\"_ser_e2e.safetensors\", pesos, {\"modelo\": \"mlp\", \"paso\": 10})\n"
            "c = serializacion.cargar_safetensors(\"_ser_e2e.safetensors\")\n"
            "m = serializacion.metadatos(\"_ser_e2e.safetensors\")\n"
            "escribir(m[\"modelo\"])\n"
            "escribir(m[\"paso\"])\n"
            "escribir(tensor.leer(c[\"f32\"], [1, 2]))\n"
            "escribir(tensor.leer(c[\"f64\"], [1]))\n"
            "escribir(tensor.leer(c[\"i32\"], [0]))\n"
            "escribir(tensor.leer(c[\"i64\"], [0]))\n"
            "escribir(tensor.forma(c[\"transp\"]))\n"
            "escribir(tensor.leer(c[\"transp\"], [2, 1]))\n"
            "archivo.borrar(\"_ser_e2e.safetensors\")\n",
            "mlp 10 6 -2.25 -7 5000000000 [3, 2] 6",
        };
        h.ejecutar(caso);
    }

    // 3. Round-trip checkpoint con metadatos JSON complejos.
    {
        static const harness::CasoTest caso{
            "serializacion_checkpoint_roundtrip",
            "incluir \"serializacion\"\n"
            "incluir \"tensor\"\n"
            "incluir \"archivo\"\n"
            "w = tensor.desde_lista([[0.5, -1.0], [2.0, 3.5]], \"f64\")\n"
            "estado = {\n"
            "    \"paso\": 100,\n"
            "    \"semilla\": 42,\n"
            "    \"hiperparametros\": {\"lr\": 0.005, \"capas\": [2, 8, 1], \"activo\": cierto}\n"
            "}\n"
            "serializacion.guardar_checkpoint(\"_ser_e2e.ckpt\", {\"w\": w}, estado)\n"
            "ckpt = serializacion.cargar_checkpoint(\"_ser_e2e.ckpt\")\n"
            "escribir(ckpt[\"version\"])\n"
            "escribir(ckpt[\"estado\"][\"paso\"])\n"
            "escribir(ckpt[\"estado\"][\"semilla\"])\n"
            "escribir(ckpt[\"estado\"][\"hiperparametros\"][\"lr\"])\n"
            "escribir(ckpt[\"estado\"][\"hiperparametros\"][\"capas\"][1])\n"
            "escribir(ckpt[\"estado\"][\"hiperparametros\"][\"activo\"])\n"
            "escribir(tensor.leer(ckpt[\"tensores\"][\"w\"], [1, 1]))\n"
            "archivo.borrar(\"_ser_e2e.ckpt\")\n",
            "1 100 42 0.005 8 cierto 3.5",
        };
        h.ejecutar(caso);
    }

    // 4. Archivo corrupto / truncado lanza excepción capturable con intentar/atrapar.
    {
        static const harness::CasoTest caso{
            "serializacion_errores_capturables",
            "incluir \"serializacion\"\n"
            "incluir \"binario\"\n"
            "incluir \"archivo\"\n"
            "b = binario.crear(4)\n"
            "binario.escribir(\"_ser_e2e_bad.safetensors\", b)\n"
            "intentar\n"
            "    serializacion.cargar_safetensors(\"_ser_e2e_bad.safetensors\")\n"
            "atrapar (e)\n"
            "    escribir(\"truncado\")\n"
            "fin\n"
            "intentar\n"
            "    serializacion.cargar_checkpoint(\"_ser_e2e_bad.safetensors\")\n"
            "atrapar (e)\n"
            "    escribir(\"ckpt_malo\")\n"
            "fin\n"
            "intentar\n"
            "    serializacion.cargar_safetensors(\"_no_existe_e2e_ser.safetensors\")\n"
            "atrapar (e)\n"
            "    escribir(\"ausente\")\n"
            "fin\n"
            "archivo.borrar(\"_ser_e2e_bad.safetensors\")\n",
            "truncado ckpt_malo ausente",
        };
        h.ejecutar(caso);
    }

    return h.resumen();
}
