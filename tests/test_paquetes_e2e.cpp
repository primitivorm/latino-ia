// test_paquetes_e2e.cpp
//
// Pruebas extremo a extremo del manejador de paquetes
// (input/PLAN_MANEJADOR_PAQUETES.md). En P4 cubre `latino nuevo` y `latino
// ayuda`, incluida la compilacion del proyecto generado con la CLI actual sin
// editar nada. La fase P6 agrega `latino construir` de punta a punta; P7
// ampliara la suite con `ejecutar`.
//
// Uso: <suite> <compilador> <runtime_dir> <temp_dir> [backend c|llvm]
//
// Los diagnosticos del manejador se comparan en stderr; stdout debe quedar
// vacio para los subcomandos y reservado para el programa del usuario.

#include <cerrno>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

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

struct Entorno {
    std::string compilador;
    std::string runtime;
    fs::path raiz;
    std::string backend;

    ~Entorno() {
        // Windows no permite borrar el directorio de trabajo actual.
        std::error_code error;
        fs::current_path(fs::temp_directory_path(), error);
        fs::remove_all(raiz, error);
    }
};

static std::string q(const std::string& s) { return "\"" + s + "\""; }

static std::string leerArchivo(const fs::path& ruta) {
    std::ifstream archivo(ruta, std::ios::binary);
    std::ostringstream contenido;
    contenido << archivo.rdbuf();
    return contenido.str();
}

static std::string recortar(std::string texto) {
    while (!texto.empty() &&
           std::isspace(static_cast<unsigned char>(texto.back()))) {
        texto.pop_back();
    }
    return texto;
}

// Ejecuta `comando` (ya entrecomillado) con stdout y stderr separados y
// devuelve el codigo de salida del proceso. Se lanza el proceso directamente,
// sin `cmd.exe`, para que las rutas con espacios y las comillas no dependan de
// las reglas de /C de Windows. Los archivos de captura viven en la raiz del
// directorio temporal, no en el cwd del caso.
static int ejecutar(const std::string& comando, const Entorno& entorno,
                    std::string& salida, std::string& error) {
    const fs::path archivoSalida = entorno.raiz / "_stdout.txt";
    const fs::path archivoError = entorno.raiz / "_stderr.txt";
    std::error_code limpieza;
    fs::remove(archivoSalida, limpieza);
    fs::remove(archivoError, limpieza);

#ifdef _WIN32
    SECURITY_ATTRIBUTES atributos{};
    atributos.nLength = sizeof(atributos);
    atributos.bInheritHandle = TRUE;

    HANDLE salidaManejador = CreateFileA(
        archivoSalida.string().c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &atributos, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE errorManejador = CreateFileA(
        archivoError.string().c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &atributos, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE entradaManejador = CreateFileA(
        "NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &atributos,
        OPEN_EXISTING, 0, nullptr);

    if (salidaManejador == INVALID_HANDLE_VALUE ||
        errorManejador == INVALID_HANDLE_VALUE ||
        entradaManejador == INVALID_HANDLE_VALUE) {
        error = "no se pudieron crear los archivos de captura";
        salida.clear();
        if (salidaManejador != INVALID_HANDLE_VALUE) CloseHandle(salidaManejador);
        if (errorManejador != INVALID_HANDLE_VALUE) CloseHandle(errorManejador);
        if (entradaManejador != INVALID_HANDLE_VALUE)
            CloseHandle(entradaManejador);
        return 1;
    }

    STARTUPINFOA arranque{};
    arranque.cb = sizeof(arranque);
    arranque.dwFlags = STARTF_USESTDHANDLES;
    arranque.hStdInput = entradaManejador;
    arranque.hStdOutput = salidaManejador;
    arranque.hStdError = errorManejador;

    PROCESS_INFORMATION proceso{};
    std::string linea = comando;  // CreateProcessA puede modificar el buffer.
    const BOOL iniciado =
        CreateProcessA(nullptr, linea.data(), nullptr, nullptr, TRUE, 0,
                       nullptr, nullptr, &arranque, &proceso);
    const DWORD errorInicio = iniciado ? 0 : GetLastError();

    CloseHandle(salidaManejador);
    CloseHandle(errorManejador);
    CloseHandle(entradaManejador);

    if (!iniciado) {
        salida = leerArchivo(archivoSalida);
        error = "no se pudo iniciar el proceso (error " +
                std::to_string(errorInicio) + ")";
        return 1;
    }

    WaitForSingleObject(proceso.hProcess, INFINITE);
    DWORD codigo = 1;
    GetExitCodeProcess(proceso.hProcess, &codigo);
    CloseHandle(proceso.hThread);
    CloseHandle(proceso.hProcess);

    salida = leerArchivo(archivoSalida);
    error = leerArchivo(archivoError);
    return static_cast<int>(codigo);
#else
    const std::string linea =
        comando + " > " + q(archivoSalida.string()) + " 2> " +
        q(archivoError.string());

    const pid_t proceso = fork();
    if (proceso < 0) {
        salida.clear();
        error = "no se pudo crear el proceso";
        return 1;
    }
    if (proceso == 0) {
        const int fdSalida = open(archivoSalida.c_str(),
                                  O_WRONLY | O_CREAT | O_TRUNC, 0644);
        const int fdError = open(archivoError.c_str(),
                                 O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fdSalida < 0 || fdError < 0) _exit(127);
        dup2(fdSalida, STDOUT_FILENO);
        dup2(fdError, STDERR_FILENO);
        close(fdSalida);
        close(fdError);
        execl("/bin/sh", "sh", "-c", linea.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }

    int estado = 0;
    while (waitpid(proceso, &estado, 0) < 0) {
        if (errno == EINTR) continue;
        salida.clear();
        error = "no se pudo esperar al proceso";
        return 1;
    }

    salida = leerArchivo(archivoSalida);
    error = leerArchivo(archivoError);
    return WIFEXITED(estado) ? WEXITSTATUS(estado) : estado;
#endif
}

static fs::path prepararCaso(const Entorno& entorno, const std::string& nombre) {
    const fs::path dir = entorno.raiz / nombre;
    std::error_code error;
    fs::remove_all(dir, error);
    fs::create_directories(dir, error);
    fs::current_path(dir, error);
    return dir;
}

static std::string sufijoExe() {
#ifdef _WIN32
    return ".exe";
#else
    return "";
#endif
}

static std::string manifiestoBinario(const std::string& nombre) {
    return "# Manifiesto del paquete (subconjunto estricto de YAML, claves en "
           "español).\n"
           "paquete:\n"
           "  nombre: " +
           nombre +
           "\n"
           "  version: 0.1.0\n"
           "\n"
           "objetivo:\n"
           "  tipo: binario\n"
           "  entrada: fuente/principal.lat\n";
}

static std::string manifiestoBiblioteca(const std::string& nombre) {
    return "# Manifiesto del paquete (subconjunto estricto de YAML, claves en "
           "español).\n"
           "paquete:\n"
           "  nombre: " +
           nombre +
           "\n"
           "  version: 0.1.0\n"
           "\n"
           "objetivo:\n"
           "  tipo: biblioteca\n"
           "  entrada: fuente/biblioteca.lat\n";
}

// ---------------------------------------------------------------------------

static void caso_nuevo_bin(const Entorno& entorno) {
    const fs::path dir = prepararCaso(entorno, "nuevo_bin");

    std::string salida;
    std::string error;
    int rc = ejecutar(q(entorno.compilador) + " nuevo hola_mundo --bin",
                      entorno, salida, error);

    CHECK(rc == 0, "nuevo deberia tener exito (rc=" << rc << ")\n" << error);
    CHECK(salida.empty(), "nuevo no debe escribir en stdout");
    CHECK(error.find("Creando paquete binario `hola_mundo`") != std::string::npos,
          "falta el mensaje de creacion en stderr:\n" << error);
    CHECK(error.find("  creado latino.yaml") != std::string::npos,
          "falta 'creado latino.yaml' en stderr");
    CHECK(error.find("  creado fuente/principal.lat") != std::string::npos,
          "falta 'creado fuente/principal.lat' en stderr");
    CHECK(error.find("  creado .gitignore") != std::string::npos,
          "falta 'creado .gitignore' en stderr");

    const fs::path proyecto = dir / "hola_mundo";
    CHECK(leerArchivo(proyecto / "latino.yaml") ==
              manifiestoBinario("hola_mundo"),
          "latino.yaml no coincide con la plantilla binaria del plan");
    CHECK(leerArchivo(proyecto / "fuente" / "principal.lat") ==
              "funcion principal()\n"
              "    escribir(\"Hola, mundo\")\n"
              "fin\n",
          "fuente/principal.lat no coincide con la plantilla del plan");
    CHECK(leerArchivo(proyecto / ".gitignore") == "destino/\n",
          ".gitignore no coincide con la plantilla del plan");
    CHECK(!fs::exists(proyecto / "fuente" / "biblioteca.lat"),
          "el paquete binario no deberia generar biblioteca.lat");

    // Criterio de aceptacion de P4: el proyecto generado compila con la CLI
    // actual sin editar nada y su programa produce la salida esperada.
    const fs::path exe = proyecto / ("hola_mundo" + sufijoExe());
    rc = ejecutar(q(entorno.compilador) + " " +
                      q((proyecto / "fuente" / "principal.lat").string()) +
                      " -o " + q(exe.string()) + " --runtime " +
                      q(entorno.runtime) + " --backend " + entorno.backend,
                  entorno, salida, error);
    CHECK(rc == 0, "el proyecto generado deberia compilar con la CLI actual\n"
                       << error << salida);
    if (rc == 0) {
        rc = ejecutar(q(exe.string()), entorno, salida, error);
        CHECK(rc == 0, "el ejecutable generado deberia correr (rc=" << rc << ")");
        CHECK(recortar(salida) == "Hola, mundo",
              "salida inesperada del proyecto generado: '" << salida << "'");
    }
}

static void caso_nuevo_lib(const Entorno& entorno) {
    const fs::path dir = prepararCaso(entorno, "nuevo_lib");

    std::string salida;
    std::string error;
    int rc = ejecutar(q(entorno.compilador) + " nuevo --lib utilidades",
                      entorno, salida, error);

    CHECK(rc == 0, "nuevo --lib deberia tener exito (rc=" << rc << ")\n"
                                                          << error);
    CHECK(salida.empty(), "nuevo no debe escribir en stdout");
    CHECK(error.find("Creando paquete biblioteca `utilidades`") !=
              std::string::npos,
          "falta el mensaje de creacion de biblioteca en stderr:\n" << error);

    const fs::path proyecto = dir / "utilidades";
    CHECK(leerArchivo(proyecto / "latino.yaml") ==
              manifiestoBiblioteca("utilidades"),
          "latino.yaml no coincide con la plantilla de biblioteca del plan");
    CHECK(leerArchivo(proyecto / "fuente" / "biblioteca.lat") ==
              "exportar funcion saludar(nombre)\n"
              "    retornar \"Hola, \" .. nombre\n"
              "fin\n",
          "fuente/biblioteca.lat no coincide con la plantilla del plan");
    CHECK(leerArchivo(proyecto / ".gitignore") == "destino/\n",
          ".gitignore no coincide con la plantilla del plan");
    CHECK(!fs::exists(proyecto / "fuente" / "principal.lat"),
          "la biblioteca no deberia generar principal.lat");

    // La plantilla de biblioteca recorre el pipeline completo con --solo-c.
    const fs::path artefacto = proyecto / "utilidades.c";
    rc = ejecutar(q(entorno.compilador) + " " +
                      q((proyecto / "fuente" / "biblioteca.lat").string()) +
                      " --solo-c -o " + q(artefacto.string()) +
                      " --runtime " + q(entorno.runtime),
                  entorno, salida, error);
    CHECK(rc == 0, "la biblioteca generada deberia compilar con --solo-c\n"
                       << error << salida);
    CHECK(fs::exists(artefacto) && fs::file_size(artefacto) > 0,
          "el artefacto C de la biblioteca deberia existir y no estar vacio");

    // Alias espanol de --lib.
    const int rcAlias =
        ejecutar(q(entorno.compilador) +
                      " nuevo biblioteca_alias --biblioteca",
                  entorno, salida, error);
    CHECK(rcAlias == 0, "--biblioteca deberia funcionar (rc=" << rcAlias << ")\n"
                                                              << error);
    CHECK(leerArchivo(dir / "biblioteca_alias" / "latino.yaml") ==
              manifiestoBiblioteca("biblioteca_alias"),
          "--biblioteca deberia generar la plantilla de biblioteca");
}

static void caso_nuevo_default(const Entorno& entorno) {
    const fs::path dir = prepararCaso(entorno, "nuevo_default");

    std::string salida;
    std::string error;
    const int rc = ejecutar(q(entorno.compilador) + " nuevo por_defecto",
                            entorno, salida, error);

    CHECK(rc == 0, "nuevo sin flags deberia tener exito (rc=" << rc << ")\n"
                                                              << error);
    CHECK(leerArchivo(dir / "por_defecto" / "latino.yaml") ==
              manifiestoBinario("por_defecto"),
          "sin --lib deberia crear un paquete binario");
    CHECK(fs::exists(dir / "por_defecto" / "fuente" / "principal.lat"),
          "sin --lib deberia crear principal.lat");

    // Alias espanol de --bin.
    const int rcAlias =
        ejecutar(q(entorno.compilador) + " nuevo --binario alias", entorno,
                 salida, error);
    CHECK(rcAlias == 0, "--binario deberia funcionar (rc=" << rcAlias << ")\n"
                                                           << error);
    CHECK(fs::exists(dir / "alias" / "fuente" / "principal.lat"),
          "--binario deberia crear principal.lat");
}

static void caso_nuevo_conflicto(const Entorno& entorno) {
    const fs::path dir = prepararCaso(entorno, "nuevo_conflicto");

    std::string salida;
    std::string error;
    const int rc = ejecutar(
        q(entorno.compilador) + " nuevo conflicto --bin --lib",
        entorno, salida, error);

    CHECK(rc == 2, "--bin con --lib deberia ser un error de uso (rc=2), fue "
                       << rc);
    CHECK(!fs::exists(dir / "conflicto"),
          "un conflicto de opciones no deberia crear el paquete");
    CHECK(error.find("--bin") != std::string::npos &&
              error.find("--lib") != std::string::npos,
          "el mensaje del conflicto deberia nombrar --bin y --lib:\n" << error);
}

static void caso_nuevo_existente(const Entorno& entorno) {
    const fs::path dir = prepararCaso(entorno, "nuevo_existente");

    std::error_code errorFs;
    fs::create_directories(dir / "existente", errorFs);
    CHECK(!errorFs, "no se pudo preparar el directorio existente");
    {
        std::ofstream marcador(dir / "existente" / "latino.yaml",
                               std::ios::binary);
        marcador << "MIO\n";
    }

    std::string salida;
    std::string error;
    const int rc =
        ejecutar(q(entorno.compilador) + " nuevo existente", entorno, salida,
                 error);

    CHECK(rc == 1, "un directorio existente deberia dar rc=1, fue " << rc);
    CHECK(error.find("ya existe") != std::string::npos,
          "el mensaje deberia avisar que el directorio ya existe:\n" << error);
    CHECK(leerArchivo(dir / "existente" / "latino.yaml") == "MIO\n",
          "no deberia sobrescribir un paquete existente");
    CHECK(!fs::exists(dir / "existente" / "fuente"),
          "no deberia crear fuente/ dentro del directorio existente");
}

static void caso_nuevo_nombre_invalido(const Entorno& entorno) {
    const std::vector<std::string> invalidos = {"Hola", "con", "hola.mundo"};

    int indice = 0;
    for (const std::string& nombre : invalidos) {
        const fs::path dir =
            prepararCaso(entorno, "nuevo_nombre_" + std::to_string(++indice));

        std::string salida;
        std::string error;
        const int rc = ejecutar(q(entorno.compilador) + " nuevo " + q(nombre),
                                entorno, salida, error);

        CHECK(rc == 2, "el nombre '" << nombre
                                     << "' deberia rechazarse con rc=2, fue "
                                     << rc);
        CHECK(!fs::exists(dir / nombre),
              "un nombre invalido no deberia crear '" << nombre << "'");
    }
}

// ---------------------------------------------------------------------------
// Fase P6: `latino construir`
// ---------------------------------------------------------------------------

static std::string comandoConstruir(const Entorno& entorno,
                                    const std::string& extra = "") {
    std::string comando = q(entorno.compilador) + " construir --backend " +
                          entorno.backend + " --runtime " +
                          q(entorno.runtime);
    if (!extra.empty()) comando += " " + extra;
    return comando;
}

static fs::path prepararProyecto(const Entorno& entorno, const std::string& caso,
                                 const std::string& nombre, bool biblioteca) {
    const fs::path dir = prepararCaso(entorno, caso);
    const std::string flag = biblioteca ? " --lib" : " --bin";

    std::string salida;
    std::string error;
    const int rc =
        ejecutar(q(entorno.compilador) + " nuevo " + nombre + flag, entorno,
                 salida, error);
    CHECK(rc == 0, "preparar '" << nombre << "' con nuevo deberia funcionar: "
                                << error);
    return dir / nombre;
}

static void caso_construir_depuracion(const Entorno& entorno) {
    const fs::path proyecto =
        prepararProyecto(entorno, "construir_depuracion", "hola_construir", false);

    std::error_code errorFs;
    fs::current_path(proyecto, errorFs);
    CHECK(!errorFs, "no se pudo entrar al proyecto");

    std::string salida;
    std::string error;
    const int rc = ejecutar(comandoConstruir(entorno), entorno, salida, error);

    CHECK(rc == 0, "construir deberia tener exito (rc=" << rc << ")\n" << error);
    CHECK(salida.empty(), "construir no debe escribir en stdout:\n" << salida);
    CHECK(error.find("Compilando hola_construir v0.1.0 (perfil depuracion, "
                     "backend " +
                         entorno.backend + ")") != std::string::npos,
          "falta el mensaje de progreso de construccion:\n" << error);

    const fs::path artefacto =
        proyecto / "destino" / "depuracion" /
        ("hola_construir" + sufijoExe());
    CHECK(fs::is_regular_file(artefacto),
          "deberia existir el artefacto en destino/depuracion/: "
              << artefacto.string());
    CHECK(error.find("Artefacto: destino/depuracion/hola_construir") !=
              std::string::npos,
          "el mensaje deberia mostrar la ruta relativa del artefacto:\n"
              << error);

    if (fs::is_regular_file(artefacto)) {
        const int rcEjecucion = ejecutar(q(artefacto.string()), entorno, salida,
                                         error);
        CHECK(rcEjecucion == 0,
              "el ejecutable construido deberia correr (rc=" << rcEjecucion
                                                             << ")");
        CHECK(recortar(salida) == "Hola, mundo",
              "salida inesperada del artefacto: '" << salida << "'");
    }
}

static void caso_construir_produccion(const Entorno& entorno) {
    const fs::path proyecto =
        prepararProyecto(entorno, "construir_produccion", "hola_release", false);

    std::error_code errorFs;
    fs::current_path(proyecto, errorFs);
    CHECK(!errorFs, "no se pudo entrar al proyecto");

    std::string salida;
    std::string error;
    const int rc = ejecutar(comandoConstruir(entorno, "--release"), entorno,
                            salida, error);

    CHECK(rc == 0, "construir --release deberia tener exito (rc=" << rc << ")\n"
                                                                 << error);
    CHECK(salida.empty(), "construir no debe escribir en stdout:\n" << salida);
    CHECK(error.find("perfil produccion") != std::string::npos,
          "el perfil deberia ser produccion:\n" << error);

    const fs::path artefacto =
        proyecto / "destino" / "produccion" /
        ("hola_release" + sufijoExe());
    CHECK(fs::is_regular_file(artefacto),
          "deberia existir el artefacto en destino/produccion/: "
              << artefacto.string());
    CHECK(!fs::exists(proyecto / "destino" / "depuracion"),
          "--release no deberia crear destino/depuracion/");

    if (fs::is_regular_file(artefacto)) {
        const int rcEjecucion = ejecutar(q(artefacto.string()), entorno, salida,
                                         error);
        CHECK(rcEjecucion == 0, "el binario de produccion deberia correr");
        CHECK(recortar(salida) == "Hola, mundo",
              "el perfil produccion no deberia cambiar la salida: '"
                  << salida << "'");
    }
}

static void caso_construir_subdirectorio(const Entorno& entorno) {
    const fs::path proyecto =
        prepararProyecto(entorno, "construir_subdirectorio", "desde_fuente", false);

    std::error_code errorFs;
    fs::current_path(proyecto / "fuente", errorFs);
    CHECK(!errorFs, "no se pudo entrar a fuente/");

    std::string salida;
    std::string error;
    const int rc = ejecutar(comandoConstruir(entorno), entorno, salida, error);

    CHECK(rc == 0, "construir desde fuente/ deberia encontrar latino.yaml "
                   "(rc=" << rc << ")\n" << error);
    CHECK(fs::is_regular_file(proyecto / "destino" / "depuracion" /
                              ("desde_fuente" + sufijoExe())),
          "el artefacto deberia quedar en el directorio del manifiesto, no en "
          "el subdirectorio actual");
}

static void caso_construir_biblioteca(const Entorno& entorno) {
    const fs::path proyecto =
        prepararProyecto(entorno, "construir_biblioteca", "utilidades", true);

    std::error_code errorFs;
    fs::current_path(proyecto, errorFs);
    CHECK(!errorFs, "no se pudo entrar al proyecto");

    std::string salida;
    std::string error;
    const int rc = ejecutar(comandoConstruir(entorno), entorno, salida, error);

    CHECK(rc == 0, "construir una biblioteca deberia tener exito (rc=" << rc
                                                                      << ")\n"
                                                                      << error);
    CHECK(salida.empty(), "construir no debe escribir en stdout:\n" << salida);
    CHECK(error.find("Verificando biblioteca utilidades") != std::string::npos,
          "falta el mensaje de verificacion de biblioteca:\n" << error);

    const std::string extension =
        entorno.backend == "llvm" ? ".ll" : ".c";
    const fs::path artefacto =
        proyecto / "destino" / "depuracion" / ("utilidades" + extension);
    CHECK(fs::is_regular_file(artefacto) && fs::file_size(artefacto) > 0,
          "deberia existir el artefacto de verificacion "
              << artefacto.string());
    CHECK(error.find("Artefacto de verificacion: destino/depuracion/"
                     "utilidades" +
                         extension) != std::string::npos,
          "el mensaje deberia indicar el artefacto de verificacion:\n" << error);
    CHECK(!fs::exists(proyecto / "destino" / "depuracion" /
                      ("utilidades" + sufijoExe())),
          "una biblioteca no deberia enlazarse a un ejecutable");
}

static void caso_construir_sin_manifiesto(const Entorno& entorno) {
    prepararCaso(entorno, "construir_sin_manifiesto");

    std::string salida;
    std::string error;
    const int rc = ejecutar(comandoConstruir(entorno), entorno, salida, error);

    CHECK(rc == 2, "construir sin manifiesto deberia dar rc=2, fue " << rc);
    CHECK(salida.empty(), "construir no debe escribir en stdout");
    CHECK(error.find("latino.yaml") != std::string::npos,
          "el error deberia mencionar latino.yaml:\n" << error);
}

static void caso_construir_manifiesto_invalido(const Entorno& entorno) {
    const fs::path proyecto =
        prepararProyecto(entorno, "construir_manifiesto_invalido", "roto", false);

    {
        std::ofstream manifiesto(proyecto / "latino.yaml", std::ios::binary);
        manifiesto << "paquete:\n"
                      "  nombre: roto\n"
                      "  version: 0.1.0\n"
                      "clave_desconocida: 1\n";
    }

    std::error_code errorFs;
    fs::current_path(proyecto, errorFs);
    CHECK(!errorFs, "no se pudo entrar al proyecto");

    std::string salida;
    std::string error;
    const int rc = ejecutar(comandoConstruir(entorno), entorno, salida, error);

    CHECK(rc == 2, "un manifiesto invalido deberia dar rc=2, fue " << rc);
    CHECK(error.find("clave_desconocida") != std::string::npos,
          "el error deberia nombrar la clave desconocida:\n" << error);
    CHECK(error.find("latino.yaml:") != std::string::npos,
          "el error deberia indicar archivo y linea:\n" << error);
    CHECK(!fs::exists(proyecto / "destino"),
          "un manifiesto invalido no deberia crear destino/");
}

static void caso_ayuda(const Entorno& entorno) {
    prepararCaso(entorno, "ayuda");

    for (const std::string& bandera : {std::string("ayuda"),
                                       std::string("--ayuda"),
                                       std::string("-h")}) {
        std::string salida;
        std::string error;
        const int rc =
            ejecutar(q(entorno.compilador) + " " + bandera, entorno, salida,
                     error);

        CHECK(rc == 0, "'latino " << bandera << "' deberia dar rc=0, fue " << rc);
        CHECK(salida.find("latino nuevo") != std::string::npos,
              "la ayuda deberia mencionar `latino nuevo`");
        CHECK(salida.find("latino construir") != std::string::npos,
              "la ayuda deberia mencionar `latino construir`");
        CHECK(salida.find("latino ejecutar") != std::string::npos,
              "la ayuda deberia mencionar `latino ejecutar`");
        CHECK(error.empty(),
              "la ayuda no deberia escribir en stderr:\n" << error);
    }
}

int main(int argc, char* argv[]) {
    if (argc < 4) {
        std::cerr << "Uso: " << argv[0]
                  << " <compilador> <runtime_dir> <temp_dir> [backend c|llvm]\n";
        return 2;
    }

    Entorno entorno;
    // Los casos cambian el directorio de trabajo; resolver las rutas ahora
    // para que el contrato <compilador> <runtime_dir> acepte rutas relativas.
    entorno.compilador = fs::absolute(argv[1]).string();
    entorno.runtime = fs::absolute(argv[2]).string();
    entorno.raiz = fs::absolute(argv[3]);
    entorno.backend = (argc >= 5) ? argv[4] : "c";

    std::error_code error;
    fs::remove_all(entorno.raiz, error);
    fs::create_directories(entorno.raiz, error);
    if (error) {
        std::cerr << "No se pudo preparar " << entorno.raiz.string() << ": "
                  << error.message() << "\n";
        return 1;
    }

    const std::vector<std::pair<const char*, void (*)(const Entorno&)>> casos = {
        {"nuevo_bin", caso_nuevo_bin},
        {"nuevo_lib", caso_nuevo_lib},
        {"nuevo_default", caso_nuevo_default},
        {"nuevo_conflicto", caso_nuevo_conflicto},
        {"nuevo_existente", caso_nuevo_existente},
        {"nuevo_nombre_invalido", caso_nuevo_nombre_invalido},
        {"construir_depuracion", caso_construir_depuracion},
        {"construir_produccion", caso_construir_produccion},
        {"construir_subdirectorio", caso_construir_subdirectorio},
        {"construir_biblioteca", caso_construir_biblioteca},
        {"construir_sin_manifiesto", caso_construir_sin_manifiesto},
        {"construir_manifiesto_invalido", caso_construir_manifiesto_invalido},
        {"ayuda", caso_ayuda},
    };

    for (const auto& caso : casos) {
        const int fallosAntes = g_fallos;
        caso.second(entorno);
        if (g_fallos == fallosAntes) {
            std::cout << "[PASO] " << caso.first << "\n";
        }
    }

    std::cout << "\nComprobaciones: " << g_checks << "   Fallos: " << g_fallos
              << std::endl;
    if (g_fallos == 0) {
        std::cout << "TODAS LAS PRUEBAS E2E DEL MANEJADOR PASARON."
                  << std::endl;
    }
    return g_fallos == 0 ? 0 : 1;
}
