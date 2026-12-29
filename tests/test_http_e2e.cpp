// test_http_e2e.cpp — E2E de IA11 (http, servidor.lat con puerto efímero,
// JSON, dependencias locales con latino.yaml y matmul multihilo bit-exacto).

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "test_harness.h"

namespace fs = std::filesystem;

static std::string leer_todo(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static bool escribir_archivo(const fs::path& p, const std::string& contenido) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary);
    if (!out) return false;
    out << contenido;
    return out.good();
}

static std::string barras_posix(const fs::path& p) {
    return p.generic_string();
}

static bool ejecutar_caso(const std::string& latino, const std::string& runtime,
                          const std::string& tmpDir, const std::string& nombre,
                          const std::string& codigo, const std::string& esperado,
                          const std::string& backend) {
    fs::path dir = fs::path(tmpDir);
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::path src = dir / (nombre + ".lat");
    fs::path exe = dir / (nombre +
#ifdef _WIN32
                          ".exe"
#else
                          ""
#endif
                         );
    if (!escribir_archivo(src, codigo)) {
        std::cerr << "FALLO [" << nombre << "]: no se pudo escribir fuente\n";
        return false;
    }
    std::string compOut;
    std::string cmdComp = harness::q(latino) + " " + harness::q(src.string()) +
                          " --backend " + backend +
                          " -o " + harness::q(exe.string()) +
                          " --runtime " + harness::q(runtime) + " 2>&1";
    int rc = harness::capturar_salida(cmdComp, compOut);
    if (rc != 0) {
        std::cerr << "FALLO [" << nombre << "]: compilacion rc=" << rc << "\n"
                  << compOut << "\n";
        return false;
    }
    std::string runOut;
    std::string cmdRun = harness::q(exe.string()) + " 2>&1";
    rc = harness::capturar_salida(cmdRun, runOut);
    // Normalizar CRLF -> LF
    std::string norm;
    norm.reserve(runOut.size());
    for (char c : runOut) {
        if (c != '\r') norm.push_back(c);
    }
    if (rc != 0 || norm != esperado) {
        std::cerr << "FALLO [" << nombre << "] rc=" << rc << "\n"
                  << "--- esperado ---\n" << esperado
                  << "--- obtenido ---\n" << norm << "\n";
        return false;
    }
    std::cout << "OK   " << nombre << "\n";
    return true;
}

int main(int argc, char** argv) {
    if (argc < 5) {
        std::cerr << "Uso: test_http_e2e <latino> <runtime> <tmp_dir> <repo_root> [backend]\n";
        return 2;
    }
    const std::string latino = argv[1];
    const std::string runtime = argv[2];
    const std::string tmpDir = argv[3];
    const std::string repoRoot = argv[4];
    const std::string backend = (argc >= 6) ? argv[5] : "c";

    int fallos = 0;
    const std::string servidorLat = barras_posix(fs::path(repoRoot) / "biblioteca/ia/servidor.lat");

    // 1. Parseo/formateo HTTP + errores recuperables + JSON round-trip.
    {
        const std::string codigo =
            "incluir \"http\"\n"
            "incluir \"" + servidorLat + "\"\n"
            "p = http.parsear_peticion(\"GET /salud?a=1 HTTP/1.1\\r\\nHost: x\\r\\nX-Test: hola\\r\\n\\r\\n\")\n"
            "escribir(p[\"metodo\"] .. \"|\" .. p[\"ruta\"] .. \"|\" .. p[\"consulta\"] .. \"|\" .. p[\"cabeceras\"][\"x-test\"])\n"
            "intentar\n"
            "    http.parsear_peticion(\"invalido\")\n"
            "    escribir(\"NO_ERROR\")\n"
            "atrapar (e)\n"
            "    escribir(\"ERR_REQ\")\n"
            "fin\n"
            "obj = servidor_json_parsear(\"{\\\"prompt\\\": \\\"hola\\\\nmundo\\\", \\\"n\\\": 3, \\\"ok\\\": true, \\\"lista\\\": [1, 2]}\")\n"
            "escribir(obj[\"prompt\"] == \"hola\\nmundo\")\n"
            "escribir(obj[\"n\"])\n"
            "escribir(obj[\"ok\"])\n"
            "escribir(obj[\"lista\"][1])\n";
        const std::string esperado =
            "GET|/salud|a=1|hola\n"
            "ERR_REQ\n"
            "cierto\n"
            "3\n"
            "cierto\n"
            "2\n";
        if (!ejecutar_caso(latino, runtime, tmpDir, "http_parser_json", codigo, esperado, backend))
            fallos++;
    }

    // 2. Servidor HTTP/1.1 real con puerto efímero en hilo + cliente http.peticion.
    {
        const std::string codigo =
            "incluir \"http\"\n"
            "incluir \"hilos\"\n"
            "incluir \"" + servidorLat + "\"\n"
            "srv = servidor_iniciar(\"127.0.0.1\", 0)\n"
            "puerto = srv[\"puerto\"]\n"
            "escribir(puerto > 0)\n"
            "funcion atender_prueba(params)\n"
            "    retornar {\"texto\": \"eco:\" .. params[\"prompt\"]}\n"
            "fin\n"
            "hilo t(s: srv)\n"
            "    servidor_servir(s, atender_prueba, 4)\n"
            "fin\n"
            "url_base = \"http://127.0.0.1:\" .. acadena(puerto)\n"
            "r1 = http.peticion(\"GET\", url_base .. \"/salud\", nulo, nulo)\n"
            "escribir(r1[\"estado\"])\n"
            "escribir(servidor_json_parsear(r1[\"cuerpo\"])[\"estado\"])\n"
            "r2 = http.peticion(\"POST\", url_base .. \"/generar\", \"{\\\"prompt\\\": \\\"latino\\\"}\", {\"Content-Type\": \"application/json\"})\n"
            "escribir(r2[\"estado\"])\n"
            "escribir(servidor_json_parsear(r2[\"cuerpo\"])[\"texto\"])\n"
            "r3 = http.peticion(\"POST\", url_base .. \"/generar\", \"{}\", {\"Content-Type\": \"application/json\"})\n"
            "escribir(r3[\"estado\"])\n"
            "r4 = http.peticion(\"GET\", url_base .. \"/no_existe\", nulo, nulo)\n"
            "escribir(r4[\"estado\"])\n"
            "esperar t\n"
            "servidor_cerrar(srv)\n";
        const std::string esperado =
            "cierto\n"
            "200\n"
            "ok\n"
            "200\n"
            "eco:latino\n"
            "400\n"
            "404\n";
        if (!ejecutar_caso(latino, runtime, tmpDir, "http_servidor_efimero", codigo, esperado, backend))
            fallos++;
    }

    // 3. Matmul multihilo nativo vs monohilo (bit-exacto).
    {
        const std::string codigo =
            "incluir \"tensor\"\n"
            "incluir \"ia\"\n"
            "ia.semilla(77)\n"
            "a = tensor.aleatorio([128, 96], \"f32\")\n"
            "b = tensor.aleatorio([96, 80], \"f32\")\n"
            "ia.configurar_hilos(1)\n"
            "c1 = tensor.matmul(a, b)\n"
            "s1 = tensor.suma_total(c1)\n"
            "ia.configurar_hilos(4)\n"
            "c4 = tensor.matmul(a, b)\n"
            "s4 = tensor.suma_total(c4)\n"
            "escribir(s1 == s4)\n"
            "ia.configurar_hilos(0)\n"
            "c0 = tensor.matmul(a, b)\n"
            "s0 = tensor.suma_total(c0)\n"
            "escribir(s1 == s0)\n";
        const std::string esperado =
            "cierto\n"
            "cierto\n";
        if (!ejecutar_caso(latino, runtime, tmpDir, "matmul_multihilo_determinista", codigo, esperado, backend))
            fallos++;
    }

    // 4. Manejador de paquetes con dependencia local (`dependencias.ia.ruta`).
    {
        const fs::path appDir = fs::path(tmpDir) / "app_dep_local";
        std::error_code ec;
        fs::remove_all(appDir, ec);
        const std::string rutaIa = barras_posix(fs::path(repoRoot) / "biblioteca/ia");
        const std::string yaml =
            "paquete:\n"
            "  nombre: app_dep_local\n"
            "  version: 0.1.0\n"
            "objetivo:\n"
            "  tipo: binario\n"
            "  entrada: fuente/principal.lat\n"
            "dependencias:\n"
            "  ia:\n"
            "    ruta: \"" + rutaIa + "\"\n";
        const std::string mainLat =
            "incluir \"ia/servidor.lat\"\n"
            "funcion principal()\n"
            "    escribir(servidor_json_a_texto({\"ok\": cierto}))\n"
            "fin\n";
        bool okFiles = escribir_archivo(appDir / "latino.yaml", yaml) &&
                       escribir_archivo(appDir / "fuente/principal.lat", mainLat);
        if (!okFiles) {
            std::cerr << "FALLO [paquete_dep_local]: no se pudo crear proyecto temporal\n";
            fallos++;
        } else {
            std::string salida;
            const std::string cmd = harness::q(latino) + " ejecutar --manifiesto " +
                                    harness::q(appDir.string()) + " --backend " + backend +
                                    " --runtime " + harness::q(runtime) + " 2>&1";
            int rc = harness::capturar_salida(cmd, salida);
            if (rc != 0 || salida.find("{\"ok\": true}") == std::string::npos) {
                std::cerr << "FALLO [paquete_dep_local] rc=" << rc
                          << " salida:\n" << salida << "\n";
                fallos++;
            } else {
                std::cout << "OK   paquete_dep_local\n";
            }
        }
    }

    if (fallos == 0) {
        std::cout << "test_http_e2e (" << backend << "): todos los casos en verde\n";
        return 0;
    }
    std::cerr << "test_http_e2e (" << backend << "): " << fallos << " fallo(s)\n";
    return 1;
}
