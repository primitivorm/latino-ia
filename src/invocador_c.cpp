// invocador_c.cpp — ver invocador_c.h

#define _CRT_SECURE_NO_WARNINGS

#include "invocador_c.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>

#include "banderas_compilacion.h"
#include "config.h"
#include "librerias_nativas.h"

namespace fs = std::filesystem;

namespace {

std::string entrecomillar(const std::string& s) {
    return "\"" + s + "\"";
}

// PLAN_IA.md (IA4): flags de compilación CBLAS para los fuentes del runtime
// (tensor.c) al compilar un ejecutable generado. Sin LATINO_CON_BLAS activo
// devuelve cadena vacía (el build no agrega dependencias externas).
std::string banderasCompilarBLAS(bool msvc) {
    std::string resultado;
    if (!LATINO_BLAS_ACTIVA) return resultado;
    if (msvc) {
        resultado += " /DLATINO_CON_BLAS=1";
        if (LATINO_BLAS_INCLUDE_DIR[0] != '\0')
            resultado += " /I" + entrecomillar(LATINO_BLAS_INCLUDE_DIR);
    } else {
        resultado += " -DLATINO_CON_BLAS=1";
        if (LATINO_BLAS_INCLUDE_DIR[0] != '\0')
            resultado += " -I" + entrecomillar(LATINO_BLAS_INCLUDE_DIR);
    }
    return resultado;
}

// Biblioteca CBLAS que necesita tensor.c cuando el build la habilitó (ruta
// completa: evita depender de que el nombre/lugar esté en el PATH del linker).
std::string enlaceBLASAutomatico() {
    std::string resultado;
    if (LATINO_BLAS_ACTIVA && LATINO_BLAS_LIBRARY[0] != '\0')
        resultado += " " + entrecomillar(LATINO_BLAS_LIBRARY);
    return resultado;
}

// Ruta de búsqueda para que "externo enlazar \"<lib>\"" (p. ej. FFI a
// cblas_sgemm/cblas_dgemm) encuentre la biblioteca importada de CBLAS.
std::string rutaBusquedaBLAS(bool msvc) {
    std::string resultado;
    if (!LATINO_BLAS_ACTIVA || LATINO_BLAS_LIB_DIR[0] == '\0') return resultado;
    if (msvc)
        resultado += " /link /LIBPATH:" + entrecomillar(LATINO_BLAS_LIB_DIR);
    else
        resultado += " -L" + entrecomillar(LATINO_BLAS_LIB_DIR);
    return resultado;
}

// En Windows una DLL de CBLAS (p. ej. openblas.dll) debe estar junto al
// ejecutable generado para que el cargador la resuelva al ejecutarlo.
void copiarDllBLASJuntoA(const std::string& salidaExe) {
    if (!LATINO_BLAS_ACTIVA || LATINO_BLAS_DLL[0] == '\0') return;
    std::error_code ec;
    fs::path origen(LATINO_BLAS_DLL);
    fs::path dirDestino = fs::path(salidaExe).parent_path();
    if (dirDestino.empty()) dirDestino = fs::current_path(ec);
    if (dirDestino.empty()) return;
    fs::path destino = dirDestino / origen.filename();
    ec.clear();
    if (fs::absolute(origen, ec) == fs::absolute(destino, ec)) return;
    ec.clear();
    fs::copy_file(origen, destino, fs::copy_options::overwrite_existing, ec);
}

// Concatena banderas ya construidas (sin espacios internos, salvo las que
// traen su propia ruta entrecomillada, como /Fd:"...").
std::string unirBanderas(const std::vector<std::string>& banderas) {
    std::string resultado;
    for (const std::string& bandera : banderas)
        resultado += " " + bandera;
    return resultado;
}

// Recopila los archivos .c a compilar como cadena de argumentos.
std::string libsCSources(const std::string& runtimeDir,
                         const std::vector<std::string>& libreriasUsadas,
                         bool selectiva) {
    std::string result;
    if (!selectiva) {
        std::error_code ec;
        fs::path rutaLatino = fs::path(runtimeDir) / "latino.c";
        if (fs::exists(rutaLatino, ec))
            result += " " + entrecomillar(rutaLatino.string());
    }
    for (const std::string& ruta :
         seleccionarFuentesRuntime(runtimeDir, libreriasUsadas, selectiva))
        result += " " + entrecomillar(ruta);
    return result;
}

// Ejecuta el comando MSVC dentro del entorno de Visual Studio escribiendo un
// .bat temporal (evita problemas de comillas anidadas con std::system).
int ejecutarMsvc(const std::string& archivoC, const std::string& salidaExe,
                 const std::string& runtimeDir, const std::string& libs,
                 const std::vector<std::string>& bibliotecasEnlazar,
                 const AjustesPerfil& perfil) {
    fs::path tmp = fs::temp_directory_path();
    fs::path objDir = tmp / "latino_obj";
    std::error_code ec;
    fs::create_directories(objDir, ec);

    std::string vsdevcmd = LATINO_VSDEVCMD;
    // Barras normales y '/' final: evita que '\"' escape la comilla de cierre.
    std::string objArg = objDir.generic_string() + "/";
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
        "cl /nologo /utf-8" + banderasCompilar + banderasCompilarBLAS(true) +
        " /I " + entrecomillar(runtimeDir) +
        " /I " + entrecomillar(runtimeDir + "/libs") +
        " " + entrecomillar(archivoC) + libs +
        " /Fe:" + entrecomillar(salidaExe) + " /Fo:" + entrecomillar(objArg) +
        banderasEnlazar + enlazarExtra + enlaceBLASAutomatico() +
        rutaBusquedaBLAS(true);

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
                const std::string& libs,
                const std::vector<std::string>& bibliotecasEnlazar,
                const AjustesPerfil& perfil) {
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
    std::string comando = entrecomillar(cc) + " -std=c11" + banderas +
                          banderasCompilarBLAS(false) + " -I " +
                          entrecomillar(runtimeDir) +
                          " -I " + entrecomillar(runtimeDir + "/libs") +
                          " " + entrecomillar(archivoC) + libs +
                          " -o " + entrecomillar(salidaExe) + " -lm -pthread" +
                          rutaBusquedaBLAS(false) + enlazarExtra +
                          enlaceBLASAutomatico();
    return std::system(comando.c_str());
}

}  // namespace

std::vector<std::string> seleccionarFuentesRuntime(
    const std::string& runtimeDir,
    const std::vector<std::string>& libreriasUsadas,
    bool selectiva) {
    std::vector<std::string> resultado;
    std::error_code ec;
    fs::path libsDir = fs::path(runtimeDir) / "libs";
    if (!selectiva) {
        if (!fs::exists(libsDir, ec) || !fs::is_directory(libsDir, ec)) return resultado;
        for (auto& entry : fs::directory_iterator(libsDir, ec)) {
            if (!ec && entry.path().extension() == ".c")
                resultado.push_back(entry.path().string());
        }
        std::sort(resultado.begin(), resultado.end());
        return resultado;
    }

    // Cierre transitivo de dependencias entre archivos .c del runtime. El
    // nombre especial "latino" representa runtime/latino.c (siempre presente).
    std::set<std::string> incluidas;
    std::vector<std::string> cola;
    cola.push_back("latino");
    for (const std::string& lib : libreriasUsadas) {
        const std::string canonica = nombreCanonicoLibreria(lib);
        cola.push_back(canonica.empty() ? lib : canonica);
    }
    while (!cola.empty()) {
        const std::string actual = cola.back();
        cola.pop_back();
        if (actual == "latino") {
            for (const std::string& dep : dependenciasLibreriaNativa("latino"))
                cola.push_back(dep);
            continue;
        }
        if (!incluidas.insert(actual).second) continue;
        for (const std::string& dep : dependenciasLibreriaNativa(actual))
            cola.push_back(dep);
    }

    fs::path rutaLatino = fs::path(runtimeDir) / "latino.c";
    if (fs::exists(rutaLatino, ec)) resultado.push_back(rutaLatino.string());
    for (const std::string& lib : incluidas) {
        fs::path ruta = libsDir / (lib + ".c");
        if (fs::exists(ruta, ec)) resultado.push_back(ruta.string());
    }
    return resultado;
}

int compilarAEjecutable(const std::string& archivoC, const std::string& salidaExe,
                        const OpcionesC& opciones) {
    std::string runtimeDir =
        opciones.runtimeDir.empty() ? std::string(LATINO_RUNTIME_DIR) : opciones.runtimeDir;
    std::string fuentesLibs =
        libsCSources(runtimeDir, opciones.libreriasUsadas, opciones.cargaSelectivaLibrerias);

    const char* ccEnv = std::getenv("CC");

    int codigo;
    if (ccEnv != nullptr) {
        // El usuario indicó un compilador propio (gcc/clang) vía CC.
        codigo = ejecutarGnu(ccEnv, archivoC, salidaExe, runtimeDir, fuentesLibs,
                             opciones.bibliotecasEnlazar, opciones.perfil);
    } else if (std::string(LATINO_CC_ESTILO) == "msvc") {
        codigo = ejecutarMsvc(archivoC, salidaExe, runtimeDir, fuentesLibs,
                              opciones.bibliotecasEnlazar, opciones.perfil);
    } else {
        codigo = ejecutarGnu(LATINO_CC, archivoC, salidaExe, runtimeDir, fuentesLibs,
                             opciones.bibliotecasEnlazar, opciones.perfil);
    }

    if (codigo != 0)
        std::cerr << "Error: el compilador de C falló (código " << codigo << ")."
                  << std::endl;
    else
        copiarDllBLASJuntoA(salidaExe);
    return codigo;
}
