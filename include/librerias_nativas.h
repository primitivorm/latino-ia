// librerias_nativas.h
//
// Registro centralizado de las librerías nativas de Latino (input/PLAN_IA.md,
// IA4). Es la única fuente de verdad para:
//   - el nombre canónico de cada librería (`cadena`, `lista`, `dic`, ...),
//   - sus alias (`diccionario` -> `dic`),
//   - el prefijo C de sus funciones (`lat_<lib>_`),
//   - las dependencias entre sus archivos .c del runtime.
//
// Lo consumen los tres lugares que antes mantenían listas a mano: el
// analizador semántico (validar `lib.funcion` y anotar librerías usadas), el
// generador C (preámbulo e includes) y el generador LLVM (reconocer llamadas
// `lib.funcion`). Agregar una librería nueva (como `serializacion`,
// `tokenizador` o `http`) es editar solo esta tabla.

#ifndef LIBRERIAS_NATIVAS_H
#define LIBRERIAS_NATIVAS_H

#include <string>
#include <vector>

struct LibreriaNativa {
    const char* nombre;   // nombre canónico (también nombre del .c sin extensión)
    const char* alias;    // alias en Latino, o "" si no tiene
    const char* prefijo;  // prefijo C de sus funciones (`lat_<lib>_`)
};

// Tabla canónica. El orden es estable y no importa para búsquedas.
inline const std::vector<LibreriaNativa>& libreriasNativas() {
    static const std::vector<LibreriaNativa> libs = {
        {"cadena",       "",           "lat_cadena_"},
        {"lista",        "",           "lat_lista_"},
        {"dic",          "diccionario", "lat_dic_"},
        {"mate",         "",           "lat_mate_"},
        {"sis",          "",           "lat_sis_"},
        {"archivo",      "",           "lat_archivo_"},
        {"paquete",      "",           "lat_paquete_"},
        {"hilos",        "",           "lat_hilos_"},
        {"ia",           "",           "lat_ia_"},
        {"binario",      "",           "lat_binario_"},
        {"tensor",       "",           "lat_tensor_"},
        {"serializacion", "",          "lat_serializacion_"},
        {"tokenizador",  "",           "lat_tokenizador_"},
        {"http",         "",           "lat_http_"},
    };
    return libs;
}

// Busca una librería por nombre canónico o alias. nullptr si no está registrada.
inline const LibreriaNativa* buscarLibreriaNativa(const std::string& nombre) {
    for (const LibreriaNativa& lib : libreriasNativas()) {
        if (nombre == lib.nombre || (lib.alias[0] != '\0' && nombre == lib.alias))
            return &lib;
    }
    return nullptr;
}

// Nombre canónico de `nombre` (resolviendo alias), o "" si no es una librería.
inline std::string nombreCanonicoLibreria(const std::string& nombre) {
    const LibreriaNativa* lib = buscarLibreriaNativa(nombre);
    return lib ? std::string(lib->nombre) : std::string();
}

inline bool esLibreriaNativa(const std::string& nombre) {
    return buscarLibreriaNativa(nombre) != nullptr;
}

// Prefijo C de las funciones de `nombre` (p. ej. "tensor" -> "lat_tensor_"),
// o "" si no es una librería registrada.
inline std::string prefijoLibreriaNativa(const std::string& nombre) {
    const LibreriaNativa* lib = buscarLibreriaNativa(nombre);
    return lib ? std::string(lib->prefijo) : std::string();
}

// Dependencias entre archivos .c del runtime, usadas por la carga selectiva de
// invocador_c.cpp. El nombre especial "latino" representa runtime/latino.c
// (que referencia helpers de dic/lista/paquete en su despacho dinámico); las
// librerías no listadas solo dependen de latino.c (o no tienen dependencias
// entre sí). Se devuelven nombres canónicos.
inline std::vector<std::string> dependenciasLibreriaNativa(const std::string& nombre) {
    if (nombre == "latino") return {"dic", "lista", "paquete"};
    if (nombre == "cadena") return {"dic"};   // cadena.contiene -> lat_dic_contiene
    if (nombre == "tensor") return {"ia"};    // tensor.aleatorio -> RNG de `ia`
    return {};
}

#endif  // LIBRERIAS_NATIVAS_H
