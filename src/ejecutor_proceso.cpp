// ejecutor_proceso.cpp — ver ejecutor_proceso.h

#include "ejecutor_proceso.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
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

int ejecutarPrograma(const std::string& ejecutable,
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
