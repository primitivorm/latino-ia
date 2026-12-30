// analizador_semantico.cpp

#include "analizador_semantico.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <iostream>

#include "librerias_nativas.h"

namespace {
// Una constante es un identificador cuyas letras son todas mayúsculas
// (p.ej. PI, G). Debe tener al menos una letra mayúscula.
bool esMayusculas(const std::string& nombre) {
    bool hayMayuscula = false;
    for (unsigned char c : nombre) {
        if (std::isalpha(c)) {
            if (std::islower(c)) return false;
            hayMayuscula = true;
        }
    }
    return hayMayuscula;
}

// Un parámetro es opcional si se declaró con `?` o con `= valor`.
bool esParametroOpcional(const ParamFuncion& p) {
    return p.opcional || static_cast<bool>(p.valorDefecto);
}

// Cuenta los parámetros obligatorios y avisa si aparece uno después de un
// opcional (misma regla que TypeScript: los opcionales van al final).
size_t contarParametrosRequeridos(const std::vector<ParamFuncion>& params,
                                  int linea, const std::string&dueno,
                                  std::function<void(int, const std::string&)> reportar) {
    size_t requeridos = 0;
    bool vioOpcional = false;
    for (const auto& p : params) {
        if (esParametroOpcional(p)) {
            if (p.esReferencia)
                reportar(linea, "el parámetro opcional '" + p.nombre + "' de " + dueno +
                                " no puede ser por referencia");
            if (p.opcional && p.valorDefecto)
                reportar(linea, "el parámetro '" + p.nombre + "' de " + dueno +
                                " no puede tener '?' y valor por defecto a la vez");
            vioOpcional = true;
        } else {
            ++requeridos;
            if (vioOpcional)
                reportar(linea, "el parámetro requerido '" + p.nombre + "' de " + dueno +
                                " no puede ir después de un parámetro opcional");
        }
    }
    return requeridos;
}
}  // namespace

AnalizadorSemantico::AnalizadorSemantico()
    : profundidadBucle(0), profundidadFuncion(0), profundidadVariadica(0),
      profundidadInseguro(0) {}

bool AnalizadorSemantico::analizar(Programa& programa) {
    ambitos.clear();
    clasesVariable.clear();
    funciones.clear();
    funcionesExternas.clear();
    tipos.clear();
    enums.clear();
    constantes.clear();
    libreriasUsadas_.clear();
    errores.clear();
    profundidadBucle = profundidadFuncion = profundidadVariadica = profundidadInseguro = 0;

    programa.aceptar(*this);

    // Reporta los errores ordenados por línea.
    std::stable_sort(errores.begin(), errores.end(),
                     [](const ErrorSemantico& a, const ErrorSemantico& b) {
                         return a.linea < b.linea;
                     });
    for (const ErrorSemantico& e : errores)
        std::cerr << "Error semántico en línea " << e.linea << ": " << e.mensaje
                  << std::endl;

    return errores.empty();
}

// ---------------------------------------------------------------------------
// Utilidades de ámbito y símbolos
// ---------------------------------------------------------------------------
void AnalizadorSemantico::entrarAmbito() {
    ambitos.emplace_back();
    clasesVariable.emplace_back();  // PLAN_POO.md (Reto 6): misma pila que ambitos
    tiposElementoVariable.emplace_back();
    clasesElementoVariable.emplace_back();
}

void AnalizadorSemantico::salirAmbito() {
    if (!ambitos.empty())
        ambitos.pop_back();
    if (!clasesVariable.empty())
        clasesVariable.pop_back();
    if (!tiposElementoVariable.empty())
        tiposElementoVariable.pop_back();
    if (!clasesElementoVariable.empty())
        clasesElementoVariable.pop_back();
}

void AnalizadorSemantico::declararVariable(const std::string& nombre,
                                           TipoAnotado tipo, int linea, bool esConst,
                                           TipoAnotado tipoElemento,
                                           const std::string& claseElemento) {
    if (constantes.count(nombre)) {
        agregarError(linea, "no se puede reasignar la constante '" + nombre + "'");
        return;
    }
    if (esConst || esMayusculas(nombre)) {
        constantes.insert(nombre);
    }
    if (!ambitos.empty())
        ambitos.back()[nombre] = tipo;
    registrarElementoVariable(nombre, tipoElemento, claseElemento);
}

bool AnalizadorSemantico::estaDeclarada(const std::string& nombre) const {
    for (const auto& ambito : ambitos)
        if (ambito.count(nombre))
            return true;
    return false;
}

void AnalizadorSemantico::registrarClaseVariable(const std::string& nombre, const std::string& clase) {
    if (clasesVariable.empty()) return;
    if (clase.empty())
        clasesVariable.back().erase(nombre);
    else
        clasesVariable.back()[nombre] = clase;
}

std::string AnalizadorSemantico::tipoClaseDeVariable(const std::string& nombre) const {
    for (auto it = clasesVariable.rbegin(); it != clasesVariable.rend(); ++it) {
        auto encontrado = it->find(nombre);
        if (encontrado != it->end()) return encontrado->second;
    }
    return "";
}

TipoAnotado AnalizadorSemantico::tipoDeVariable(const std::string& nombre) const {
    for (auto it = ambitos.rbegin(); it != ambitos.rend(); ++it) {
        auto encontrado = it->find(nombre);
        if (encontrado != it->end()) return encontrado->second;
    }
    return TipoAnotado::Ninguno;
}

TipoAnotado AnalizadorSemantico::tipoElementoDeVariable(const std::string& nombre) const {
    for (auto it = tiposElementoVariable.rbegin(); it != tiposElementoVariable.rend(); ++it) {
        auto enc = it->find(nombre);
        if (enc != it->end()) return enc->second;
    }
    return TipoAnotado::Ninguno;
}

std::string AnalizadorSemantico::claseElementoDeVariable(const std::string& nombre) const {
    for (auto it = clasesElementoVariable.rbegin(); it != clasesElementoVariable.rend(); ++it) {
        auto enc = it->find(nombre);
        if (enc != it->end()) return enc->second;
    }
    return "";
}

void AnalizadorSemantico::registrarElementoVariable(const std::string& nombre, TipoAnotado tipoElemento,
                                                    const std::string& claseElemento) {
    if (tiposElementoVariable.empty() || clasesElementoVariable.empty()) return;
    if (tipoElemento == TipoAnotado::Ninguno) {
        tiposElementoVariable.back().erase(nombre);
        clasesElementoVariable.back().erase(nombre);
    } else {
        tiposElementoVariable.back()[nombre] = tipoElemento;
        clasesElementoVariable.back()[nombre] = claseElemento;
    }
}

namespace {
static std::string nombreTipoAnotado(TipoAnotado t) {
    switch (t) {
        case TipoAnotado::Numero:  return "numero";
        case TipoAnotado::Cadena:  return "cadena";
        case TipoAnotado::Logico:  return "logico";
        case TipoAnotado::Lista:   return "lista";
        case TipoAnotado::Dic:     return "dic";
        case TipoAnotado::Nulo:    return "nulo";
        case TipoAnotado::Arreglo: return "arreglo";
        default: return "desconocido";
    }
}

// Devuelve el tipo anotado correspondiente a un nodo literal puro.
// Devuelve Ninguno para expresiones dinámicas (no se puede verificar en compilación).
static TipoAnotado tipoDelLiteral(Expresion* e) {
    if (dynamic_cast<LitNumero*>(e))          return TipoAnotado::Numero;
    if (dynamic_cast<LitCadena*>(e))          return TipoAnotado::Cadena;
    if (dynamic_cast<LitLogico*>(e))          return TipoAnotado::Logico;
    if (dynamic_cast<LitNulo*>(e))            return TipoAnotado::Nulo;
    if (dynamic_cast<ListaLiteral*>(e))       return TipoAnotado::Lista;
    if (dynamic_cast<DiccionarioLiteral*>(e)) return TipoAnotado::Dic;
    if (auto* n = dynamic_cast<NuevoExpr*>(e))
        if (n->esArreglo) return TipoAnotado::Arreglo;
    return TipoAnotado::Ninguno;
}

// PLAN_FFI.md (F4): nombre de lexema de un TipoFFI, para mensajes de error
// (misma duplicación deliberada que nombreTipoAst en ast_impresor.cpp -- cada
// capa tiene su propia función de una sola dirección, enum -> string).
static std::string nombreTipoFFI(TipoFFI t) {
    switch (t) {
        case TipoFFI::Numero:    return "numero";
        case TipoFFI::Real32:    return "real32";
        case TipoFFI::Logico:    return "logico";
        case TipoFFI::Cadena:    return "cadena";
        case TipoFFI::Nulo:      return "nulo";
        case TipoFFI::Entero8:   return "entero8";
        case TipoFFI::Entero16:  return "entero16";
        case TipoFFI::Entero32:  return "entero32";
        case TipoFFI::Entero64:  return "entero64";
        case TipoFFI::Natural8:  return "natural8";
        case TipoFFI::Natural16: return "natural16";
        case TipoFFI::Natural32: return "natural32";
        case TipoFFI::Natural64: return "natural64";
        case TipoFFI::Puntero:   return "puntero";
    }
    return "";
}

// PLAN_FFI.md (F4): categoría amplia de un TipoFFI para el chequeo estático
// de un argumento en un sitio de llamada. Los distintos anchos de
// entero/natural son intercambiables entre sí y con "numero" para este
// chequeo -- el ancho/truncado real al tipo C exacto se aplica en el
// marshalling de F5/F6, no aquí (mismo motivo que lat_ffi_verificar_tipo,
// en runtime/latino.c, recibe un LatTipo y no un TipoFFI).
enum class CategoriaFFI { Numero, Logico, Cadena, Puntero, Nulo };

static CategoriaFFI categoriaDeTipoFFI(TipoFFI t) {
    switch (t) {
        case TipoFFI::Logico:  return CategoriaFFI::Logico;
        case TipoFFI::Cadena:  return CategoriaFFI::Cadena;
        case TipoFFI::Puntero: return CategoriaFFI::Puntero;
        case TipoFFI::Nulo:    return CategoriaFFI::Nulo;
        default:               return CategoriaFFI::Numero;  // numero + entero*/natural*
    }
}

const std::unordered_set<std::string>& tiposPrimitivosGenericos() {
    static const std::unordered_set<std::string> primitivos = {
        "numero", "cadena", "logico", "lista", "dic", "nulo"
    };
    return primitivos;
}
}  // namespace (anon)

// PLAN_GENERICOS.md: nombre de tipo concreto estático de una expresión, usado
// para inferir parámetros genéricos en un sitio de llamada. Cadena vacía si
// la expresión es dinámica (no se puede determinar en compilación) — misma
// filosofía de degradación gradual que tipoDelLiteral (Fase 27).
std::string AnalizadorSemantico::nombreConcretoDeExpr(Expresion* e) {
    if (!e) return "";
    if (dynamic_cast<LitNumero*>(e))          return "numero";
    if (dynamic_cast<LitCadena*>(e))          return "cadena";
    if (dynamic_cast<LitLogico*>(e))          return "logico";
    if (dynamic_cast<LitNulo*>(e))            return "nulo";
    if (dynamic_cast<ListaLiteral*>(e))       return "lista";
    if (dynamic_cast<DiccionarioLiteral*>(e)) return "dic";
    if (auto* nuevo = dynamic_cast<NuevoExpr*>(e)) return nuevo->clase;
    return "";
}

// PLAN_POO.md (Reto 6 / 4.10): nombre de clase estático de 'e' para control
// de acceso. Deliberadamente más limitado que nombreConcretoDeExpr: acá solo
// interesan tipos de OBJETO (nunca "numero"/"cadena"/... -- no tienen campos
// privados), y un Identificador SÍ se resuelve (vía tipoClaseDeVariable),
// porque el caso de uso típico de "objeto.campo" es una variable, no un
// "nuevo Clase()" inline en cada acceso.
std::string AnalizadorSemantico::nombreClaseEstaticaAcceso(Expresion* e) const {
    if (!e) return "";
    if (auto* nuevo = dynamic_cast<NuevoExpr*>(e)) return nuevo->clase;
    if (auto* id = dynamic_cast<Identificador*>(e)) return tipoClaseDeVariable(id->nombre);
    return "";
}

void AnalizadorSemantico::usarIdentificador(const std::string& nombre, int linea) {
    if (estaDeclarada(nombre)) return;
    if (funciones.count(nombre)) return;  // nombre de función usado como valor
    if (estaEnumDefinida(nombre)) return; // nombre de un enumerador usado como tipo/valor
    if (esIncorporada(nombre)) return;
    // Nota: los namespaces de librería (cadena, lista, etc.) se filtran en
    // visitar(AccesoMiembro&), NO aquí, para que `lista[0]` sin declarar siga
    // reportando error.
    agregarError(linea, "variable no declarada '" + nombre + "'");
}

void AnalizadorSemantico::validarExpresionesDefecto(
    const std::vector<ParamFuncion>& params) {
    std::unordered_set<std::string> nombres;
    for (const ParamFuncion& p : params) nombres.insert(p.nombre);
    parametrosEnDefecto_.push_back(std::move(nombres));
    for (const ParamFuncion& p : params)
        if (p.valorDefecto) p.valorDefecto->aceptar(*this);
    parametrosEnDefecto_.pop_back();
}

bool AnalizadorSemantico::esIncorporada(const std::string& nombre) const {
    return nombre == "escribir" || nombre == "imprimir" || nombre == "escribe" || nombre == "poner" ||
           nombre == "acadena" || nombre == "alogico" || nombre == "anumero" ||
           nombre == "leer" || nombre == "tipo" || nombre == "imprimirf" ||
           nombre == "limpiar" || nombre == "error" || nombre == "rango" ||
           nombre == "tiempo_ns";  // PLAN_MACROS.md: reloj usado por @tiempo
    // PLAN_HILOS.md: `esperar` es palabra reservada (no una incorporada);
    // las operaciones explícitas viven en la librería `hilos`.
}

void AnalizadorSemantico::recolectarFunciones(Programa& programa) {
    for (auto& s : programa.sentencias) {
        if (auto* f = dynamic_cast<FuncionDef*>(s.get())) {
            // PLAN_FFI.md (F4): colisión con un nombre ya declarado en un
            // bloque "externo" -- se detecta acá para cubrir el caso en que
            // el "externo" aparece antes en el archivo; el caso inverso
            // (FuncionDef antes que externo) lo detecta el bucle de abajo.
            if (funcionesExternas.count(f->nombre)) {
                agregarError(f->linea, "'" + f->nombre + "' ya está declarada como función externa");
                continue;
            }
            if (funciones.count(f->nombre)) {
                agregarError(f->linea, "la función '" + f->nombre + "' ya está definida");
                continue;
            }
            InfoFuncion info;
            info.numParametros = f->parametros.size();
            info.numMinParametros = contarParametrosRequeridos(
                f->parametros, f->linea, "la función '" + f->nombre + "'",
                [this](int linea, const std::string& mensaje) { agregarError(linea, mensaje); });
            info.variadico = f->variadico;
            info.linea = f->linea;
            info.genericos = f->genericos;
            info.tipoRetorno = f->tipoRetorno;
            info.tipoRetornoClase = f->tipoRetornoClase;
            for (const ParamFuncion& p : f->parametros) {
                info.parametrosTipo.push_back(p.tipo);
                info.parametrosClase.push_back(p.tipoClase);
                info.parametrosEsReferencia.push_back(p.esReferencia);
            }
            funciones[f->nombre] = std::move(info);
        } else if (auto* ext = dynamic_cast<ExternoBloque*>(s.get())) {
            // PLAN_FFI.md (F4): registra cada firma "funcion nombre(...): tipo"
            // del bloque "externo" en su propia tabla, separada de `funciones`.
            for (const FuncionExterna& fe : ext->funciones) {
                if (funciones.count(fe.nombre)) {
                    agregarError(fe.linea, "'" + fe.nombre + "' ya está declarada como función Latino");
                    continue;
                }
                if (funcionesExternas.count(fe.nombre)) {
                    agregarError(fe.linea, "'" + fe.nombre + "' ya está declarada como función externa");
                    continue;
                }
                InfoFuncionExterna info;
                info.tipoRetorno = fe.tipoRetorno;
                info.linea = fe.linea;
                for (const ParamFFI& p : fe.parametros)
                    info.parametrosTipo.push_back(p.tipo);
                funcionesExternas[fe.nombre] = std::move(info);
            }
        }
    }
}

void AnalizadorSemantico::analizarBloque(ListaSent& cuerpo) {
    for (auto& s : cuerpo)
        if (s) s->aceptar(*this);
}

void AnalizadorSemantico::analizarMetodo(MetodoDef& metodo) {
    entrarGenericos(metodo.genericos);  // PLAN_GENERICOS.md: <T> propio del método, además del de la clase

    validarTipoObjeto(metodo.tipoRetorno, metodo.tipoRetornoClase, metodo.linea);

    entrarAmbito();
    validarEtiquetasGotos(metodo.cuerpo);

    std::unordered_set<std::string> vistos;
    for (const ParamFuncion& p : metodo.parametros) {
        if (!vistos.insert(p.nombre).second)
            agregarError(metodo.linea,
                         "parámetro duplicado '" + p.nombre + "' en el método '" + metodo.nombre + "'");
        validarTipoAnotadoCompleto(p.tipo, p.tipoClase, p.tipoElemento, p.tipoElementoClase, metodo.linea);
        declararVariable(p.nombre, p.tipo, metodo.linea, false, p.tipoElemento, p.tipoElementoClase);
        // PLAN_POO.md (Reto 6): un parámetro "p: Perro" tiene tipo estático
        // conocido durante todo el cuerpo del método -- habilita el control
        // de acceso para "p.campo" sin necesitar ningún "nuevo" inline.
        if (p.tipo == TipoAnotado::Objeto) registrarClaseVariable(p.nombre, p.tipoClase);
    }

    validarExpresionesDefecto(metodo.parametros);

    // Los métodos se invocan por valor (convención nargs/args); no admiten
    // parámetros por referencia (no habría un alias real a la celda del
    // llamador).
    for (const ParamFuncion& p : metodo.parametros)
        if (p.esReferencia)
            agregarError(metodo.linea,
                         "parámetro por referencia '" + p.nombre +
                             "' no válido en un método");

    ++profundidadFuncion;
    analizarBloque(metodo.cuerpo);
    --profundidadFuncion;

    salirAmbito();
    salirGenericos();
}

void AnalizadorSemantico::agregarError(int linea, const std::string& mensaje) {
    errores.push_back(ErrorSemantico{linea, mensaje});
}

void AnalizadorSemantico::validarEtiquetasGotos(const ListaSent& cuerpo) {
    std::unordered_map<std::string, int> etiquetas;
    std::vector<std::pair<std::string, int>> gotos;
    std::vector<ErrorSemantico> locales;

    auto recolectar = [&](auto&& self, const ListaSent& lista) -> void {
        for (const auto& s : lista) {
            if (!s) continue;
            if (auto* et = dynamic_cast<Etiqueta*>(s.get())) {
                auto it = etiquetas.find(et->nombre);
                if (it != etiquetas.end()) {
                    locales.push_back({et->linea, "etiqueta duplicada '" + et->nombre + "'"});
                } else {
                    etiquetas[et->nombre] = et->linea;
                }
                continue;
            }
            if (auto* g = dynamic_cast<IrA*>(s.get())) {
                gotos.push_back({g->nombre, g->linea});
                continue;
            }
            // Descender en estructuras de control, pero NO en funciones/hilos/métodos (alcance propio).
            if (auto* si = dynamic_cast<Si*>(s.get())) {
                self(self, si->entonces);
                for (auto& r : si->osis) self(self, r.cuerpo);
                if (si->tieneSino) self(self, si->sino);
            } else if (auto* d = dynamic_cast<Desde*>(s.get())) {
                self(self, d->cuerpo);
            } else if (auto* pa = dynamic_cast<Para*>(s.get())) {
                self(self, pa->cuerpo);
            } else if (auto* m = dynamic_cast<Mientras*>(s.get())) {
                self(self, m->cuerpo);
            } else if (auto* rep = dynamic_cast<Repetir*>(s.get())) {
                self(self, rep->cuerpo);
            } else if (auto* el = dynamic_cast<Elegir*>(s.get())) {
                for (auto& c : el->casos) self(self, c.cuerpo);
                if (el->tieneDefecto) self(self, el->defecto);
            } else if (auto* in = dynamic_cast<InseguroBloque*>(s.get())) {
                self(self, in->cuerpo);
            } else if (auto* bl = dynamic_cast<Bloquear*>(s.get())) {
                self(self, bl->cuerpo);
            } else if (auto* it = dynamic_cast<IntentarAtrapar*>(s.get())) {
                self(self, it->intento);
                for (auto& cap : it->capturas) self(self, cap.cuerpo);
                self(self, it->finalmente);
            }
            // FuncionDef/FuncionAnonima/HiloDef/MacroDef: no descender (alcance distinto)
        }
    };

    recolectar(recolectar, cuerpo);
    for (auto& e : locales) errores.push_back(e);
    for (auto& g : gotos) {
        if (etiquetas.find(g.first) == etiquetas.end()) {
            errores.push_back({g.second, "etiqueta no definida '" + g.first + "' para 'ir_a'"});
        }
    }
}

bool AnalizadorSemantico::estaTipoDefinido(const std::string& nombre) const {
    return tipos.count(nombre) > 0;
}

const AnalizadorSemantico::InfoTipo* AnalizadorSemantico::obtenerTipo(
    const std::string& nombre) const {
    auto it = tipos.find(nombre);
    return it != tipos.end() ? &it->second : nullptr;
}

void AnalizadorSemantico::validarTipoObjeto(TipoAnotado tipo,
                                            const std::string& clase,
                                            int linea) {
    if (tipo == TipoAnotado::Arreglo) return; // elemento validado aparte
    if (tipo != TipoAnotado::Objeto) return;
    if (esGenericoActivo(clase)) return;  // PLAN_GENERICOS.md: "T" en su propio ámbito
    if (!estaTipoDefinido(clase))
        agregarError(linea, "tipo de objeto desconocido '" + clase + "'");
}

void AnalizadorSemantico::validarTipoAnotadoCompleto(TipoAnotado tipo, const std::string& tipoClase,
                                                     TipoAnotado tipoElemento, const std::string& tipoElementoClase,
                                                     int linea) {
    validarTipoObjeto(tipo, tipoClase, linea);
    if (tipo == TipoAnotado::Arreglo)
        validarTipoObjeto(tipoElemento, tipoElementoClase, linea);
}

// ---------------------------------------------------------------------------
// Genéricos (PLAN_GENERICOS.md)
// ---------------------------------------------------------------------------
void AnalizadorSemantico::entrarGenericos(const std::vector<ParametroGenerico>& genericos) {
    std::unordered_map<std::string, ParametroGenerico> mapa;
    for (const ParametroGenerico& g : genericos) {
        for (const std::string& b : g.bounds) {
            if (!estaTipoDefinido(b))
                agregarError(g.linea, "restricción genérica desconocida '" + b +
                                          "' en el parámetro '" + g.nombre + "'");
            else if (obtenerTipo(b)->tipo != TipoInfoKind::Interfaz)
                agregarError(g.linea, "'" + b +
                                          "' no es una interfaz; las restricciones genéricas solo pueden ser interfaces");
        }
        mapa[g.nombre] = g;
    }
    genericosActivos.push_back(std::move(mapa));
}

void AnalizadorSemantico::salirGenericos() {
    if (!genericosActivos.empty())
        genericosActivos.pop_back();
}

bool AnalizadorSemantico::esGenericoActivo(const std::string& nombre) const {
    for (const auto& mapa : genericosActivos)
        if (mapa.count(nombre))
            return true;
    return false;
}

bool AnalizadorSemantico::tipoImplementaInterfaz(const std::string& nombreTipo,
                                                 const std::string& interfaz) const {
    const InfoTipo* t = obtenerTipo(nombreTipo);
    while (t) {
        for (const std::string& i : t->interfaces)
            if (i == interfaz) return true;
        if (t->padre.empty()) break;
        t = obtenerTipo(t->padre);
    }
    return false;
}

// PLAN_POO.md (Reto 6 / 4.10): control de acceso "mejor esfuerzo" en
// compilación. Busca 'miembro' en 'tipoObjeto' y su cadena de herencia; si
// no aparece en ningún nivel, no hace nada (esta función no valida
// existencia de miembros -- un miembro desconocido cae, como siempre, en el
// despacho dinámico de runtime, lat_obj_get/lat_obj_llamar_metodo). Si
// aparece, compara el modificador de acceso contra 'tipoActual' (la
// clase/estructura cuyo método se está analizando en este momento, "" si
// estamos fuera de cualquier método).
void AnalizadorSemantico::verificarAccesoMiembro(const std::string& tipoObjeto,
                                                 const std::string& miembro, int linea) {
    std::string declarante;
    ModificadorAcceso acceso = ModificadorAcceso::Publico;
    bool esMetodo = false;
    bool encontrado = false;

    for (std::string nivel = tipoObjeto; !nivel.empty();) {
        const InfoTipo* t = obtenerTipo(nivel);
        if (!t) break;
        auto itCampo = t->campos.find(miembro);
        if (itCampo != t->campos.end()) {
            acceso = itCampo->second;
            declarante = nivel;
            encontrado = true;
            break;
        }
        auto itMetodo = t->metodos.find(miembro);
        if (itMetodo != t->metodos.end()) {
            acceso = itMetodo->second.acceso;
            declarante = nivel;
            esMetodo = true;
            encontrado = true;
            break;
        }
        nivel = t->padre;
    }

    if (!encontrado || acceso == ModificadorAcceso::Publico) return;

    const char* nombreMiembro = esMetodo ? "método" : "campo";

    if (acceso == ModificadorAcceso::Privado) {
        if (tipoActual != declarante)
            agregarError(linea, std::string(nombreMiembro) + " privado '" + miembro +
                                     "' no accesible fuera de '" + declarante + "'");
        return;
    }

    // Protegido: 'tipoActual' debe ser 'declarante' o una subclase de él.
    bool permitido = false;
    for (std::string nivel = tipoActual; !nivel.empty();) {
        if (nivel == declarante) {
            permitido = true;
            break;
        }
        const InfoTipo* t = obtenerTipo(nivel);
        nivel = t ? t->padre : "";
    }
    if (!permitido)
        agregarError(linea, std::string(nombreMiembro) + " protegido '" + miembro +
                                 "' no accesible fuera de '" + declarante +
                                 "' o sus subclases");
}

void AnalizadorSemantico::validarBoundConcreto(const std::string& concreto,
                                               const ParametroGenerico& g, int linea) {
    if (g.bounds.empty() || concreto.empty()) return;  // sin bound, o tipo dinámico: sin chequeo (gradual)
    if (tiposPrimitivosGenericos().count(concreto)) {
        std::string listaBounds;
        for (const std::string& b : g.bounds)
            listaBounds += (listaBounds.empty() ? "" : " + ") + b;
        agregarError(linea, "los tipos primitivos no pueden satisfacer la restricción genérica '" +
                                 listaBounds + "' (parámetro '" + g.nombre + "')");
        return;
    }
    if (!estaTipoDefinido(concreto)) return;  // ya se reporta "tipo desconocido" en otro lado
    for (const std::string& bound : g.bounds) {
        if (!tipoImplementaInterfaz(concreto, bound))
            agregarError(linea, "'" + concreto + "' no implementa '" + bound +
                                     "', requerido por el parámetro genérico '" + g.nombre + "'");
    }
}

void AnalizadorSemantico::recolectarTipos(Programa& programa) {
    tipos.clear();

    for (auto& s : programa.sentencias) {
        if (auto* c = dynamic_cast<ClaseDef*>(s.get())) {
            if (tipos.count(c->nombre)) {
                agregarError(c->linea, "el tipo '" + c->nombre + "' ya está definido");
                continue;
            }

            InfoTipo info;
            info.tipo = TipoInfoKind::Clase;
            info.esAbstracta = c->esAbstracta;
            info.padre = c->padre;
            info.interfaces = c->interfaces;
            info.genericos = c->genericos;
            info.linea = c->linea;

            std::unordered_set<std::string> nombresCampos;
            std::unordered_set<std::string> nombresMetodos;
            bool tieneConstructor = false;

            for (const CampoDef& campo : c->campos) {
                if (!nombresCampos.insert(campo.nombre).second)
                    agregarError(campo.linea,
                                 "campo duplicado '" + campo.nombre + "' en la clase '" + c->nombre + "'");
                info.campos[campo.nombre] = campo.acceso;
            }

            for (const MetodoDef& metodo : c->metodos) {
                if (!nombresMetodos.insert(metodo.nombre).second) {
                    agregarError(metodo.linea,
                                 "método duplicado '" + metodo.nombre + "' en la clase '" + c->nombre + "'");
                    continue;
                }
                if (metodo.esConstructor) {
                    if (tieneConstructor)
                        agregarError(metodo.linea,
                                     "constructor duplicado en la clase '" + c->nombre + "'");
                    tieneConstructor = true;
                }

                InfoMetodo infoMetodo;
                infoMetodo.nombre = metodo.nombre;
                infoMetodo.numMinParametros = contarParametrosRequeridos(
                    metodo.parametros, metodo.linea,
                    "la función '" + metodo.nombre + "'",
                    [this](int linea, const std::string& mensaje) { agregarError(linea, mensaje); });
                infoMetodo.tipoRetorno = metodo.tipoRetorno;
                infoMetodo.tipoRetornoClase = metodo.tipoRetornoClase;
                infoMetodo.esConstructor = metodo.esConstructor;
                infoMetodo.esAbstracto = metodo.esAbstracto;
                infoMetodo.esEstatico = metodo.esEstatico;
                infoMetodo.esSobreescritura = metodo.esSobreescritura;
                infoMetodo.acceso = metodo.acceso;
                infoMetodo.linea = metodo.linea;
                for (const ParamFuncion& parametro : metodo.parametros) {
                    infoMetodo.parametros.push_back(parametro.tipo);
                    infoMetodo.parametrosClase.push_back(parametro.tipoClase);
                }

                info.metodos[metodo.nombre] = std::move(infoMetodo);
            }

            tipos[c->nombre] = std::move(info);
        } else if (auto* e = dynamic_cast<EstructuraDef*>(s.get())) {
            if (tipos.count(e->nombre)) {
                agregarError(e->linea, "el tipo '" + e->nombre + "' ya está definido");
                continue;
            }

            InfoTipo info;
            info.tipo = TipoInfoKind::Estructura;
            info.esAbstracta = false;
            info.genericos = e->genericos;
            info.linea = e->linea;

            std::unordered_set<std::string> nombresCampos;
            std::unordered_set<std::string> nombresMetodos;
            bool tieneConstructor = false;

            for (const CampoDef& campo : e->campos) {
                if (!nombresCampos.insert(campo.nombre).second)
                    agregarError(campo.linea,
                                 "campo duplicado '" + campo.nombre + "' en la estructura '" + e->nombre + "'");
                info.campos[campo.nombre] = campo.acceso;
            }

            for (const MetodoDef& metodo : e->metodos) {
                if (!nombresMetodos.insert(metodo.nombre).second) {
                    agregarError(metodo.linea,
                                 "método duplicado '" + metodo.nombre + "' en la estructura '" + e->nombre + "'");
                    continue;
                }
                if (metodo.esConstructor) {
                    if (tieneConstructor)
                        agregarError(metodo.linea,
                                     "constructor duplicado en la estructura '" + e->nombre + "'");
                    tieneConstructor = true;
                }

                InfoMetodo infoMetodo;
                infoMetodo.nombre = metodo.nombre;
                infoMetodo.numMinParametros = contarParametrosRequeridos(
                    metodo.parametros, metodo.linea,
                    "la función '" + metodo.nombre + "'",
                    [this](int linea, const std::string& mensaje) { agregarError(linea, mensaje); });
                infoMetodo.tipoRetorno = metodo.tipoRetorno;
                infoMetodo.tipoRetornoClase = metodo.tipoRetornoClase;
                infoMetodo.esConstructor = metodo.esConstructor;
                infoMetodo.esAbstracto = metodo.esAbstracto;
                infoMetodo.esEstatico = metodo.esEstatico;
                infoMetodo.esSobreescritura = metodo.esSobreescritura;
                infoMetodo.acceso = metodo.acceso;
                infoMetodo.linea = metodo.linea;
                for (const ParamFuncion& parametro : metodo.parametros) {
                    infoMetodo.parametros.push_back(parametro.tipo);
                    infoMetodo.parametrosClase.push_back(parametro.tipoClase);
                }

                info.metodos[metodo.nombre] = std::move(infoMetodo);
            }

            tipos[e->nombre] = std::move(info);
        } else if (auto* i = dynamic_cast<InterfazDef*>(s.get())) {
            if (tipos.count(i->nombre)) {
                agregarError(i->linea, "el tipo '" + i->nombre + "' ya está definido");
                continue;
            }

            InfoTipo info;
            info.tipo = TipoInfoKind::Interfaz;
            info.esAbstracta = true;
            info.genericos = i->genericos;
            info.linea = i->linea;

            std::unordered_set<std::string> nombresMetodos;
            for (const MetodoDef& metodo : i->metodos) {
                if (!nombresMetodos.insert(metodo.nombre).second) {
                    agregarError(metodo.linea,
                                 "método duplicado '" + metodo.nombre + "' en la interfaz '" + i->nombre + "'");
                    continue;
                }

                InfoMetodo infoMetodo;
                infoMetodo.nombre = metodo.nombre;
                infoMetodo.numMinParametros = contarParametrosRequeridos(
                    metodo.parametros, metodo.linea,
                    "la función '" + metodo.nombre + "'",
                    [this](int linea, const std::string& mensaje) { agregarError(linea, mensaje); });
                infoMetodo.tipoRetorno = metodo.tipoRetorno;
                infoMetodo.tipoRetornoClase = metodo.tipoRetornoClase;
                infoMetodo.esConstructor = false;
                infoMetodo.esAbstracto = true;
                infoMetodo.esEstatico = metodo.esEstatico;
                infoMetodo.esSobreescritura = false;
                infoMetodo.acceso = metodo.acceso;
                infoMetodo.linea = metodo.linea;
                for (const ParamFuncion& parametro : metodo.parametros) {
                    infoMetodo.parametros.push_back(parametro.tipo);
                    infoMetodo.parametrosClase.push_back(parametro.tipoClase);
                }

                info.metodos[metodo.nombre] = std::move(infoMetodo);
            }

            tipos[i->nombre] = std::move(info);
        }
    }
}

void AnalizadorSemantico::recolectarEnums(Programa& programa) {
    for (auto& s : programa.sentencias) {
        if (auto* e = dynamic_cast<EnumDef*>(s.get())) {
            if (enums.count(e->nombre)) {
                agregarError(e->linea, "el enumerador '" + e->nombre + "' ya esta definido");
                continue;
            }
            EnumInfo info;
            info.linea = e->linea;
            std::unordered_set<std::string> nombresMiembros;
            for (const EnumMiembro& m : e->miembros) {
                if (!nombresMiembros.insert(m.nombre).second)
                    agregarError(e->linea,
                                 "miembro duplicado '" + m.nombre + "' en el enumerador '" + e->nombre + "'");
                info.miembros.push_back({m.nombre, m.valor});
            }
            enums[e->nombre] = std::move(info);
        }
    }
}

bool AnalizadorSemantico::estaEnumDefinida(const std::string& nombre) const {
    return enums.count(nombre) > 0;
}

const AnalizadorSemantico::EnumInfo* AnalizadorSemantico::obtenerEnum(
    const std::string& nombre) const {
    auto it = enums.find(nombre);
    return it != enums.end() ? &it->second : nullptr;
}

// ---------------------------------------------------------------------------
// Expresiones
// ---------------------------------------------------------------------------
void AnalizadorSemantico::visitar(LitNumero&) {}
void AnalizadorSemantico::visitar(LitCadena&) {}
void AnalizadorSemantico::visitar(LitLogico&) {}
void AnalizadorSemantico::visitar(LitNulo&) {}

void AnalizadorSemantico::visitar(Identificador& n) {
    // Revisar toda la pila, no solo el marco superior: un default anidado
    // dentro de otra expresión por defecto sigue sin poder ver los parámetros
    // de la firma exterior.
    for (const auto& nombres : parametrosEnDefecto_) {
        if (nombres.count(n.nombre)) {
            agregarError(n.linea, "la expresión por defecto no puede referirse al parámetro '" +
                                      n.nombre + "'");
            return;
        }
    }
    usarIdentificador(n.nombre, n.linea);
}

void AnalizadorSemantico::visitar(Binaria& n) {
    if (n.izq) n.izq->aceptar(*this);
    if (n.der) n.der->aceptar(*this);
}

void AnalizadorSemantico::visitar(Unaria& n) {
    if (n.operando) n.operando->aceptar(*this);
}

void AnalizadorSemantico::visitar(PostOperador& n) {
    if (n.operando) n.operando->aceptar(*this);
}

void AnalizadorSemantico::visitar(Ternaria& n) {
    if (n.condicion) n.condicion->aceptar(*this);
    if (n.siCierto) n.siCierto->aceptar(*this);
    if (n.siFalso) n.siFalso->aceptar(*this);
}

void AnalizadorSemantico::visitar(AccesoIndice& n) {
    if (n.objeto) n.objeto->aceptar(*this);
    if (n.indice) n.indice->aceptar(*this);

    // Chequeo estático de elemento de arreglo: a[i] = x / lectura en contexto tipado.
    if (auto* id = dynamic_cast<Identificador*>(n.objeto.get())) {
        TipoAnotado t = tipoDeVariable(id->nombre);
        if (t == TipoAnotado::Arreglo) {
            // índice numérico literal fuera de rango no se puede comprobar sin tamaño conocido;
            // el tamaño solo se conoce para nuevo tipo[N] literal en algunos casos - omitido por ahora.
            (void)id;
        }
    }
}

static bool esLiteralEntero(Expresion* e, long& out) {
    if (auto* n = dynamic_cast<LitNumero*>(e)) {
        if (n->esEntero) { out = (long)n->valor; return true; }
    }
    return false;
}

void AnalizadorSemantico::visitar(AccesoMiembro& n) {
    if (!n.objeto) return;
    // Si el objeto es el nombre de una librería, de un tipo POO o de un
    // enumerador (acceso a un miembro estático / constante del enumerador),
    // no es una variable; omitir el chequeo de variable no declarada.
    if (auto* id = dynamic_cast<Identificador*>(n.objeto.get())) {
        const std::string canonica = nombreCanonicoLibreria(id->nombre);
        if (!canonica.empty()) {
            // PLAN_IA.md (IA4): registrar la librería usada (alias incluido)
            // para la carga selectiva de runtime/libs/*.c.
            libreriasUsadas_.insert(canonica);
            return;
        }
        if (estaTipoDefinido(id->nombre)) return;
        if (estaEnumDefinida(id->nombre)) {
            const EnumInfo* info = obtenerEnum(id->nombre);
            bool existe = false;
            for (const EnumMiembroInfo& m : info->miembros)
                if (m.nombre == n.miembro) { existe = true; break; }
            if (!existe)
                agregarError(n.linea,
                             "miembro '" + n.miembro + "' no existe en el enumerador '" + id->nombre + "'");
            return;
        }
    }
    n.objeto->aceptar(*this);

    // PLAN_POO.md (Reto 6 / 4.10): control de acceso "mejor esfuerzo". 'este.X'
    // siempre está permitido (se está, por definición, dentro de un método de
    // la propia clase o de una subclase) -- no hace falta ni siquiera resolver
    // un tipo estático para ese caso. Para el resto, solo se verifica cuando
    // el tipo estático del objeto se puede determinar (ver
    // nombreClaseEstaticaAcceso); si es dinámico, se degrada sin chequeo,
    // igual filosofía que el resto del tipado gradual.
    if (dynamic_cast<AccesoEste*>(n.objeto.get())) return;
    std::string tipoObjeto = nombreClaseEstaticaAcceso(n.objeto.get());
    if (!tipoObjeto.empty())
        verificarAccesoMiembro(tipoObjeto, n.miembro, n.linea);
}

void AnalizadorSemantico::visitar(Llamada& n) {
    for (auto& a : n.argumentos)
        if (a) a->aceptar(*this);

    if (auto* id = dynamic_cast<Identificador*>(n.destino.get())) {
        const std::string& nombre = id->nombre;
        auto it = funciones.find(nombre);
        if (it != funciones.end()) {
            const InfoFuncion& info = it->second;
            size_t nargs = n.argumentos.size();
            bool aridadOk = true;
            if (nargs < info.numMinParametros ||
                (!info.variadico && nargs > info.numParametros)) {
                aridadOk = false;
                std::string esperado = info.variadico
                    ? "al menos " + std::to_string(info.numMinParametros)
                    : (info.numMinParametros == info.numParametros
                           ? std::to_string(info.numParametros)
                           : std::to_string(info.numMinParametros) + ".." +
                                 std::to_string(info.numParametros));
                agregarError(id->linea,
                             "la función '" + nombre + "' espera " + esperado +
                                 " argumento(s), se pasaron " + std::to_string(nargs));
            }

            // Parámetros por referencia: el argumento debe ser una variable
            // simple (lvalue), no una expresión arbitraria, pues se pasa la
            // dirección de su celda.
            for (size_t i = 0; i < info.parametrosEsReferencia.size() && i < nargs; i++)
                if (info.parametrosEsReferencia[i] &&
                    !dynamic_cast<Identificador*>(n.argumentos[i].get()))
                    agregarError(id->linea,
                                 "el parámetro por referencia de '" + nombre +
                                     "' requiere una variable como argumento");

            // PLAN_GENERICOS.md: inferencia + chequeo de bounds en el sitio de
            // llamada de una función genérica ("identidad(5)" / turbofish
            // "identidad::<numero>(5)"). No se intenta si la aridad ya falló.
            if (aridadOk && !info.genericos.empty()) {
                std::unordered_map<std::string, std::string> sustitucion;
                auto esNombreGenerico = [&](const std::string& nombreTipo) {
                    for (const ParametroGenerico& g : info.genericos)
                        if (g.nombre == nombreTipo) return true;
                    return false;
                };

                if (!n.tipoArgsExplicitos.empty()) {
                    // Turbofish: sin inferencia, mapeo directo por posición.
                    if (n.tipoArgsExplicitos.size() != info.genericos.size()) {
                        agregarError(id->linea,
                                     "'" + nombre + "' espera " + std::to_string(info.genericos.size()) +
                                         " argumento(s) de tipo genérico, se dieron " +
                                         std::to_string(n.tipoArgsExplicitos.size()));
                    } else {
                        for (size_t i = 0; i < info.genericos.size(); i++)
                            sustitucion[info.genericos[i].nombre] = n.tipoArgsExplicitos[i];
                    }
                } else {
                    for (size_t i = 0; i < info.parametrosTipo.size() && i < n.argumentos.size(); i++) {
                        if (info.parametrosTipo[i] != TipoAnotado::Objeto) continue;
                        const std::string& nombreParam = info.parametrosClase[i];
                        if (!esNombreGenerico(nombreParam)) continue;
                        std::string concreto = nombreConcretoDeExpr(n.argumentos[i].get());
                        if (concreto.empty()) {
                            // Argumento identificador ya anotado con un tipo primitivo
                            // (p.ej. "x: numero = 5"): la anotación de la variable
                            // también sirve para inferir. Los identificadores de tipo
                            // Objeto no se pueden usar aquí porque Asignacion no
                            // guarda el nombre de clase de una variable anotada como
                            // tipo de objeto (limitación preexistente a este plan).
                            if (auto* idArg = dynamic_cast<Identificador*>(n.argumentos[i].get())) {
                                TipoAnotado t = tipoDeVariable(idArg->nombre);
                                if (t != TipoAnotado::Ninguno && t != TipoAnotado::Objeto)
                                    concreto = nombreTipoAnotado(t);
                            }
                        }
                        if (concreto.empty()) continue;  // dinámico: no se puede inferir, se degrada (gradual)
                        auto itSust = sustitucion.find(nombreParam);
                        if (itSust == sustitucion.end())
                            sustitucion[nombreParam] = concreto;
                        else if (itSust->second != concreto)
                            agregarError(id->linea,
                                         "el tipo genérico '" + nombreParam + "' se infirió como '" +
                                             itSust->second + "' pero este argumento es de tipo '" +
                                             concreto + "'");
                    }
                    if (info.tipoRetorno == TipoAnotado::Objeto &&
                        esNombreGenerico(info.tipoRetornoClase) &&
                        !sustitucion.count(info.tipoRetornoClase)) {
                        agregarError(id->linea,
                                     "no se puede inferir el tipo genérico '" + info.tipoRetornoClase +
                                         "' de '" + nombre + "'; usá '" + nombre + "::<Tipo>(...)'");
                    }
                }

                for (const ParametroGenerico& g : info.genericos) {
                    auto itSust = sustitucion.find(g.nombre);
                    if (itSust != sustitucion.end())
                        validarBoundConcreto(itSust->second, g, id->linea);
                }
            }
        } else if (auto itExt = funcionesExternas.find(nombre); itExt != funcionesExternas.end()) {
            // PLAN_FFI.md (F4): llamada a una función "externo".
            const InfoFuncionExterna& info = itExt->second;

            if (profundidadInseguro == 0)
                agregarError(id->linea,
                             "llamada a función externa '" + nombre + "' fuera de un bloque 'inseguro'");

            size_t nargs = n.argumentos.size();
            if (nargs != info.parametrosTipo.size()) {
                agregarError(id->linea,
                             "número de argumentos incorrecto para la función externa '" + nombre +
                                 "': se esperaban " + std::to_string(info.parametrosTipo.size()) +
                                 ", se recibieron " + std::to_string(nargs));
            } else {
                for (size_t i = 0; i < nargs; i++) {
                    CategoriaFFI catEsperada = categoriaDeTipoFFI(info.parametrosTipo[i]);

                    TipoAnotado real = tipoDelLiteral(n.argumentos[i].get());
                    if (real == TipoAnotado::Ninguno) {
                        if (auto* idArg = dynamic_cast<Identificador*>(n.argumentos[i].get()))
                            real = tipoDeVariable(idArg->nombre);
                    }
                    if (real == TipoAnotado::Ninguno)
                        continue;  // dinámico: no se puede verificar en compilación (se difiere a runtime)

                    // "nulo" literal es un puntero nulo válido para un parámetro
                    // 'puntero' (ver ejemplo "MessageBoxA(nulo, ...)" de
                    // "Sintaxis propuesta" y hallazgo de F4 en PLAN_FFI.md).
                    if (real == TipoAnotado::Nulo && catEsperada == CategoriaFFI::Puntero)
                        continue;

                    bool compatible =
                        (catEsperada == CategoriaFFI::Numero && real == TipoAnotado::Numero) ||
                        (catEsperada == CategoriaFFI::Logico && real == TipoAnotado::Logico) ||
                        (catEsperada == CategoriaFFI::Cadena && real == TipoAnotado::Cadena) ||
                        (catEsperada == CategoriaFFI::Nulo && real == TipoAnotado::Nulo);
                    if (!compatible) {
                        agregarError(id->linea,
                                     "tipo incompatible: el argumento " + std::to_string(i + 1) +
                                         " de la función externa '" + nombre + "' espera '" +
                                         nombreTipoFFI(info.parametrosTipo[i]) +
                                         "' pero se pasó un valor de tipo '" +
                                         nombreTipoAnotado(real) + "'");
                    }
                }
            }
        } else if (esIncorporada(nombre)) {
            // función incorporada: aridad variable, no se comprueba
        } else if (estaDeclarada(nombre)) {
            // variable usada como función (llamada dinámica): permitido
        } else {
            agregarError(id->linea, "función no definida '" + nombre + "'");
        }
    } else if (n.destino) {
        // enum.valores(Tipo): "enum" es un pseudo-espacio de nombres, no una
        // variable; solo se valida la aridad y que el argumento nombre un
        // enumerador definido.
        if (auto* am = dynamic_cast<AccesoMiembro*>(n.destino.get()))
            if (auto* obj = dynamic_cast<Identificador*>(am->objeto.get()))
                if (obj->nombre == "enum" && am->miembro == "valores") {
                    if (n.argumentos.size() != 1)
                        agregarError(n.linea,
                                     "enum.valores espera exactamente 1 argumento (el nombre del enumerador)");
                    else if (auto* id = dynamic_cast<Identificador*>(n.argumentos[0].get()))
                        if (!estaEnumDefinida(id->nombre))
                            agregarError(n.linea,
                                         "enumerador desconocido '" + id->nombre + "' en enum.valores");
                    return;
                }
        n.destino->aceptar(*this);
    }
}

void AnalizadorSemantico::visitar(NuevoExpr& n) {
    if (n.esArreglo) {
        for (auto& t : n.tamanosArreglo) if (t) t->aceptar(*this);
        if (n.tamanoArreglo && n.tamanosArreglo.empty()) n.tamanoArreglo->aceptar(*this);
        if (n.tipoElemento == TipoAnotado::Objeto && !n.tipoElementoClase.empty()) {
            if (!esGenericoActivo(n.tipoElementoClase) && !estaTipoDefinido(n.tipoElementoClase))
                agregarError(n.linea, "tipo de objeto desconocido '" + n.tipoElementoClase + "' en arreglo");
        }
        auto validarTam = [&](Expresion* e) {
            long tam = -1;
            if (e && esLiteralEntero(e, tam) && tam < 0)
                agregarError(n.linea, "el tamaño del arreglo debe ser >= 0");
        };
        for (auto& t : n.tamanosArreglo) validarTam(t.get());
        if (n.tamanoArreglo && n.tamanosArreglo.empty()) validarTam(n.tamanoArreglo.get());
        return;
    }

    for (auto& a : n.argumentos)
        if (a) a->aceptar(*this);

    const InfoTipo* tipo = obtenerTipo(n.clase);
    if (!tipo) {
        agregarError(n.linea, "tipo de objeto desconocido '" + n.clase + "'");
        return;
    }
    if (tipo->tipo == TipoInfoKind::Interfaz) {
        agregarError(n.linea, "no se puede instanciar la interfaz '" + n.clase + "'");
        return;
    }
    if (tipo->esAbstracta) {
        agregarError(n.linea, "no se puede instanciar la clase abstracta '" + n.clase + "'");
        return;
    }

    // PLAN_GENERICOS.md: "nuevo Pila<numero>()". Sin argumentos de tipo, se
    // permite igual (filosofía gradual: sin especificar, no hay chequeo de
    // bounds) siempre que la clase sea genérica.
    if (!n.tipoArgs.empty()) {
        if (n.tipoArgs.size() != tipo->genericos.size()) {
            agregarError(n.linea, "'" + n.clase + "' espera " +
                                       std::to_string(tipo->genericos.size()) +
                                       " argumento(s) de tipo genérico (<...>), se dieron " +
                                       std::to_string(n.tipoArgs.size()));
        } else {
            for (size_t i = 0; i < tipo->genericos.size(); i++)
                validarBoundConcreto(n.tipoArgs[i], tipo->genericos[i], n.linea);
        }
    }

    auto it = tipo->metodos.find(n.clase);
    if (it != tipo->metodos.end()) {
        const InfoMetodo& ctor = it->second;
        if (n.argumentos.size() < ctor.numMinParametros ||
            n.argumentos.size() > ctor.parametros.size()) {
            agregarError(n.linea,
                         "constructor de '" + n.clase + "' espera " +
                             std::to_string(ctor.numMinParametros) + ".." +
                             std::to_string(ctor.parametros.size()) +
                             " argumento(s), se pasaron " + std::to_string(n.argumentos.size()));
        }
    } else if (!n.argumentos.empty()) {
        agregarError(n.linea,
                     "la clase/estructura '" + n.clase + "' no tiene constructor que reciba " +
                         std::to_string(n.argumentos.size()) + " argumento(s)");
    }
}

void AnalizadorSemantico::visitar(EsExpr& n) {
    if (n.objeto) n.objeto->aceptar(*this);
    if (!estaTipoDefinido(n.clase))
        agregarError(n.linea, "tipo desconocido '" + n.clase + "' en la expresión 'es'");
}

void AnalizadorSemantico::visitar(AccesoEste& n) {
    if (!enClase || !enMetodoInstancia)
        agregarError(n.linea, "'este' sólo puede usarse dentro de un método de instancia");
}

void AnalizadorSemantico::visitar(LlamadaBase& n) {
    for (auto& a : n.argumentos)
        if (a) a->aceptar(*this);

    if (!enConstructor) {
        agregarError(n.linea, "'base' sólo puede llamarse dentro de un constructor");
        return;
    }
    const InfoTipo* actual = obtenerTipo(tipoActual);
    if (!actual) return;
    if (actual->padre.empty()) {
        agregarError(n.linea, "la clase '" + tipoActual + "' no tiene clase base");
        return;
    }
    const InfoTipo* padre = obtenerTipo(actual->padre);
    if (!padre) return;

    auto it = padre->metodos.find(actual->padre);
    if (it != padre->metodos.end()) {
        const InfoMetodo& ctor = it->second;
        if (n.argumentos.size() < ctor.numMinParametros ||
            n.argumentos.size() > ctor.parametros.size()) {
            agregarError(n.linea,
                         "constructor de la clase base '" + actual->padre + "' espera " +
                             std::to_string(ctor.numMinParametros) + ".." +
                             std::to_string(ctor.parametros.size()) +
                             " argumento(s), se pasaron " + std::to_string(n.argumentos.size()));
        }
    } else if (!n.argumentos.empty()) {
        agregarError(n.linea,
                     "la clase base '" + actual->padre + "' no tiene constructor que reciba " +
                         std::to_string(n.argumentos.size()) + " argumento(s)");
    }
}

void AnalizadorSemantico::visitar(ListaLiteral& n) {
    for (auto& e : n.elementos)
        if (e) e->aceptar(*this);
}

void AnalizadorSemantico::visitar(DiccionarioLiteral& n) {
    for (auto& par : n.pares) {
        if (par.clave) par.clave->aceptar(*this);
        if (par.valor) par.valor->aceptar(*this);
    }
}

void AnalizadorSemantico::visitar(VarArgs& n) {
    if (profundidadVariadica == 0)
        agregarError(n.linea, "'...' sólo es válido dentro de una función variádica");
}

// ---------------------------------------------------------------------------
// Sentencias
// ---------------------------------------------------------------------------
void AnalizadorSemantico::visitar(Incluir& n) {
    // PLAN_IA.md (IA4): `incluir "libreria"` registra la librería usada para
    // la carga selectiva; los archivos .lat ya se expandieron antes del
    // análisis semántico (y se ignoran aquí).
    const std::string& mod = n.modulo;
    if (mod.size() >= 4 && mod.substr(mod.size() - 4) == ".lat") return;
    const std::string canonica = nombreCanonicoLibreria(mod);
    if (!canonica.empty()) libreriasUsadas_.insert(canonica);
}

void AnalizadorSemantico::visitar(ClaseDef& n) {
    const InfoTipo* tipo = obtenerTipo(n.nombre);
    if (!tipo) return;

    if (!n.padre.empty()) {
        if (n.padre == n.nombre)
            agregarError(n.linea, "una clase no puede heredar de sí misma");
        else if (!estaTipoDefinido(n.padre))
            agregarError(n.linea, "tipo base desconocido '" + n.padre + "'");
        else if (obtenerTipo(n.padre)->tipo != TipoInfoKind::Clase)
            agregarError(n.linea, "la clase base de '" + n.nombre + "' debe ser otra clase");
    }

    for (const std::string& interfaz : n.interfaces) {
        if (!estaTipoDefinido(interfaz))
            agregarError(n.linea, "interfaz desconocida '" + interfaz + "'");
        else if (obtenerTipo(interfaz)->tipo != TipoInfoKind::Interfaz)
            agregarError(n.linea, "'" + interfaz + "' no es una interfaz");
    }

    const InfoTipo* padre = n.padre.empty() ? nullptr : obtenerTipo(n.padre);
    for (const MetodoDef& metodo : n.metodos) {
        if (metodo.esAbstracto) {
            if (!n.esAbstracta)
                agregarError(metodo.linea,
                             "la clase '" + n.nombre + "' no puede contener métodos abstractos sin declarar 'abstracto'");
        }
        if (metodo.esSobreescritura) {
            if (n.padre.empty()) {
                agregarError(metodo.linea,
                             "el método '" + metodo.nombre + "' declara 'sobreescribir' pero '" + n.nombre + "' no hereda de ninguna clase");
            } else if (padre) {
                auto it = padre->metodos.find(metodo.nombre);
                if (it == padre->metodos.end())
                    agregarError(metodo.linea,
                                 "el método '" + metodo.nombre + "' declara 'sobreescribir' pero no existe en la clase base '" + n.padre + "'");
                else if (it->second.parametros.size() != metodo.parametros.size())
                    agregarError(metodo.linea,
                                 "el método '" + metodo.nombre + "' no coincide con la firma del método de la clase base '" + n.padre + "'");
            }
        }
    }
    if (padre && !n.esAbstracta) {
        for (const auto& [nombre, infoMetodo] : padre->metodos) {
            if (infoMetodo.esAbstracto) {
                auto it = tipo->metodos.find(nombre);
                if (it == tipo->metodos.end() ||
                    it->second.parametros.size() != infoMetodo.parametros.size()) {
                    agregarError(n.linea,
                                 "la clase '" + n.nombre + "' debe implementar el método abstracto '" + nombre +
                                     "' de la clase base '" + n.padre + "' o declararse abstracto");
                }
            }
        }
    }

    for (const std::string& interfaz : n.interfaces) {
        const InfoTipo* infoInterfaz = obtenerTipo(interfaz);
        if (!infoInterfaz || infoInterfaz->tipo != TipoInfoKind::Interfaz)
            continue;
        if (!n.esAbstracta) {
            for (const auto& [nombre, metodoInterface] : infoInterfaz->metodos) {
                auto it = tipo->metodos.find(nombre);
                if (it == tipo->metodos.end() ||
                    it->second.parametros.size() != metodoInterface.parametros.size()) {
                    agregarError(n.linea,
                                 "la clase '" + n.nombre + "' no implementa el método '" + nombre +
                                     "' de la interfaz '" + interfaz + "'");
                }
            }
        }
    }

    entrarGenericos(n.genericos);  // PLAN_GENERICOS.md: <T> visible en campos y métodos

    for (const CampoDef& campo : n.campos) {
        validarTipoAnotadoCompleto(campo.tipoAnotado, campo.tipoClase, campo.tipoElemento, campo.tipoElementoClase, campo.linea);
        if (campo.valorDefecto) campo.valorDefecto->aceptar(*this);
    }

    bool anteriorEnClase = enClase;
    bool anteriorEnMetodoInstancia = enMetodoInstancia;
    bool anteriorEnConstructor = enConstructor;
    std::string anteriorTipoActual = tipoActual;

    enClase = true;
    tipoActual = n.nombre;
    for (MetodoDef& metodo : n.metodos) {
        enMetodoInstancia = !metodo.esEstatico;
        enConstructor = metodo.esConstructor;
        analizarMetodo(metodo);
    }

    enClase = anteriorEnClase;
    enMetodoInstancia = anteriorEnMetodoInstancia;
    enConstructor = anteriorEnConstructor;
    tipoActual = anteriorTipoActual;

    salirGenericos();
}

void AnalizadorSemantico::visitar(EstructuraDef& n) {
    const InfoTipo* tipo = obtenerTipo(n.nombre);
    if (!tipo) return;

    entrarGenericos(n.genericos);  // PLAN_GENERICOS.md: <T> visible en campos y métodos

    for (const CampoDef& campo : n.campos) {
        validarTipoAnotadoCompleto(campo.tipoAnotado, campo.tipoClase, campo.tipoElemento, campo.tipoElementoClase, campo.linea);
        if (campo.valorDefecto) campo.valorDefecto->aceptar(*this);
    }

    bool anteriorEnClase = enClase;
    bool anteriorEnMetodoInstancia = enMetodoInstancia;
    bool anteriorEnConstructor = enConstructor;
    std::string anteriorTipoActual = tipoActual;

    enClase = true;
    tipoActual = n.nombre;
    for (MetodoDef& metodo : n.metodos) {
        if (metodo.esSobreescritura)
            agregarError(metodo.linea,
                         "las estructuras no pueden declarar métodos con 'sobreescribir'");
        if (metodo.esAbstracto)
            agregarError(metodo.linea,
                         "las estructuras no pueden declarar métodos abstractos");
        enMetodoInstancia = !metodo.esEstatico;
        enConstructor = metodo.esConstructor;
        analizarMetodo(metodo);
    }

    enClase = anteriorEnClase;
    enMetodoInstancia = anteriorEnMetodoInstancia;
    enConstructor = anteriorEnConstructor;
    tipoActual = anteriorTipoActual;

    salirGenericos();
}

void AnalizadorSemantico::visitar(InterfazDef& n) {
    entrarGenericos(n.genericos);  // PLAN_GENERICOS.md: <T> visible en las firmas de métodos
    for (const MetodoDef& metodo : n.metodos) {
        if (!metodo.esAbstracto)
            agregarError(metodo.linea,
                         "los métodos de una interfaz deben ser abstractos");
        if (!metodo.cuerpo.empty())
            agregarError(metodo.linea,
                         "los métodos de una interfaz no pueden tener implementación");
        validarTipoAnotadoCompleto(metodo.tipoRetorno, metodo.tipoRetornoClase, metodo.tipoRetornoElemento, metodo.tipoRetornoElementoClase, metodo.linea);
        for (const ParamFuncion& parametro : metodo.parametros)
            validarTipoAnotadoCompleto(parametro.tipo, parametro.tipoClase, parametro.tipoElemento, parametro.tipoElementoClase, metodo.linea);
    }
    salirGenericos();
}

void AnalizadorSemantico::visitar(EnumDef&) {
    // El enumerador ya fue validado en recolectarEnums (nombre duplicado y
    // miembros duplicados). Los valores son siempre enteros (el parser lo
    // garantiza) y los valores por defecto los calcula el parser.
}

void AnalizadorSemantico::visitar(Programa& n) {
    entrarAmbito();
    recolectarFunciones(n);
    recolectarTipos(n);
    recolectarEnums(n);
    validarEtiquetasGotos(n.sentencias);
    for (auto& s : n.sentencias)
        if (s) s->aceptar(*this);
    salirAmbito();
}

void AnalizadorSemantico::visitar(Asignacion& n) {
    // "global" solo es válida a nivel superior del módulo -- dentro de una
    // función/método se sombrearía igual que "var"/"const", contradiciendo
    // el propósito de la palabra clave (ver el flag Asignacion::esGlobal).
    if (n.esGlobal && profundidadFuncion > 0)
        agregarError(n.linea,
                     "'global' solo puede usarse a nivel superior del módulo, "
                     "no dentro de una función o método");

    // Primero los valores (lecturas), luego se declaran los destinos.
    for (auto& v : n.valores)
        if (v) v->aceptar(*this);

    for (size_t i = 0; i < n.destinos.size(); i++) {
        TipoAnotado tipo = (i < n.tiposDestino.size())
                               ? n.tiposDestino[i]
                               : TipoAnotado::Ninguno;

        if (auto* id = dynamic_cast<Identificador*>(n.destinos[i].get())) {
            // Una referencia de solo lectura ("const Tipo&") no se puede
            // reasignar dentro del cuerpo de la función.
            bool soloLectura = false;
            for (auto it = pilaParametrosSoloLectura_.rbegin();
                 it != pilaParametrosSoloLectura_.rend(); ++it)
                if (it->count(id->nombre)) { soloLectura = true; break; }
            if (soloLectura)
                agregarError(id->linea,
                             "no se puede asignar a la referencia de solo lectura '" +
                                 id->nombre + "'");

            // Verificación estática: si hay anotación y el valor es un literal,
            // detectar la incompatibilidad en compilación.
            if (tipo != TipoAnotado::Ninguno && i < n.valores.size() && n.valores[i]) {
                TipoAnotado real = tipoDelLiteral(n.valores[i].get());
                bool compatible = (real == TipoAnotado::Ninguno || real == tipo);
                if (!compatible && tipo == TipoAnotado::Arreglo && real == TipoAnotado::Lista)
                    compatible = true;
                if (!compatible)
                    agregarError(id->linea,
                                 "tipo incompatible: se declaró '" +
                                     nombreTipoAnotado(tipo) +
                                     "' pero el valor es '" +
                                     nombreTipoAnotado(real) + "'");
                // Validar elementos de inicializador de arreglo tipado: numero[] a = {1,2,3}
                if (tipo == TipoAnotado::Arreglo && real == TipoAnotado::Lista) {
                    if (auto* lit = dynamic_cast<ListaLiteral*>(n.valores[i].get())) {
                        TipoAnotado tipoEl = (i < n.tiposElementoDestino.size()) ? n.tiposElementoDestino[i] : TipoAnotado::Ninguno;
                        std::string claseEl = (i < n.tiposElementoClaseDestino.size()) ? n.tiposElementoClaseDestino[i] : "";
                        for (size_t k = 0; k < lit->elementos.size(); k++) {
                            TipoAnotado tk = tipoDelLiteral(lit->elementos[k].get());
                            if (tipoEl != TipoAnotado::Ninguno && tk != TipoAnotado::Ninguno && tk != tipoEl) {
                                agregarError(id->linea,
                                             "tipo incompatible: el elemento " + std::to_string(k) +
                                             " del arreglo se esperaba de tipo '" +
                                             nombreTipoAnotado(tipoEl) +
                                             "' pero recibió '" + nombreTipoAnotado(tk) + "'");
                            }
                            if (tipoEl == TipoAnotado::Objeto && !claseEl.empty()) {
                                if (auto* ne = dynamic_cast<NuevoExpr*>(lit->elementos[k].get())) {
                                    if (!ne->esArreglo && ne->clase != claseEl)
                                        agregarError(id->linea,
                                                     "tipo incompatible: el elemento " + std::to_string(k) +
                                                     " del arreglo se esperaba de tipo '" + claseEl +
                                                     "' pero recibió '" + ne->clase + "'");
                                }
                            }
                        }
                    }
                }
            }
            TipoAnotado tipoElem = (i < n.tiposElementoDestino.size()) ? n.tiposElementoDestino[i] : TipoAnotado::Ninguno;
            std::string claseElem = (i < n.tiposElementoClaseDestino.size()) ? n.tiposElementoClaseDestino[i] : "";
            std::vector<long long> dimsDest = (i < n.tamanosDestinoArreglo.size()) ? n.tamanosDestinoArreglo[i] : std::vector<long long>{};
            if (tipo == TipoAnotado::Arreglo && dimsDest.size() > 1) {
                // multidim: elemento inmediato es arreglo; hoja es tipoElem/claseElem
                // mantenemos tipoElem hoja para chequeos de asignación profunda no implementados, pero registro elem inmediato como Arreglo
            }
            if (tipo == TipoAnotado::Arreglo && tipoElem == TipoAnotado::Ninguno && i < n.valores.size() && n.valores[i]) {
                if (auto* nv = dynamic_cast<NuevoExpr*>(n.valores[i].get())) {
                    if (nv->esArreglo) { tipoElem = nv->tipoElemento; claseElem = nv->tipoElementoClase; if (dimsDest.empty()) dimsDest = {}; }
                } else if (auto* idv = dynamic_cast<Identificador*>(n.valores[i].get())) {
                    tipoElem = tipoElementoDeVariable(idv->nombre);
                    claseElem = claseElementoDeVariable(idv->nombre);
                }
            }
            declararVariable(id->nombre, tipo, id->linea, n.esConst, tipoElem, claseElem);
            // PLAN_POO.md (Reto 6): rastreo "mejor esfuerzo" del tipo estático
            // de una variable a partir de su última asignación vista --
            // "p = nuevo Perro(...)" habilita el control de acceso para
            // "p.campo" más adelante en el mismo ámbito. Cualquier otra
            // asignación (incluida una anotación de tipo sin valor "nuevo")
            // borra el dato en vez de arriesgar un hint incorrecto.
            std::string claseValor;
            if (i < n.valores.size()) {
                if (auto* nuevo = dynamic_cast<NuevoExpr*>(n.valores[i].get())) {
                    if (!nuevo->esArreglo) claseValor = nuevo->clase;
                } else if (auto* idv = dynamic_cast<Identificador*>(n.valores[i].get())) {
                    claseValor = tipoClaseDeVariable(idv->nombre);
                }
            }
            registrarClaseVariable(id->nombre, claseValor);
        } else if (n.destinos[i]) {
            // Chequeo estático de asignación a elemento de arreglo tipado: arr[i] = x
            if (auto* acc = dynamic_cast<AccesoIndice*>(n.destinos[i].get())) {
                if (auto* idObj = dynamic_cast<Identificador*>(acc->objeto.get())) {
                    TipoAnotado tArr = tipoDeVariable(idObj->nombre);
                    if (tArr == TipoAnotado::Arreglo) {
                        TipoAnotado tEl = tipoElementoDeVariable(idObj->nombre);
                        std::string cEl = claseElementoDeVariable(idObj->nombre);
                        if (i < n.valores.size() && n.valores[i] && tEl != TipoAnotado::Ninguno) {
                            TipoAnotado tVal = tipoDelLiteral(n.valores[i].get());
                            if (tVal != TipoAnotado::Ninguno && tVal != tEl) {
                                agregarError(n.linea,
                                             "tipo incompatible: el arreglo '" + idObj->nombre +
                                             "' espera elementos de tipo '" + nombreTipoAnotado(tEl) +
                                             "' pero recibió '" + nombreTipoAnotado(tVal) + "'");
                            }
                            if (tEl == TipoAnotado::Objeto && !cEl.empty()) {
                                if (auto* nv = dynamic_cast<NuevoExpr*>(n.valores[i].get())) {
                                    if (!nv->esArreglo && nv->clase != cEl)
                                        agregarError(n.linea,
                                                     "tipo incompatible: el arreglo '" + idObj->nombre +
                                                     "' espera elementos de tipo '" + cEl +
                                                     "' pero recibió '" + nv->clase + "'");
                                } else if (auto* idv = dynamic_cast<Identificador*>(n.valores[i].get())) {
                                    std::string cv = tipoClaseDeVariable(idv->nombre);
                                    if (!cv.empty() && cv != cEl)
                                        agregarError(n.linea,
                                                     "tipo incompatible: el arreglo '" + idObj->nombre +
                                                     "' espera elementos de tipo '" + cEl +
                                                     "' pero recibió '" + cv + "'");
                                }
                            }
                        }
                    }
                }
            }
            n.destinos[i]->aceptar(*this);
        }
    }
}

void AnalizadorSemantico::visitar(ExprSentencia& n) {
    if (n.expr) n.expr->aceptar(*this);
}

void AnalizadorSemantico::visitar(Si& n) {
    if (n.condicion) n.condicion->aceptar(*this);
    analizarBloque(n.entonces);
    for (auto& rama : n.osis) {
        if (rama.condicion) rama.condicion->aceptar(*this);
        analizarBloque(rama.cuerpo);
    }
    if (n.tieneSino)
        analizarBloque(n.sino);
}

void AnalizadorSemantico::visitar(Elegir& n) {
    if (n.opcion) n.opcion->aceptar(*this);
    for (auto& caso : n.casos) {
        for (auto& v : caso.valores)
            if (v) v->aceptar(*this);
        analizarBloque(caso.cuerpo);
    }
    if (n.tieneDefecto)
        analizarBloque(n.defecto);
}

void AnalizadorSemantico::visitar(Desde& n) {
    if (n.inicio) n.inicio->aceptar(*this);
    if (n.condicion) n.condicion->aceptar(*this);
    if (n.incremento) n.incremento->aceptar(*this);
    ++profundidadBucle;
    analizarBloque(n.cuerpo);
    --profundidadBucle;
}

void AnalizadorSemantico::visitar(Para& n) {
    if (n.iterable) n.iterable->aceptar(*this);
    if (constantes.count(n.variable))
        agregarError(n.linea, "no se puede reasignar la constante '" + n.variable + "'");
    else if (!estaDeclarada(n.variable))
        declararVariable(n.variable, TipoAnotado::Ninguno, n.linea);
    ++profundidadBucle;
    analizarBloque(n.cuerpo);
    --profundidadBucle;
}

void AnalizadorSemantico::visitar(Mientras& n) {
    if (n.condicion) n.condicion->aceptar(*this);
    ++profundidadBucle;
    analizarBloque(n.cuerpo);
    --profundidadBucle;
}

void AnalizadorSemantico::visitar(Repetir& n) {
    ++profundidadBucle;
    analizarBloque(n.cuerpo);
    --profundidadBucle;
    if (n.condicionHasta) n.condicionHasta->aceptar(*this);
}

void AnalizadorSemantico::visitar(Romper& n) {
    if (profundidadBucle == 0)
        agregarError(n.linea, "'romper' fuera de un bucle");
}

void AnalizadorSemantico::visitar(Continuar& n) {
    if (profundidadBucle == 0)
        agregarError(n.linea, "'continuar' fuera de un bucle");
}

void AnalizadorSemantico::visitar(IrA& /*n*/) {
    // ir_a (goto): la resolucion de la etiqueta la realiza el backend/enlazador.
}

void AnalizadorSemantico::visitar(Etiqueta& /*n*/) {
    // Etiqueta de destino para ir_a.
}

void AnalizadorSemantico::visitar(FuncionDef& n) {
    if (n.esGlobal && profundidadFuncion > 0)
        agregarError(n.linea,
                     "'global' solo puede usarse a nivel superior del módulo, "
                     "no dentro de una función o método");

    entrarGenericos(n.genericos);  // PLAN_GENERICOS.md
    validarTipoAnotadoCompleto(n.tipoRetorno, n.tipoRetornoClase, n.tipoRetornoElemento, n.tipoRetornoElementoClase, n.linea);
    entrarAmbito();
    validarEtiquetasGotos(n.cuerpo);

    std::unordered_set<std::string> vistos;
    for (const ParamFuncion& p : n.parametros) {
        if (!vistos.insert(p.nombre).second)
            agregarError(n.linea, "parámetro duplicado '" + p.nombre + "' en la función '" +
                                      n.nombre + "'");
        validarTipoAnotadoCompleto(p.tipo, p.tipoClase, p.tipoElemento, p.tipoElementoClase, n.linea);
        declararVariable(p.nombre, p.tipo, n.linea, false, p.tipoElemento, p.tipoElementoClase);
        if (p.tipo == TipoAnotado::Objeto) registrarClaseVariable(p.nombre, p.tipoClase);  // PLAN_POO.md (Reto 6)
    }

    // Las expresiones por defecto se validan en el ámbito de la declaración.
    // Se evalúan fuera del cuerpo, así que no pueden referirse a los
    // parámetros de la propia firma; sí ven tipos/funciones/globales ya
    // declarados en ese ámbito.
    validarExpresionesDefecto(n.parametros);

    // Parámetros de solo lectura ("const Tipo&"): el cuerpo no puede
    // reasignarlos (se rastrean por pila para soportar funciones anidadas).
    std::unordered_set<std::string> soloLectura;
    for (const ParamFuncion& p : n.parametros)
        if (p.esReferenciaConst) soloLectura.insert(p.nombre);
    pilaParametrosSoloLectura_.push_back(std::move(soloLectura));

    ++profundidadFuncion;
    if (n.variadico) ++profundidadVariadica;
    if (n.inseguro) ++profundidadInseguro;  // PLAN_FFI.md (F4): "funcion inseguro nombre(...)"
    analizarBloque(n.cuerpo);
    if (n.inseguro) --profundidadInseguro;
    if (n.variadico) --profundidadVariadica;
    --profundidadFuncion;

    pilaParametrosSoloLectura_.pop_back();
    salirAmbito();
    salirGenericos();
}

void AnalizadorSemantico::visitar(FuncionAnonima& n) {
    entrarAmbito();
    validarEtiquetasGotos(n.cuerpo);

    std::unordered_set<std::string> vistos;
    for (const ParamFuncion& p : n.parametros) {
        if (!vistos.insert(p.nombre).second)
            agregarError(n.linea, "parámetro duplicado '" + p.nombre + "' en una función anónima");
        validarTipoAnotadoCompleto(p.tipo, p.tipoClase, p.tipoElemento, p.tipoElementoClase, n.linea);
        declararVariable(p.nombre, p.tipo, n.linea, false, p.tipoElemento, p.tipoElementoClase);
        if (p.tipo == TipoAnotado::Objeto) registrarClaseVariable(p.nombre, p.tipoClase);
    }

    validarExpresionesDefecto(n.parametros);

    // Las funciones anónimas se invocan por valor (convención LatFnModulo);
    // no admiten parámetros por referencia (no hay forma de aliasar la celda
    // del llamador a través de un valor LatValor).
    for (const ParamFuncion& p : n.parametros)
        if (p.esReferencia)
            agregarError(n.linea,
                         "parámetro por referencia '" + p.nombre +
                             "' no válido en una función anónima");

    ++profundidadFuncion;          // 'retorno' es válido dentro del cuerpo
    if (n.variadico) ++profundidadVariadica;
    analizarBloque(n.cuerpo);
    if (n.variadico) --profundidadVariadica;
    --profundidadFuncion;

    salirAmbito();
}

// PLAN_FFI.md (F4): "inseguro ... fin" -- análogo a "unsafe { }" en Rust,
// habilita llamar funciones "externo" dentro de su cuerpo (y de cualquier
// bloque normal anidado adentro, igual que profundidadFuncion/
// profundidadVariadica).
void AnalizadorSemantico::visitar(InseguroBloque& n) {
    ++profundidadInseguro;
    analizarBloque(n.cuerpo);
    --profundidadInseguro;
}

// PLAN_HILOS.md: el cuerpo de un hilo se analiza como una función anónima
// (parámetros y locales propios), pero el manejar se declara en el ámbito
// creador. `esperar` valida que su argumento sea un identificador declarado.
void AnalizadorSemantico::visitar(HiloDef& n) {
    if (!n.cuerpo) return;
    if (estaDeclarada(n.nombre))
        agregarError(n.linea, "la variable '" + n.nombre + "' ya está declarada");
    declararVariable(n.nombre, TipoAnotado::Ninguno, n.linea, false);
    // Las capturas se evalúan en el ámbito creador, antes de que los nombres
    // de los parámetros del hilo entren en alcance.
    for (const auto& p : n.cuerpo->parametros)
        if (p.valorInicial) p.valorInicial->aceptar(*this);
    entrarAmbito();
    validarEtiquetasGotos(n.cuerpo->cuerpo);
    for (const auto& p : n.cuerpo->parametros)
        declararVariable(p.nombre, p.tipo, n.linea, false, p.tipoElemento, p.tipoElementoClase);
    ++profundidadFuncion;
    analizarBloque(n.cuerpo->cuerpo);
    --profundidadFuncion;
    salirAmbito();
}

void AnalizadorSemantico::visitar(Esperar& n) {
    if (n.hilo) n.hilo->aceptar(*this);
}

void AnalizadorSemantico::visitar(Bloquear& n) {
    if (n.cerrojo) n.cerrojo->aceptar(*this);
    analizarBloque(n.cuerpo);
}

void AnalizadorSemantico::visitar(Retornar& n) {
    if (profundidadFuncion == 0)
        agregarError(n.linea, "'retornar' fuera de una función");
    for (auto& v : n.valores)
        if (v) v->aceptar(*this);
}

void AnalizadorSemantico::visitar(Lanzar& n) {
    if (n.excepcion) n.excepcion->aceptar(*this);
    // Chequeo suave: todo es unchecked en Latino. No se exige intentar/atrapar
    // ni se valiza que el operando sea una subclase de Error.
}

void AnalizadorSemantico::visitar(IntentarAtrapar& n) {
    analizarBloque(n.intento);
    for (auto& cap : n.capturas) {
        entrarAmbito();
        declararVariable(cap.variable, TipoAnotado::Objeto, n.linea);
        analizarBloque(cap.cuerpo);
        salirAmbito();
    }
    analizarBloque(n.finalmente);
}
