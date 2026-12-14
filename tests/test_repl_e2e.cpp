// test_repl_e2e.cpp — pruebas de punta a punta del REPL (PLAN_REPL.md, R5).
//
// Invoca el binario real de `latino` con stdin redirigido desde un archivo y
// compara stdout, stderr (por subcadena) y el código de salida. Sirve para el
// modo no interactivo del REPL: sin terminal no hay prompts ni colores, así
// que stdout queda limpio para comparar.
//
// Uso:
//   test_repl_e2e <ruta_latino> <directorio_temporal>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#  ifndef popen
#    define popen  _popen
#    define pclose _pclose
#  endif
#else
#  include <sys/wait.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_checks = 0;
int g_fallos = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_fallos;                                                        \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                      \
    } while (0)

std::string citar(const std::string& texto) { return "\"" + texto + "\""; }

int codigoDeSalida(int estado) {
#ifdef _WIN32
    return estado;
#else
    if (WIFEXITED(estado)) return WEXITSTATUS(estado);
    if (WIFSIGNALED(estado)) return 128 + WTERMSIG(estado);
    return -1;
#endif
}

std::string leerArchivo(const fs::path& ruta) {
    std::ifstream archivo(ruta, std::ios::binary);
    std::ostringstream contenido;
    contenido << archivo.rdbuf();
    return contenido.str();
}

// Normaliza los saltos de línea: cuando stdout es un archivo, el CRT de
// Windows traduce '\n' a "\r\n".
std::string normalizar(std::string texto) {
    std::string resultado;
    resultado.reserve(texto.size());
    for (char c : texto) {
        if (c != '\r') resultado.push_back(c);
    }
    return resultado;
}

struct SalidaProceso {
    int codigo = -1;
    std::string salida;
    std::string errores;
};

SalidaProceso ejecutarRepl(const std::string& latino, const fs::path& dir,
                           const std::string& nombre,
                           const std::string& entrada) {
    const fs::path rutaEntrada = dir / (nombre + "_entrada.txt");
    const fs::path rutaSalida = dir / (nombre + "_salida.txt");
    const fs::path rutaErrores = dir / (nombre + "_errores.txt");

    {
        std::ofstream archivo(rutaEntrada, std::ios::binary);
        archivo << entrada;
        if (!archivo) {
            std::cerr << "No se pudo escribir " << rutaEntrada << "\n";
            return {};
        }
    }

    std::string comando = citar(latino) + " < " +
                          citar(rutaEntrada.string()) + " > " +
                          citar(rutaSalida.string()) + " 2> " +
                          citar(rutaErrores.string());
#ifdef _WIN32
    // `_popen` ejecuta `cmd /c <comando>`. Con redirecciones, cmd necesita
    // que toda la línea vaya entre comillas (si no, el primer par de comillas
    // alrededor del ejecutable se interpreta de forma especial y el comando
    // falla).
    comando = "\"" + comando + "\"";
#endif

    SalidaProceso resultado;
    FILE* tuberia = popen(comando.c_str(), "r");
    if (!tuberia) {
        std::cerr << "No se pudo invocar: " << comando << "\n";
        return resultado;
    }
    // Nada sale por la tubería: stdout/stderr están redirigidos a archivos.
    const int estado = pclose(tuberia);
    resultado.codigo = codigoDeSalida(estado);
    resultado.salida = normalizar(leerArchivo(rutaSalida));
    resultado.errores = normalizar(leerArchivo(rutaErrores));
    return resultado;
}

struct Caso {
    const char* nombre;
    const char* entrada;
    const char* salidaExacta;      // nullptr = no comparar contra igualdad
    const char* salidaContiene;    // nullptr = no comprobar subcadena
    const char* erroresContiene;   // nullptr = se exige stderr vacío
    int codigo = 0;
};

bool contiene(const std::string& texto, const std::string& subcadena) {
    return texto.find(subcadena) != std::string::npos;
}

void ejecutar(const Caso& caso, const std::string& latino, const fs::path& dir) {
    const int fallosAntes = g_fallos;
    const SalidaProceso r =
        ejecutarRepl(latino, dir, caso.nombre, caso.entrada);

    CHECK(r.codigo == caso.codigo,
          caso.nombre << ": código " << r.codigo << " vs " << caso.codigo);
    if (caso.salidaExacta) {
        CHECK(r.salida == caso.salidaExacta,
              caso.nombre << ": stdout '" << r.salida << "' vs '"
                          << caso.salidaExacta << "'");
    }
    if (caso.salidaContiene) {
        CHECK(contiene(r.salida, caso.salidaContiene),
              caso.nombre << ": stdout '" << r.salida
                          << "' no contiene '" << caso.salidaContiene << "'");
    }
    if (caso.erroresContiene) {
        CHECK(contiene(r.errores, caso.erroresContiene),
              caso.nombre << ": stderr '" << r.errores
                          << "' no contiene '" << caso.erroresContiene << "'");
    } else {
        CHECK(r.errores.empty(),
              caso.nombre << ": stderr inesperado: '" << r.errores << "'");
    }

    if (g_fallos == fallosAntes)
        std::cout << "[PASO] " << caso.nombre << "\n";
    else
        std::cout << "[FALLO] " << caso.nombre << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Uso: " << argv[0]
                  << " <ruta_latino> <directorio_temporal>\n";
        return 2;
    }
    const std::string latino = argv[1];
    const fs::path dir = argv[2];
    std::error_code ec;
    fs::create_directories(dir, ec);

    const Caso casos[] = {
        {"expresion", "1 + 2\n", "3\n", nullptr, nullptr, 0},
        {"estado", "x = 10\nx * 2\n", "20\n", nullptr, nullptr, 0},
        {"funcion",
         "funcion doble(n)\n"
         "    retornar n * 2\n"
         "fin\n"
         "doble(21)\n",
         "42\n", nullptr, nullptr, 0},
        {"multilinea",
         "si cierto\n"
         "    escribir(\"ok\")\n"
         "fin\n",
         "ok\n", nullptr, nullptr, 0},
        {"continuacion_operador", "1 +\n2\n", "3\n", nullptr, nullptr, 0},
        {"firma_multilinea",
         "funcion suma(a,\n"
         "             b)\n"
         "    retornar a + b\n"
         "fin\n"
         "suma(2, 3)\n",
         "5\n", nullptr, nullptr, 0},
        {"continuacion_anidada",
         "funcion suma(a, b)\n"
         "    si a > b\n"
         "        retornar a\n"
         "    fin\n"
         "    retornar b\n"
         "fin\n"
         "suma(3, 5)\n",
         "5\n", nullptr, nullptr, 0},
        {"error_y_recuperacion", "1 / 0\n2 + 2\n", "4\n", nullptr,
         "Error de ejecución", 0},
        {"ans", "40 + 2\nans\n", "42\n42\n", nullptr, nullptr, 0},
        {"sin_eco_de_asignacion", "y = 1\n", "", nullptr, nullptr, 0},
        {"salir", "1 + 1\n:salir\n2 + 2\n", "2\n", nullptr, nullptr, 0},
        {"eof_incompleto", "si cierto\n", nullptr, nullptr,
         "entrada incompleta", 1},
        {"ayuda", "?\n1 + 1\n", nullptr, "REPL de Latino", nullptr, 0},
        {"ayuda_tema", "?macro\n", nullptr, "quote", nullptr, 0},
        {"tema_desconocido", "?xyz\n1 + 1\n", nullptr, "2\n",
         "Tema desconocido", 0},
        {"comando_desconocido", ":foo\n2 + 2\n", "4\n", nullptr,
         "Comando desconocido", 0},
        {"limpiar_por_tuberia", ":limpiar\n2 + 2\n", "4\n", nullptr, nullptr,
         0},
        {"historial", "z = 1\n:historial\n", nullptr, "1  z = 1", nullptr, 0},
        {"paquete_ayuda", "] ayuda\n2 + 2\n", nullptr, "latino construir",
         nullptr, 0},
        {"reiniciar",
         "x = 1\n"
         ":reiniciar\n"
         "x\n"
         "1 + 1\n",
         nullptr, "2\n", "Error", 0},
    };

    for (const Caso& caso : casos) ejecutar(caso, latino, dir);

    // `] construir` sin manifiesto válido no debe romper la sesión: el
    // manejador diagnostica en stderr y el REPL vuelve al prompt.
    {
        const std::string entrada =
            "] construir --manifiesto " +
            (dir / "no_existe_latino.yaml").string() + "\n2 + 2\n";
        const SalidaProceso r =
            ejecutarRepl(latino, dir, "paquete_construir", entrada);
        CHECK(r.codigo == 0, "paquete_construir: código " << r.codigo);
        CHECK(contiene(r.salida, "4\n"),
              "paquete_construir: la sesión debe seguir viva, stdout '"
                  << r.salida << "'");
        CHECK(!r.errores.empty(),
              "paquete_construir: el manejador debe diagnosticar en stderr");
    }

    // `:guardar` / `:cargar`: el estado declarativo se reproduce en otra
    // ejecución del REPL.
    {
        const fs::path rutaSesion = dir / "sesion_repl.lat";
        const std::string guardar =
            "x = 41\n:guardar " + rutaSesion.string() + "\n:salir\n";
        const SalidaProceso rGuardar =
            ejecutarRepl(latino, dir, "guardar", guardar);
        CHECK(rGuardar.codigo == 0, "guardar: código " << rGuardar.codigo);
        CHECK(fs::exists(rutaSesion), "guardar: debe crear el archivo");
        CHECK(contiene(normalizar(leerArchivo(rutaSesion)), "x = 41"),
              "guardar: debe conservar la fuente");

        const std::string cargar =
            ":cargar " + rutaSesion.string() + "\nx + 1\n";
        const SalidaProceso rCargar =
            ejecutarRepl(latino, dir, "cargar", cargar);
        CHECK(rCargar.codigo == 0, "cargar: código " << rCargar.codigo);
        CHECK(rCargar.salida == "42\n",
              "cargar: stdout '" << rCargar.salida << "' vs '42\\n'");
    }

    std::cout << "\nResultado: " << g_checks << " comprobaciones, " << g_fallos
              << " fallos\n";
    return g_fallos == 0 ? 0 : 1;
}
