// invocador_c.cpp — ver invocador_c.h

#define _CRT_SECURE_NO_WARNINGS

#include "invocador_c.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "banderas_compilacion.h"
#include "config.h"

namespace fs = std::filesystem;

namespace {

std::string entrecomillar(const std::string& s) {
    return "\"" + s + "\"";
}

// Concatena banderas ya construidas (sin espacios internos, salvo las que
// traen su propia ruta entrecomillada, como /Fd:"...").
std::string unirBanderas(const std::vector<std::string>& banderas) {
    std::string resultado;
    for (const std::string& bandera : banderas)
        resultado += " " + bandera;
    return resultado;
}

// Recopila todos los archivos .c en runtime/libs/ como cadena de argumentos.
std::string libsCSources(const std::string& runtimeDir) {
    std::string result;
    fs::path libsDir = fs::path(runtimeDir) / "libs";
    std::error_code ec;
    if (!fs::exists(libsDir, ec) || !fs::is_directory(libsDir, ec)) return result;
    for (auto& entry : fs::directory_iterator(libsDir, ec)) {
        if (!ec && entry.path().extension() == ".c")
            result += " " + entrecomillar(entry.path().generic_string());
    }
    return result;
}

// Ejecuta el comando MSVC dentro del entorno de Visual Studio escribiendo un
// .bat temporal (evita problemas de comillas anidadas con std::system).
int ejecutarMsvc(const std::string& archivoC, const std::string& salidaExe,
                 const std::string& runtimeDir,
                 const std::vector<std::string>& bibliotecasEnlazar,
                 const AjustesPerfil& perfil) {
    fs::path tmp = fs::temp_directory_path();
    fs::path objDir = tmp / "latino_obj";
    std::error_code ec;
    fs::create_directories(objDir, ec);

    std::string vsdevcmd = LATINO_VSDEVCMD;
    // Barras normales y '/' final: evita que '\"' escape la comilla de cierre.
    std::string objArg = objDir.generic_string() + "/";
    std::string libs   = libsCSources(runtimeDir);
    // PLAN_FFI.md (F6): a diferencia del backend C (cuyo .c generado ya lleva
    // "#ifdef _MSC_VER / #pragma comment(lib,...)" embebido, ver
    // GeneradorC::generar()), un objeto emitido por el backend LLVM no tiene
    // ningún mecanismo textual equivalente -- así que cada "externo enlazar
    // \"lib\"" se agrega acá explícitamente como "<lib>.lib" en la línea de
    // cl.exe. Enlazar la misma import lib dos veces (backend C, que ya la
    // trae embebida) es inofensivo.
    std::string enlazarExtra;
    for (const std::string& lib : bibliotecasEnlazar)
        enlazarExtra += " " + entrecomillar(lib + ".lib");
    // Fase P5: /Od../O2 y /Zi en depuración; /DEBUG y /Fd en el enlace. En
    // modo legado ambas listas quedan vacías y la línea no cambia.
    const std::string banderasCompilar =
        unirBanderas(banderasCompilacionC(perfil, CompiladorC::Msvc));
    const std::string banderasEnlazar =
        unirBanderas(banderasEnlaceC(perfil, CompiladorC::Msvc, salidaExe));
    std::string cl =
        "cl /nologo /utf-8" + banderasCompilar + " /I " + entrecomillar(runtimeDir) +
        " /I " + entrecomillar(runtimeDir + "/libs") +
        " " + entrecomillar(archivoC) +
        " " + entrecomillar(runtimeDir + "/latino.c") + libs +
        " /Fe:" + entrecomillar(salidaExe) + " /Fo:" + entrecomillar(objArg) +
        banderasEnlazar + enlazarExtra;

    fs::path log = tmp / "latino_compilar.log";

    if (!vsdevcmd.empty() && !fs::exists(vsdevcmd)) {
        std::cerr << "Advertencia: no se encontró VsDevCmd.bat en " << vsdevcmd
                  << "; se intentará usar 'cl' del PATH." << std::endl;
    }

    std::string comando = "cmd /d /s /c \"";
    if (!vsdevcmd.empty()) {
        comando += "call " + entrecomillar(vsdevcmd) + " -arch=x64 -no_logo -startdir=none >nul && ";
    }
    comando += cl + " > " + entrecomillar(log.string()) + " 2>&1\"";
    int codigo = std::system(comando.c_str());
    std::ifstream salidaCompilador(log);
    if (codigo != 0 && salidaCompilador)
        std::cerr << salidaCompilador.rdbuf();
    salidaCompilador.close();
    fs::remove(log, ec);
    return codigo;
}

// Compila con un compilador de estilo GNU (gcc/clang/cc).
int ejecutarGnu(const std::string& cc, const std::string& archivoC,
                const std::string& salidaExe, const std::string& runtimeDir,
                const std::vector<std::string>& bibliotecasEnlazar,
                const AjustesPerfil& perfil) {
    std::string libs = libsCSources(runtimeDir);
    // PLAN_FFI.md (F5): "#pragma comment(lib,...)" del .c generado solo lo
    // entiende MSVC; en GNU/Clang cada "externo enlazar \"lib\"" se agrega
    // acá como "-l<lib>".
    std::string enlazarExtra;
    for (const std::string& lib : bibliotecasEnlazar)
        enlazarExtra += " -l" + lib;
    // Fase P5: -O0..-O3 y -g según el perfil; el modo legado sigue emitiendo
    // exactamente "-O2" sin -g.
    const std::string banderas =
        unirBanderas(banderasCompilacionC(perfil, CompiladorC::Gnu));
    std::string comando = entrecomillar(cc) + " -std=c11" + banderas + " -I " +
                          entrecomillar(runtimeDir) +
                          " -I " + entrecomillar(runtimeDir + "/libs") +
                          " " + entrecomillar(archivoC) +
                          " " + entrecomillar(runtimeDir + "/latino.c") + libs +
                          " -o " + entrecomillar(salidaExe) + " -lm -pthread" + enlazarExtra;
    return std::system(comando.c_str());
}

}  // namespace

int compilarAEjecutable(const std::string& archivoC, const std::string& salidaExe,
                        const OpcionesC& opciones) {
    std::string runtimeDir =
        opciones.runtimeDir.empty() ? std::string(LATINO_RUNTIME_DIR) : opciones.runtimeDir;

    const char* ccEnv = std::getenv("CC");

    int codigo;
    if (ccEnv != nullptr) {
        // El usuario indicó un compilador propio (gcc/clang) vía CC.
        codigo = ejecutarGnu(ccEnv, archivoC, salidaExe, runtimeDir,
                             opciones.bibliotecasEnlazar, opciones.perfil);
    } else if (std::string(LATINO_CC_ESTILO) == "msvc") {
        codigo = ejecutarMsvc(archivoC, salidaExe, runtimeDir,
                              opciones.bibliotecasEnlazar, opciones.perfil);
    } else {
        codigo = ejecutarGnu(LATINO_CC, archivoC, salidaExe, runtimeDir,
                             opciones.bibliotecasEnlazar, opciones.perfil);
    }

    if (codigo != 0)
        std::cerr << "Error: el compilador de C falló (código " << codigo << ")."
                  << std::endl;
    return codigo;
}
