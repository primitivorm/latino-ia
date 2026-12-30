// test_carga_selectiva_e2e.cpp — PLAN_IA.md (IA4):
//
// Demuestra con el binario 'latino' real que la compilación es selectiva:
// se copia el runtime a un directorio temporal y se sabotea runtime/libs/tensor.c
// con `#error`. Un programa sin librerías (hola.lat) debe compilar y ejecutar
// igual (nunca se compila tensor.c), mientras que uno que usa `tensor` debe
// fallar el enlace al intentar compilar el tensor.c saboteado.
//
// Uso:
//   test_carga_selectiva_e2e <ruta_latino> <runtime_dir> <dir_temporal> [backend]

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "test_harness.h"

namespace fs = std::filesystem;

static int g_checks = 0;
static int g_fallos = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_fallos;                                                        \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                      \
    } while (0)

static bool escribir(const fs::path& ruta, const std::string& contenido) {
    std::ofstream f(ruta, std::ios::binary);
    if (!f) return false;
    f << contenido;
    return static_cast<bool>(f);
}

int main(int argc, char* argv[]) {
    if (argc < 4) {
        std::cerr << "Uso: " << argv[0]
                  << " <compilador> <runtime_dir> <temp_dir> [backend]\n";
        return 2;
    }
    const std::string latino = argv[1];
    const fs::path runtime = argv[2];
    const fs::path tmp = argv[3];
    const std::string backend = (argc >= 5) ? argv[4] : "c";

    std::error_code ec;
    const fs::path runtimeSaboteado = tmp / ("runtime_sin_tensor_" + backend);
    fs::remove_all(runtimeSaboteado, ec);
    fs::create_directories(runtimeSaboteado / "libs", ec);
    for (const char* h : {"latino.h"}) {
        fs::copy_file(runtime / h, runtimeSaboteado / h,
                      fs::copy_options::overwrite_existing, ec);
    }
    fs::copy_file(runtime / "latino.c", runtimeSaboteado / "latino.c",
                  fs::copy_options::overwrite_existing, ec);
    for (const auto& entry : fs::directory_iterator(runtime / "libs", ec)) {
        if (entry.path().extension() == ".h")
            fs::copy_file(entry.path(), runtimeSaboteado / "libs" / entry.path().filename(),
                          fs::copy_options::overwrite_existing, ec);
        else if (entry.path().extension() == ".c") {
            if (entry.path().filename() == "tensor.c") {
                escribir(runtimeSaboteado / "libs" / "tensor.c",
                         "#error \"tensor.c NO debe compilarse en este programa\"\n");
            } else {
                fs::copy_file(entry.path(), runtimeSaboteado / "libs" / entry.path().filename(),
                              fs::copy_options::overwrite_existing, ec);
            }
        }
    }

    // 1. hola.lat no usa librerías nativas: no debe compilar tensor.c.
    const fs::path holaLat = tmp / ("hola_selectiva_" + backend + ".lat");
    escribir(holaLat, "escribir(\"hola\")\n");
    const fs::path holaExe = tmp / ("hola_selectiva_" + backend +
#ifdef _WIN32
                                    ".exe"
#else
                                    ""
#endif
    );
    const std::string cmdHola =
        harness::q(latino) + " " + harness::q(holaLat.string()) + " -o " +
        harness::q(holaExe.string()) + " --runtime " +
        harness::q(runtimeSaboteado.string()) + " --backend " + backend + " 2>&1";
    std::string outHola;
    const int rcHola = harness::capturar_salida(cmdHola, outHola);
    CHECK(rcHola == 0,
          "hola.lat compila con tensor.c saboteado (rc=" << rcHola << ")\n" << outHola);
    if (rcHola == 0) {
        std::string outExec;
        const int rcExec = harness::capturar_salida(harness::q(holaExe.string()) + " 2>&1",
                                                    outExec);
        CHECK(rcExec == 0 && harness::limpiarAnsi(outExec).find("hola") != std::string::npos,
              "hola.lat se ejecuta y escribe hola (rc=" << rcExec << ", out=" << outExec << ")");
    }

    // 2. Un programa que usa tensor sí compila tensor.c: el sabotaje falla.
    const fs::path tensorLat = tmp / ("tensor_selectiva_" + backend + ".lat");
    escribir(tensorLat,
             "incluir \"tensor\"\n"
             "t = tensor.ceros([2, 2], \"f64\")\n"
             "escribir(tensor.tamanio(t))\n");
    const fs::path tensorExe = tmp / ("tensor_selectiva_" + backend +
#ifdef _WIN32
                                      ".exe"
#else
                                      ""
#endif
    );
    const std::string cmdTensor =
        harness::q(latino) + " " + harness::q(tensorLat.string()) + " -o " +
        harness::q(tensorExe.string()) + " --runtime " +
        harness::q(runtimeSaboteado.string()) + " --backend " + backend + " 2>&1";
    std::string outTensor;
    const int rcTensor = harness::capturar_salida(cmdTensor, outTensor);
    CHECK(rcTensor != 0,
          "usar tensor intenta compilar tensor.c y falla con el sabotaje (rc=" << rcTensor << ")");
    CHECK(outTensor.find("tensor.c NO debe compilarse") != std::string::npos,
          "el error del tensor.c saboteado aparece en la salida\n" << outTensor);

    std::cout << "\nResultado: " << g_checks << " comprobaciones, "
              << g_fallos << " fallos.\n";
    return g_fallos == 0 ? 0 : 1;
}
