// test_ia_base_e2e.cpp — PLAN_IA.md (IA1): errores capturables lanzados desde
// una librería nativa nueva (ia.semilla), compilados y ejecutados de punta a
// punta con el binario 'latino' real (backend C y variante _llvm registrada
// por tests/CMakeLists.txt vía add_suite20).

#include "test_harness.h"

static const harness::CasoTest CASOS[] = {
    {
        "ia_error_capturable",
        "incluir \"ia\"\n"
        "intentar\n"
        "    ia.semilla(-1)\n"
        "atrapar (e)\n"
        "    escribir(\"Capturado: \" .. e)\n"
        "fin\n"
        "ia.semilla(42)\n"
        "escribir(\"listo\")\n",
        "Capturado: ia.semilla: no se admiten valores negativos listo",
    },
    {
        "ia_error_fraccionario",
        "incluir \"ia\"\n"
        "intentar\n"
        "    ia.semilla(1.5)\n"
        "atrapar (e)\n"
        "    escribir(\"atrapado\")\n"
        "fin\n"
        "escribir(\"sigue\")\n",
        "atrapado sigue",
    },
};

int main(int argc, char* argv[]) {
    return harness::ejecutar_main(argc, argv, CASOS, std::size(CASOS));
}
