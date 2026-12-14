// repl.cpp — front-end interactivo y no interactivo del REPL
// (input/PLAN_REPL.md, R5/R6).
//
// Responsabilidades:
//   - acumular líneas en una celda y decidir cuándo está completa (D6: el
//     parser marca `incompleto` cuando el error cae sobre EOF, y una
//     heurística léxica mínima pide continuación si la última línea termina en
//     un operador o deja comillas/paréntesis/corchetes/llaves abiertos);
//   - imprimir prompts solo cuando stdin es un terminal (D8);
//   - despachar los comandos de sesión (`:...`) y modos (`?`, `]`);
//   - delegar la lectura en `EditorLinea` (R6: editor raw, historial y
//     colores en TTY; `getline` en tubería) y su `Cancelada` en Ctrl-C;
//   - salir con el mismo camino seguro que `--jit` (D11: `lat_liberar_todo`,
//     `fflush` y `_Exit`, para no desenrollar C++ sobre el LLJIT), restaurando
//     el terminal y guardando el historial antes, porque `_Exit` no ejecuta
//     destructores.

#include "repl.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "cli_paquetes.h"
#include "editor_linea.h"
#include "manejador_paquetes.h"
#include "sesion_repl.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

extern "C" {
#include "latino.h"
}

namespace {

// ---------------------------------------------------------------------------
// Utilidades de texto
// ---------------------------------------------------------------------------

bool esEspacio(char c) {
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

std::string recortar(const std::string& texto) {
    size_t inicio = 0;
    while (inicio < texto.size() && esEspacio(texto[inicio])) ++inicio;
    size_t fin = texto.size();
    while (fin > inicio && esEspacio(texto[fin - 1])) --fin;
    return texto.substr(inicio, fin - inicio);
}

std::string primeraPalabra(const std::string& texto) {
    size_t fin = 0;
    while (fin < texto.size() && !esEspacio(texto[fin])) ++fin;
    return texto.substr(0, fin);
}

// Divide la línea de un comando de paquete en argumentos respetando comillas
// simples o dobles, igual que el shell entrega los argv a la CLI. Es necesario
// para `--manifiesto "ruta con espacios"` y para los argumentos del programa
// tras `--`. Las barras invertidas son literales (rutas de Windows).
// Devuelve false si queda una comilla sin cerrar.
bool dividirArgumentos(const std::string& texto,
                       std::vector<std::string>* partes) {
    partes->clear();
    std::string actual;
    bool enToken = false;
    char comilla = 0;

    for (char c : texto) {
        if (comilla != 0) {
            if (c == comilla)
                comilla = 0;
            else
                actual.push_back(c);
            continue;
        }
        if (c == '"' || c == '\'') {
            comilla = c;
            enToken = true;
            continue;
        }
        if (esEspacio(c)) {
            if (enToken) {
                partes->push_back(actual);
                actual.clear();
                enToken = false;
            }
            continue;
        }
        actual.push_back(c);
        enToken = true;
    }
    if (comilla != 0) return false;
    if (enToken) partes->push_back(actual);
    return true;
}

// `:guardar` / `:cargar` reciben la ruta como el resto de la línea: si el
// usuario la entrecomilla entera, se quitan las comillas; si no, se conservan
// los espacios internos sin obligar a entrecomillar.
std::string descomillarRuta(const std::string& texto) {
    if (texto.size() >= 2) {
        const char comilla = texto.front();
        if ((comilla == '"' || comilla == '\'') && texto.back() == comilla)
            return texto.substr(1, texto.size() - 2);
    }
    return texto;
}

// ---------------------------------------------------------------------------
// Detección de terminal (D8)
// ---------------------------------------------------------------------------

bool esTerminalEntrada() {
#ifdef _WIN32
    DWORD modo;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &modo) != 0;
#else
    return isatty(STDIN_FILENO) != 0;
#endif
}

// ---------------------------------------------------------------------------
// Heurística de celda incompleta (D6)
// ---------------------------------------------------------------------------
//
// Regla del REPL, no de la gramática: un salto de línea sigue siendo
// terminador de sentencia en un archivo `.lat`. Aquí solo se evita invocar al
// parser (y sus diagnósticos) cuando la entrada visiblemente necesita más
// líneas.
struct EstadoLexico {
    char comilla = 0;     // comilla de la cadena abierta, o 0
    int parentesis = 0;
    int corchetes = 0;
    int llaves = 0;
    char ultimo = 0;      // último carácter significativo fuera de comentarios
    size_t finUltimo = 0; // posición (exclusiva) de ese carácter
};

EstadoLexico escanearEstado(const std::string& fuente) {
    EstadoLexico estado;
    bool escape = false;
    bool comentario = false;

    for (size_t i = 0; i < fuente.size(); ++i) {
        const char c = fuente[i];
        if (comentario) {
            if (c == '\n') comentario = false;
            continue;
        }
        if (estado.comilla != 0) {
            if (escape) {
                escape = false;
            } else if (c == '\\') {
                escape = true;
            } else if (c == estado.comilla) {
                estado.comilla = 0;
            }
            continue;
        }
        if (c == '#') {
            comentario = true;
            continue;
        }
        if (c == '"' || c == '\'') {
            estado.comilla = c;
            estado.ultimo = c;
            estado.finUltimo = i + 1;
            continue;
        }
        if (c == '(') ++estado.parentesis;
        else if (c == ')' && estado.parentesis > 0) --estado.parentesis;
        else if (c == '[') ++estado.corchetes;
        else if (c == ']' && estado.corchetes > 0) --estado.corchetes;
        else if (c == '{') ++estado.llaves;
        else if (c == '}' && estado.llaves > 0) --estado.llaves;
        if (!esEspacio(c)) {
            estado.ultimo = c;
            estado.finUltimo = i + 1;
        }
    }
    return estado;
}

// Operador binario en espera de operando (incluye comas de listas y el ':' de
// un `caso` o de un ternario).
bool operadorEnEspera(char ultimo) {
    static const std::string operadores = "+-*/%^=<>!&|,:?";
    return ultimo != 0 && operadores.find(ultimo) != std::string::npos;
}

bool entradaIncompleta(const std::string& fuente) {
    const EstadoLexico estado = escanearEstado(fuente);
    return estado.comilla != 0 || estado.parentesis > 0 ||
           estado.corchetes > 0 || estado.llaves > 0 ||
           operadorEnEspera(estado.ultimo);
}

// ---------------------------------------------------------------------------
// Ayuda (R5: tabla estática, en español)
// ---------------------------------------------------------------------------

void imprimirAyudaRepl(std::ostream& salida) {
    salida <<
        "REPL de Latino\n"
        "==============\n"
        "\n"
        "Escribe una celda (una o varias líneas) y pulsa Enter. Los bloques\n"
        "abiertos (`si`, `funcion`, `clase`, ...) admiten continuación con el\n"
        "prompt `latino(continuación)>` hasta su `fin`. Un error de compilación\n"
        "o de ejecución descarta la celda y la sesión continúa.\n"
        "\n"
        "El valor de la última expresión de la celda se muestra y queda en `ans`.\n"
        "\n"
        "Sintaxis rápida\n"
        "---------------\n"
        "  x = 42                  variable             \"hola\"     cadena\n"
        "  [1, 2, 3]               lista                {\"a\": 1}   diccionario\n"
        "  si cond ... fin         condicional          para i en rango(5) ... fin\n"
        "  desde i = 1 hasta 5     bucle                mientras cond ... fin\n"
        "  funcion f(a, b) ... fin función             f(1, 2)\n"
        "  clase Punto ... fin     POO                  nuevo Punto(2, 3)\n"
        "  incluir \"cadena\"        librería             cadena.mayusculas(\"hola\")\n"
        "  \"..\" concatena, \"~=\" compara con RegEx, cond ? a : b es el ternario\n"
        "\n"
        "Comandos de sesión\n"
        "------------------\n"
        "  :ayuda, ?               esta ayuda\n"
        "  ?tema                   ayuda de un tema (?funcion, ?clase, ?macro, ...)\n"
        "  :salir, :q              libera el runtime y termina\n"
        "  :limpiar                limpia la pantalla (solo en terminal)\n"
        "  :reiniciar              descarta el JIT y el estado de la sesión\n"
        "  :guardar <ruta>         guarda las celdas exitosas como fuente .lat\n"
        "  :cargar <ruta>          evalúa un archivo como una celda\n"
        "  :historial              muestra el historial numerado\n"
        "  Las rutas con espacios admiten comillas: :guardar \"mi sesion.lat\"\n"
        "\n"
        "Manejador de paquetes\n"
        "---------------------\n"
        "  ] nuevo <nombre> [--bin|--lib]\n"
        "  ] construir [--release] [--backend c|llvm] [--manifiesto <ruta>]\n"
        "  ] ejecutar  [opciones] [-- <argumentos del programa>]\n"
        "  ] ayuda\n"
        "  Las rutas con espacios también se entrecomillan en `]`.\n"
        "\n"
        "Temas disponibles: funcion, clase, estructura, interfaz, enum, macro,\n"
        "hilo, excepcion, externo, modulo, incluir, repl\n";
}

void imprimirTema(const std::string& tema, std::ostream& salida,
                  std::ostream& errores) {
    struct Tema {
        const char* nombre;
        const char* texto;
    };
    static const Tema temas[] = {
        {"funcion",
         "funcion nombre(a, b)\n"
         "    retornar a + b\n"
         "fin\n"
         "\n"
         "Las funciones de nivel superior persisten entre celdas. Se admiten\n"
         "anotaciones de tipo opcionales (`a: numero`) y varios valores de\n"
         "retorno: `retornar a, b` con `x, y = f(...)`.\n"},
        {"clase",
         "clase Punto\n"
         "    publico x: numero\n"
         "    funcion Punto(x: numero)\n"
         "        este.x = x\n"
         "    fin\n"
         "fin\n"
         "\n"
         "Se admiten herencia (`extiende`), interfaces (`implementa`),\n"
         "`nuevo`, `este`, `base` y el operador `es`.\n"},
        {"estructura",
         "estructura Par\n"
         "    publico a: numero\n"
         "    publico b: numero\n"
         "fin\n"
         "\n"
         "Las estructuras se comportan como clases de datos; el acceso a sus\n"
         "campos es el mismo que en una clase.\n"},
        {"interfaz",
         "interfaz Imprimible\n"
         "    funcion imprimir()\n"
         "fin\n"
         "\n"
         "Una clase declara la interfaz con `implementa Imprimible`; los\n"
         "genéricos pueden restringirse a interfaces con `<T: Imprimible>`.\n"},
        {"enum",
         "enum Color:\n"
         "    Rojo,\n"
         "    Verde\n"
         "fin\n"
         "\n"
         "Los miembros se usan como `Color.Rojo`.\n"},
        {"macro",
         "macro doble(x)\n"
         "    retornar quote $x * 2 fin\n"
         "fin\n"
         "@doble 21\n"
         "\n"
         "Las macros se expanden en tiempo de compilación y persisten entre\n"
         "celdas. También existen @mostrar, @afirmar, @tiempo y @expandir_macro.\n"},
        {"hilo",
         "hilo t(x: 1)\n"
         "    escribir(x)\n"
         "fin\n"
         "esperar t\n"
         "\n"
         "También existe la API hilos.crear/esperar/dormir/rendir y los\n"
         "cerrojos con bloquear/cerrojo_liberar.\n"},
        {"excepcion",
         "intentar\n"
         "    lanzar nuevo Error(\"algo\")\n"
         "atrapar (e: Error)\n"
         "    escribir(e.mensaje)\n"
         "finalmente\n"
         "    escribir(\"fin\")\n"
         "fin\n"
         "\n"
         "Las excepciones son unchecked: solo fallan en runtime si se ejecuta\n"
         "`lanzar` sin un `intentar` activo (y el REPL se recupera de ello).\n"},
        {"externo",
         "externo funcion longitud(cadena como cadena): entero64\n"
         "\n"
         "inseguro\n"
         "    longitud(\"hola\")\n"
         "fin\n"
         "\n"
         "Toda llamada a una función `externo` debe ir dentro de `inseguro`.\n"},
        {"modulo",
         "exportar funcion saludo()\n"
         "    retornar \"hola\"\n"
         "fin\n"
         "\n"
         "importar { saludo } desde \"otro.lat\"\n"
         "importar * como otro desde \"otro.lat\"\n"
         "\n"
         "Volver a importar el mismo módulo en otra celda se rechaza como\n"
         "redefinición (limitación v1): usa los nombres ya importados.\n"},
        {"incluir",
         "incluir \"cadena\"\n"
         "cadena.mayusculas(\"hola\")\n"
         "\n"
         "Incluir dos veces el mismo archivo en celdas distintas se ignora en\n"
         "silencio, igual que en un archivo .lat normal.\n"},
        {"repl",
         "El REPL evalúa cada entrada como una celda y conserva el estado:\n"
         "variables, funciones, clases, estructuras, interfaces, enums, macros,\n"
         "`incluir`/`importar` y `externo`.\n"
         "\n"
         "Usa `latino` sin argumentos o `latino --repl` (requiere el backend\n"
         "LLVM). Con stdin redirigido no se muestran prompts ni colores.\n"
         "\n"
         ":ayuda muestra la hoja completa.\n"},
    };

    std::string buscado = tema;
    for (char& c : buscado)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    for (const Tema& t : temas) {
        if (buscado == t.nombre) {
            salida << t.texto << '\n';
            return;
        }
    }
    errores << "Tema desconocido: " << tema
            << ". Temas disponibles: funcion, clase, estructura, interfaz, "
               "enum, macro, hilo, excepcion, externo, modulo, incluir, repl\n";
}

// ---------------------------------------------------------------------------
// Comandos de sesión (`:`) y modos (`?`, `]`)
// ---------------------------------------------------------------------------

enum class FinComando { Continuar, Salir };

int ejecutarComandoPaquete(const std::vector<std::string>& argumentos,
                           std::ostream& salida, std::ostream& errores) {
    if (argumentos.empty()) {
        errores << "Falta el subcomando de paquete. Usa `] ayuda`.\n";
        return 2;
    }
    const std::string subcomando = argumentos[0];
    const std::vector<std::string> resto(argumentos.begin() + 1,
                                         argumentos.end());

    if (subcomando == "ayuda" || subcomando == "--ayuda" ||
        subcomando == "-h") {
        imprimirAyuda(salida);
        return 0;
    }
    if (subcomando == "nuevo") {
        OpcionesNuevo opciones;
        if (parsearOpcionesNuevo(resto, &opciones, errores) != 0) return 2;
        return crearPaqueteNuevo(opciones);
    }
    if (subcomando == "construir" || subcomando == "ejecutar") {
        const bool permiteArgumentos = subcomando == "ejecutar";
        OpcionesConstruir opciones;
        std::vector<std::string> argumentosPrograma;
        if (parsearOpcionesConstruir(resto, subcomando.c_str(),
                                     permiteArgumentos, &opciones,
                                     &argumentosPrograma, errores) != 0)
            return 2;
        if (permiteArgumentos)
            return ejecutarPaquete(opciones, argumentosPrograma);
        return construirPaquete(opciones);
    }

    errores << "Subcomando de paquete desconocido: " << subcomando
            << ". Usa `] ayuda`.\n";
    return 2;
}

FinComando ejecutarComandoSesion(const std::string& linea, SesionRepl& sesion,
                                 EditorLinea& editor, std::ostream& salida,
                                 std::ostream& errores) {
    const std::string comando = primeraPalabra(linea);
    const std::string resto = recortar(linea.substr(comando.size()));

    if (comando == ":salir" || comando == ":q") return FinComando::Salir;

    if (comando == ":ayuda" || comando == ":h") {
        imprimirAyudaRepl(salida);
        salida.flush();
        return FinComando::Continuar;
    }
    if (comando == ":limpiar" || comando == ":clear" || comando == ":cls") {
        editor.limpiarPantalla();
        return FinComando::Continuar;
    }
    if (comando == ":reiniciar") {
        sesion.reiniciar();
        if (!sesion.errorInicial().empty()) {
            errores << "Error: no se pudo reiniciar el REPL: "
                    << sesion.errorInicial() << '\n';
        } else {
            salida << "Sesión reiniciada.\n";
            salida.flush();
        }
        return FinComando::Continuar;
    }
    if (comando == ":guardar") {
        if (resto.empty()) {
            errores << "Uso: :guardar <ruta>\n";
            return FinComando::Continuar;
        }
        const std::string ruta = descomillarRuta(resto);
        std::string motivo;
        if (sesion.guardar(ruta, &motivo)) {
            salida << "Sesión guardada en " << ruta << ".\n";
            salida.flush();
        } else {
            errores << "Error: no se pudo guardar la sesión en '" << ruta
                    << "'";
            if (!motivo.empty()) errores << ": " << motivo;
            errores << '\n';
        }
        return FinComando::Continuar;
    }
    if (comando == ":cargar") {
        if (resto.empty()) {
            errores << "Uso: :cargar <ruta>\n";
            return FinComando::Continuar;
        }
        const std::string ruta = descomillarRuta(resto);
        // SesionRepl informa sus propios errores por `errores`.
        const ResultadoCelda resultado = sesion.cargar(ruta);
        if (resultado.estado == EstadoCelda::Incompleta) {
            errores << "Error: '" << ruta
                    << "' termina con una celda incompleta.\n";
        }
        return FinComando::Continuar;
    }
    if (comando == ":historial") {
        const std::vector<std::string>& historial = editor.historial();
        if (historial.empty()) {
            salida << "(historial vacío)\n";
        } else {
            for (size_t i = 0; i < historial.size(); ++i)
                salida << (i + 1) << "  " << historial[i] << '\n';
        }
        salida.flush();
        return FinComando::Continuar;
    }

    errores << "Comando desconocido: " << comando << ". Usa :ayuda.\n";
    return FinComando::Continuar;
}

// Salida segura de la sesión (D11): mismo camino que el modo --jit, para no
// desenrollar C++/destruir el LLJIT al salir (hallazgo L10 en Windows).
[[noreturn]] void terminarSesion(int codigo) {
    lat_liberar_todo();
    std::cout.flush();
    std::cerr.flush();
    std::fflush(nullptr);
    std::_Exit(codigo);
}

}  // namespace

int iniciarRepl(const OpcionesRepl& opciones) {
    const bool interactivo = opciones.interactivo && esTerminalEntrada();

    SesionRepl sesion(std::cout, std::cerr);
    if (!sesion.errorInicial().empty()) {
        std::cerr << "Error: el REPL no pudo iniciar el JIT: "
                  << sesion.errorInicial() << '\n';
        return 1;
    }

    EditorLinea editor(std::cin, std::cout, interactivo);

    // Salida segura (D11): restaurar el terminal y persistir el historial
    // antes de _Exit, que no ejecuta destructores.
    auto salir = [&editor](int codigo) {
        editor.restaurarTerminal();
        editor.guardarHistorial();
        terminarSesion(codigo);
    };

    if (interactivo) {
        std::cout << editor.color("REPL de Latino (LLVM JIT)", "\x1b[1;36m")
                  << ". :ayuda para la ayuda, :salir para terminar.\n";
        std::cout.flush();
    }

    std::string buffer;

    while (true) {
        const std::string prompt =
            interactivo
                ? (buffer.empty() ? std::string("latino> ")
                                  : std::string("latino(continuación)> "))
                : std::string();

        std::string linea;
        const EstadoLectura leido = editor.leer(prompt, &linea);
        if (leido == EstadoLectura::Cancelada) {
            // Ctrl-C cancela la línea (y la celda a medias, si la había).
            buffer.clear();
            continue;
        }
        if (leido == EstadoLectura::Eof) {
            // EOF: sesión limpia si no había nada a medias; si había una
            // celda incompleta, es un error de uso (D8/R5.6) para que una
            // tubería truncada no pase desapercibida.
            if (!buffer.empty()) {
                std::cerr << "Error: entrada incompleta al final de la "
                             "entrada; falta cerrar la celda (¿un `fin`?).\n";
                salir(1);
            }
            break;
        }

        if (buffer.empty()) {
            const std::string comando = recortar(linea);

            if (comando.empty()) continue;  // línea en blanco

            if (comando[0] == ':') {
                if (ejecutarComandoSesion(comando, sesion, editor,
                                          std::cout,
                                          std::cerr) == FinComando::Salir)
                    break;
                continue;
            }
            if (comando[0] == '?') {
                const std::string tema = recortar(comando.substr(1));
                if (tema.empty())
                    imprimirAyudaRepl(std::cout);
                else
                    imprimirTema(tema, std::cout, std::cerr);
                std::cout.flush();
                continue;
            }
            if (comando[0] == ']') {
                std::vector<std::string> argumentos;
                if (!dividirArgumentos(recortar(comando.substr(1)),
                                       &argumentos)) {
                    std::cerr << "Error: comillas sin cerrar en el comando "
                                 "de paquete.\n";
                    continue;
                }
                ejecutarComandoPaquete(argumentos, std::cout, std::cerr);
                continue;
            }
        }

        // Continuación de expresión (D6): si lo acumulado quedó esperando un
        // operando, el salto de línea no debe actuar como terminador de la
        // sentencia. Se recorta hasta el último carácter significativo
        // (descartando un comentario final) y se empalma con un espacio, de
        // modo que `1 +` seguido de `2` se evalúe como `1 + 2`. Lo mismo
        // dentro de un paréntesis abierto (`funcion f(` en una línea y sus
        // parámetros en la siguiente): en Latino los paréntesis nunca
        // delimitan un bloque de sentencias, así que un espacio es seguro (a
        // diferencia de `[`/`{`, donde las nuevas líneas ya se saltan y un
        // `{` podría abrir un bloque). Una cadena multilínea conserva sus
        // saltos.
        if (!buffer.empty()) {
            const EstadoLexico estadoBuffer = escanearEstado(buffer);
            const bool empalmar =
                operadorEnEspera(estadoBuffer.ultimo) ||
                (estadoBuffer.parentesis > 0 && estadoBuffer.comilla == 0);
            if (empalmar) {
                buffer.resize(estadoBuffer.finUltimo);
                buffer.push_back(' ');
            }
        }
        buffer += linea;
        buffer.push_back('\n');

        if (entradaIncompleta(buffer)) continue;

        const ResultadoCelda resultado = sesion.evaluar(buffer);
        if (resultado.estado == EstadoCelda::Incompleta) continue;

        buffer.clear();
        if (resultado.estado == EstadoCelda::ErrorInterno) salir(1);
    }

    salir(0);
}
