// ejecutor_proceso.cpp — ver ejecutor_proceso.h
//
// En Windows se usa CreateProcess con una línea de comandos armada según las
// reglas de CommandLineToArgvW: `_spawnv` no entrecomilla argv[0], así que un
// ejecutable en una ruta con espacios se partía y los argumentos se
// desplazaban (hallazgo de la fase P6, corregido en P7 de
// input/PLAN_MANEJADOR_PAQUETES.md).

#include "ejecutor_proceso.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef _WIN32
namespace {

// Entrecomilla un argumento para la línea de comandos de Windows siguiendo
// las reglas que usa el CRT (CommandLineToArgvW): comillas dobles alrededor
// de los argumentos vacíos o con espacios, y duplicación de las barras
// invertidas que preceden a una comilla o al cierre del argumento.
std::string entrecomillarArgumentoWindows(const std::string& argumento) {
    if (!argumento.empty() &&
        argumento.find_first_of(" \t\n\v\"") == std::string::npos) {
        return argumento;
    }

    std::string resultado;
    resultado.push_back('"');
    std::size_t barras = 0;
    for (const char caracter : argumento) {
        if (caracter == '\\') {
            ++barras;
            continue;
        }
        if (caracter == '"') {
            // 2n + 1 barras: las n originales (escapadas) y la que escapa la
            // comilla.
            resultado.append(barras * 2 + 1, '\\');
            resultado.push_back('"');
            barras = 0;
            continue;
        }
        resultado.append(barras, '\\');
        barras = 0;
        resultado.push_back(caracter);
    }
    // Las barras finales se duplican para que no escapen la comilla de
    // cierre.
    resultado.append(barras * 2, '\\');
    resultado.push_back('"');
    return resultado;
}

}  // namespace
#endif

int ejecutarPrograma(const std::string& ejecutable,
                     const std::vector<std::string>& argumentos) {
    std::vector<std::string> valores;
    valores.reserve(argumentos.size() + 1);
    valores.push_back(ejecutable);
    valores.insert(valores.end(), argumentos.begin(), argumentos.end());

#ifdef _WIN32
    std::string linea;
    for (std::size_t i = 0; i < valores.size(); ++i) {
        if (i > 0) linea.push_back(' ');
        linea += entrecomillarArgumentoWindows(valores[i]);
    }

    STARTUPINFOA arranque{};
    arranque.cb = sizeof(arranque);
    PROCESS_INFORMATION proceso{};

    // `linea` es mutable: CreateProcessA puede modificar el buffer. Heredar
    // los handles permite que el programa escriba en el stdout/stderr del
    // compilador (tuberías incluidas).
    if (!CreateProcessA(nullptr, linea.data(), nullptr, nullptr, TRUE, 0,
                        nullptr, nullptr, &arranque, &proceso)) {
        const DWORD fallo = GetLastError();
        std::cerr << "Error: no se pudo ejecutar " << ejecutable << ": "
                  << std::system_category().message(static_cast<int>(fallo))
                  << std::endl;
        return 1;
    }

    DWORD codigo = 1;
    const DWORD espera = WaitForSingleObject(proceso.hProcess, INFINITE);
    const bool obtuvoCodigo =
        espera == WAIT_OBJECT_0 && GetExitCodeProcess(proceso.hProcess, &codigo);
    const DWORD fallo = obtuvoCodigo ? 0 : GetLastError();
    CloseHandle(proceso.hThread);
    CloseHandle(proceso.hProcess);

    if (!obtuvoCodigo) {
        std::cerr << "Error: no se pudo esperar al programa: "
                  << std::system_category().message(static_cast<int>(fallo))
                  << std::endl;
        return 1;
    }
    return static_cast<int>(codigo);
#else
    std::vector<char*> argv;
    argv.reserve(valores.size() + 1);
    for (std::string& valor : valores) argv.push_back(valor.data());
    argv.push_back(nullptr);

    pid_t proceso = fork();
    if (proceso < 0) {
        std::cerr << "Error: no se pudo iniciar " << ejecutable << ": "
                  << std::error_code(errno, std::generic_category()).message()
                  << std::endl;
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
                  << std::error_code(errno, std::generic_category()).message()
                  << std::endl;
        return 1;
    }
    if (WIFEXITED(estado)) return WEXITSTATUS(estado);
    if (WIFSIGNALED(estado)) return 128 + WTERMSIG(estado);
    return 1;
#endif
}
