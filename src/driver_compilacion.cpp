// driver_compilacion.cpp — ver driver_compilacion.h
//
// Este archivo contiene el pipeline que antes vivía en src/main.cpp. La
// extracción es un refactor sin cambio funcional (fase P1 de
// input/PLAN_MANEJADOR_PAQUETES.md): mismos mensajes, mismos códigos de
// salida y mismo comportamiento de auto-ejecución.

#include "driver_compilacion.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "analizador_semantico.h"
#include "ast.h"
#include "ast_impresor.h"
#include "compiler.h"
#include "ejecutor_proceso.h"
#include "expandidor_macros.h"
#include "invocador_c.h"
#include "lexer.h"
#include "parser.h"
#include "resolutor_modulos.h"

#ifdef LATINO_CON_LLVM
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/raw_ostream.h>

extern "C" {
#include "latino.h"
}

#include "compiler_llvm.h"
#include "invocador_llvm.h"
#endif

namespace fs = std::filesystem;

namespace {

FuncionDef* buscarFuncionEntrada(Programa& programa) {
    FuncionDef* inicio = nullptr;
    for (auto& sentencia : programa.sentencias) {
        auto* funcion = dynamic_cast<FuncionDef*>(sentencia.get());
        if (!funcion) continue;
        if (funcion->nombre == "principal") return funcion;
        if (funcion->nombre == "inicio") inicio = funcion;
    }
    return inicio;
}

// ---------------------------------------------------------------------------
// 17.3: Resolución de inclusiones .lat
// Expande recursivamente cada nodo Incluir cuyo módulo termina en ".lat",
// insertando las sentencias del archivo incluido en el lugar del nodo.
// Los archivos ya procesados se rastrean con 'visitados' para evitar ciclos.
// ---------------------------------------------------------------------------
static const std::vector<std::pair<std::string, std::string>>* g_rutasDeps = nullptr;

static fs::path resolverRutaInclusion(const fs::path& dirBase,
                                      const std::string& mod) {
    std::error_code ec;
    fs::path directa = dirBase / mod;
    if (fs::is_regular_file(directa, ec)) return directa;
    if (g_rutasDeps) {
        for (const auto& dep : *g_rutasDeps) {
            const std::string& nombre = dep.first;
            const fs::path dirDep(dep.second);
            const std::string prefijo = nombre + "/";
            if (mod.size() > prefijo.size() &&
                mod.compare(0, prefijo.size(), prefijo) == 0) {
                const std::string resto = mod.substr(prefijo.size());
                fs::path c1 = dirDep / resto;
                if (fs::is_regular_file(c1, ec)) return c1;
                fs::path c2 = dirDep / "fuente" / resto;
                if (fs::is_regular_file(c2, ec)) return c2;
            }
            fs::path c3 = dirDep / mod;
            if (fs::is_regular_file(c3, ec)) return c3;
            fs::path c4 = dirDep / "fuente" / mod;
            if (fs::is_regular_file(c4, ec)) return c4;
        }
    }
    return directa;
}

bool procesarInclusionesLatImpl(Programa& programa, const fs::path& dirBase,
                                std::set<std::string>& visitados) {
    ListaSent nueva;
    bool ok = true;

    for (auto& s : programa.sentencias) {
        auto* inc = dynamic_cast<Incluir*>(s.get());
        if (!inc) {
            nueva.push_back(std::move(s));
            continue;
        }

        const std::string& mod = inc->modulo;
        // Solo expandir archivos .lat; las librerías estándar las maneja el compilador.
        bool esLat = mod.size() >= 4 && mod.substr(mod.size() - 4) == ".lat";
        if (!esLat) {
            nueva.push_back(std::move(s));
            continue;
        }

        fs::path ruta = resolverRutaInclusion(dirBase, mod);
        std::error_code ecCanon;
        fs::path rutaNorm = fs::weakly_canonical(ruta, ecCanon);
        std::string rutaStr = ecCanon ? ruta.generic_string() : rutaNorm.generic_string();

        if (visitados.count(rutaStr)) {
            // Inclusión circular o duplicada: ignorar silenciosamente.
            continue;
        }
        visitados.insert(rutaStr);

        std::ifstream archivo(ruta, std::ios::binary);
        if (!archivo) {
            std::cerr << "Error: no se pudo abrir el archivo incluido: " << ruta << std::endl;
            ok = false;
            continue;
        }
        std::stringstream ss;
        ss << archivo.rdbuf();
        std::string fuente = ss.str();

        Lexer lexerSub(fuente);
        Parser parserSub(lexerSub);
        auto subProg = parserSub.parse();
        if (!subProg) {
            std::cerr << "Error de sintaxis en el archivo incluido: " << ruta << std::endl;
            ok = false;
            continue;
        }
        ResolutorModulos::elevarFuncionesAnidadas(*subProg);

        // Procesar recursivamente los includes del archivo incluido.
        if (!procesarInclusionesLatImpl(*subProg, ruta.parent_path(), visitados))
            ok = false;

        // Insertar las sentencias del archivo incluido en lugar del nodo Incluir.
        for (auto& ss2 : subProg->sentencias)
            nueva.push_back(std::move(ss2));
    }

    programa.sentencias = std::move(nueva);
    return ok;
}

}  // namespace

bool procesarInclusionesLat(Programa& programa, const std::string& dirBase,
                            std::set<std::string>& visitados) {
    return procesarInclusionesLatImpl(programa, fs::path(dirBase), visitados);
}

std::string backendPorDefecto() {
#ifdef LATINO_CON_LLVM
    return "llvm";
#else
    return "c";
#endif
}

int compilarArchivo(const OpcionesCompilacion& opciones) {
    const std::string& ruta = opciones.rutaFuente;
    std::string salida = opciones.salida;
    // La CLI legada solo auto-ejecuta cuando no se indicó -o (aunque la
    // salida se derive luego del nombre del fuente). El manejador de paquetes
    // siempre pasa una salida explícita, así que nunca auto-ejecuta.
    const bool salidaExplicita = !salida.empty();
    std::string backend =
        opciones.backend.empty() ? backendPorDefecto() : opciones.backend;
    const bool modoAst = opciones.modoAst;
    const bool soloC = opciones.soloC;
    const bool soloIr = opciones.soloIr;
    const bool modoJit = opciones.modoJit;
    const std::vector<std::string>& argumentosPrograma = opciones.argumentosPrograma;

    if (ruta.empty()) {
        std::cerr << "Falta el archivo de entrada.\n";
        return 2;
    }

    std::ifstream archivo(ruta, std::ios::binary);
    if (!archivo) {
        std::cerr << "No se pudo abrir el archivo: " << ruta << std::endl;
        return 1;
    }
    std::stringstream ss;
    ss << archivo.rdbuf();
    std::string codigoFuente = ss.str();

    // Análisis léxico + sintáctico.
    Lexer lexer(codigoFuente);
    Parser parser(lexer);
    std::unique_ptr<Programa> programa = parser.parse();
    if (!programa)
        return 1;  // error de sintaxis (ya reportado)
    ResolutorModulos::elevarFuncionesAnidadas(*programa);
    if (!ResolutorModulos::adaptarIncluirComoModulo(*programa))
        return 1;  // 'retornar' de módulo inválido (ya reportado)

    // PLAN_MODULOS.md: resolución de módulos ('exportar'/'importar'). Se
    // aplica al archivo de entrada ANTES de expandir sus 'incluir': un
    // archivo alcanzado por 'incluir' nunca se mangla ('exportar' es solo
    // documental bajo 'incluir', Decisión de diseño 6). Sin 'importar'/
    // 'exportar ... desde', resuelve un solo módulo (M3); con ellos, resuelve
    // el grafo de módulos completo (M4), leyendo del disco cada módulo
    // referenciado.
    if (ResolutorModulos::participaDeModulos(*programa)) {
        programa = ResolutorModulos::resolverProyecto(std::move(programa),
                                                       fs::absolute(ruta).generic_string());
        if (!programa)
            return 1;  // error de resolución de módulos (ya reportado)
    }

    // 17.3: Expansión de archivos .lat antes del análisis semántico.
    {
        fs::path dirBase = fs::path(ruta).parent_path();
        std::set<std::string> visitados;
        visitados.insert(fs::absolute(ruta).generic_string());
        const auto* prevDeps = g_rutasDeps;
        g_rutasDeps = opciones.rutasDependencias.empty()
                          ? nullptr
                          : &opciones.rutasDependencias;
        bool okInc = procesarInclusionesLat(*programa, dirBase.generic_string(), visitados);
        g_rutasDeps = prevDeps;
        if (!okInc)
            return 1;
    }

    // PLAN_MACROS.md: expansión de macros. Ocurre después de resolver módulos e
    // `incluir`, y antes del análisis semántico: los cuerpos de macro se
    // ejecutan en tiempo de compilación y los nodos MacroDef/MacroInvocacion
    // desaparecen del AST, de modo que semántico y backends no los ven.
    {
        std::ostringstream reporte;
        if (!ExpandidorMacros::expandir(*programa, reporte))
            return 1;  // error de expansión (ya reportado)
        std::string texto = reporte.str();
        if (!texto.empty()) std::cout << texto;
    }

    // Análisis semántico.
    AnalizadorSemantico semantico;
    if (!semantico.analizar(*programa))
        return 1;  // errores semánticos (ya reportados)

    FuncionDef* funcionEntrada = buscarFuncionEntrada(*programa);
    if (funcionEntrada &&
        (funcionEntrada->variadico ||
         (funcionEntrada->parametros.size() != 0 && funcionEntrada->parametros.size() != 2))) {
        std::cerr << "Error: principal/inicio debe declarar cero parámetros o "
                     "exactamente (argc, argv).\n";
        return 1;
    }
    if (!argumentosPrograma.empty() && !funcionEntrada) {
        std::cerr << "Error: los argumentos de ejecución requieren una función "
                     "'principal' o 'inicio'.\n";
        return 2;
    }
    if (!argumentosPrograma.empty() && (modoAst || soloC || soloIr)) {
        std::cerr << "Error: los argumentos de ejecución no se pueden usar con "
                     "--ast, --solo-c o --solo-ir.\n";
        return 2;
    }

    // PLAN_IA.md (IA4): librerías nativas usadas (anotadas por el análisis
    // semántico) para la carga selectiva de runtime/libs/*.c. principal/inicio
    // con (argc, argv) usa lat_sis_args() del runtime `sis`, que el código
    // generado invoca aunque el fuente no escriba `sis.*`.
    std::vector<std::string> libreriasUsadas(semantico.libreriasUsadas().begin(),
                                             semantico.libreriasUsadas().end());
    if (funcionEntrada && funcionEntrada->parametros.size() == 2)
        libreriasUsadas.push_back("sis");

    // Volcado del AST (depuración).
    if (modoAst) {
        ImpresorAST impresor(std::cout);
        impresor.imprimir(*programa);
        return 0;
    }

    if (backend == "llvm") {
#ifdef LATINO_CON_LLVM
        if (soloC) {
            std::cerr << "--solo-c no es válido con --backend llvm (use --solo-ir)\n";
            return 2;
        }
        if (modoJit && soloIr) {
            std::cerr << "--jit y --solo-ir no se pueden usar juntos\n";
            return 2;
        }

        GeneradorLLVM generadorLlvm;
        std::unique_ptr<llvm::Module> modulo = generadorLlvm.generar(*programa);
        if (!modulo) {
            std::cerr << "Error: el generador LLVM produjo un módulo inválido." << std::endl;
            return 1;
        }

        // --jit (Fase L10): ejecuta el módulo directamente en memoria vía
        // llvm::orc::LLJIT, sin pasar por objeto + enlazador -- ignora -o.
        if (modoJit) {
            std::unique_ptr<llvm::LLVMContext> contexto = generadorLlvm.tomarContexto();
            int codigoJit = ejecutarJit(std::move(modulo), std::move(contexto),
                                        argumentosPrograma);

            // Hallazgo real: el programa JIT-eado ejecuta y retorna
            // correctamente (confirmado paso a paso: el LLJIT se destruye
            // sin problema dentro de ejecutarJit), pero el proceso
            // termina en una violación de acceso MÁS TARDE, durante el
            // desenrollado normal del resto de este main()/la limpieza
            // global de C++ al salir -- muy probablemente por el orden en
            // que Windows descarga latino_runtime_estatico.dll (cargada
            // explícitamente por ruta, ver ejecutarJit) frente al de la
            // propia salida del proceso. Para cuando llegamos aquí, todo
            // el trabajo real ya terminó (el programa del usuario ya
            // ejecutó y ya imprimió su salida), así que se evita el
            // problema saliendo del proceso de inmediato -- vaciando antes
            // los búferes de stdio, que _Exit (a diferencia de exit) no
            // vacía por sí solo -- en vez de dejar que continúe el
            // desenrollado normal de C++.
            // PLAN_PERF: la ruta JIT sale con _Exit, que no ejecuta los
            // handlers de atexit; liberar aquí los bloques supervivientes
            // (idempotente, también cubre el caso de que ya se hiciera en
            // el propio módulo JIT-eado).
            lat_liberar_todo();
            std::fflush(nullptr);
            std::_Exit(codigoJit);
        }

        // --solo-ir: volcar el IR textual (a -o si se indica, si no a
        // stdout), sin compilar -- análogo a --solo-c para el backend C.
        if (soloIr) {
            std::string ir;
            llvm::raw_string_ostream flujo(ir);
            modulo->print(flujo, nullptr);
            if (salida.empty()) {
                std::cout << ir;
            } else {
                std::ofstream f(salida, std::ios::binary);
                if (!f) {
                    std::cerr << "No se pudo escribir el archivo: " << salida << std::endl;
                    return 1;
                }
                f << ir;
                std::cerr << "IR de LLVM generado: " << salida << std::endl;
            }
            return 0;
        }

        if (salida.empty()) {
            fs::path p(ruta);
            salida = p.stem().string();
#ifdef _WIN32
            salida += ".exe";
#endif
        }
        std::string salidaAbs = fs::absolute(salida).string();

        OpcionesLLVM opcLlvm;
        opcLlvm.runtimeDir = opciones.runtimeDir;
        opcLlvm.perfil = opciones.perfil;
        opcLlvm.bibliotecasEnlazar.assign(generadorLlvm.bibliotecasEnlazadas().begin(),
                                          generadorLlvm.bibliotecasEnlazadas().end());
        // PLAN_IA.md (IA4): carga selectiva también en el enlace del backend
        // LLVM (compilarLLVMAEjecutable reenvía a OpcionesC).
        opcLlvm.cargaSelectivaLibrerias = true;
        opcLlvm.libreriasUsadas = libreriasUsadas;
        int codigo = compilarLLVMAEjecutable(*modulo, salidaAbs, opcLlvm);
        if (codigo != 0)
            return 1;

        std::cerr << "Ejecutable generado (backend LLVM): " << salida << std::endl;
        // Con -o el usuario solo pidió compilar; la ejecución la hace luego
        // invocando el .exe por su cuenta (p. ej. .\principal.exe arg1 arg2).
        if (funcionEntrada && !salidaExplicita)
            return ejecutarPrograma(salidaAbs, argumentosPrograma);
        return 0;
#else
        std::cerr << "Este build de latino no incluye el backend LLVM "
                     "(LATINO_LLVM_BACKEND estaba OFF al configurar CMake). "
                     "Ver input/PLAN_LLVM.md para instalar LLVM 17.x.\n";
        return 2;
#endif
    }

    if (soloIr) {
        std::cerr << "--solo-ir solo es válido con --backend llvm\n";
        return 2;
    }
    if (modoJit) {
        std::cerr << "--jit solo es válido con --backend llvm\n";
        return 2;
    }

    // Generación de código C.
    GeneradorC generador;
    std::string codigoC = generador.generar(*programa);

    // --solo-c: emitir el C a un archivo (si se indicó -o) o por stdout.
    if (soloC) {
        if (salida.empty()) {
            std::cout << codigoC;
        } else {
            std::ofstream f(salida, std::ios::binary);
            if (!f) {
                std::cerr << "No se pudo escribir el archivo: " << salida << std::endl;
                return 1;
            }
            f << codigoC;
            std::cerr << "Código C generado: " << salida << std::endl;
        }
        return 0;
    }

    // Determinar la ruta del ejecutable de salida.
    if (salida.empty()) {
        fs::path p(ruta);
        salida = p.stem().string();
#ifdef _WIN32
        salida += ".exe";
#endif
    }

    // Escribir el C generado a un archivo temporal. Se nombra a partir de la
    // ruta de salida (no del archivo de entrada) para que nunca colisione con
    // los fuentes de runtime/libs/*.c: un programa "hilos.lat" antes generaba
    // temp/hilos.c, que al compilarse junto con runtime/libs/hilos.c producía
    // dos hilos.obj en el mismo directorio de objetos (LNK4042) y el enlace
    // fallaba con símbolo externo sin resolver (LNK1120).
    fs::path archivoC = fs::temp_directory_path() / (fs::path(salida).stem().string() + ".c");
    {
        std::ofstream f(archivoC, std::ios::binary);
        if (!f) {
            std::cerr << "No se pudo escribir el archivo temporal: " << archivoC << std::endl;
            return 1;
        }
        f << codigoC;
    }

    // Invocar el compilador de C para producir el ejecutable. Se usan rutas
    // absolutas porque el entorno del compilador puede cambiar el directorio.
    std::string salidaAbs = fs::absolute(salida).string();
    OpcionesC opc;
    opc.runtimeDir = opciones.runtimeDir;
    opc.perfil = opciones.perfil;
    opc.bibliotecasEnlazar.assign(generador.bibliotecasEnlazadas().begin(),
                                  generador.bibliotecasEnlazadas().end());
    // PLAN_IA.md (IA4): unión de lo anotado por el semántico y lo detectado
    // durante la generación C (mismo contrato; carga selectiva activada).
    {
        std::set<std::string> libs(libreriasUsadas.begin(), libreriasUsadas.end());
        libs.insert(generador.libreriasUsadas().begin(), generador.libreriasUsadas().end());
        opc.libreriasUsadas.assign(libs.begin(), libs.end());
    }
    opc.cargaSelectivaLibrerias = true;
    int codigo = compilarAEjecutable(archivoC.string(), salidaAbs, opc);
    if (codigo != 0)
        return 1;

    std::cerr << "Ejecutable generado: " << salida << std::endl;
    // Con -o el usuario solo pidió compilar; la ejecución la hace luego
    // invocando el .exe por su cuenta (p. ej. .\principal.exe arg1 arg2).
    if (funcionEntrada && !salidaExplicita)
        return ejecutarPrograma(salidaAbs, argumentosPrograma);
    return 0;
}
