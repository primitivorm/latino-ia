// cli_paquetes.cpp — parseo compartido de subcomandos de paquetes.
// Ver include/cli_paquetes.h e input/PLAN_REPL.md (R5).
//
// Los mensajes reproducen exactamente los que imprimía main.cpp antes de
// extraer este módulo (fase P4 del manejador de paquetes).

#include "cli_paquetes.h"

#include <iostream>

namespace {

void uso(std::ostream& errores) { imprimirAyuda(errores); }

std::string comandoConPrefijo(const char* comando) {
    std::string texto = "latino ";
    texto += comando;
    return texto;
}

}  // namespace

int parsearOpcionesNuevo(const std::vector<std::string>& argumentos,
                         OpcionesNuevo* opciones, std::ostream& errores) {
    for (const std::string& arg : argumentos) {
        if (arg == "--bin" || arg == "--binario") {
            opciones->pedirBin = true;
        } else if (arg == "--lib" || arg == "--biblioteca") {
            opciones->pedirLib = true;
        } else if (!arg.empty() && arg[0] == '-') {
            errores << "Opción desconocida: " << arg << std::endl;
            uso(errores);
            return 2;
        } else if (opciones->nombre.empty()) {
            opciones->nombre = arg;
        } else {
            errores << "Solo se espera un nombre de paquete; sobra `" << arg
                    << "`." << std::endl;
            uso(errores);
            return 2;
        }
    }
    return 0;
}

int parsearOpcionesConstruir(const std::vector<std::string>& argumentos,
                             const char* comando, bool permiteArgumentos,
                             OpcionesConstruir* opciones,
                             std::vector<std::string>* argumentosPrograma,
                             std::ostream& errores) {
    const std::string prefijo = comandoConPrefijo(comando);
    bool perfilFijado = false;

    const auto fijarPerfil = [&](Perfil perfil, const char* opcion) -> bool {
        if (perfilFijado && opciones->perfil != perfil) {
            errores << "Opciones incompatibles: " << opcion
                    << " contradice el perfil ya indicado.\n";
            return false;
        }
        opciones->perfil = perfil;
        perfilFijado = true;
        return true;
    };

    for (size_t i = 0; i < argumentos.size(); ++i) {
        const std::string& arg = argumentos[i];
        if (arg == "--") {
            if (!permiteArgumentos) {
                errores << "`" << prefijo
                        << "` no acepta argumentos del programa; usa "
                           "`latino ejecutar`.\n";
                uso(errores);
                return 2;
            }
            for (size_t j = i + 1; j < argumentos.size(); ++j)
                argumentosPrograma->push_back(argumentos[j]);
            return 0;
        }
        if (arg == "--release" || arg == "--produccion") {
            if (!fijarPerfil(Perfil::Produccion, arg.c_str())) {
                uso(errores);
                return 2;
            }
        } else if (arg == "--perfil") {
            if (i + 1 >= argumentos.size()) {
                errores << "Falta el valor de --perfil "
                           "(depuracion|produccion).\n";
                uso(errores);
                return 2;
            }
            const std::string& valor = argumentos[++i];
            if (valor == "depuracion") {
                if (!fijarPerfil(Perfil::Depuracion, "--perfil")) {
                    uso(errores);
                    return 2;
                }
            } else if (valor == "produccion") {
                if (!fijarPerfil(Perfil::Produccion, "--perfil")) {
                    uso(errores);
                    return 2;
                }
            } else {
                errores << "Perfil desconocido: " << valor
                        << " (use 'depuracion' o 'produccion')\n";
                uso(errores);
                return 2;
            }
        } else if (arg == "--backend") {
            if (i + 1 >= argumentos.size()) {
                uso(errores);
                return 2;
            }
            opciones->backend = argumentos[++i];
            if (opciones->backend != "c" && opciones->backend != "llvm") {
                errores << "Backend desconocido: " << opciones->backend
                        << " (use 'c' o 'llvm')\n";
                return 2;
            }
        } else if (arg == "--runtime") {
            if (i + 1 >= argumentos.size()) {
                uso(errores);
                return 2;
            }
            opciones->runtimeDir = argumentos[++i];
        } else if (arg == "--manifiesto") {
            if (i + 1 >= argumentos.size()) {
                uso(errores);
                return 2;
            }
            opciones->manifiesto = argumentos[++i];
        } else if (!arg.empty() && arg[0] == '-') {
            errores << "Opción desconocida: " << arg << std::endl;
            uso(errores);
            return 2;
        } else if (!permiteArgumentos) {
            errores << "`" << prefijo
                    << "` no acepta argumentos posicionales; sobra `" << arg
                    << "`.\n"
                    << "Para ejecutar el programa, usa `latino ejecutar`.\n";
            uso(errores);
            return 2;
        } else {
            errores << "`" << prefijo
                    << "` no acepta el argumento posicional `" << arg
                    << "`.\n"
                    << "Los argumentos del programa van después de `--`.\n";
            uso(errores);
            return 2;
        }
    }

    return 0;
}
