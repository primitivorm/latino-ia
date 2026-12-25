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

std::string escaparRutaLat(const std::string& ruta) {
    std::string r;
    r.reserve(ruta.size() + 8);
    for (char c : ruta) {
        if (c == '\\') r += "\\\\";
        else r += c;
    }
    return r;
}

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
                           const std::string& entrada,
                           const fs::path& cwd = fs::path()) {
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

    // R7: algunas pruebas necesitan ejecutar el REPL con otro cwd para
    // comprobar rutas relativas y el descubrimiento del manifiesto.
    std::string comando;
    if (!cwd.empty()) {
#ifdef _WIN32
        comando = "cd /d " + citar(cwd.string()) + " && ";
#else
        comando = "cd " + citar(cwd.string()) + " && ";
#endif
    }
    comando += citar(latino) + " < " + citar(rutaEntrada.string()) + " > " +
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
                  << " <ruta_latino> <directorio_temporal> [raiz_repo]\n";
        return 2;
    }
    std::error_code ec;
    // El cwd de las pruebas puede cambiar (R7), asi que el binario debe ser
    // absoluto antes de anteponer `cd`.
    std::string latino = fs::absolute(fs::path(argv[1]), ec).string();
    if (ec) {
        ec.clear();
        latino = argv[1];
    }
    const fs::path dir = fs::absolute(fs::path(argv[2]), ec);
    fs::create_directories(dir, ec);
    // Raiz del repo para las pruebas de IA8 que incluyen biblioteca/ia/*.lat
    // y cargan el fixture de ejemplos/datos/. Sin el argumento, se asume
    // three niveles por encima del directorio temporal (build/tests/repl_e2e).
    fs::path raiz = (argc >= 4) ? fs::path(argv[3]) : (dir / ".." / ".." / "..");
    raiz = fs::absolute(raiz, ec);
    if (ec) ec.clear();

    // IA8: entrada del REPL con transformer/muestreo (incluye el fixture
    // versionado y biblioteca/ia; rutas absolutas escapadas para Latino).
    const std::string entradaTransformerRepl = [&]() {
        const std::string transformer = escaparRutaLat(
            (raiz / "biblioteca" / "ia" / "transformer.lat").string());
        const std::string muestreo = escaparRutaLat(
            (raiz / "biblioteca" / "ia" / "muestreo.lat").string());
        const std::string ckpt = escaparRutaLat(
            (raiz / "ejemplos" / "datos" / "ia_transformer.ckpt").string());
        std::string entrada;
        entrada += "incluir \"tensor\"\n";
        entrada += "incluir \"ia\"\n";
        entrada += "incluir \"" + transformer + "\"\n";
        entrada += "incluir \"" + muestreo + "\"\n";
        entrada += "m = transformer_cargar_checkpoint(\"" + ckpt + "\")\n";
        entrada += "l = transformer_forward(m, [1, 4, 2, 7, 0, 3])\n";
        entrada += "avaricioso(l)\n";
        entrada += "c1 = transformer_forward(m, [1, 4], cierto)\n";
        entrada += "c2 = transformer_forward(m, [2, 7], cierto)\n";
        entrada += "c3 = transformer_forward(m, [0], cierto)\n";
        entrada += "c4 = transformer_forward(m, [3], cierto)\n";
        entrada += "m[\"posicion\"]\n";
        entrada += "avaricioso(c4)\n";
        entrada += "ia.semilla(7)\n";
        entrada += "a = muestrear(l, 0.8, 3, 0.9, 1.2, [1, 2])\n";
        entrada += "ia.semilla(7)\n";
        entrada += "b = muestrear(l, 0.8, 3, 0.9, 1.2, [1, 2])\n";
        entrada += "a == b && a >= 0 && a < 12\n";
        entrada += "intentar\n";
        entrada += "    transformer_forward(m, [1, 2, 3], cierto)\n";
        entrada += "atrapar (e)\n";
        entrada += "    escribir(\"capacidad\")\n";
        entrada += "fin\n";
        entrada += "intentar\n";
        entrada += "    tensor.embedding(m[\"pesos\"][\"embedding.tokens\"], [99])\n";
        entrada += "atrapar (e)\n";
        entrada += "    escribir(\"forma\")\n";
        entrada += "fin\n";
        entrada += "m[\"posicion\"]\n";
        return entrada;
    }();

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
        // PLAN_IA.md (IA1): una excepción lanzada por una librería nativa nueva
        // se captura dentro de la celda y la sesión del REPL sigue viva.
        {"error_nativo_ia",
         "incluir \"ia\"\n"
         "intentar\n"
         "    ia.semilla(-1)\n"
         "atrapar (e)\n"
         "    escribir(\"Capturado: \" .. e)\n"
         "fin\n"
         "ia.semilla(7)\n"
         "1 + 1\n",
         "Capturado: ia.semilla: no se admiten valores negativos\n2\n",
         nullptr, nullptr, 0},
        // PLAN_IA.md (IA2): celdas del REPL/JIT con la librería nativa
        // `binario` en latino_runtime_estatico y error de rango capturado sin
        // perder el estado de la sesión.
        {"binario_celdas_repl",
         "incluir \"binario\"\n"
         "b = binario.crear(4)\n"
         "binario.escribir_u32(b, 0, 16909060)\n"
         "binario.leer_u32(b, 0)\n"
         "intentar\n"
         "    binario.leer_u32(b, 2)\n"
         "atrapar (e)\n"
         "    escribir(\"rango\")\n"
         "fin\n"
         "binario.tamanio(b)\n",
         "16909060\nrango\n4\n",
         nullptr, nullptr, 0},
        // PLAN_IA.md (IA3): celdas del REPL/JIT con la librería nativa
        // `tensor` en latino_runtime_estatico: matmul, error de forma
        // capturado sin perder el estado y vista transpuesta.
        {"tensor_celdas_repl",
         "incluir \"tensor\"\n"
         "a = tensor.desde_lista([[1, 2], [3, 4]], \"f64\")\n"
         "b = tensor.desde_lista([[5, 6], [7, 8]], \"f64\")\n"
         "c = tensor.matmul(a, b)\n"
         "tensor.leer(c, [1, 1])\n"
         "intentar\n"
         "    tensor.matmul(a, tensor.ceros([3, 2], \"f64\"))\n"
         "atrapar (e)\n"
         "    escribir(\"forma\")\n"
         "fin\n"
         "t = tensor.transponer(a)\n"
         "tensor.leer(t, [0, 1])\n",
         "50\nforma\n3\n", nullptr, nullptr, 0},
        // PLAN_IA.md (IA8): celdas del REPL/JIT con transformer y muestreo:
        // fixture versionado, cache KV, determinismo del RNG y errores de
        // capacidad/forma capturados sin perder el estado.
        {"transformer_celdas_repl", entradaTransformerRepl.c_str(),
         "8\n6\n8\ncierto\ncapacidad\nforma\n6\n", nullptr, nullptr, 0},
        // PLAN_IA.md (IA5): celdas del REPL/JIT con `serializacion` en
        // latino_runtime_estatico: guardar/cargar safetensors y error capturable
        // sin perder el estado de la sesión.
        {"serializacion_celdas_repl",
         "incluir \"serializacion\"\n"
         "incluir \"tensor\"\n"
         "incluir \"archivo\"\n"
         "w = tensor.desde_lista([[1, 2], [3, 4]], \"f32\")\n"
         "serializacion.guardar_safetensors(\"_repl_ia5.safetensors\", {\"w\": w}, {\"paso\": 3})\n"
         "p = serializacion.cargar_safetensors(\"_repl_ia5.safetensors\")\n"
         "tensor.leer(p[\"w\"], [1, 0])\n"
         "intentar\n"
         "    serializacion.cargar_safetensors(\"_no_existe_repl_ia5.safetensors\")\n"
         "atrapar (e)\n"
         "    escribir(\"error_ckpt\")\n"
         "fin\n"
         "m = serializacion.metadatos(\"_repl_ia5.safetensors\")\n"
         "m[\"paso\"]\n"
         "archivo.borrar(\"_repl_ia5.safetensors\")\n",
         "3\nerror_ckpt\n3\n", nullptr, nullptr, 0},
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

    // R7: `?tema` cubre la tabla estática completa y no distingue mayúsculas.
    {
        struct TemaEsperado {
            const char* comando;
            const char* fragmento;
        };
        static const TemaEsperado temas[] = {
            {"?funcion", "retornar a + b"},
            {"?clase", "clase Punto"},
            {"?estructura", "estructura Par"},
            {"?interfaz", "interfaz Imprimible"},
            {"?enum", "enum Color"},
            {"?macro", "quote $x * 2"},
            {"?hilo", "hilo t(x: 1)"},
            {"?excepcion", "intentar"},
            {"?externo", "externo funcion"},
            {"?modulo", "importar"},
            {"?incluir", "incluir \"cadena\""},
            {"?repl", "REPL evalúa cada entrada"},
            {"?Macro", "quote $x * 2"},
        };
        std::string entrada;
        for (const TemaEsperado& tema : temas)
            entrada += std::string(tema.comando) + "\n";

        const SalidaProceso r = ejecutarRepl(latino, dir, "temas", entrada);
        CHECK(r.codigo == 0, "temas: código " << r.codigo);
        CHECK(r.errores.empty(),
              "temas: stderr inesperado: '" << r.errores << "'");
        for (const TemaEsperado& tema : temas) {
            CHECK(contiene(r.salida, tema.fragmento),
                  "temas: " << tema.comando << " no muestra '"
                            << tema.fragmento << "'; stdout '" << r.salida
                            << "'");
        }
    }

    // R7: `:guardar`/`:cargar` con rutas relativas al cwd y comillas; los
    // errores son claros y la sesión sigue viva.
    {
        const fs::path relativa = "sesion con espacios.lat";
        const fs::path absoluta = dir / relativa;
        std::error_code ec;
        fs::remove(absoluta, ec);

        const SalidaProceso rGuardar = ejecutarRepl(
            latino, dir, "guardar_relativo",
            "x = 7\n"
            "funcion doble_r7(n)\n"
            "    retornar n * 2\n"
            "fin\n"
            ":guardar \"" + relativa.string() + "\"\n", dir);
        CHECK(rGuardar.codigo == 0,
              "guardar_relativo: código " << rGuardar.codigo);
        CHECK(contiene(rGuardar.salida, "Sesión guardada en "),
              "guardar_relativo: stdout '" << rGuardar.salida << "'");
        CHECK(fs::exists(absoluta),
              "guardar_relativo: debe crear " << absoluta.string());
        CHECK(contiene(normalizar(leerArchivo(absoluta)), "x = 7"),
              "guardar_relativo: debe conservar la fuente");
        CHECK(contiene(normalizar(leerArchivo(absoluta)), "funcion doble_r7"),
              "guardar_relativo: debe conservar las declaraciones");

        const SalidaProceso rCargar = ejecutarRepl(
            latino, dir, "cargar_relativo",
            ":cargar \"" + relativa.string() + "\"\ndoble_r7(x) + 1\n", dir);
        CHECK(rCargar.codigo == 0,
              "cargar_relativo: código " << rCargar.codigo);
        CHECK(rCargar.salida == "15\n", "cargar_relativo: stdout '"
                                           << rCargar.salida
                                           << "' vs '15\\n'");

        const SalidaProceso rErrores = ejecutarRepl(
            latino, dir, "guardar_cargar_errores",
            ":guardar\n"
            ":cargar\n"
            ":guardar no_existe_dir/x.lat\n"
            ":cargar no_existe_r7.lat\n"
            "2 + 2\n",
            dir);
        CHECK(rErrores.codigo == 0,
              "guardar_cargar_errores: código " << rErrores.codigo);
        CHECK(rErrores.salida == "4\n",
              "guardar_cargar_errores: la sesión debe seguir viva, stdout '"
                  << rErrores.salida << "'");
        CHECK(contiene(rErrores.errores, "Uso: :guardar <ruta>"),
              "guardar_cargar_errores: falta el uso de :guardar");
        CHECK(contiene(rErrores.errores, "Uso: :cargar <ruta>"),
              "guardar_cargar_errores: falta el uso de :cargar");
        CHECK(contiene(rErrores.errores,
                       "no se pudo guardar la sesión en 'no_existe_dir/x.lat':"),
              "guardar_cargar_errores: falta el motivo del fallo de escritura");
        CHECK(contiene(rErrores.errores,
                       "no se pudo abrir 'no_existe_r7.lat'"),
              "guardar_cargar_errores: falta el error de archivo inexistente");
    }

    // R7: `] nuevo`, `] construir --release` (desde el cwd del paquete),
    // `] ejecutar` y rutas entrecomilladas con espacios.
    {
        const fs::path proyecto = dir / "paquete_r7";
        const fs::path conEspacios = dir / "paquete r7";
        std::error_code ec;
        fs::remove_all(proyecto, ec);
        fs::remove_all(conEspacios, ec);

        const SalidaProceso rNuevo = ejecutarRepl(
            latino, dir, "paquete_nuevo",
            "] nuevo paquete_r7\n"
            "] construir --release --manifiesto paquete_r7\n"
            "2 + 2\n",
            dir);
        CHECK(rNuevo.codigo == 0, "paquete_nuevo: código " << rNuevo.codigo);
        CHECK(contiene(rNuevo.salida, "4\n"),
              "paquete_nuevo: la sesión debe seguir viva, stdout '"
                  << rNuevo.salida << "'");
        CHECK(contiene(rNuevo.errores, "Creando paquete"),
              "paquete_nuevo: el manejador debe informar la creación");
        CHECK(fs::exists(proyecto / "latino.yaml"),
              "paquete_nuevo: debe crear latino.yaml");

        fs::path artefacto = proyecto / "destino" / "produccion" / "paquete_r7";
#ifdef _WIN32
        artefacto += ".exe";
#endif
        CHECK(fs::exists(artefacto),
              "paquete_nuevo: debe generar " << artefacto.string());

        fs::rename(proyecto, conEspacios, ec);
        CHECK(!ec, "paquete_nuevo: renombrar con espacios: " << ec.message());

        // Sin --manifiesto: lo descubre desde el cwd del paquete.
        const SalidaProceso rCwd = ejecutarRepl(
            latino, conEspacios, "paquete_cwd",
            "] construir --release\n"
            "] ejecutar\n"
            "3 + 4\n",
            conEspacios);
        CHECK(rCwd.codigo == 0, "paquete_cwd: código " << rCwd.codigo);
        CHECK(contiene(rCwd.salida, "Hola, mundo"),
              "paquete_cwd: stdout '" << rCwd.salida << "'");
        CHECK(contiene(rCwd.salida, "7\n"),
              "paquete_cwd: la sesión debe seguir viva, stdout '"
                  << rCwd.salida << "'");
        CHECK(contiene(rCwd.errores, "Ejecutable generado"),
              "paquete_cwd: stderr '" << rCwd.errores << "'");

        // Ruta con espacios entrecomillada: el divisor de `]` debe respetar
        // las comillas y no partir el argumento de --manifiesto.
        const SalidaProceso rComillas = ejecutarRepl(
            latino, dir, "paquete_comillas",
            "] ejecutar --manifiesto \"paquete r7\"\n"
            "5 + 5\n",
            dir);
        CHECK(rComillas.codigo == 0,
              "paquete_comillas: código " << rComillas.codigo);
        CHECK(contiene(rComillas.salida, "Hola, mundo"),
              "paquete_comillas: stdout '" << rComillas.salida << "'");
        CHECK(contiene(rComillas.salida, "10\n"),
              "paquete_comillas: la sesión debe seguir viva, stdout '"
                  << rComillas.salida << "'");
    }

    std::cout << "\nResultado: " << g_checks << " comprobaciones, " << g_fallos
              << " fallos\n";
    return g_fallos == 0 ? 0 : 1;
}
