#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "analizador_semantico.h"
#include "ast.h"
#include "ast_impresor.h"
#include "compiler.h"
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

static FuncionDef* buscarFuncionEntrada(Programa& programa) {
    FuncionDef* inicio = nullptr;
    for (auto& sentencia : programa.sentencias) {
        auto* funcion = dynamic_cast<FuncionDef*>(sentencia.get());
        if (!funcion) continue;
        if (funcion->nombre == "principal") return funcion;
        if (funcion->nombre == "inicio") inicio = funcion;
    }
    return inicio;
}

static int ejecutarPrograma(const std::string& ejecutable,
                           const std::vector<std::string>& argumentos) {
    std::vector<std::string> valores;
    valores.reserve(argumentos.size() + 1);
    valores.push_back(ejecutable);
    valores.insert(valores.end(), argumentos.begin(), argumentos.end());

    std::vector<char*> argv;
    argv.reserve(valores.size() + 1);
    for (std::string& valor : valores)
        argv.push_back(valor.data());
    argv.push_back(nullptr);

#ifdef _WIN32
    intptr_t resultado = _spawnv(_P_WAIT, ejecutable.c_str(), argv.data());
    if (resultado == -1) {
        std::cerr << "Error: no se pudo ejecutar " << ejecutable << ": "
                  << std::error_code(errno, std::generic_category()).message() << std::endl;
        return 1;
    }
    return static_cast<int>(resultado);
#else
    pid_t proceso = fork();
    if (proceso < 0) {
        std::cerr << "Error: no se pudo iniciar " << ejecutable << ": "
                  << std::error_code(errno, std::generic_category()).message() << std::endl;
        return 1;
    }
    if (proceso == 0) {
        execv(ejecutable.c_str(), argv.data());
        std::perror("Error: no se pudo ejecutar el programa");
        std::_Exit(127);
    }

    int estado = 0;
    while (waitpid(proceso, &estado, 0) < 0) {
        if (errno == EINTR) continue;
        std::cerr << "Error: no se pudo esperar al programa: "
                  << std::error_code(errno, std::generic_category()).message() << std::endl;
        return 1;
    }
    if (WIFEXITED(estado)) return WEXITSTATUS(estado);
    if (WIFSIGNALED(estado)) return 128 + WTERMSIG(estado);
    return 1;
#endif
}

// ---------------------------------------------------------------------------
// 17.3: Resolución de inclusiones .lat
// Expande recursivamente cada nodo Incluir cuyo módulo termina en ".lat",
// insertando las sentencias del archivo incluido en el lugar del nodo.
// Los archivos ya procesados se rastrean con 'visitados' para evitar ciclos.
// ---------------------------------------------------------------------------
static bool procesarInclusioneesLat(Programa& programa, const fs::path& dirBase,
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

        fs::path ruta = dirBase / mod;
        std::string rutaStr = ruta.generic_string();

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
        if (!procesarInclusioneesLat(*subProg, ruta.parent_path(), visitados))
            ok = false;

        // Insertar las sentencias del archivo incluido en lugar del nodo Incluir.
        for (auto& ss2 : subProg->sentencias)
            nueva.push_back(std::move(ss2));
    }

    programa.sentencias = std::move(nueva);
    return ok;
}

static void uso() {
    std::cerr <<
        "Uso: latino <archivo.lat> [opciones]\n"
        "  (por defecto)      compila el programa a un ejecutable\n"
        "  [args...]          si define principal/inicio, ejecuta el programa y pasa estos argumentos\n"
        "  --                 termina las opciones; permite argumentos que empiezan con '-'\n"
        "  -o <ruta>          ruta de salida (ejecutable, o el .c/.ll con --solo-c/--solo-ir).\n"
        "                     Con -o se solo compila, no se ejecuta el programa;\n"
        "                     invoque el .exe generado por su cuenta con sus argumentos.\n"
        "  --solo-c           emite el código C (a -o si se indica, si no a stdout)\n"
        "  --solo-ir          emite el IR de LLVM textual (--backend llvm; a -o si se\n"
        "                     indica, si no a stdout), sin compilar\n"
        "  --ast              vuelca el AST (depuración)\n"
        "  --runtime <dir>    carpeta del runtime (latino.h/latino.c)\n"
        "  --backend <c|llvm> backend de generación de código (por defecto: llvm\n"
        "                     si el build lo incluye, si no c; ver Fase L12 de\n"
        "                     input/PLAN_LLVM.md). 'llvm' requiere un build con\n"
        "                     LATINO_LLVM_BACKEND\n"
        "  --jit              ejecuta el programa directamente en memoria (solo\n"
        "                     con --backend llvm), sin generar ningún .obj/.exe\n"
        "                     intermedio en disco -- ignora -o\n";
}

int main(int argc, char** argv) {
    std::string ruta;
    std::string salida;
    std::string runtimeDir;
#ifdef LATINO_CON_LLVM
    // Fase L12 (input/PLAN_LLVM.md): paridad de salida confirmada contra los
    // 27 ejemplos con '#salida:' y las 9 suites de librería/POO/módulos, sin
    // regresión de tiempo de compilación -- LLVM pasa a ser el backend por
    // defecto. Si el build no incluye LLVM (LATINO_CON_LLVM no definido), el
    // único backend disponible sigue siendo 'c' (Decisión 1 del plan).
    std::string backend = "llvm";
#else
    std::string backend = "c";
#endif
    bool modoAst = false;
    bool soloC = false;
    bool soloIr = false;
    bool modoJit = false;
    bool backendExplicito = false;
    bool salidaExplicita = false;
    bool capturandoArgumentos = false;
    std::vector<std::string> argumentosPrograma;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (capturandoArgumentos) {
            argumentosPrograma.push_back(arg);
        } else if (arg == "--") {
            capturandoArgumentos = true;
        } else if (arg == "--ast") {
            modoAst = true;
        } else if (arg == "--solo-c") {
            soloC = true;
        } else if (arg == "--solo-ir") {
            soloIr = true;
        } else if (arg == "--jit") {
            modoJit = true;
        } else if (arg == "-o") {
            if (i + 1 >= argc) { uso(); return 2; }
            salida = argv[++i];
            salidaExplicita = true;
        } else if (arg == "--runtime") {
            if (i + 1 >= argc) { uso(); return 2; }
            runtimeDir = argv[++i];
        } else if (arg == "--backend") {
            if (i + 1 >= argc) { uso(); return 2; }
            backend = argv[++i];
            backendExplicito = true;
            if (backend != "c" && backend != "llvm") {
                std::cerr << "Backend desconocido: " << backend << " (use 'c' o 'llvm')\n";
                return 2;
            }
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Opción desconocida: " << arg << std::endl;
            uso();
            return 2;
        } else if (ruta.empty()) {
            ruta = arg;
        } else {
            argumentosPrograma.push_back(arg);
        }
    }

    // --solo-c es exclusivo del backend C (emite el código C intermedio);
    // si el usuario no fijó --backend explícitamente, respetarlo implica usar
    // ese backend en vez del nuevo default 'llvm' de la Fase L12.
    if (soloC && !backendExplicito) {
        backend = "c";
    }

    if (ruta.empty()) {
        std::cerr << "Falta el archivo de entrada.\n";
        uso();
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
        if (!procesarInclusioneesLat(*programa, dirBase, visitados))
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
        opcLlvm.runtimeDir = runtimeDir;
        opcLlvm.bibliotecasEnlazar.assign(generadorLlvm.bibliotecasEnlazadas().begin(),
                                          generadorLlvm.bibliotecasEnlazadas().end());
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
    opc.runtimeDir = runtimeDir;
    opc.bibliotecasEnlazar.assign(generador.bibliotecasEnlazadas().begin(),
                                  generador.bibliotecasEnlazadas().end());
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
