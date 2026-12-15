// editor_linea.cpp — editor de línea del REPL (PLAN_REPL.md, R5/R6).
//
// Modos:
//   - No interactivo (stdin/stdout redirigidos o build sin terminal): filtro
//     de texto equivalente a std::getline, sin prompts, historial persistido
//     ni colores.
//   - Interactivo con terminal: editor raw con flechas, Inicio/Fin,
//     Backspace/Delete, Ctrl-A/E/B/F/K/U/W/L/C/D, historial en memoria
//     navegable y colores ANSI (NO_COLOR lo desactiva).
//   - Si el terminal no admite el modo raw/VT, se degrada a std::getline.
//
// El historial se persiste en %APPDATA%\latino\historial.txt (Windows) o
// $HOME/.latino_historial (Unix), sin duplicados consecutivos y con un tope
// de 1000 entradas.

#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS 1
#endif

#include "editor_linea.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {

constexpr std::size_t kMaxHistorial = 1000;

const char* const kColorPrompt = "\x1b[1;36m";
const char* const kReset = "\x1b[0m";

bool esEspacio(char c) {
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

std::string recortar(const std::string& texto) {
    std::size_t inicio = 0;
    while (inicio < texto.size() && esEspacio(texto[inicio])) ++inicio;
    std::size_t fin = texto.size();
    while (fin > inicio && esEspacio(texto[fin - 1])) --fin;
    return texto.substr(inicio, fin - inicio);
}

bool hayNoColor() {
    const char* valor = std::getenv("NO_COLOR");
    return valor != nullptr && *valor != '\0';
}

// ---------------------------------------------------------------------------
// Utilidades de texto UTF-8 / ANSI
// ---------------------------------------------------------------------------

// Longitud visible de un texto con escapes ANSI CSI (los escapes no ocupan
// columnas). El prompt se colorea antes de dibujar, así que hay que medirlo.
std::size_t anchoVisible(const std::string& texto) {
    std::size_t ancho = 0;
    for (std::size_t i = 0; i < texto.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(texto[i]);
        if (c == 0x1b && i + 1 < texto.size() && texto[i + 1] == '[') {
            i += 2;
            while (i < texto.size()) {
                const unsigned char d = static_cast<unsigned char>(texto[i]);
                if (d >= 0x40 && d <= 0x7e) break;
                ++i;
            }
            continue;
        }
        if ((c & 0xc0) != 0x80) ++ancho;  // no cuenta bytes de continuación
    }
    return ancho;
}

// Número de columnas (puntos de código) de un prefijo UTF-8.
std::size_t columnasUtf8(const std::string& texto) {
    std::size_t columnas = 0;
    for (char c : texto) {
        if ((static_cast<unsigned char>(c) & 0xc0) != 0x80) ++columnas;
    }
    return columnas;
}

std::size_t anteriorCodepoint(const std::string& texto, std::size_t pos) {
    if (pos == 0) return 0;
    --pos;
    while (pos > 0 &&
           (static_cast<unsigned char>(texto[pos]) & 0xc0) == 0x80)
        --pos;
    return pos;
}

std::size_t siguienteCodepoint(const std::string& texto, std::size_t pos) {
    if (pos >= texto.size()) return texto.size();
    ++pos;
    while (pos < texto.size() &&
           (static_cast<unsigned char>(texto[pos]) & 0xc0) == 0x80)
        ++pos;
    return pos;
}

void agregarCodigoUtf8(std::string* salida, unsigned int codigo) {
    if (codigo < 0x80) {
        salida->push_back(static_cast<char>(codigo));
    } else if (codigo < 0x800) {
        salida->push_back(static_cast<char>(0xc0 | (codigo >> 6)));
        salida->push_back(static_cast<char>(0x80 | (codigo & 0x3f)));
    } else if (codigo < 0x10000) {
        salida->push_back(static_cast<char>(0xe0 | (codigo >> 12)));
        salida->push_back(static_cast<char>(0x80 | ((codigo >> 6) & 0x3f)));
        salida->push_back(static_cast<char>(0x80 | (codigo & 0x3f)));
    } else {
        salida->push_back(static_cast<char>(0xf0 | (codigo >> 18)));
        salida->push_back(static_cast<char>(0x80 | ((codigo >> 12) & 0x3f)));
        salida->push_back(static_cast<char>(0x80 | ((codigo >> 6) & 0x3f)));
        salida->push_back(static_cast<char>(0x80 | (codigo & 0x3f)));
    }
}

// ---------------------------------------------------------------------------
// Estado global del terminal (solo hay un REPL por proceso)
// ---------------------------------------------------------------------------

#ifdef _WIN32

HANDLE g_entrada = INVALID_HANDLE_VALUE;
DWORD g_modoEntradaOriginal = 0;
bool g_entradaGuardada = false;

HANDLE g_salida = INVALID_HANDLE_VALUE;
DWORD g_modoSalidaOriginal = 0;
bool g_salidaGuardada = false;
bool g_vt = false;

WCHAR g_altoPendiente = 0;

#else

termios g_termiosOriginal{};
bool g_entradaGuardada = false;

#endif

enum class Tecla {
    Ninguna,
    Caracter,
    Enter,
    Eof,
    Cancelar,
    Arriba,
    Abajo,
    Izquierda,
    Derecha,
    Inicio,
    Fin,
    Borrar,
    BorrarIzquierda,
    BorrarPalabra,
    BorrarHastaInicio,
    BorrarHastaFin,
    LimpiarPantalla,
};

Tecla teclaDeControl(unsigned int codigo) {
    switch (codigo) {
        case 1: return Tecla::Inicio;            // Ctrl-A
        case 2: return Tecla::Izquierda;         // Ctrl-B
        case 3: return Tecla::Cancelar;          // Ctrl-C
        case 4: return Tecla::Eof;               // Ctrl-D
        case 5: return Tecla::Fin;               // Ctrl-E
        case 6: return Tecla::Derecha;           // Ctrl-F
        case 11: return Tecla::BorrarHastaFin;   // Ctrl-K
        case 12: return Tecla::LimpiarPantalla;  // Ctrl-L
        case 14: return Tecla::Abajo;            // Ctrl-N
        case 16: return Tecla::Arriba;           // Ctrl-P
        case 21: return Tecla::BorrarHastaInicio;  // Ctrl-U
        case 23: return Tecla::BorrarPalabra;      // Ctrl-W
        case 26: return Tecla::Eof;                // Ctrl-Z
        default: return Tecla::Ninguna;
    }
}

#ifdef _WIN32

// La salida queda con VT habilitado durante toda la sesión (el prompt, el
// borrado de pantalla y el banner se emiten como ANSI). Sin VT (Windows 10+)
// no hay forma portable de redibujar: el editor degrada a getline.
bool prepararSalida() {
    g_salida = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD modo = 0;
    if (g_salida == INVALID_HANDLE_VALUE ||
        !GetConsoleMode(g_salida, &modo))
        return false;
    if (!SetConsoleMode(g_salida, modo | ENABLE_PROCESSED_OUTPUT |
                                      ENABLE_VIRTUAL_TERMINAL_PROCESSING))
        return false;
    g_modoSalidaOriginal = modo;
    g_salidaGuardada = true;
    g_vt = true;
    return true;
}

void restaurarSalida() {
    if (!g_salidaGuardada) return;
    SetConsoleMode(g_salida, g_modoSalidaOriginal);
    g_salidaGuardada = false;
    g_vt = false;
}

// El modo raw se activa solo mientras se edita una línea, igual que readline:
// durante la ejecución de una celda el terminal recupera su comportamiento
// normal (y Ctrl-C no queda bufferizado para la línea siguiente).
bool habilitarEntrada() {
    g_entrada = GetStdHandle(STD_INPUT_HANDLE);
    DWORD modo = 0;
    if (g_entrada == INVALID_HANDLE_VALUE ||
        !GetConsoleMode(g_entrada, &modo))
        return false;

    // Sin ENABLE_LINE_INPUT/ENABLE_ECHO_INPUT el conhost no bufferiza ni
    // refleja las teclas y, al desactivar ENABLE_PROCESSED_INPUT, Ctrl-C llega
    // como un evento de teclado normal en vez de disparar el manejador.
    const DWORD nuevo =
        (modo & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT |
                  ENABLE_PROCESSED_INPUT | ENABLE_MOUSE_INPUT |
                  ENABLE_QUICK_EDIT_MODE)) |
        ENABLE_EXTENDED_FLAGS;
    if (!SetConsoleMode(g_entrada, nuevo)) return false;

    g_modoEntradaOriginal = modo;
    g_entradaGuardada = true;
    g_altoPendiente = 0;
    return true;
}

void restaurarEntrada() {
    if (!g_entradaGuardada) return;
    SetConsoleMode(g_entrada, g_modoEntradaOriginal);
    g_entradaGuardada = false;
}

bool probarEntrada() {
    if (!habilitarEntrada()) return false;
    restaurarEntrada();
    return true;
}

// Añade una unidad UTF-16 al texto UTF-8 recibido; devuelve false mientras
// haya un surrogate alto pendiente o la unidad sea inválida.
bool agregarUnidadUtf16(WCHAR unidad, std::string* texto) {
    if (g_altoPendiente != 0) {
        if (unidad >= 0xdc00 && unidad <= 0xdfff) {
            const unsigned int codigo =
                0x10000 + ((static_cast<unsigned int>(g_altoPendiente) -
                            0xd800)
                           << 10) +
                (static_cast<unsigned int>(unidad) - 0xdc00);
            agregarCodigoUtf8(texto, codigo);
            g_altoPendiente = 0;
            return true;
        }
        g_altoPendiente = 0;  // huérfano: se descarta
    }
    if (unidad >= 0xd800 && unidad <= 0xdbff) {
        g_altoPendiente = unidad;
        return false;
    }
    if (unidad >= 0xdc00 && unidad <= 0xdfff) return false;  // huérfano
    agregarCodigoUtf8(texto, unidad);
    return true;
}

Tecla leerTeclaPlataforma(std::string* texto) {
    for (;;) {
        INPUT_RECORD registro;
        DWORD leidos = 0;
        if (!ReadConsoleInputW(g_entrada, &registro, 1, &leidos) ||
            leidos == 0)
            return Tecla::Eof;
        if (registro.EventType != KEY_EVENT) continue;
        const KEY_EVENT_RECORD& clave = registro.Event.KeyEvent;
        if (!clave.bKeyDown) continue;

        const WCHAR c = clave.uChar.UnicodeChar;
        const bool ctrl =
            (clave.dwControlKeyState & (LEFT_CTRL_PRESSED |
                                        RIGHT_CTRL_PRESSED)) != 0;

        switch (clave.wVirtualKeyCode) {
            case VK_RETURN: return Tecla::Enter;
            case VK_BACK: return Tecla::BorrarIzquierda;
            case VK_DELETE: return Tecla::Borrar;
            case VK_LEFT: return Tecla::Izquierda;
            case VK_RIGHT: return Tecla::Derecha;
            case VK_UP: return Tecla::Arriba;
            case VK_DOWN: return Tecla::Abajo;
            case VK_HOME: return Tecla::Inicio;
            case VK_END: return Tecla::Fin;
            default: break;
        }

        if (ctrl) {
            const Tecla tecla = teclaDeControl(c);
            if (tecla != Tecla::Ninguna) return tecla;
            // Algunos layouts no entregan el carácter de control: se deduce
            // de la tecla virtual (Ctrl+A..Ctrl+Z).
            if (c == 0 && clave.wVirtualKeyCode >= 'A' &&
                clave.wVirtualKeyCode <= 'Z') {
                const Tecla porVirtual =
                    teclaDeControl(clave.wVirtualKeyCode - 'A' + 1);
                if (porVirtual != Tecla::Ninguna) return porVirtual;
            }
        }
        if (c == 0) continue;
        // Nota: no se descarta Alt+tecla cuyo UnicodeChar ya viene resuelto
        // (AltGr en layouts españoles produce '@', '#' con Ctrl+Alt).
        if (c == '\r' || c == '\n') return Tecla::Enter;
        if (c == 27) return Tecla::Ninguna;  // Escape: sin efecto en v1
        if (c < 32) continue;                // Tab y otros controles
        if (!agregarUnidadUtf16(c, texto)) continue;
        return Tecla::Caracter;
    }
}

#else  // !_WIN32

bool prepararSalida() {
    if (isatty(STDOUT_FILENO) == 0) return false;
    const char* term = std::getenv("TERM");
    if (term != nullptr && std::strcmp(term, "dumb") == 0) return false;
    return true;
}

void restaurarSalida() {}

bool habilitarEntrada() {
    if (isatty(STDIN_FILENO) == 0) return false;

    termios actual{};
    if (tcgetattr(STDIN_FILENO, &actual) != 0) return false;
    termios raw = actual;
    raw.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | ISIG | IEXTEN);
    raw.c_iflag &=
        ~static_cast<tcflag_t>(IXON | ICRNL | INPCK | ISTRIP | BRKINT);
    raw.c_cflag |= CS8;
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    // TCSADRAIN: conserva lo que el usuario ya haya escrito (type-ahead).
    if (tcsetattr(STDIN_FILENO, TCSADRAIN, &raw) != 0) return false;

    g_termiosOriginal = actual;
    g_entradaGuardada = true;
    return true;
}

void restaurarEntrada() {
    if (!g_entradaGuardada) return;
    tcsetattr(STDIN_FILENO, TCSANOW, &g_termiosOriginal);
    g_entradaGuardada = false;
}

bool probarEntrada() {
    if (!habilitarEntrada()) return false;
    restaurarEntrada();
    return true;
}

bool leerByte(unsigned char* byte) {
    for (;;) {
        const ssize_t leidos = read(STDIN_FILENO, byte, 1);
        if (leidos == 1) return true;
        if (leidos < 0 && errno == EINTR) continue;
        return false;
    }
}

// Espera hasta `ms` milisegundos por un byte (para no bloquear si el usuario
// pulsa Escape solo, sin secuencia que lo acompañe).
bool leerByteConEspera(unsigned char* byte, int ms) {
    fd_set conjunto;
    FD_ZERO(&conjunto);
    FD_SET(STDIN_FILENO, &conjunto);
    timeval espera{};
    espera.tv_sec = ms / 1000;
    espera.tv_usec = (ms % 1000) * 1000;
    for (;;) {
        const int listos =
            select(STDIN_FILENO + 1, &conjunto, nullptr, nullptr, &espera);
        if (listos > 0) return leerByte(byte);
        if (listos < 0 && errno == EINTR) continue;
        return false;
    }
}

Tecla leerTeclaPlataforma(std::string* texto) {
    unsigned char c = 0;
    if (!leerByte(&c)) return Tecla::Eof;

    if (c == 0x1b) {  // secuencias de escape: flechas, Inicio/Fin, Supr
        unsigned char siguiente = 0;
        if (!leerByteConEspera(&siguiente, 50)) return Tecla::Ninguna;
        if (siguiente == '[') {
            std::string secuencia;
            while (secuencia.size() < 8) {
                unsigned char d = 0;
                if (!leerByte(&d)) return Tecla::Eof;
                secuencia.push_back(static_cast<char>(d));
                if (d >= 0x40 && d <= 0x7e) break;
            }
            if (secuencia.empty()) return Tecla::Ninguna;
            const char final = secuencia.back();
            const std::string parametros = secuencia.substr(0, secuencia.size() - 1);
            switch (final) {
                case 'A': return Tecla::Arriba;
                case 'B': return Tecla::Abajo;
                case 'C': return Tecla::Derecha;
                case 'D': return Tecla::Izquierda;
                case 'H': return Tecla::Inicio;
                case 'F': return Tecla::Fin;
                case '~':
                    if (parametros == "1" || parametros == "7")
                        return Tecla::Inicio;
                    if (parametros == "4" || parametros == "8")
                        return Tecla::Fin;
                    if (parametros == "3") return Tecla::Borrar;
                    return Tecla::Ninguna;
                default: return Tecla::Ninguna;
            }
        }
        if (siguiente == 'O') {  // SS3 (terminales antiguos)
            unsigned char d = 0;
            if (!leerByte(&d)) return Tecla::Eof;
            switch (d) {
                case 'A': return Tecla::Arriba;
                case 'B': return Tecla::Abajo;
                case 'C': return Tecla::Derecha;
                case 'D': return Tecla::Izquierda;
                case 'H': return Tecla::Inicio;
                case 'F': return Tecla::Fin;
                default: return Tecla::Ninguna;
            }
        }
        return Tecla::Ninguna;  // Alt+tecla u otra secuencia: sin efecto
    }

    if (c == '\r' || c == '\n') return Tecla::Enter;
    if (c < 32) return teclaDeControl(c);
    if (c == 127 || c == 8) return Tecla::BorrarIzquierda;
    if (c < 0x80) {
        texto->assign(1, static_cast<char>(c));
        return Tecla::Caracter;
    }

    // UTF-8: se conserva la secuencia completa para insertarla/borrarla junta.
    int extra = 0;
    if ((c & 0xe0) == 0xc0) extra = 1;
    else if ((c & 0xf0) == 0xe0) extra = 2;
    else if ((c & 0xf8) == 0xf0) extra = 3;
    else return Tecla::Ninguna;
    texto->assign(1, static_cast<char>(c));
    for (int i = 0; i < extra; ++i) {
        unsigned char d = 0;
        if (!leerByte(&d)) return Tecla::Eof;
        texto->push_back(static_cast<char>(d));
    }
    return Tecla::Caracter;
}

#endif  // _WIN32

// Devuelve el terminal a su modo normal al salir de `leerRaw`, incluso en las
// salidas tempranas (Ctrl-C, Ctrl-D, error de lectura).
struct RestauradorEntrada {
    ~RestauradorEntrada() { restaurarEntrada(); }
};

std::string rutaHistorial() {
#ifdef _WIN32
    const char* appdata = std::getenv("APPDATA");
    if (appdata == nullptr || *appdata == '\0') return {};
    return std::string(appdata) + "\\latino\\historial.txt";
#else
    const char* home = std::getenv("HOME");
    if (home == nullptr || *home == '\0') return {};
    return std::string(home) + "/.latino_historial";
#endif
}

}  // namespace

// ---------------------------------------------------------------------------
// EditorLinea
// ---------------------------------------------------------------------------

EditorLinea::EditorLinea(std::istream& entrada, std::ostream& salida,
                         bool interactivo)
    : entrada_(entrada), salida_(salida), interactivo_(interactivo) {
    if (!interactivo_) return;

    vt_ = prepararSalida();
    if (!vt_ || !probarEntrada()) {
        modoRaw_ = false;
        colores_ = false;
        restaurarSalida();
        return;
    }

    modoRaw_ = true;
    colores_ = !hayNoColor();
    actualizarAncho();
    cargarHistorial();
}

EditorLinea::~EditorLinea() { restaurarTerminal(); }

void EditorLinea::restaurarTerminal() {
    restaurarEntrada();
    restaurarSalida();
}

std::string EditorLinea::color(const std::string& texto,
                               const std::string& codigo) const {
    if (!colores_ || codigo.empty()) return texto;
    return codigo + texto + kReset;
}

void EditorLinea::agregarAlHistorial(const std::string& linea) {
    if (recortar(linea).empty()) return;
    if (!historial_.empty() && historial_.back() == linea) return;
    historial_.push_back(linea);
    if (historial_.size() > kMaxHistorial) {
        const std::size_t sobrante = historial_.size() - kMaxHistorial;
        historial_.erase(historial_.begin(),
                         historial_.begin() + static_cast<std::ptrdiff_t>(sobrante));
    }
}

void EditorLinea::cargarHistorial() {
    if (!interactivo_ || !modoRaw_) return;
    const std::string ruta = rutaHistorial();
    if (ruta.empty()) return;

    std::ifstream archivo(ruta, std::ios::binary);
    if (!archivo) return;

    std::vector<std::string> leidas;
    std::string linea;
    while (std::getline(archivo, linea)) {
        if (!linea.empty() && linea.back() == '\r') linea.pop_back();
        if (recortar(linea).empty()) continue;
        leidas.push_back(linea);
    }
    if (leidas.empty()) return;

    historial_.clear();
    for (const std::string& entrada : leidas) agregarAlHistorial(entrada);
}

void EditorLinea::guardarHistorial() const {
    if (!interactivo_ || !modoRaw_) return;
    const std::string ruta = rutaHistorial();
    if (ruta.empty()) return;

    std::error_code error;
    const std::filesystem::path destino(ruta);
    if (destino.has_parent_path())
        std::filesystem::create_directories(destino.parent_path(), error);

    std::ofstream archivo(ruta, std::ios::binary | std::ios::trunc);
    if (!archivo) return;
    for (const std::string& linea : historial_) archivo << linea << '\n';
}

void EditorLinea::escribirTerminal(const std::string& texto) {
    if (texto.empty()) return;
#ifdef _WIN32
    salida_.flush();
    if (g_salida == INVALID_HANDLE_VALUE) return;
    const int unidades =
        MultiByteToWideChar(CP_UTF8, 0, texto.data(),
                            static_cast<int>(texto.size()), nullptr, 0);
    if (unidades <= 0) return;
    std::wstring ancho(static_cast<std::size_t>(unidades), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, texto.data(),
                        static_cast<int>(texto.size()), ancho.data(), unidades);
    DWORD escritos = 0;
    WriteConsoleW(g_salida, ancho.data(), static_cast<DWORD>(ancho.size()),
                  &escritos, nullptr);
#else
    salida_ << texto;
    salida_.flush();
#endif
}

void EditorLinea::finDeLinea() {
#ifdef _WIN32
    escribirTerminal("\r\n");
#else
    escribirTerminal("\n");
#endif
}

void EditorLinea::actualizarAncho() {
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (g_salida != INVALID_HANDLE_VALUE &&
        GetConsoleScreenBufferInfo(g_salida, &info)) {
        const int ancho = info.srWindow.Right - info.srWindow.Left + 1;
        if (ancho > 0) ancho_ = static_cast<std::size_t>(ancho);
    }
#else
    winsize ventana{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ventana) == 0 &&
        ventana.ws_col > 0)
        ancho_ = ventana.ws_col;
#endif
}

void EditorLinea::redibujar(const std::string& prompt) {
    actualizarAncho();
    const std::size_t ancho = ancho_ > 0 ? ancho_ : 80;
    const std::size_t plen = anchoVisible(prompt);
    const std::size_t antes = plen + columnasUtf8(linea_.substr(0, cursor_));
    const std::size_t total = plen + columnasUtf8(linea_);

    // Fila física de la última columna escrita (el terminal difiere el salto
    // de línea hasta que se escribe otro carácter: "deferred wrap").
    const std::size_t filaFin = total == 0 ? 0 : (total - 1) / ancho;
    const std::size_t filaDestino = antes == 0 ? 0 : (antes - 1) / ancho;
    std::size_t columna = antes == 0 ? 0 : ((antes - 1) % ancho) + 1;
    if (columna >= ancho) columna = ancho - 1;  // margen derecho

    std::string salida;
    if (filaCursor_ > 0)
        salida += "\x1b[" + std::to_string(filaCursor_) + "A";
    salida += '\r';
    salida += color(prompt, kColorPrompt);
    salida += linea_;
    salida += "\x1b[J";  // borra restos de un dibujo anterior más largo
    salida += '\r';
    if (filaFin > filaDestino)
        salida += "\x1b[" + std::to_string(filaFin - filaDestino) + "A";
    if (columna > 0)
        salida += "\x1b[" + std::to_string(columna) + "C";
    filaCursor_ = filaDestino;
    escribirTerminal(salida);
}

void EditorLinea::limpiarPantalla() {
    if (!interactivo_) return;
    if (!vt_) {
#ifdef _WIN32
        std::system("cls");
        filaCursor_ = 0;
#endif
        return;
    }
    escribirTerminal("\x1b[2J\x1b[H");
    filaCursor_ = 0;
}

EstadoLectura EditorLinea::leerSimple(const std::string& prompt,
                                      std::string* linea) {
    if (interactivo_ && !prompt.empty()) {
        salida_ << prompt;
        salida_.flush();
    }

    if (!std::getline(entrada_, *linea)) {
        // EOF sin línea: en TTY baja de línea para que el mensaje de salida
        // no quede pegado al prompt impreso.
        if (interactivo_ && !prompt.empty()) {
            salida_ << '\n';
            salida_.flush();
        }
        return EstadoLectura::Eof;
    }

    // Defensivo: si la entrada llegó en modo binario con CRLF, el '\r' no es
    // parte de la línea.
    if (!linea->empty() && linea->back() == '\r') linea->pop_back();
    agregarAlHistorial(*linea);
    return EstadoLectura::Leida;
}

EstadoLectura EditorLinea::leerRaw(const std::string& prompt,
                                   std::string* linea) {
    if (!habilitarEntrada()) return leerSimple(prompt, linea);
    RestauradorEntrada restaurador;
    (void)restaurador;
    linea_.clear();
    cursor_ = 0;
    historialPos_ = historial_.size();
    lineaGuardada_.clear();
    filaCursor_ = 0;
    redibujar(prompt);

    for (;;) {
        std::string texto;
        const Tecla tecla = leerTeclaPlataforma(&texto);
        switch (tecla) {
            case Tecla::Ninguna:
                continue;
            case Tecla::Caracter:
                linea_.insert(cursor_, texto);
                cursor_ += texto.size();
                break;
            case Tecla::Enter:
                finDeLinea();
                *linea = linea_;
                agregarAlHistorial(linea_);
                filaCursor_ = 0;
                return EstadoLectura::Leida;
            case Tecla::Cancelar:
                escribirTerminal("^C");
                finDeLinea();
                linea_.clear();
                cursor_ = 0;
                historialPos_ = historial_.size();
                lineaGuardada_.clear();
                filaCursor_ = 0;
                return EstadoLectura::Cancelada;
            case Tecla::Eof:
                if (linea_.empty()) {
                    finDeLinea();
                    filaCursor_ = 0;
                    return EstadoLectura::Eof;
                }
                // Ctrl-D con contenido: borra el carácter bajo el cursor.
                if (cursor_ < linea_.size())
                    linea_.erase(cursor_, siguienteCodepoint(linea_, cursor_) -
                                              cursor_);
                break;
            case Tecla::Izquierda:
                if (cursor_ > 0) cursor_ = anteriorCodepoint(linea_, cursor_);
                break;
            case Tecla::Derecha:
                if (cursor_ < linea_.size())
                    cursor_ = siguienteCodepoint(linea_, cursor_);
                break;
            case Tecla::Inicio:
                cursor_ = 0;
                break;
            case Tecla::Fin:
                cursor_ = linea_.size();
                break;
            case Tecla::BorrarIzquierda:
                if (cursor_ > 0) {
                    const std::size_t inicio =
                        anteriorCodepoint(linea_, cursor_);
                    linea_.erase(inicio, cursor_ - inicio);
                    cursor_ = inicio;
                }
                break;
            case Tecla::Borrar:
                if (cursor_ < linea_.size())
                    linea_.erase(cursor_, siguienteCodepoint(linea_, cursor_) -
                                              cursor_);
                break;
            case Tecla::BorrarPalabra: {
                std::size_t inicio = cursor_;
                while (inicio > 0 && esEspacio(linea_[inicio - 1])) --inicio;
                while (inicio > 0 && !esEspacio(linea_[inicio - 1])) --inicio;
                linea_.erase(inicio, cursor_ - inicio);
                cursor_ = inicio;
                break;
            }
            case Tecla::BorrarHastaInicio:
                linea_.erase(0, cursor_);
                cursor_ = 0;
                break;
            case Tecla::BorrarHastaFin:
                linea_.erase(cursor_);
                break;
            case Tecla::Arriba:
                if (historial_.empty()) break;
                if (historialPos_ == historial_.size())
                    lineaGuardada_ = linea_;
                if (historialPos_ > 0) --historialPos_;
                linea_ = historial_[historialPos_];
                cursor_ = linea_.size();
                break;
            case Tecla::Abajo:
                if (historialPos_ >= historial_.size()) break;
                ++historialPos_;
                linea_ = historialPos_ == historial_.size()
                             ? lineaGuardada_
                             : historial_[historialPos_];
                cursor_ = linea_.size();
                break;
            case Tecla::LimpiarPantalla:
                limpiarPantalla();
                break;
        }
        redibujar(prompt);
    }
}

EstadoLectura EditorLinea::leer(const std::string& prompt,
                                std::string* linea) {
    if (!interactivo_ || !modoRaw_) return leerSimple(prompt, linea);
    return leerRaw(prompt, linea);
}
