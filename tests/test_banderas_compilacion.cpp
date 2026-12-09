// test_banderas_compilacion.cpp
//
// Pruebas unitarias de la traducción perfil -> banderas de compilación
// (input/PLAN_MANEJADOR_PAQUETES.md, fase P5). Verifica la tabla "Perfiles y
// banderas" del plan sin invocar a cl.exe/gcc ni tocar el sistema de
// archivos.

#include <iostream>
#include <string>
#include <vector>

#include "banderas_compilacion.h"
#include "perfil.h"

static int g_fallos = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                        \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            ++g_fallos;                                                         \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                       \
    } while (0)

static std::string unir(const std::vector<std::string>& valores) {
    std::string resultado;
    for (const std::string& valor : valores) {
        if (!resultado.empty()) resultado += " ";
        resultado += valor;
    }
    return resultado;
}

static void esperarBanderas(const std::vector<std::string>& reales,
                            const std::string& esperadas, const char* caso) {
    ++g_checks;
    const std::string texto = unir(reales);
    if (texto != esperadas) {
        ++g_fallos;
        std::cerr << "  FALLO [" << caso << "]: esperado `" << esperadas
                  << "`, obtenido `" << texto << "`\n";
    }
}

static void prueba_modo_legado() {
    const AjustesPerfil legado = ajustesLegado();
    CHECK(!legado.aplicarPerfil, "legado: aplicarPerfil debe ser false");
    CHECK(legado.optimizacion == 2, "legado: optimización 2");
    CHECK(!legado.simbolos, "legado: sin símbolos");
    CHECK(!legado.pasesIR, "legado: sin pases de IR");

    // Tabla del plan: CLI legada = -O2 sin -g en GNU/Clang.
    esperarBanderas(banderasCompilacionC(legado, CompiladorC::Gnu), "-O2",
                    "legado GNU");
    // CLI legada = sin flags de optimización en MSVC.
    esperarBanderas(banderasCompilacionC(legado, CompiladorC::Msvc), "",
                    "legado MSVC");
    esperarBanderas(banderasEnlaceC(legado, CompiladorC::Msvc, "salida.exe"),
                    "", "legado MSVC enlace sin PDB");
    esperarBanderas(banderasEnlaceC(legado, CompiladorC::Gnu, "salida.exe"),
                    "", "legado GNU enlace");

    // La CLI legada conserva Default y no ejecuta pases de IR.
    CHECK(nivelCodeGenLLVM(legado) == 2, "legado LLVM: CodeGen Default (2)");
    CHECK(!usarPasesIRLLVM(legado), "legado LLVM: sin pases de IR");
    CHECK(nivelPasesIRLLVM(legado) == 0, "legado LLVM: nivel de pases 0");
}

static void prueba_perfiles_canonicos() {
    const AjustesPerfil depuracion = ajustesDePerfil(Perfil::Depuracion);
    CHECK(depuracion.aplicarPerfil, "depuracion: aplicarPerfil true");
    CHECK(depuracion.optimizacion == 0, "depuracion: optimización 0");
    CHECK(depuracion.simbolos, "depuracion: símbolos activos");
    CHECK(!depuracion.pasesIR, "depuracion: sin pases de IR");

    const AjustesPerfil produccion = ajustesDePerfil(Perfil::Produccion);
    CHECK(produccion.aplicarPerfil, "produccion: aplicarPerfil true");
    CHECK(produccion.optimizacion == 2, "produccion: optimización 2");
    CHECK(!produccion.simbolos, "produccion: sin símbolos");
    CHECK(produccion.pasesIR, "produccion: pases de IR activos");

    // Depuracion en GNU/Clang: -O0 + -g; MSVC: /Od /Zi y PDB.
    esperarBanderas(banderasCompilacionC(depuracion, CompiladorC::Gnu),
                    "-O0 -g", "depuracion GNU");
    esperarBanderas(banderasCompilacionC(depuracion, CompiladorC::Msvc),
                    "/Od /Zi", "depuracion MSVC");
    esperarBanderas(
        banderasEnlaceC(depuracion, CompiladorC::Msvc, "salida.exe"),
        "/DEBUG /Fd:\"salida.pdb\"", "depuracion MSVC enlace");

    // Produccion en GNU/Clang: -O2 sin -g; MSVC: /O2 sin PDB.
    esperarBanderas(banderasCompilacionC(produccion, CompiladorC::Gnu), "-O2",
                    "produccion GNU");
    esperarBanderas(banderasCompilacionC(produccion, CompiladorC::Msvc), "/O2",
                    "produccion MSVC");
    esperarBanderas(
        banderasEnlaceC(produccion, CompiladorC::Msvc, "salida.exe"), "",
        "produccion MSVC enlace");

    // Produccion en LLVM: Default + pipeline O2; depuracion: None sin pases.
    CHECK(nivelCodeGenLLVM(produccion) == 2, "produccion LLVM: CodeGen 2");
    CHECK(usarPasesIRLLVM(produccion), "produccion LLVM: pases activos");
    CHECK(nivelPasesIRLLVM(produccion) == 2, "produccion LLVM: pases O2");
    CHECK(nivelCodeGenLLVM(depuracion) == 0, "depuracion LLVM: CodeGen 0");
    CHECK(!usarPasesIRLLVM(depuracion), "depuracion LLVM: sin pases");
}

static void prueba_tabla_optimizacion_gnu() {
    AjustesPerfil ajustes = ajustesDePerfil(Perfil::Produccion);
    ajustes.simbolos = false;

    ajustes.optimizacion = 0;
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Gnu), "-O0",
                    "GNU O0");
    ajustes.optimizacion = 1;
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Gnu), "-O1",
                    "GNU O1");
    ajustes.optimizacion = 2;
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Gnu), "-O2",
                    "GNU O2");
    ajustes.optimizacion = 3;
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Gnu), "-O3",
                    "GNU O3");

    // Símbolos es independiente del nivel.
    ajustes.simbolos = true;
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Gnu), "-O3 -g",
                    "GNU O3 con símbolos");
}

static void prueba_tabla_optimizacion_msvc() {
    AjustesPerfil ajustes = ajustesDePerfil(Perfil::Produccion);
    ajustes.simbolos = false;

    ajustes.optimizacion = 0;
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Msvc), "/Od",
                    "MSVC O0");
    ajustes.optimizacion = 1;
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Msvc), "/O1",
                    "MSVC O1");
    ajustes.optimizacion = 2;
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Msvc), "/O2",
                    "MSVC O2");
    // MSVC no tiene /O3: el nivel 3 se mapea a /O2.
    ajustes.optimizacion = 3;
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Msvc), "/O2",
                    "MSVC O3 -> /O2");
}

static void prueba_tabla_llvm() {
    AjustesPerfil ajustes = ajustesDePerfil(Perfil::Produccion);

    ajustes.optimizacion = 0;
    CHECK(nivelCodeGenLLVM(ajustes) == 0, "LLVM O0 -> None (0)");
    // Con optimización 0 no hay pases aunque el perfil los pida.
    CHECK(!usarPasesIRLLVM(ajustes), "LLVM O0: sin pases de IR");
    CHECK(nivelPasesIRLLVM(ajustes) == 0, "LLVM O0: nivel de pases 0");

    ajustes.optimizacion = 1;
    CHECK(nivelCodeGenLLVM(ajustes) == 1, "LLVM O1 -> Less (1)");
    CHECK(nivelPasesIRLLVM(ajustes) == 1, "LLVM O1 -> pases O1");

    ajustes.optimizacion = 2;
    CHECK(nivelCodeGenLLVM(ajustes) == 2, "LLVM O2 -> Default (2)");
    CHECK(nivelPasesIRLLVM(ajustes) == 2, "LLVM O2 -> pases O2");

    ajustes.optimizacion = 3;
    CHECK(nivelCodeGenLLVM(ajustes) == 3, "LLVM O3 -> Aggressive (3)");
    CHECK(nivelPasesIRLLVM(ajustes) == 3, "LLVM O3 -> pases O3");

    // Sin pasesIR no se aplica ningún pipeline, cualquiera sea el nivel.
    ajustes.pasesIR = false;
    CHECK(!usarPasesIRLLVM(ajustes), "LLVM sin pasesIR: sin pases");
    CHECK(nivelPasesIRLLVM(ajustes) == 0, "LLVM sin pasesIR: nivel 0");
}

static void prueba_ruta_pdb() {
    CHECK(rutaPdb("salida.exe") == "salida.pdb", "pdbsimple");
    CHECK(rutaPdb("destino/depuracion/hola_mundo.exe") ==
              "destino/depuracion/hola_mundo.pdb",
          "pdb en subdirectorio");
    CHECK(rutaPdb("salida") == "salida.pdb", "pdb sin extensión");
    CHECK(rutaPdb("archivo.tar.gz") == "archivo.tar.pdb",
          "pdb reemplaza solo la última extensión");
}

static void prueba_limites() {
    AjustesPerfil ajustes = ajustesDePerfil(Perfil::Produccion);

    // Los invocadores acotan fuera de rango aunque el manifiesto ya valide.
    ajustes.optimizacion = -5;
    CHECK(nivelOptimizacion(ajustes) == 0, "clamp: -5 -> 0");
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Gnu), "-O0",
                    "clamp GNU -5");
    ajustes.optimizacion = 9;
    CHECK(nivelOptimizacion(ajustes) == 3, "clamp: 9 -> 3");
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Gnu), "-O3",
                    "clamp GNU 9");
    esperarBanderas(banderasCompilacionC(ajustes, CompiladorC::Msvc), "/O2",
                    "clamp MSVC 9");
    CHECK(nivelCodeGenLLVM(ajustes) == 3, "clamp LLVM 9 -> 3");
}

static void prueba_enlace_gnu() {
    AjustesPerfil ajustes = ajustesDePerfil(Perfil::Depuracion);
    // GNU/Clang no necesitan banderas de enlace: -g ya viaja en la compilación.
    esperarBanderas(banderasEnlaceC(ajustes, CompiladorC::Gnu, "salida.exe"),
                    "", "GNU enlace con símbolos");
    esperarBanderas(banderasEnlaceC(ajustes, CompiladorC::Msvc, "salida.exe"),
                    "/DEBUG /Fd:\"salida.pdb\"", "MSVC enlace con símbolos");
}

int main() {
    std::cout << "Pruebas de banderas de compilación (PLAN_MANEJADOR_PAQUETES P5)\n";

    prueba_modo_legado();
    prueba_perfiles_canonicos();
    prueba_tabla_optimizacion_gnu();
    prueba_tabla_optimizacion_msvc();
    prueba_tabla_llvm();
    prueba_ruta_pdb();
    prueba_limites();
    prueba_enlace_gnu();

    std::cout << "Resultado: " << (g_checks - g_fallos) << " pasaron, "
              << g_fallos << " fallaron (" << g_checks << " comprobaciones).\n";
    return g_fallos > 0 ? 1 : 0;
}
