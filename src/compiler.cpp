// compiler.cpp — generación de código C (Fase 5). Ver compiler.h.

#include "compiler.h"

#include <cstdio>
#include <functional>

#include "fn_binaria.h"

namespace {

const char* tipoALatTipo(TipoAnotado t) {
    switch (t) {
        case TipoAnotado::Numero:  return "LAT_NUMERO";
        case TipoAnotado::Cadena:  return "LAT_CADENA";
        case TipoAnotado::Logico:  return "LAT_LOGICO";
        case TipoAnotado::Lista:   return "LAT_LISTA";
        case TipoAnotado::Dic:     return "LAT_DICCIONARIO";
        case TipoAnotado::Nulo:    return "LAT_NULO";
        case TipoAnotado::Objeto:  return "LAT_OBJETO";
        case TipoAnotado::Arreglo: return "LAT_ARREGLO";
        default: return nullptr;
    }
}

// PLAN_FFI.md (F5): tipo C real de un TipoFFI, para la declaración "extern"
// del símbolo nativo y para el cast al ancho exacto en el marshalling de
// argumentos/retorno (ver tabla de tipos FFI del plan).
const char* tipoFFIaC(TipoFFI t) {
    switch (t) {
        case TipoFFI::Numero:    return "double";
        case TipoFFI::Logico:    return "int";
        case TipoFFI::Cadena:    return "const char*";
        case TipoFFI::Nulo:      return "void";
        case TipoFFI::Entero8:   return "int8_t";
        case TipoFFI::Entero16:  return "int16_t";
        case TipoFFI::Entero32:  return "int32_t";
        case TipoFFI::Entero64:  return "int64_t";
        case TipoFFI::Natural8:  return "uint8_t";
        case TipoFFI::Natural16: return "uint16_t";
        case TipoFFI::Natural32: return "uint32_t";
        case TipoFFI::Natural64: return "uint64_t";
        case TipoFFI::Puntero:   return "void*";
    }
    return "void";
}

// PLAN_FFI.md (F5): LatTipo que le corresponde a un TipoFFI para
// lat_ffi_verificar_tipo -- los ocho anchos de entero/natural comparten
// LAT_NUMERO (mismo motivo que categoriaDeTipoFFI en analizador_semantico.cpp:
// el ancho exacto se aplica en el cast a tipoFFIaC, no en la verificación).
const char* tipoFFIaLatTipo(TipoFFI t) {
    switch (t) {
        case TipoFFI::Logico:  return "LAT_LOGICO";
        case TipoFFI::Cadena:  return "LAT_CADENA";
        case TipoFFI::Puntero: return "LAT_PUNTERO";
        case TipoFFI::Nulo:    return "LAT_NULO";
        default:               return "LAT_NUMERO";  // numero + entero*/natural*
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Utilidades
// ---------------------------------------------------------------------------
std::string GeneradorC::varC(const std::string& nombre) { return "v_" + nombre; }
std::string GeneradorC::funC(const std::string& nombre) { return "lat_fn_" + nombre; }

static std::string funModuloC(const std::string& nombre) { return "lat_fn_modulo_" + nombre; }

static std::string firmaParametrosC(const std::vector<ParamFuncion>& params) {
    std::string firma;
    for (size_t i = 0; i < params.size(); ++i) {
        if (i) firma += ", ";
        if (params[i].esReferencia)
            firma += "LatValor* " + GeneradorC::varC(params[i].nombre);
        else
            firma += "LatValor " + GeneradorC::varC(params[i].nombre);
    }
    return firma;
}

static std::string firmaDirectaFuncion(const std::vector<ParamFuncion>& params, bool variadico) {
    std::string firma = firmaParametrosC(params);
    if (variadico) {
        if (!params.empty()) firma += ", ";
        firma += "LatValor lat_resto";
    }
    return firma;
}

static std::string firmaPrototipoFuncion(const std::vector<ParamFuncion>& params, bool variadico) {
    std::string firma;
    for (size_t i = 0; i < params.size(); ++i) {
        if (i) firma += ", ";
        firma += params[i].esReferencia ? "LatValor*" : "LatValor";
    }
    if (variadico) {
        if (!params.empty()) firma += ", ";
        firma += "LatValor";
    }
    return firma;
}

static std::string firmaDirectaMetodo(bool instancia, const std::vector<ParamFuncion>& params) {
    std::string firma;
    if (instancia) {
        firma += "LatValor este";
        if (!params.empty()) firma += ", ";
    }
    if (!params.empty()) {
        firma += firmaParametrosC(params);
    }
    return firma;
}

static std::string firmaPrototipoMetodo(bool instancia, const std::vector<ParamFuncion>& params) {
    std::string firma;
    if (instancia) {
        firma += "LatValor";
        if (!params.empty()) firma += ", ";
    }
    for (size_t i = 0; i < params.size(); ++i) {
        if (i) firma += ", ";
        firma += "LatValor";
    }
    return firma;
}

std::string GeneradorC::escaparCadena(const std::string& s) {
    std::string r;
    for (char c : s) {
        switch (c) {
            case '\\': r += "\\\\"; break;
            case '"':  r += "\\\""; break;
            case '\n': r += "\\n"; break;
            case '\t': r += "\\t"; break;
            case '\r': r += "\\r"; break;
            default:   r += c; break;
        }
    }
    return r;
}

void GeneradorC::emitir(const std::string& linea) {
    salida << std::string(indentacion * 4, ' ') << linea << "\n";
}

std::string GeneradorC::nuevoTemp() {
    return "_t" + std::to_string(contadorTemp++);
}

void GeneradorC::emitirMarcoRaices(const std::set<std::string>& nombres,
                                   bool conEste, bool conResto) {
    std::vector<std::string> raices;
    for (const std::string& n : nombres) raices.push_back("&" + n);
    if (conEste) raices.push_back("&este");
    if (conResto) raices.push_back("&lat_resto");

    if (raices.empty()) {
        emitir("LatValor* _raices[1] = { 0 };");
        emitir("lat_raices_empujar(_raices, 0);");
        return;
    }
    std::string lista;
    for (const std::string& r : raices) {
        if (!lista.empty()) lista += ", ";
        lista += r;
    }
    emitir("LatValor* _raices[] = { " + lista + " };");
    emitir("lat_raices_empujar(_raices, " + std::to_string(raices.size()) + ");");
}

void GeneradorC::emitirLiberarBloqueos(size_t desde) {
    for (size_t i = bloqueosActivos.size(); i > desde; --i)
        emitir("lat_hilo_salir(" + bloqueosActivos[i - 1] + ");");
}

void GeneradorC::emitirRetorno(const std::string& valorC) {
    std::string t = nuevoTemp();
    emitir("LatValor " + t + " = " + valorC + ";");
    emitir("lat_recoger(" + t + ");");
    emitir("lat_raices_sacar();");
    emitir("return " + t + ";");
}

void GeneradorC::emitirRetornoNulo() {
    emitirRetorno("lat_nulo()");
}

void GeneradorC::establecerParametrosReferencia(const std::vector<ParamFuncion>& params) {
    parametrosReferenciaActual_.clear();
    for (const auto& p : params)
        if (p.esReferencia) parametrosReferenciaActual_.insert(p.nombre);
}

void GeneradorC::genSentencia(Sentencia* s) {
    genSentenciaImpl(s);
    /* Un 'retornar' ya cerró su marco y emitió el return; cualquier otra
     * sentencia cierra aquí la vida de sus temporales. */
    if (!dynamic_cast<Retornar*>(s))
        emitir("lat_recoger(lat_nulo());");
}

void GeneradorC::recolectarFunciones(Programa& programa) {
    for (auto& s : programa.sentencias)
        if (auto* f = dynamic_cast<FuncionDef*>(s.get())) {
            InfoFuncion info;
            info.numParametros = f->parametros.size();
            info.variadico = f->variadico;
            for (const auto& p : f->parametros) {
                info.parametrosEsReferencia.push_back(p.esReferencia);
                info.valoresDefecto.push_back(p.valorDefecto);
            }
            funciones[f->nombre] = std::move(info);
        }
}

// PLAN_FFI.md (F5): registra cada firma de un bloque "externo" de nivel
// superior (mismo alcance que recolectarFunciones/recolectarTipos: no
// desciende dentro de bloques anidados, igual que un FuncionDef anidado
// tampoco se registra) y las bibliotecas nombradas por "enlazar".
void GeneradorC::recolectarExterno(Programa& programa) {
    for (auto& s : programa.sentencias) {
        if (auto* ext = dynamic_cast<ExternoBloque*>(s.get())) {
            if (!ext->enlazar.empty()) bibliotecasEnlazar.insert(ext->enlazar);
            for (const FuncionExterna& fe : ext->funciones) {
                InfoFuncionExterna info;
                info.tipoRetorno = fe.tipoRetorno;
                for (const ParamFFI& p : fe.parametros)
                    info.parametrosTipo.push_back(p.tipo);
                funcionesExternas[fe.nombre] = std::move(info);
            }
        }
    }
}

void GeneradorC::recolectarTipos(Programa& programa) {
    clases.clear();
    estructuras.clear();
    interfaces.clear();
    enumeradores.clear();
    valoresDefectoMetodos.clear();
    auto registrarMetodos = [this](const std::string& tipo, const std::vector<MetodoDef>& metodos) {
        for (const MetodoDef& m : metodos) {
            std::vector<std::shared_ptr<Expresion>> defectos;
            for (const ParamFuncion& p : m.parametros) defectos.push_back(p.valorDefecto);
            valoresDefectoMetodos[tipo + "_" + m.nombre] = std::move(defectos);
        }
    };
    for (auto& s : programa.sentencias) {
        if (auto* c = dynamic_cast<ClaseDef*>(s.get())) {
            clases[c->nombre] = c;
            registrarMetodos(c->nombre, c->metodos);
        } else if (auto* e = dynamic_cast<EstructuraDef*>(s.get())) {
            estructuras[e->nombre] = e;
            registrarMetodos(e->nombre, e->metodos);
        } else if (auto* i = dynamic_cast<InterfazDef*>(s.get()))
            interfaces[i->nombre] = i;
        else if (auto* e = dynamic_cast<EnumDef*>(s.get()))
            enumeradores[e->nombre] = e;
    }
}

void GeneradorC::recolectarAnonimasLista(const ListaSent& cuerpo) {
    for (const auto& s : cuerpo)
        recolectarAnonimasEnSentencia(s.get());
}

void GeneradorC::recolectarAnonimas(Programa& programa) {
    for (auto& s : programa.sentencias)
        recolectarAnonimasEnSentencia(s.get());
}

void GeneradorC::recolectarAnonimasEnSentencia(Sentencia* s) {
    if (!s) return;
    if (auto* a = dynamic_cast<Asignacion*>(s)) {
        for (auto& v : a->valores) recolectarAnonimasEnExpresion(v.get());
        for (auto& d : a->destinos) recolectarAnonimasEnExpresion(d.get());
        return;
    }
    if (auto* es = dynamic_cast<ExprSentencia*>(s)) {
        recolectarAnonimasEnExpresion(es->expr.get());
        return;
    }
    if (auto* si = dynamic_cast<Si*>(s)) {
        recolectarAnonimasEnExpresion(si->condicion.get());
        recolectarAnonimasLista(si->entonces);
        for (auto& r : si->osis) {
            recolectarAnonimasEnExpresion(r.condicion.get());
            recolectarAnonimasLista(r.cuerpo);
        }
        if (si->tieneSino) recolectarAnonimasLista(si->sino);
        return;
    }
    if (auto* el = dynamic_cast<Elegir*>(s)) {
        recolectarAnonimasEnExpresion(el->opcion.get());
        for (auto& c : el->casos) {
            for (auto& v : c.valores) recolectarAnonimasEnExpresion(v.get());
            recolectarAnonimasLista(c.cuerpo);
        }
        if (el->tieneDefecto) recolectarAnonimasLista(el->defecto);
        return;
    }
    if (auto* de = dynamic_cast<Desde*>(s)) {
        recolectarAnonimasEnSentencia(de->inicio.get());
        recolectarAnonimasEnExpresion(de->condicion.get());
        recolectarAnonimasEnSentencia(de->incremento.get());
        recolectarAnonimasLista(de->cuerpo);
        return;
    }
    if (auto* pa = dynamic_cast<Para*>(s)) {
        recolectarAnonimasEnExpresion(pa->iterable.get());
        recolectarAnonimasLista(pa->cuerpo);
        return;
    }
    if (auto* mi = dynamic_cast<Mientras*>(s)) {
        recolectarAnonimasEnExpresion(mi->condicion.get());
        recolectarAnonimasLista(mi->cuerpo);
        return;
    }
    if (auto* re = dynamic_cast<Repetir*>(s)) {
        recolectarAnonimasLista(re->cuerpo);
        recolectarAnonimasEnExpresion(re->condicionHasta.get());
        return;
    }
    if (auto* rt = dynamic_cast<Retornar*>(s)) {
        for (auto& v : rt->valores)
            recolectarAnonimasEnExpresion(v.get());
        return;
    }
    if (auto* ib = dynamic_cast<InseguroBloque*>(s)) {
        recolectarAnonimasLista(ib->cuerpo);
        return;
    }
    if (auto* h = dynamic_cast<HiloDef*>(s)) {
        registrarAnonima(h->cuerpo.get());
        if (h->cuerpo) cuerposHilo.insert(h->cuerpo.get());
        return;
    }
    if (auto* es = dynamic_cast<Esperar*>(s)) {
        recolectarAnonimasEnExpresion(es->hilo.get());
        return;
    }
    if (auto* bl = dynamic_cast<Bloquear*>(s)) {
        recolectarAnonimasEnExpresion(bl->cerrojo.get());
        recolectarAnonimasLista(bl->cuerpo);
        return;
    }
    if (auto* f = dynamic_cast<FuncionDef*>(s)) {
        // Una función nombrada puede contener funciones anónimas en su cuerpo.
        recolectarAnonimasLista(f->cuerpo);
        return;
    }
    if (auto* c = dynamic_cast<ClaseDef*>(s)) {
        for (const CampoDef& campo : c->campos)
            recolectarAnonimasEnExpresion(campo.valorDefecto.get());
        for (const MetodoDef& m : c->metodos) recolectarAnonimasLista(m.cuerpo);
        return;
    }
    if (auto* e = dynamic_cast<EstructuraDef*>(s)) {
        for (const CampoDef& campo : e->campos)
            recolectarAnonimasEnExpresion(campo.valorDefecto.get());
        for (const MetodoDef& m : e->metodos) recolectarAnonimasLista(m.cuerpo);
        return;
    }
    if (auto* base = dynamic_cast<LlamadaBase*>(s)) {
        for (auto& argumento : base->argumentos)
            recolectarAnonimasEnExpresion(argumento.get());
        return;
    }
    // Incluir, ImportarDecl, ExportarDesde, InterfazDef, Romper:
    // sin expresiones que contengan anónimas en este nivel.
}

void GeneradorC::recolectarAnonimasEnExpresion(Expresion* e) {
    if (!e) return;
    if (auto* f = dynamic_cast<FuncionAnonima*>(e)) {
        registrarAnonima(f);
        return;
    }
    if (auto* b = dynamic_cast<Binaria*>(e)) {
        recolectarAnonimasEnExpresion(b->izq.get());
        recolectarAnonimasEnExpresion(b->der.get());
        return;
    }
    if (auto* u = dynamic_cast<Unaria*>(e)) {
        recolectarAnonimasEnExpresion(u->operando.get());
        return;
    }
    if (auto* p = dynamic_cast<PostOperador*>(e)) {
        recolectarAnonimasEnExpresion(p->operando.get());
        return;
    }
    if (auto* t = dynamic_cast<Ternaria*>(e)) {
        recolectarAnonimasEnExpresion(t->condicion.get());
        recolectarAnonimasEnExpresion(t->siCierto.get());
        recolectarAnonimasEnExpresion(t->siFalso.get());
        return;
    }
    if (auto* ai = dynamic_cast<AccesoIndice*>(e)) {
        recolectarAnonimasEnExpresion(ai->objeto.get());
        recolectarAnonimasEnExpresion(ai->indice.get());
        return;
    }
    if (auto* am = dynamic_cast<AccesoMiembro*>(e)) {
        recolectarAnonimasEnExpresion(am->objeto.get());
        return;
    }
    if (auto* ll = dynamic_cast<Llamada*>(e)) {
        recolectarAnonimasEnExpresion(ll->destino.get());
        for (auto& a : ll->argumentos) recolectarAnonimasEnExpresion(a.get());
        return;
    }
    if (auto* li = dynamic_cast<ListaLiteral*>(e)) {
        for (auto& el : li->elementos) recolectarAnonimasEnExpresion(el.get());
        return;
    }
    if (auto* d = dynamic_cast<DiccionarioLiteral*>(e)) {
        for (auto& par : d->pares) {
            recolectarAnonimasEnExpresion(par.clave.get());
            recolectarAnonimasEnExpresion(par.valor.get());
        }
        return;
    }
    if (auto* ne = dynamic_cast<NuevoExpr*>(e)) {
        for (auto& a : ne->argumentos) recolectarAnonimasEnExpresion(a.get());
        return;
    }
    if (auto* ee = dynamic_cast<EsExpr*>(e)) {
        recolectarAnonimasEnExpresion(ee->objeto.get());
        return;
    }
    // LitNumero, LitCadena, LitLogico, LitNulo, Identificador, VarArgs,
    // AccesoEste: sin subexpresiones.
}

std::string GeneradorC::anonimoC(FuncionAnonima* f) {
    auto it = indiceAnonimo.find(f);
    if (it == indiceAnonimo.end()) return "lat_fn_anon_desconocido";
    return "lat_fn_anon_" + std::to_string(it->second);
}

void GeneradorC::registrarAnonima(FuncionAnonima* f) {
    if (!f || indiceAnonimo.count(f)) return;
    indiceAnonimo[f] = contadorAnonimo++;
    anonimas.push_back(f);
    // Su cuerpo también puede contener anónimas anidadas.
    recolectarAnonimasLista(f->cuerpo);
}

void GeneradorC::genFuncionAnonima(FuncionAnonima* f, const std::string& nombreC) {
    emitir("static LatValor " + nombreC + "(int nargs, LatValor* args) {");
    ++indentacion;
    establecerParametrosReferencia(f->parametros);

    // Declarar primero todas las celdas: el marco de raíces debe estar activo
    // antes de evaluar cualquier expresión por defecto.
    for (const auto& p : f->parametros)
        emitir("LatValor " + GeneradorC::varC(p.nombre) + " = lat_nulo();");
    if (f->variadico) {
        size_t nfix = f->parametros.size();
        std::string expr = "lat_lista_de_args((nargs > " + std::to_string(nfix) +
                           ") ? (size_t)(nargs - " + std::to_string(nfix) + ") : 0, (nargs > " +
                           std::to_string(nfix) + ") ? &args[" + std::to_string(nfix) + "] : NULL)";
        emitir("LatValor lat_resto = " + expr + ";");
    }

    std::set<std::string> excluir;
    for (const auto& p : f->parametros) excluir.insert(p.nombre);
    if (f->variadico) excluir.insert("lat_resto");

    std::set<std::string> vars;
    recolectarVariables(f->cuerpo, vars, excluir);
    for (const std::string& v : vars)
        emitir("LatValor " + GeneradorC::varC(v) + " = lat_nulo();");

    std::set<std::string> raices;
    for (const auto& p : f->parametros) raices.insert(GeneradorC::varC(p.nombre));
    if (f->variadico) raices.insert("lat_resto");
    for (const std::string& v : vars) raices.insert(GeneradorC::varC(v));
    for (const std::string& g : variablesGlobalesC) raices.insert(GeneradorC::varC(g));
    emitirMarcoRaices(raices);

    // Asignar argumentos/valores por defecto con el marco de raíces activo.
    {
        auto refs = parametrosReferenciaActual_;
        parametrosReferenciaActual_.clear();
        for (size_t i = 0; i < f->parametros.size(); ++i) {
            const auto& p = f->parametros[i];
            const std::string celda = GeneradorC::varC(p.nombre);
            if (p.valorDefecto) {
                emitir("if (nargs > " + std::to_string(i) + ") {");
                ++indentacion;
                emitir(celda + " = args[" + std::to_string(i) + "];");
                --indentacion;
                emitir("} else {");
                ++indentacion;
                emitir(celda + " = " + genExpr(p.valorDefecto.get()) + ";");
                --indentacion;
                emitir("}");
            } else if (!p.opcional) {
                emitir(celda + " = (nargs > " + std::to_string(i) + ") ? args[" +
                       std::to_string(i) + "] : lat_nulo();");
            }
        }
        parametrosReferenciaActual_ = refs;
    }

    // Chequeos de tipo de parámetros anotados.
    for (const auto& p : f->parametros) {
        if (p.tipo != TipoAnotado::Ninguno) {
            const char* ct = tipoALatTipo(p.tipo);
            emitir("lat_verificar_tipo(" + GeneradorC::varC(p.nombre) + ", " + ct +
                   ", \"" + p.nombre + "\", " + std::to_string(f->linea) + ");");
        }
    }

    genBloque(f->cuerpo);
    emitirRetornoNulo();

    --indentacion;
    emitir("}");
    emitir("");

}

// PLAN_HILOS.md: trampolín con la firma que espera el runtime. El hilo
// creado por `hilo nombre(...) ... fin` captura sus argumentos por valor
// (semántica de C#), así que el trampolín los copia de la estructura
// `LatHiloArgs` a las celdas locales del callable antes de ejecutarlo.
void GeneradorC::genTrampolinHilo(FuncionAnonima* f, const std::string& nombreC) {
    emitir("static void* " + nombreC + "_hilo(void* ptr) {");
    ++indentacion;
    establecerParametrosReferencia(f->parametros);
    emitir("LatHiloArgs* argsHilo = (LatHiloArgs*)ptr;");
    for (size_t i = 0; i < f->parametros.size(); i++) {
        emitir("LatValor " + GeneradorC::varC(f->parametros[i].nombre) +
               " = argsHilo->args[" + std::to_string(i) + "];");
    }
    std::set<std::string> excluir;
    for (const auto& p : f->parametros) excluir.insert(p.nombre);
    excluir.insert(globalesExplicitos.begin(), globalesExplicitos.end());
    std::set<std::string> vars;
    recolectarVariables(f->cuerpo, vars, excluir);
    for (const std::string& v : vars)
        emitir("LatValor " + GeneradorC::varC(v) + " = lat_nulo();");
    std::set<std::string> raices;
    for (const auto& p : f->parametros) raices.insert(GeneradorC::varC(p.nombre));
    for (const std::string& v : vars) raices.insert(GeneradorC::varC(v));
    for (const std::string& g : variablesGlobalesC) raices.insert(GeneradorC::varC(g));
    emitirMarcoRaices(raices);
    std::string etiqueta = nombreC + "_hilo_fin";
    etiquetaFinHilo.push_back(etiqueta);
    genBloque(f->cuerpo);
    etiquetaFinHilo.pop_back();
    emitir(etiqueta + ":");
    emitir("lat_recoger(lat_nulo());");
    emitir("lat_raices_sacar();");
    // PLAN_HILOS: el arreglo TLS de temporales se realloca bajo demanda; sin
    // liberarlo aquí cada hilo que use temporales deja escapar su bloque.
    emitir("lat_hilo_liberar_recursos();");
    emitir("return NULL;");
    --indentacion;
    emitir("}");
    emitir("");
}

// ---------------------------------------------------------------------------
// Expresiones
// ---------------------------------------------------------------------------
std::string GeneradorC::genExpr(Expresion* e) {
    if (!e) return "lat_nulo()";

    if (auto* n = dynamic_cast<LitNumero*>(e)) {
        std::string num = n->lexema.empty() ? std::to_string(n->valor) : n->lexema;
        return "lat_numero(" + num + ")";
    }
    if (auto* n = dynamic_cast<LitCadena*>(e)) {
        return "lat_cadena(\"" + escaparCadena(n->valor) + "\")";
    }
    if (auto* n = dynamic_cast<LitLogico*>(e)) {
        return n->valor ? "lat_logico(1)" : "lat_logico(0)";
    }
    if (dynamic_cast<LitNulo*>(e)) {
        return "lat_nulo()";
    }
    if (auto* n = dynamic_cast<Identificador*>(e)) {
        // Un nombre de enumerador usado como valor se reduce a la cadena
        // con su nombre (p.ej. argumento de enum.valores(DiasDeLaSemana)).
        if (enumeradores.count(n->nombre))
            return "lat_cadena(\"" + escaparCadena(n->nombre) + "\")";
        auto it = funciones.find(n->nombre);
        if (it != funciones.end())
            return "lat_funcion_nueva(" + funModuloC(n->nombre) + ")";
        std::string nombreC = GeneradorC::varC(n->nombre);
        if (parametrosReferenciaActual_.count(n->nombre))
            return "*" + nombreC;  // parámetro por referencia: lee a través del alias
        return nombreC;
    }
    if (dynamic_cast<VarArgs*>(e)) {
        return "lat_resto";
    }
    if (auto* n = dynamic_cast<Binaria*>(e)) {
        const char* fn = fnBinaria(n->op);
        if (!fn) return "lat_nulo()";
        return std::string(fn) + "(" + genExpr(n->izq.get()) + ", " +
               genExpr(n->der.get()) + ")";
    }
    if (auto* n = dynamic_cast<Unaria*>(e)) {
        return "lat_negar(" + genExpr(n->operando.get()) + ")";
    }
    if (auto* n = dynamic_cast<PostOperador*>(e)) {
        // i++ / i--  ->  (v_i = lat_sumar(v_i, lat_numero(1)))
        std::string lv = genExpr(n->operando.get());
        std::string fn = (n->op == "++") ? "lat_sumar" : "lat_restar";
        return "(" + lv + " = " + fn + "(" + lv + ", lat_numero(1)))";
    }
    if (auto* n = dynamic_cast<Ternaria*>(e)) {
        return "(lat_es_verdadero(" + genExpr(n->condicion.get()) + ") ? " +
               genExpr(n->siCierto.get()) + " : " + genExpr(n->siFalso.get()) + ")";
    }
    if (auto* n = dynamic_cast<AccesoIndice*>(e)) {
        return "lat_obtener_indice(" + genExpr(n->objeto.get()) + ", " +
               genExpr(n->indice.get()) + ")";
    }
    if (auto* n = dynamic_cast<AccesoMiembro*>(e)) {
        // Acceso a miembro de un enumerador: DiasDeLaSemana.Lunes
        if (auto* obj = dynamic_cast<Identificador*>(n->objeto.get()))
            if (enumeradores.count(obj->nombre))
                return "lat_enum_obtener(\"" + escaparCadena(obj->nombre) +
                       "\", \"" + escaparCadena(n->miembro) + "\")";
        // Acceso por punto: una llave ausente da "" (a diferencia de d["x"]).
        return "lat_obtener_miembro(" + genExpr(n->objeto.get()) +
               ", lat_cadena(\"" + escaparCadena(n->miembro) + "\"))";
    }
    if (auto* n = dynamic_cast<Llamada*>(e)) {
        return genLlamada(n);
    }
    if (auto* n = dynamic_cast<NuevoExpr*>(e)) {
        if (n->esArreglo) {
            const char* ct = tipoALatTipo(n->tipoElemento);
            std::string claseEl = (n->tipoElemento == TipoAnotado::Objeto)
                                      ? "\"" + escaparCadena(n->tipoElementoClase) + "\""
                                      : "\"\"";
            if (n->tamanosArreglo.size() > 1) {
                std::string dims = nuevoTemp();
                emitir("size_t " + dims + "[" + std::to_string(n->tamanosArreglo.size()) + "];");
                for (size_t i = 0; i < n->tamanosArreglo.size(); i++)
                    emitir(dims + "[" + std::to_string(i) + "] = (size_t)lat_anumero(" + genExpr(n->tamanosArreglo[i].get()) + ").como.numero;");
                return "lat_arreglo_nuevo_multi(" + std::to_string(n->tamanosArreglo.size()) + ", " + dims + ", " + ct + ", " + claseEl + ")";
            }
            Expresion* tamExpr = !n->tamanosArreglo.empty() ? n->tamanosArreglo[0].get() : n->tamanoArreglo.get();
            std::string tam = genExpr(tamExpr);
            return "lat_arreglo_nuevo((size_t)lat_anumero(" + tam + ").como.numero, " + ct + ", " + claseEl + ")";
        }
        std::string obj = nuevoTemp();

        auto itC = clases.find(n->clase);
        if (itC != clases.end()) {
            ClaseDef* c = itC->second;

            // Cadena de ascendencia (de la clase base a la derivada), para que
            // lat_obj_es_instancia reconozca a los ancestros tras la herencia.
            std::vector<std::string> cadena;
            for (ClaseDef* t = c; t != nullptr;) {
                cadena.push_back(t->nombre);
                if (t->padre.empty()) break;
                auto itPadreTipo = clases.find(t->padre);
                t = (itPadreTipo != clases.end()) ? itPadreTipo->second : nullptr;
            }
            emitir("LatValor " + obj + " = lat_obj_nuevo(\"" + escaparCadena(cadena.back()) + "\");");
            for (size_t i = cadena.size() - 1; i-- > 0;)
                emitir("lat_obj_set_clase(" + obj + ", \"" + escaparCadena(cadena[i]) + "\");");

            std::function<void(ClaseDef*)> registrarTipo = [&](ClaseDef* tipo) {
                if (!tipo) return;
                if (!tipo->padre.empty()) {
                    auto itPadre = clases.find(tipo->padre);
                    if (itPadre != clases.end()) registrarTipo(itPadre->second);
                }
                for (const CampoDef& campo : tipo->campos) {
                    if (campo.valorDefecto) {
                        std::string valor = genExpr(campo.valorDefecto.get());
                        emitir("lat_obj_set(" + obj + ", lat_cadena(\"" + escaparCadena(campo.nombre) + "\"), " + valor + ");");
                    }
                }
                for (const MetodoDef& metodo : tipo->metodos) {
                    if (metodo.esConstructor || metodo.esEstatico || metodo.esAbstracto) continue;
                    emitir("lat_obj_set_metodo(" + obj + ", \"" + escaparCadena(metodo.nombre) + "\", lat_funcion_nueva(" + funModuloC(tipo->nombre + "_" + metodo.nombre) + "));" );
                }
            };
            registrarTipo(c);

            bool tieneCtor = false;
            for (const MetodoDef& metodo : c->metodos) {
                if (metodo.esConstructor) {
                    tieneCtor = true;
                    break;
                }
            }
            if (tieneCtor) {
                std::string argsArr = nuevoTemp();
                size_t nargs = n->argumentos.size() + 1;
                emitir("LatValor " + argsArr + "[" + std::to_string(nargs) + "]; ");
                emitir(argsArr + "[0] = " + obj + ";");
                for (size_t i = 0; i < n->argumentos.size(); i++) {
                    std::string arg = genExpr(n->argumentos[i].get());
                    emitir(argsArr + "[" + std::to_string(i + 1) + "] = " + arg + ";");
                }
                std::string ctorArgs;
                auto itDef = valoresDefectoMetodos.find(n->clase + "_" + n->clase);
                size_t nParams = (itDef != valoresDefectoMetodos.end())
                                     ? itDef->second.size() : n->argumentos.size();
                if (nParams < n->argumentos.size()) nParams = n->argumentos.size();
                for (size_t i = 0; i < nParams; ++i) {
                    if (!ctorArgs.empty()) ctorArgs += ", ";
                    if (i < n->argumentos.size())
                        ctorArgs += genExpr(n->argumentos[i].get());
                    else
                        ctorArgs += (itDef != valoresDefectoMetodos.end() && itDef->second[i])
                            ? genExpr(itDef->second[i].get()) : "lat_nulo()";
                }
                emitir(funC(n->clase + "_" + n->clase) + "(" + obj + (ctorArgs.empty() ? "" : ", " + ctorArgs) + ");");
            }
        } else {
            emitir("LatValor " + obj + " = lat_obj_nuevo(\"" + escaparCadena(n->clase) + "\");");
            auto itE = estructuras.find(n->clase);
            if (itE != estructuras.end()) {
                EstructuraDef* e = itE->second;
                for (const CampoDef& campo : e->campos) {
                    if (campo.valorDefecto) {
                        std::string valor = genExpr(campo.valorDefecto.get());
                        emitir("lat_obj_set(" + obj + ", lat_cadena(\"" + escaparCadena(campo.nombre) + "\"), " + valor + ");");
                    }
                }
                for (const MetodoDef& metodo : e->metodos) {
                    if (metodo.esConstructor || metodo.esEstatico || metodo.esAbstracto) continue;
                    emitir("lat_obj_set_metodo(" + obj + ", \"" + escaparCadena(metodo.nombre) + "\", lat_funcion_nueva(" + funModuloC(e->nombre + "_" + metodo.nombre) + "));" );
                }

                bool tieneCtor = false;
                for (const MetodoDef& metodo : e->metodos) {
                    if (metodo.esConstructor) {
                        tieneCtor = true;
                        break;
                    }
                }
                if (tieneCtor) {
                    std::string argsArr = nuevoTemp();
                    size_t nargs = n->argumentos.size() + 1;
                    emitir("LatValor " + argsArr + "[" + std::to_string(nargs) + "]; ");
                    emitir(argsArr + "[0] = " + obj + ";");
                    for (size_t i = 0; i < n->argumentos.size(); i++) {
                        std::string arg = genExpr(n->argumentos[i].get());
                        emitir(argsArr + "[" + std::to_string(i + 1) + "] = " + arg + ";");
                    }
                std::string ctorArgs;
                auto itDef = valoresDefectoMetodos.find(n->clase + "_" + n->clase);
                size_t nParams = (itDef != valoresDefectoMetodos.end())
                                     ? itDef->second.size() : n->argumentos.size();
                if (nParams < n->argumentos.size()) nParams = n->argumentos.size();
                for (size_t i = 0; i < nParams; ++i) {
                    if (!ctorArgs.empty()) ctorArgs += ", ";
                    if (i < n->argumentos.size())
                        ctorArgs += genExpr(n->argumentos[i].get());
                    else
                        ctorArgs += (itDef != valoresDefectoMetodos.end() && itDef->second[i])
                            ? genExpr(itDef->second[i].get()) : "lat_nulo()";
                }
                emitir(funC(n->clase + "_" + n->clase) + "(" + obj + (ctorArgs.empty() ? "" : ", " + ctorArgs) + ");");
                }
            }
        }
        return obj;
    }
    if (auto* n = dynamic_cast<EsExpr*>(e)) {
        return "lat_logico(lat_obj_es_instancia(" + genExpr(n->objeto.get()) + ", \"" + escaparCadena(n->clase) + "\"))";
    }
    if (auto* n = dynamic_cast<AccesoEste*>(e)) {
        return "este";
    }
    if (auto* n = dynamic_cast<ListaLiteral*>(e)) {
        // "[...]" significa la lista de argumentos variádicos (lat_resto), no
        // una lista que la contiene.
        if (n->elementos.size() == 1 && dynamic_cast<VarArgs*>(n->elementos[0].get()))
            return "lat_resto";
        std::string s = "lat_lista_de(" + std::to_string(n->elementos.size());
        for (auto& el : n->elementos)
            s += ", " + genExpr(el.get());
        s += ")";
        return s;
    }
    if (auto* n = dynamic_cast<DiccionarioLiteral*>(e)) {
        std::string s = "lat_dic_de(" + std::to_string(n->pares.size());
        for (auto& par : n->pares)
            s += ", " + genExpr(par.clave.get()) + ", " + genExpr(par.valor.get());
        s += ")";
        return s;
    }
    if (auto* n = dynamic_cast<FuncionAnonima*>(e)) {
        // Un valor funcion: lat_funcion_nueva(envuelve la definición C
        // estática emitida a nivel superior por genFuncionAnonima).
        return "lat_funcion_nueva(" + anonimoC(n) + ")";
    }
    return "lat_nulo()";
}

std::string GeneradorC::genLlamada(Llamada* ll) {
    if (auto* id = dynamic_cast<Identificador*>(ll->destino.get())) {
        const std::string& nombre = id->nombre;

        if (nombre == "escribir" || nombre == "imprimir" || nombre == "escribe" || nombre == "poner") {
            std::string fn = (nombre == "imprimir") ? "lat_imprimir" : "lat_escribir";
            std::string arg =
                ll->argumentos.empty() ? "lat_nulo()" : genExpr(ll->argumentos[0].get());
            return fn + "(" + arg + ")";
        }
        if (nombre == "acadena" || nombre == "alogico" || nombre == "anumero" || nombre == "tipo" || nombre == "error" || nombre == "incluir") {
            std::string arg =
                ll->argumentos.empty() ? "lat_nulo()" : genExpr(ll->argumentos[0].get());
            return "lat_" + nombre + "(" + arg + ")";
        }
        if (nombre == "leer" || nombre == "limpiar" || nombre == "tiempo_ns") {
            return "lat_" + nombre + "()";
        }
        if (nombre == "rango") {
            size_t nargs = ll->argumentos.size();
            std::string args = nuevoTemp();
            emitir("LatValor " + args + "[" + std::to_string(nargs ? nargs : 1) + "];");
            for (size_t i = 0; i < nargs; ++i)
                emitir(args + "[" + std::to_string(i) + "] = " +
                       genExpr(ll->argumentos[i].get()) + ";");
            return "lat_rango(" + std::to_string(nargs) + ", " + args + ")";
        }
        if (nombre == "imprimirf") {
            std::string s = "lat_imprimirf(" + std::to_string(ll->argumentos.size());
            for (auto& arg : ll->argumentos) {
                s += ", " + genExpr(arg.get());
            }
            s += ")";
            return s;
        }

        auto it = funciones.find(nombre);
        if (it != funciones.end()) {
            std::string args;
            size_t fixed = it->second.numParametros;
            size_t total = ll->argumentos.size();
            for (size_t i = 0; i < total && i < fixed; ++i) {
                if (!args.empty()) args += ", ";
                bool esRef = i < it->second.parametrosEsReferencia.size() &&
                             it->second.parametrosEsReferencia[i];
                if (esRef) {
                    // Parámetro por referencia: se pasa la dirección de la
                    // celda del argumento (debe ser una variable/lvalue,
                    // validado en el análisis semántico). Si el argumento es a
                    // su vez un parámetro por referencia (su celda ya es un
                    // LatValor*), se pasa el puntero directamente para evitar
                    // un LatValor** y mantener el alias a la celda original.
                    if (auto* id = dynamic_cast<Identificador*>(ll->argumentos[i].get())) {
                        if (parametrosReferenciaActual_.count(id->nombre))
                            args += GeneradorC::varC(id->nombre);
                        else
                            args += "&" + GeneradorC::varC(id->nombre);
                    } else {
                        args += genExpr(ll->argumentos[i].get());
                    }
                } else {
                    args += genExpr(ll->argumentos[i].get());
                }
            }
            // Argumentos omitidos: se evalúan en el sitio de llamada. `?` se
            // enlaza a `nulo`; `= expr` genera esa expresión.
            for (size_t i = total; i < fixed; ++i) {
                if (!args.empty()) args += ", ";
                const auto& def = (i < it->second.valoresDefecto.size())
                                      ? it->second.valoresDefecto[i] : nullptr;
                args += def ? genExpr(def.get()) : "lat_nulo()";
            }
            if (it->second.variadico) {
                if (total > fixed) {
                    if (!args.empty()) args += ", ";
                    args += "lat_lista_de(" + std::to_string(total - fixed);
                    for (size_t i = fixed; i < total; ++i)
                        args += ", " + genExpr(ll->argumentos[i].get());
                    args += ")";
                } else {
                    if (!args.empty()) args += ", ";
                    args += "lat_lista_de(0)";
                }
            }
            return funC(nombre) + "(" + args + ")";
        }

        // PLAN_FFI.md (F5): llamada a una función "externo". La aridad/tipo
        // ya se validaron estáticamente cuando fue posible en el análisis
        // semántico (F4); acá se genera el marshalling real.
        auto itExt = funcionesExternas.find(nombre);
        if (itExt != funcionesExternas.end())
            return genLlamadaExterna(nombre, itExt->second, ll);

        // Identificador que no es una función nombrada/externa/built-in: es un
        // valor funcion dinámico (variable, elemento de lista/diccionario, ...).
        // Llamar vía lat_llamar_funcion (paridad con el resto de destinos no
        // Identificador).
        {
            std::string fn = GeneradorC::varC(nombre);
            size_t nargs = ll->argumentos.size();
            size_t cap = nargs > 0 ? nargs : 1;  // evitar array de tamaño cero
            std::string argsArr = nuevoTemp();
            emitir("LatValor " + argsArr + "[" + std::to_string(cap) + "];");
            for (size_t i = 0; i < nargs; i++)
                emitir(argsArr + "[" + std::to_string(i) + "] = " +
                       genExpr(ll->argumentos[i].get()) + ";");
            return "lat_llamar_funcion(" + fn + ", " + std::to_string(nargs) +
                   ", " + argsArr + ")";
        }
    }
    // Llamada de librería: cadena.xxx(args), lista.xxx(args), etc.
    if (auto* am = dynamic_cast<AccesoMiembro*>(ll->destino.get())) {
        if (auto* obj = dynamic_cast<Identificador*>(am->objeto.get())) {
            // enum.valores(Tipo): devuelve la lista de todos los miembros
            // del enumerador (cada uno es un valor LAT_ENUM).
            if (obj->nombre == "enum" && am->miembro == "valores") {
                if (ll->argumentos.size() != 1)
                    return "lat_nulo()";
                if (auto* id = dynamic_cast<Identificador*>(ll->argumentos[0].get()))
                    if (enumeradores.count(id->nombre))
                        return "lat_enum_valores(\"" + escaparCadena(id->nombre) + "\")";
                return "lat_nulo()";
            }

            static const char* LIBS[] = {
                "cadena", "lista", "dic", "diccionario", "mate", "sis", "archivo", "paquete",
                "hilos", "ia", "binario", "tensor", nullptr
            };
            bool esLib = false;
            for (int i = 0; LIBS[i]; i++)
                if (obj->nombre == LIBS[i]) { esLib = true; break; }

            if (esLib) {
                // "diccionario" es un alias de la librería "dic".
                const std::string lib = (obj->nombre == "diccionario") ? "dic" : obj->nombre;
                libsUsadas.insert(lib);
                const std::string& fn  = am->miembro;

                // cadena.formato es variádica (primer arg = fmt, resto = valores)
                if (lib == "cadena" && fn == "formato") {
                    std::string s = "lat_cadena_formato(" +
                                    std::to_string(ll->argumentos.size());
                    for (auto& arg : ll->argumentos)
                        s += ", " + genExpr(arg.get());
                    s += ")";
                    return s;
                }

                // Hallazgo de la auditoría de PLAN_LIBS.md: paquete.llamar(modulo,
                // nombre, nargs, arg0, ...) es la única función de librería cuyo
                // tercer parámetro fijo NO es un LatValor real en C --
                // lat_paquete_llamar(LatValor, LatValor, int nargs, ...) recibe
                // "nargs" como un int crudo, escrito por el usuario en el sitio de
                // llamada (no derivado de contar argumentos, a diferencia de
                // cadena.formato arriba). El camino genérico de "args fijos" de
                // abajo pasaba ese argumento tal cual (un LatValor), rompiendo la
                // compilación C con un error de conversión de tipo -- nunca
                // funcionó llamado así, solo "milib.fn(args)" (que pasa por
                // lat_obj_llamar_metodo, con su propio nargs literal) funcionaba.
                if (lib == "paquete" && fn == "llamar" && ll->argumentos.size() >= 3) {
                    std::string s = "lat_paquete_llamar(" + genExpr(ll->argumentos[0].get()) +
                                    ", " + genExpr(ll->argumentos[1].get()) + ", (int)(" +
                                    genExpr(ll->argumentos[2].get()) + ").como.numero";
                    for (size_t i = 3; i < ll->argumentos.size(); i++)
                        s += ", " + genExpr(ll->argumentos[i].get());
                    s += ")";
                    return s;
                }

                // Resto de funciones de librería: args fijos
                std::string nombre_c = "lat_" + lib + "_" + fn;
                std::string s = nombre_c + "(";
                for (size_t i = 0; i < ll->argumentos.size(); i++) {
                    if (i) s += ", ";
                    s += genExpr(ll->argumentos[i].get());
                }
                s += ")";
                return s;
            }

            // Método estático: NombreClase.metodo(args...) / NombreEstructura.metodo(args...)
            std::string tipoDeclarante;
            {
                auto itC = clases.find(obj->nombre);
                for (ClaseDef* t = (itC != clases.end()) ? itC->second : nullptr; t;) {
                    bool encontrado = false;
                    for (const MetodoDef& m : t->metodos)
                        if (m.nombre == am->miembro && m.esEstatico) { encontrado = true; break; }
                    if (encontrado) { tipoDeclarante = t->nombre; break; }
                    if (t->padre.empty()) break;
                    auto itPadre = clases.find(t->padre);
                    t = (itPadre != clases.end()) ? itPadre->second : nullptr;
                }
                if (tipoDeclarante.empty()) {
                    auto itE = estructuras.find(obj->nombre);
                    if (itE != estructuras.end()) {
                        for (const MetodoDef& m : itE->second->metodos)
                            if (m.nombre == am->miembro && m.esEstatico) { tipoDeclarante = itE->second->nombre; break; }
                    }
                }
            }
            if (!tipoDeclarante.empty()) {
                size_t nargs = ll->argumentos.size();
                const std::string clave = tipoDeclarante + "_" + am->miembro;
                auto itDef = valoresDefectoMetodos.find(clave);
                size_t nParams = (itDef != valoresDefectoMetodos.end()) ? itDef->second.size() : nargs;
                if (nParams < nargs) nParams = nargs;
                std::string argsArr = "NULL";
                if (nParams > 0) {
                    argsArr = nuevoTemp();
                    emitir("LatValor " + argsArr + "[" + std::to_string(nParams) + "]; ");
                    for (size_t i = 0; i < nParams; i++) {
                        std::string valor = (i < nargs)
                            ? genExpr(ll->argumentos[i].get())
                            : ((itDef != valoresDefectoMetodos.end() && itDef->second[i])
                                   ? genExpr(itDef->second[i].get()) : "lat_nulo()");
                        emitir(argsArr + "[" + std::to_string(i) + "] = " + valor + ";");
                    }
                }
                return funC(clave) + "(" + std::to_string(nParams) + ", " + argsArr + ")";
            }
        }

        // Llamada a método de objeto, módulo dinámico o valor invocable. Los
        // argumentos omitidos se completan dentro del wrapper del método, que
        // sí conoce la clase concreta (evita elegir un defaultValue de otra
        // clase con el mismo nombre de método).
        {
            std::string s = "lat_obj_llamar_metodo(" + genExpr(am->objeto.get()) +
                            ", \"" + escaparCadena(am->miembro) + "\", " +
                            std::to_string(ll->argumentos.size());
            for (auto& arg : ll->argumentos)
                s += ", " + genExpr(arg.get());
            s += ")";
            return s;
        }
    }

    // Llamada dinámica: el destino es cualquier expresión que evalúe a un
    // valor función (variable, elemento de lista, función anónima inline, ...).
    {
        std::string fn = genExpr(ll->destino.get());
        size_t nargs = ll->argumentos.size();
        size_t cap = nargs > 0 ? nargs : 1;  // evitar array de tamaño cero
        std::string argsArr = nuevoTemp();
        emitir("LatValor " + argsArr + "[" + std::to_string(cap) + "];");
        for (size_t i = 0; i < nargs; i++)
            emitir(argsArr + "[" + std::to_string(i) + "] = " +
                   genExpr(ll->argumentos[i].get()) + ";");
        return "lat_llamar_funcion(" + fn + ", " + std::to_string(nargs) +
               ", " + argsArr + ")";
    }
}

// PLAN_FFI.md (F5): extrae el valor C primitivo de un argumento LatValor,
// con el chequeo dinámico lat_ffi_verificar_tipo (mismo espíritu que
// lat_verificar_tipo para un parámetro anotado de una función Latino normal:
// se emite siempre, sin importar si F4 ya lo verificó estáticamente).
std::string GeneradorC::genArgumentoFFI(Expresion* arg, TipoFFI tipo,
                                        const std::string& nombreFn, int indice) {
    std::string val = genExpr(arg);  // arg == nullptr -> "lat_nulo()" (ver genExpr)

    if (tipo == TipoFFI::Puntero) {
        // Hallazgo de F4 (ver PLAN_FFI.md): el literal "nulo" es un puntero
        // nulo válido, pero LAT_NULO != LAT_PUNTERO para
        // lat_ffi_verificar_tipo -- hay que desviarlo a NULL antes de pasar
        // por la verificación dinámica. Se usa un temporal porque 'val'
        // puede tener efectos de lado (p.ej. otra llamada) y no debe
        // evaluarse dos veces.
        std::string t = nuevoTemp();
        emitir("LatValor " + t + " = " + val + ";");
        return "(" + t + ".tipo == LAT_NULO ? NULL : lat_ffi_verificar_tipo(" + t +
               ", LAT_PUNTERO, \"" + escaparCadena(nombreFn) + "\", " + std::to_string(indice) +
               ").como.puntero)";
    }

    std::string verificado = "lat_ffi_verificar_tipo(" + val + ", " + tipoFFIaLatTipo(tipo) +
                             ", \"" + escaparCadena(nombreFn) + "\", " + std::to_string(indice) + ")";
    switch (tipo) {
        case TipoFFI::Logico: return verificado + ".como.logico";
        case TipoFFI::Cadena: return verificado + ".como.cadena";
        case TipoFFI::Numero: return verificado + ".como.numero";
        default:
            // Entero8/16/32/64, Natural8/16/32/64: LAT_NUMERO comparte
            // storage double; el ancho C exacto se aplica con el cast.
            return "(" + std::string(tipoFFIaC(tipo)) + ")" + verificado + ".como.numero";
    }
}

// PLAN_FFI.md (F5): llamada real al símbolo nativo (ya declarado "extern"
// en el preámbulo por generar()) y empaquetado del resultado en un LatValor.
std::string GeneradorC::genLlamadaExterna(const std::string& nombre,
                                          const InfoFuncionExterna& info, Llamada* ll) {
    std::string args;
    for (size_t i = 0; i < info.parametrosTipo.size(); i++) {
        if (i) args += ", ";
        Expresion* arg = (i < ll->argumentos.size()) ? ll->argumentos[i].get() : nullptr;
        args += genArgumentoFFI(arg, info.parametrosTipo[i], nombre, static_cast<int>(i + 1));
    }
    std::string llamadaC = nombre + "(" + args + ")";

    switch (info.tipoRetorno) {
        case TipoFFI::Nulo:
            // Retorno void: la coma permite descartar el resultado (que no
            // existe) y devolver un LatValor nulo en la misma expresión.
            return "(" + llamadaC + ", lat_nulo())";
        case TipoFFI::Logico:
            return "lat_logico((int)(" + llamadaC + "))";
        case TipoFFI::Cadena:
            return "lat_cadena(" + llamadaC + ")";
        case TipoFFI::Puntero:
            return "lat_puntero((void*)(" + llamadaC + "))";
        default:
            // Numero + Entero*/Natural*: LAT_NUMERO es double (ver riesgo de
            // precisión en enteros de 64 bits, documentado en PLAN_FFI.md).
            return "lat_numero((double)(" + llamadaC + "))";
    }
}

// ---------------------------------------------------------------------------
// Sentencias
// ---------------------------------------------------------------------------
std::string GeneradorC::genAsignacionDestino(Expresion* destino,
                                             const std::string& valorC) {
    if (auto* id = dynamic_cast<Identificador*>(destino)) {
        std::string lhs = GeneradorC::varC(id->nombre);
        if (parametrosReferenciaActual_.count(id->nombre))
            lhs = "*" + lhs;  // parámetro por referencia: escribe a través del alias
        return lhs + " = " + valorC + ";";
    }
    if (auto* ai = dynamic_cast<AccesoIndice*>(destino)) {
        return "lat_asignar_indice(" + genExpr(ai->objeto.get()) + ", " +
               genExpr(ai->indice.get()) + ", " + valorC + ");";
    }
    if (auto* am = dynamic_cast<AccesoMiembro*>(destino)) {
        return "lat_asignar_indice(" + genExpr(am->objeto.get()) + ", lat_cadena(\"" +
               escaparCadena(am->miembro) + "\"), " + valorC + ");";
    }
    return "/* destino de asignacion no soportado */;";
}

void GeneradorC::genSentenciaImpl(Sentencia* s) {
    // incluir "nombre" — registra la librería para que el preámbulo emita #include.
    // El archivo .lat ya fue expandido por main.cpp antes de llegar aquí.
    if (auto* inc = dynamic_cast<Incluir*>(s)) {
        const std::string& mod = inc->modulo;
        // Solo agregar a libsUsadas si no termina en ".lat"
        if (mod.size() < 4 || mod.substr(mod.size() - 4) != ".lat")
            libsUsadas.insert(mod == "diccionario" ? "dic" : mod);
        return;
    }
    if (auto* a = dynamic_cast<Asignacion*>(s)) {
        if (a->destinos.size() == 1 && a->valores.size() == 1) {
            TipoAnotado tipo = a->tiposDestino.empty()
                                   ? TipoAnotado::Ninguno
                                   : a->tiposDestino[0];
            std::string val;
            // Azúcar: numero[] a = {1,2,3} -> lat_arreglo_de_args(...)
            if (tipo == TipoAnotado::Arreglo) {
                if (auto* lit = dynamic_cast<ListaLiteral*>(a->valores[0].get())) {
                    TipoAnotado tipoEl = a->tiposElementoDestino.empty() ? TipoAnotado::Ninguno : a->tiposElementoDestino[0];
                    const char* ctEl = tipoALatTipo(tipoEl);
                    std::string claseEl = (tipoEl == TipoAnotado::Objeto && !a->tiposElementoClaseDestino.empty())
                                              ? "\"" + escaparCadena(a->tiposElementoClaseDestino[0]) + "\""
                                              : "\"\"";
                    std::string arr = nuevoTemp();
                    size_t n = lit->elementos.size();
                    emitir("LatValor " + arr + "[" + std::to_string(n ? n : 1) + "];");
                    for (size_t i = 0; i < n; i++)
                        emitir(arr + "[" + std::to_string(i) + "] = " + genExpr(lit->elementos[i].get()) + ";");
                    val = "lat_arreglo_de_args(" + std::to_string(n) + ", " + ctEl + ", " + claseEl + ", " + arr + ")";
                } else {
                    val = genExpr(a->valores[0].get());
                }
            } else {
                val = genExpr(a->valores[0].get());
            }
            if (tipo != TipoAnotado::Ninguno) {
                const char* ct = tipoALatTipo(tipo);
                std::string nombreVar;
                if (auto* id = dynamic_cast<Identificador*>(a->destinos[0].get()))
                    nombreVar = id->nombre;
                val = "lat_verificar_tipo(" + val + ", " + ct +
                      ", \"" + nombreVar + "\", " + std::to_string(a->linea) + ")";
            }
            emitir(genAsignacionDestino(a->destinos[0].get(), val));
            return;
        }
        // Asignación múltiple con una sola llamada que retorna varios valores
        // (estilo Go): "a, b = f()" desempaqueta la lista retornada.
        if (a->destinos.size() > 1 && a->valores.size() == 1 &&
            dynamic_cast<Llamada*>(a->valores[0].get())) {
            std::string r = nuevoTemp();
            emitir("LatValor " + r + " = " + genExpr(a->valores[0].get()) + ";");
            for (size_t i = 0; i < a->destinos.size(); i++)
                emitir(genAsignacionDestino(a->destinos[i].get(),
                    "lat_desempaquetar_elem(" + r + ", " + std::to_string(i) + ")"));
            return;
        }
        std::vector<std::string> temps;
        for (auto& v : a->valores) {
            std::string t = nuevoTemp();
            emitir("LatValor " + t + " = " + genExpr(v.get()) + ";");
            temps.push_back(t);
        }
        for (size_t i = 0; i < a->destinos.size(); i++) {
            std::string rhs = (i < temps.size()) ? temps[i] : "lat_nulo()";
            emitir(genAsignacionDestino(a->destinos[i].get(), rhs));
        }
        return;
    }
    if (auto* es = dynamic_cast<ExprSentencia*>(s)) {
        emitir(genExpr(es->expr.get()) + ";");
        return;
    }
    if (auto* si = dynamic_cast<Si*>(s)) {
        emitir("if (lat_es_verdadero(" + genExpr(si->condicion.get()) + ")) {");
        ++indentacion; genBloque(si->entonces); --indentacion;
        for (auto& r : si->osis) {
            emitir("} else if (lat_es_verdadero(" + genExpr(r.condicion.get()) + ")) {");
            ++indentacion; genBloque(r.cuerpo); --indentacion;
        }
        if (si->tieneSino) {
            emitir("} else {");
            ++indentacion; genBloque(si->sino); --indentacion;
        }
        emitir("}");
        return;
    }
    if (auto* el = dynamic_cast<Elegir*>(s)) {
        std::string sw = nuevoTemp();
        emitir("LatValor " + sw + " = " + genExpr(el->opcion.get()) + ";");
        emitir("lat_raices_empujar_temporal(&" + sw + ");");
        bool primero = true;
        for (auto& c : el->casos) {
            for (auto& v : c.valores) {
                std::string cond =
                    "lat_es_verdadero(lat_igual(" + sw + ", " + genExpr(v.get()) + "))";
                emitir((primero ? std::string("if (") : std::string("} else if (")) + cond +
                       ") {");
                primero = false;
                ++indentacion; genBloque(c.cuerpo); --indentacion;
            }
        }
        if (el->tieneDefecto) {
            if (primero) {
                emitir("(void)" + sw + ";");
                emitir("{");
                ++indentacion; genBloque(el->defecto); --indentacion;
                emitir("}");
            } else {
                emitir("} else {");
                ++indentacion; genBloque(el->defecto); --indentacion;
                emitir("}");
            }
        } else if (!primero) {
            emitir("}");
        } else {
            emitir("(void)" + sw + ";");
        }
        emitir("lat_raices_sacar_temporal();");
        return;
    }
    if (auto* de = dynamic_cast<Desde*>(s)) {
        genSentencia(de->inicio.get());
        emitir("while (lat_es_verdadero(" + genExpr(de->condicion.get()) + ")) {");
        ++indentacion;
        std::string lblCont = "lat_cont_" + nuevoTemp();
        bloqueosPorBucle.push_back(bloqueosActivos.size());
        etiquetasContinuarBucle.push_back(lblCont);
        genBloque(de->cuerpo);
        etiquetasContinuarBucle.pop_back();
        bloqueosPorBucle.pop_back();
        emitir(lblCont + ": ;");
        genSentencia(de->incremento.get());
        --indentacion;
        emitir("}");
        return;
    }
    if (auto* pa = dynamic_cast<Para*>(s)) {
        std::string iter = nuevoTemp();
        std::string idx = nuevoTemp();
        std::string len = nuevoTemp();
        std::string actual = nuevoTemp();
        std::string lblCont = "lat_cont_" + nuevoTemp();
        emitir("LatValor " + iter + " = " + genExpr(pa->iterable.get()) + ";");
        emitir("lat_raices_empujar_temporal(&" + iter + ");");
        emitir("if (" + iter + ".tipo == LAT_ARREGLO) {");
        ++indentacion;
        emitir("for (size_t " + idx + " = 0; " + idx + " < " + iter + ".como.arreglo->longitud; " + idx + "++) {");
        ++indentacion;
        emitir("LatValor " + actual + " = " + iter + ".como.arreglo->datos[" + idx + "];");
        emitir(GeneradorC::varC(pa->variable) + " = " + actual + ";");
        bloqueosPorBucle.push_back(bloqueosActivos.size());
        etiquetasContinuarBucle.push_back(""); // for-loop: continue nativo es correcto
        genBloque(pa->cuerpo);
        etiquetasContinuarBucle.pop_back();
        bloqueosPorBucle.pop_back();
        --indentacion;
        emitir("}");
        --indentacion;
        emitir("} else if (" + iter + ".tipo == LAT_LISTA) {");
        ++indentacion;
        emitir("for (size_t " + idx + " = 0; " + idx + " < " + iter + ".como.lista->longitud; " + idx + "++) {");
        ++indentacion;
        emitir("LatValor " + actual + " = " + iter + ".como.lista->datos[" + idx + "];");
        emitir(GeneradorC::varC(pa->variable) + " = " + actual + ";");
        bloqueosPorBucle.push_back(bloqueosActivos.size());
        etiquetasContinuarBucle.push_back("");
        genBloque(pa->cuerpo);
        etiquetasContinuarBucle.pop_back();
        bloqueosPorBucle.pop_back();
        --indentacion;
        emitir("}");
        --indentacion;
        emitir("} else {");
        ++indentacion;
        emitir("LatValor " + actual + " = lat_rango_inicio(" + iter + ");");
        emitir("lat_raices_empujar_temporal(&" + actual + ");");
        emitir("while (lat_rango_contiene(" + iter + ", " + actual + ")) {");
        ++indentacion;
        emitir(GeneradorC::varC(pa->variable) + " = " + actual + ";");
        bloqueosPorBucle.push_back(bloqueosActivos.size());
        etiquetasContinuarBucle.push_back(lblCont);
        genBloque(pa->cuerpo);
        etiquetasContinuarBucle.pop_back();
        bloqueosPorBucle.pop_back();
        emitir(lblCont + ": ;");
        emitir(actual + " = lat_rango_siguiente(" + iter + ", " + actual + ");");
        --indentacion;
        emitir("}");
        emitir("lat_raices_sacar_temporal();");
        --indentacion;
        emitir("}");
        emitir("lat_raices_sacar_temporal();");
        return;
    }
    if (auto* mi = dynamic_cast<Mientras*>(s)) {
        emitir("while (lat_es_verdadero(" + genExpr(mi->condicion.get()) + ")) {");
        ++indentacion;
        bloqueosPorBucle.push_back(bloqueosActivos.size());
        etiquetasContinuarBucle.push_back(""); // while: continue nativo reevalúa condición
        genBloque(mi->cuerpo);
        etiquetasContinuarBucle.pop_back();
        bloqueosPorBucle.pop_back();
        --indentacion;
        emitir("}");
        return;
    }
    if (auto* re = dynamic_cast<Repetir*>(s)) {
        emitir("do {");
        ++indentacion;
        std::string lblCont = "lat_cont_" + nuevoTemp();
        bloqueosPorBucle.push_back(bloqueosActivos.size());
        etiquetasContinuarBucle.push_back(lblCont);
        genBloque(re->cuerpo);
        etiquetasContinuarBucle.pop_back();
        bloqueosPorBucle.pop_back();
        emitir(lblCont + ": ;");
        --indentacion;
        emitir("} while (!lat_es_verdadero(" + genExpr(re->condicionHasta.get()) + "));");
        return;
    }
    if (auto* b = dynamic_cast<LlamadaBase*>(s)) {
        std::string argsArr = nuevoTemp();
        size_t nargs = b->argumentos.size() + 1;
        emitir("LatValor " + argsArr + "[" + std::to_string(nargs) + "]; ");
        emitir(argsArr + "[0] = este;");
        for (size_t i = 0; i < b->argumentos.size(); i++) {
            emitir(argsArr + "[" + std::to_string(i + 1) + "] = " + genExpr(b->argumentos[i].get()) + ";");
        }
        bool padreTieneCtor = false;
        if (!actualPadre.empty()) {
            auto itPadre = clases.find(actualPadre);
            if (itPadre != clases.end())
                for (const MetodoDef& m : itPadre->second->metodos)
                    if (m.esConstructor) { padreTieneCtor = true; break; }
        }
        if (!padreTieneCtor) {
            emitir("/* base() sin constructor de clase base que ejecutar */");
        } else {
            std::string args;
            args += "este";
            auto itDef = valoresDefectoMetodos.find(actualPadre + "_" + actualPadre);
            size_t nParams = (itDef != valoresDefectoMetodos.end())
                                 ? itDef->second.size() : b->argumentos.size();
            if (nParams < b->argumentos.size()) nParams = b->argumentos.size();
            for (size_t i = 0; i < nParams; ++i) {
                args += ", ";
                if (i < b->argumentos.size())
                    args += genExpr(b->argumentos[i].get());
                else
                    args += (itDef != valoresDefectoMetodos.end() && itDef->second[i])
                        ? genExpr(itDef->second[i].get()) : "lat_nulo()";
            }
            emitir(funC(actualPadre + "_" + actualPadre) + "(" + args + ");");
        }
        return;
    }
    if (dynamic_cast<Romper*>(s)) {
        // PLAN_HILOS: un `romper` dentro de un `bloquear` que a su vez está
        // dentro del bucle debe soltar ese cerrojo antes de saltar. Los
        // cerrojos tomados antes del bucle siguen vigentes.
        emitirLiberarBloqueos(bloqueosPorBucle.empty()
                                  ? bloqueosActivos.size()
                                  : bloqueosPorBucle.back());
        emitir("lat_recoger(lat_nulo());");
        emitir("break;");
        return;
    }
    if (dynamic_cast<Continuar*>(s)) {
        // Igual que romper: liberar solo los cerrojos tomados dentro del bucle.
        emitirLiberarBloqueos(bloqueosPorBucle.empty()
                                  ? bloqueosActivos.size()
                                  : bloqueosPorBucle.back());
        emitir("lat_recoger(lat_nulo());");
        if (!etiquetasContinuarBucle.empty() && !etiquetasContinuarBucle.back().empty()) {
            emitir("goto " + etiquetasContinuarBucle.back() + ";");
        } else {
            emitir("continue;");
        }
        return;
    }
    if (auto* g = dynamic_cast<IrA*>(s)) {
        emitir("goto lat_lbl_" + g->nombre + ";");
        return;
    }
    if (auto* et = dynamic_cast<Etiqueta*>(s)) {
        emitir("lat_lbl_" + et->nombre + ": ;");
        return;
    }
    if (auto* rt = dynamic_cast<Retornar*>(s)) {
        // PLAN_HILOS: un `retornar` dentro del cuerpo de un hilo no tiene
        // llamador al que devolver un valor; equivale a terminar el hilo.
        if (!etiquetaFinHilo.empty()) {
            emitirLiberarBloqueos();
            for (auto& v : rt->valores) {
                std::string t = nuevoTemp();
                emitir("LatValor " + t + " = " + genExpr(v.get()) + ";");
                emitir("(void)" + t + ";");
            }
            emitir("goto " + etiquetaFinHilo.back() + ";");
            return;
        }
        emitirLiberarBloqueos();
        if (rt->valores.empty()) {
            emitirRetornoNulo();
            return;
        }
        if (rt->valores.size() == 1) {
            emitirRetorno(genExpr(rt->valores[0].get()));
            return;
        }
        // Múltiples valores de retorno (estilo Go): empaquetar en una lista.
        std::vector<std::string> temps;
        for (auto& v : rt->valores) {
            std::string t = nuevoTemp();
            emitir("LatValor " + t + " = " + genExpr(v.get()) + ";");
            temps.push_back(t);
        }
        std::string arr = nuevoTemp();
        emitir("LatValor " + arr + "[" + std::to_string(temps.size()) + "];");
        for (size_t i = 0; i < temps.size(); i++)
            emitir(arr + "[" + std::to_string(i) + "] = " + temps[i] + ";");
        emitirRetorno("lat_lista_de_args(" + std::to_string(temps.size()) + ", " +
                      arr + ")");
        return;
    }
    // PLAN_FFI.md (F5): "inseguro" es puramente un marcador estático (F4 ya
    // verificó que las llamadas dentro son válidas) -- no genera código
    // propio, solo emite su cuerpo tal cual.
    if (auto* ib = dynamic_cast<InseguroBloque*>(s)) {
        genBloque(ib->cuerpo);
        return;
    }
    if (auto* h = dynamic_cast<HiloDef*>(s)) {
        genHilo(h);
        return;
    }
    if (auto* e = dynamic_cast<Esperar*>(s)) {
        emitir("lat_hilo_esperar(" + genExpr(e->hilo.get()) + ");");
        return;
    }
    if (auto* bl = dynamic_cast<Bloquear*>(s)) {
        std::string c = nuevoTemp();
        emitir("LatValor " + c + " = " + genExpr(bl->cerrojo.get()) + ";");
        emitir("lat_hilo_entrar(" + c + ");");
        bloqueosActivos.push_back(c);
        // Bloque simple, no `do { } while (0)`: un `romper` dentro de
        // `bloquear` debe romper el BUCLE contenedor, no este bloque.
        emitir("{");
        ++indentacion;
        genBloque(bl->cuerpo);
        --indentacion;
        emitir("}");
        bloqueosActivos.pop_back();
        emitir("lat_hilo_salir(" + c + ");");
        return;
    }
    // --- Excepciones (input/PLAN_EXCEPCIONES.md) ---
    if (auto* ln = dynamic_cast<Lanzar*>(s)) {
        emitir("lat_lanzar(" + genExpr(ln->excepcion.get()) + ");");
        return;
    }
    if (auto* ia = dynamic_cast<IntentarAtrapar*>(s)) {
        std::string exc = nuevoTemp();
        std::string idx = nuevoTemp();
        // La excepción se comparte entre las ramas; cada variable capturada
        // se declara dentro de su propia rama.
        emitir("LatValor " + exc + " = lat_nulo();");
        // Empujar contexto y hacer setjmp directamente (no vía función, para
        // que longjmp desde lat_lanzar restaure el marco correcto -- ver nota
        // en PLAN_EXCEPCIONES.md y en runtime/latino.c).
        emitir("int " + idx + " = lat_intentar_push();");
        emitir("if (setjmp(g_excepcion_buf[" + idx + "]) == 0) {");
        ++indentacion;
        genBloque(ia->intento);
        --indentacion;
        emitir("} else {");
        ++indentacion;
        emitir(exc + " = lat_obtener_excepcion();");
        emitir("lat_raices_empujar_temporal(&" + exc + ");");
        bool primero = true;
        for (size_t i = 0; i < ia->capturas.size(); ++i) {
            auto& cap = ia->capturas[i];
            std::string cond;
            if (cap.tipoClase.empty()) {
                cond = "1";  // atrapar cualquier tipo
            } else {
                cond = exc + ".tipo == LAT_OBJETO && lat_obj_es_instancia(" +
                       exc + ", \"" + escaparCadena(cap.tipoClase) + "\")";
            }
            if (primero) {
                emitir("if (" + cond + ") {");
                primero = false;
            } else {
                emitir("} else if (" + cond + ") {");
            }
            ++indentacion;
            emitir("LatValor " + GeneradorC::varC(cap.variable) + " = " + exc + ";");
            genBloque(cap.cuerpo);
            --indentacion;
            if (i + 1 == ia->capturas.size()) emitir("}");
        }
        emitir("lat_raices_sacar_temporal();");
        --indentacion;
        emitir("}");
        // lat_intentar_pop se llama una sola vez tras el if/else completo.
        emitir("lat_intentar_pop();");
        // bloque finalmente (opcional): se ejecuta siempre.
        if (!ia->finalmente.empty()) {
            emitir("{");
            ++indentacion;
            genBloque(ia->finalmente);
            --indentacion;
            emitir("}");
        }
        return;
    }
    // FuncionDef, ExternoBloque u otros: no se emiten dentro de un bloque
    // (ExternoBloque ya se recolectó en recolectarExterno/generar(), igual
    // que un FuncionDef anidado tampoco se registra).
}

void GeneradorC::genBloque(const ListaSent& cuerpo) {
    for (const auto& s : cuerpo)
        if (s) genSentencia(s.get());
}

std::string GeneradorC::genHilo(HiloDef* h) {
    if (!h->cuerpo) return "";
    std::string fn = anonimoC(h->cuerpo.get());

    std::string arr = nuevoTemp();
    size_t n = h->cuerpo->parametros.size();
    // C no permite arreglos de tamaño 0: reservamos una celda aunque nargs=0.
    emitir("LatValor " + arr + "[" + std::to_string(n ? n : 1) + "];");
    // Publicar las celdas como raices temporales mientras se evalúan las
    // capturas: una expresión que recoja basura no puede liberar una captura
    // ya evaluada antes de que lat_hilo_crear() la copie.
    for (size_t i = 0; i < n; i++)
        emitir("lat_raices_empujar_temporal(&" + arr + "[" + std::to_string(i) + "]);");
    for (size_t i = 0; i < h->cuerpo->parametros.size(); i++)
        emitir(arr + "[" + std::to_string(i) + "] = " +
               genExpr(h->cuerpo->parametros[i].valorInicial.get()) + ";");

    std::string args = nuevoTemp();
    emitir("LatHiloArgs " + args + ";");
    emitir(args + ".nargs = " + std::to_string(h->cuerpo->parametros.size()) + ";");
    emitir(args + ".args = " + arr + ";");
    emitir(GeneradorC::varC(h->nombre) + " = lat_hilo_crear(" + fn + "_hilo, " + args + ");");
    emitir("lat_hilo_iniciar(" + GeneradorC::varC(h->nombre) + ");");
    // A partir de iniciar(), la copia privada del hilo está protegida por
    // g_marcosActivos; las celdas temporales del creador ya no hacen falta.
    for (size_t i = 0; i < n; i++) emitir("lat_raices_sacar_temporal();");
    return "";
}

void GeneradorC::genFuncion(FuncionDef* f) {
    std::string firma = firmaDirectaFuncion(f->parametros, f->variadico);
    std::string directName = funC(f->nombre);
    std::string moduloName = funModuloC(f->nombre);
    emitir("static LatValor " + directName + "(" + firma + ") {");
    ++indentacion;
    establecerParametrosReferencia(f->parametros);

    std::set<std::string> excluir;
    for (const auto& p : f->parametros) excluir.insert(p.nombre);
    if (f->variadico) excluir.insert("lat_resto");
    excluir.insert(globalesExplicitos.begin(), globalesExplicitos.end());

    std::set<std::string> vars;
    recolectarVariables(f->cuerpo, vars, excluir);
    for (const std::string& v : vars)
        emitir("LatValor " + GeneradorC::varC(v) + " = lat_nulo();");

    std::set<std::string> raices;
    // Un parámetro por referencia es un puntero (LatValor*) a la celda del
    // llamador, que ya es raíz en el marco del llamador; no se registra como
    // raíz propia (evitaría "&v_x" con tipo LatValor**).
    for (const auto& p : f->parametros)
        if (!p.esReferencia) raices.insert(GeneradorC::varC(p.nombre));
    if (f->variadico) raices.insert("lat_resto");
    for (const std::string& v : vars) raices.insert(GeneradorC::varC(v));
    for (const std::string& g : variablesGlobalesC) raices.insert(GeneradorC::varC(g));
    emitirMarcoRaices(raices);

    std::set<std::string> genericosFn;
    for (const auto& g : f->genericos) genericosFn.insert(g.nombre);

    for (const auto& p : f->parametros) {
        if (p.tipo == TipoAnotado::Objeto && genericosFn.count(p.tipoClase)) continue;
        if (p.tipo != TipoAnotado::Ninguno) {
            const char* ct = tipoALatTipo(p.tipo);
            std::string argVerificar = p.esReferencia ? "*" + GeneradorC::varC(p.nombre)
                                                      : GeneradorC::varC(p.nombre);
            emitir("lat_verificar_tipo(" + argVerificar + ", " + ct +
                   ", \"" + p.nombre + "\", " + std::to_string(f->linea) + ");");
        }
    }

    genBloque(f->cuerpo);
    emitirRetornoNulo();

    --indentacion;
    emitir("}");
    emitir("");

    emitir("static LatValor " + moduloName + "(int nargs, LatValor* args) {");
    ++indentacion;
    if (!f->parametros.empty()) {
        for (size_t i = 0; i < f->parametros.size(); ++i) {
            const auto& p = f->parametros[i];
            if (p.valorDefecto) {
                // Se completa después de abrir el marco de raíces, porque la
                // expresión por defecto puede asignar temporales.
                emitir("LatValor " + GeneradorC::varC(p.nombre) + " = lat_nulo();");
            } else {
                std::string expr = "(nargs > " + std::to_string(i) + ") ? args[" +
                                   std::to_string(i) + "] : lat_nulo()";
                emitir("LatValor " + GeneradorC::varC(p.nombre) + " = " + expr + ";");
            }
        }
    }
    if (f->variadico) {
        size_t nfix = f->parametros.size();
        std::string expr = "lat_lista_de_args((nargs > " + std::to_string(nfix) + ") ? (size_t)(nargs - " +
                           std::to_string(nfix) + ") : 0, (nargs > " + std::to_string(nfix) + ") ? &args[" +
                           std::to_string(nfix) + "] : NULL)";
        emitir("LatValor lat_resto = " + expr + ";");
    }

    std::set<std::string> raicesWrapper;
    for (const auto& p : f->parametros) raicesWrapper.insert(GeneradorC::varC(p.nombre));
    if (f->variadico) raicesWrapper.insert("lat_resto");
    for (const std::string& g : variablesGlobalesC) raicesWrapper.insert(GeneradorC::varC(g));
    emitirMarcoRaices(raicesWrapper);

    // El wrapper es la convención usada cuando la función se pasa como valor.
    // Debe aplicar los mismos defaults que una llamada directa por nombre; si
    // no, `g = f; g(1)` recibiría `nulo` donde `f(1)` recibe el default.
    {
        auto refs = parametrosReferenciaActual_;
        parametrosReferenciaActual_.clear();
        for (size_t i = 0; i < f->parametros.size(); ++i) {
            const auto& p = f->parametros[i];
            if (!p.valorDefecto) continue;
            const std::string celda = GeneradorC::varC(p.nombre);
            emitir("if (nargs > " + std::to_string(i) + ") {");
            ++indentacion;
            emitir(celda + " = args[" + std::to_string(i) + "];");
            --indentacion;
            emitir("} else {");
            ++indentacion;
            emitir(celda + " = " + genExpr(p.valorDefecto.get()) + ";");
            --indentacion;
            emitir("}");
        }
        parametrosReferenciaActual_ = refs;
    }

    std::string callArgs;
    for (size_t i = 0; i < f->parametros.size(); ++i) {
        if (!callArgs.empty()) callArgs += ", ";
        const auto& p = f->parametros[i];
        // La envoltura recibe valores (LatValor); al reenviar a la firma
        // directa (LatValor* para referencias) se pasa la dirección de la
        // copia local. Las llamadas directas desde el usuario (genLlamada)
        // pasan el "&" de la celda real del llamador, que sí aliasa.
        callArgs += p.esReferencia ? "&" + GeneradorC::varC(p.nombre)
                                   : GeneradorC::varC(p.nombre);
    }
    if (f->variadico) {
        if (!callArgs.empty()) callArgs += ", ";
        callArgs += "lat_resto";
    }
    emitirRetorno(directName + "(" + callArgs + ")");
    --indentacion;
    emitir("}");
    emitir("");
}

void GeneradorC::genMetodo(const std::string& claseNombre, MetodoDef* metodo,
                           const std::string& padreNombre) {
    if (metodo->esAbstracto) return;

    std::string directName = funC(claseNombre + "_" + metodo->nombre);
    std::string moduloName = funModuloC(claseNombre + "_" + metodo->nombre);
    std::string firma = metodo->esEstatico ? "int nargs, LatValor* args"
                                           : firmaDirectaMetodo(!metodo->esEstatico, metodo->parametros);
    emitir("static LatValor " + directName + "(" + firma + ") {");
    ++indentacion;
    establecerParametrosReferencia(metodo->parametros);

    // Los métodos empaquetados (estático directo y wrapper de instancia)
    // pueden recibir menos argumentos de los declarados: las celdas se
    // crean primero y se completan con el marco de raíces ya activo.
    auto asignarParametros = [&](size_t base) {
        for (size_t i = 0; i < metodo->parametros.size(); ++i) {
            const auto& p = metodo->parametros[i];
            const std::string idx = std::to_string(i + base);
            const std::string celda = GeneradorC::varC(p.nombre);
            if (p.valorDefecto) {
                emitir("if (nargs > " + idx + ") {");
                ++indentacion;
                emitir(celda + " = args[" + idx + "];");
                --indentacion;
                emitir("} else {");
                ++indentacion;
                emitir(celda + " = " + genExpr(p.valorDefecto.get()) + ";");
                --indentacion;
                emitir("}");
            } else {
                emitir(celda + " = (nargs > " + idx + ") ? args[" + idx + "] : lat_nulo();");
            }
        }
    };

    if (metodo->esEstatico) {
        for (const auto& p : metodo->parametros)
            emitir("LatValor " + GeneradorC::varC(p.nombre) + " = lat_nulo();");
    }

    std::set<std::string> excluir;
    if (!metodo->esEstatico) excluir.insert("este");
    for (const auto& p : metodo->parametros) excluir.insert(p.nombre);
    excluir.insert(globalesExplicitos.begin(), globalesExplicitos.end());

    std::set<std::string> vars;
    recolectarVariables(metodo->cuerpo, vars, excluir);
    for (const std::string& v : vars)
        emitir("LatValor " + GeneradorC::varC(v) + " = lat_nulo();");

    std::set<std::string> raices;
    for (const auto& p : metodo->parametros) raices.insert(GeneradorC::varC(p.nombre));
    for (const std::string& v : vars) raices.insert(GeneradorC::varC(v));
    for (const std::string& g : variablesGlobalesC) raices.insert(GeneradorC::varC(g));
    emitirMarcoRaices(raices, !metodo->esEstatico);

    if (metodo->esEstatico) asignarParametros(0);

    std::set<std::string> genericosMetodo;
    for (const auto& g : metodo->genericos) genericosMetodo.insert(g.nombre);
    if (auto itClase = clases.find(claseNombre); itClase != clases.end())
        for (const auto& g : itClase->second->genericos) genericosMetodo.insert(g.nombre);
    if (auto itEstructura = estructuras.find(claseNombre); itEstructura != estructuras.end())
        for (const auto& g : itEstructura->second->genericos) genericosMetodo.insert(g.nombre);

    for (const auto& p : metodo->parametros) {
        if (p.tipo == TipoAnotado::Objeto && genericosMetodo.count(p.tipoClase)) continue;
        if (p.tipo != TipoAnotado::Ninguno) {
            const char* ct = tipoALatTipo(p.tipo);
            emitir("lat_verificar_tipo(" + GeneradorC::varC(p.nombre) + ", " + ct +
                   ", \"" + p.nombre + "\", " + std::to_string(metodo->linea) + ");");
        }
    }

    if (!metodo->cuerpo.empty()) {
        std::string anteriorClase = actualClase;
        std::string anteriorPadre = actualPadre;
        actualClase = claseNombre;
        actualPadre = padreNombre;
        genBloque(metodo->cuerpo);
        actualClase = anteriorClase;
        actualPadre = anteriorPadre;
    }
    emitirRetornoNulo();

    --indentacion;
    emitir("}");
    emitir("");

    emitir("static LatValor " + moduloName + "(int nargs, LatValor* args) {");
    ++indentacion;
    if (metodo->esEstatico) {
        std::set<std::string> raicesWrapper;
        for (const std::string& g : variablesGlobalesC) raicesWrapper.insert(GeneradorC::varC(g));
        emitirMarcoRaices(raicesWrapper);
        emitirRetorno(directName + "(nargs, args)");
    } else {
        emitir("LatValor este = (nargs > 0) ? args[0] : lat_nulo();");
        for (const auto& p : metodo->parametros)
            emitir("LatValor " + GeneradorC::varC(p.nombre) + " = lat_nulo();");
        std::set<std::string> raicesWrapper;
        for (const auto& p : metodo->parametros) raicesWrapper.insert(GeneradorC::varC(p.nombre));
        for (const std::string& g : variablesGlobalesC) raicesWrapper.insert(GeneradorC::varC(g));
        emitirMarcoRaices(raicesWrapper, true);
        asignarParametros(1);
        std::string callArgs = "este";
        for (size_t i = 0; i < metodo->parametros.size(); ++i) {
            callArgs += ", " + GeneradorC::varC(metodo->parametros[i].nombre);
        }
        emitirRetorno(directName + "(" + callArgs + ")");
    }
    --indentacion;
    emitir("}");
    emitir("");
}

void GeneradorC::genClase(ClaseDef* c) {
    std::string anteriorClase = actualClase;
    std::string anteriorPadre = actualPadre;
    actualClase = c->nombre;
    actualPadre = c->padre;
    for (MetodoDef& metodo : c->metodos)
        genMetodo(c->nombre, &metodo, c->padre);
    actualClase = anteriorClase;
    actualPadre = anteriorPadre;
}

void GeneradorC::genEstructura(EstructuraDef* e) {
    std::string anteriorClase = actualClase;
    std::string anteriorPadre = actualPadre;
    actualClase = e->nombre;
    actualPadre.clear();
    for (MetodoDef& metodo : e->metodos)
        genMetodo(e->nombre, &metodo, "");
    actualClase = anteriorClase;
    actualPadre = anteriorPadre;
}

void GeneradorC::genInterfaz(InterfazDef* i) {
    (void)i;
}

// ---------------------------------------------------------------------------
// Programa completo — generación en dos fases:
//   1. cuerpo (funciones + main) → detecta libsUsadas vía genLlamada
//   2. preámbulo (#include) + cuerpo → salida final
// ---------------------------------------------------------------------------
void GeneradorC::generarCuerpo(Programa& programa) {
    FuncionDef* funcionPrincipal = nullptr;
    FuncionDef* funcionInicio = nullptr;
    for (auto& s : programa.sentencias) {
        if (auto* f = dynamic_cast<FuncionDef*>(s.get())) {
            if (f->nombre == "principal") funcionPrincipal = f;
            else if (f->nombre == "inicio") funcionInicio = f;
        }
    }
    if (!funcionPrincipal) funcionPrincipal = funcionInicio;

    // Prototipos de las funciones de usuario usando la firma directa C.
    bool hayFunciones = false;
    for (auto& s : programa.sentencias) {
        if (auto* f = dynamic_cast<FuncionDef*>(s.get())) {
            std::string firma = firmaPrototipoFuncion(f->parametros, f->variadico);
            emitir("static LatValor " + funC(f->nombre) + "(" + firma + ");");
            hayFunciones = true;
        }
    }
    for (FuncionAnonima* f : anonimas) {
        emitir("static LatValor " + anonimoC(f) + "(int nargs, LatValor* args);");
        hayFunciones = true;
    }

    // Prototipos de métodos de clases y estructuras.
    for (auto& [nombre, c] : clases) {
        for (const MetodoDef& m : c->metodos) {
            std::string firma = m.esEstatico
                                ? "int nargs, LatValor* args"
                                : firmaPrototipoMetodo(true, m.parametros);
            emitir("static LatValor " + funC(nombre + "_" + m.nombre) + "(" + firma + ");");
            hayFunciones = true;
        }
    }
    for (auto& [nombre, e] : estructuras) {
        for (const MetodoDef& m : e->metodos) {
            std::string firma = m.esEstatico
                                ? "int nargs, LatValor* args"
                                : firmaPrototipoMetodo(true, m.parametros);
            emitir("static LatValor " + funC(nombre + "_" + m.nombre) + "(" + firma + ");");
            hayFunciones = true;
        }
    }
    if (hayFunciones) emitir("");

    // Hallazgo real (auditoría de input/): una variable/constante de nivel
    // superior (p.ej. "const PI = 3.14159") se declaraba como LOCAL de
    // main() -- invisible para cualquier función definida a nivel superior
    // que la referenciara ("identificador no declarado" al compilar el C
    // generado; nunca se detectó porque ningún ejemplo/prueba existente
    // ejercitaba este patrón). Se declaran acá como globales reales de C,
    // ANTES de las definiciones de función/método, para que puedan verlas.
    // Sin inicializador explícito: static-storage se zero-inicializa por el
    // propio estándar de C, y LAT_NULO es el primer valor de LatTipo (0), así
    // que el resultado es exactamente lat_nulo() sin necesidad de llamarlo.
    // main() sigue siendo quien las asigna con su valor real, en el mismo
    // orden de sentencias que antes -- solo cambia dónde vive el storage.
    std::set<std::string> vars;
    recolectarVariables(programa.sentencias, vars, {});
    variablesGlobalesC = vars;
    for (const std::string& v : vars)
        emitir("static LatValor " + GeneradorC::varC(v) + ";");
    if (!vars.empty()) emitir("");

    // "global" (ver ast.h, Asignacion::esGlobal): mismo storage "static
    // LatValor" que cualquier otra variable de nivel superior (ya cubierto
    // arriba) -- lo único que necesita esta palabra clave es que genFuncion/
    // genMetodo no vuelvan a declarar una local con el mismo nombre.
    globalesExplicitos.clear();
    recolectarGlobalesExplicitos(programa.sentencias, globalesExplicitos);

    // Definiciones de las funciones de usuario.
    for (auto& s : programa.sentencias)
        if (auto* f = dynamic_cast<FuncionDef*>(s.get()))
            genFuncion(f);

    // Definiciones de funciones anónimas (expresiones fun ... fin). Se emiten
    // a nivel superior (estáticas) antes de main(), así cualquier sitio que
    // las referencie ya dispone del símbolo.
    for (FuncionAnonima* f : anonimas)
        genFuncionAnonima(f, anonimoC(f));
    for (FuncionAnonima* f : anonimas)
        if (cuerposHilo.count(f)) genTrampolinHilo(f, anonimoC(f));

    // Definiciones de métodos de clases y estructuras.
    for (auto& [nombre, c] : clases)
        genClase(c);
    for (auto& [nombre, e] : estructuras)
        genEstructura(e);

    // main: el resto de las sentencias de nivel superior.
    emitir("int main(int argc, char *argv[]) {");
    ++indentacion;
    emitir("lat_set_args(argc, argv);");

    // Registrar los miembros de cada enumerador antes de cualquier sentencia,
    // para que `enum.valores(Tipo)` y `Tipo.Miembro` resuelvan desde el inicio.
    for (const auto& [nombre, e] : enumeradores) {
        for (const EnumMiembro& m : e->miembros)
            emitir("lat_enum_agregar_miembro(\"" + escaparCadena(nombre) +
                   "\", \"" + escaparCadena(m.nombre) +
                   "\", " + std::to_string(m.valor) + ");");
    }
    if (!enumeradores.empty()) emitir("");

    std::set<std::string> raicesMain;
    for (const std::string& v : vars) raicesMain.insert(GeneradorC::varC(v));
    emitirMarcoRaices(raicesMain);

    for (auto& s : programa.sentencias)
        if (!dynamic_cast<FuncionDef*>(s.get()))
            genSentencia(s.get());  // genSentencia ignora Incluir internamente

    if (funcionPrincipal) {
        if (funcionPrincipal->parametros.size() == 2) {
            libsUsadas.insert("sis");
            emitir(funC(funcionPrincipal->nombre) +
                   "(lat_numero(argc - 1), lat_sis_args());");
        } else {
            emitir(funC(funcionPrincipal->nombre) + "();");
        }
    }

    emitir("lat_recoger(lat_nulo());");
    emitir("lat_raices_sacar();");
    emitir("return 0;");
    --indentacion;
    emitir("}");
}

std::string GeneradorC::generar(Programa& programa) {
    salida.str("");
    salida.clear();
    indentacion = 0;
    contadorTemp = 0;
    funciones.clear();
    funcionesExternas.clear();
    bibliotecasEnlazar.clear();
    libsUsadas.clear();

    recolectarFunciones(programa);
    recolectarExterno(programa);
    recolectarTipos(programa);
    recolectarAnonimas(programa);

    // Fase 1: generar el cuerpo para detectar qué librerías se usan.
    generarCuerpo(programa);
    std::string cuerpo = salida.str();

    // Fase 2: preámbulo con los #include correctos, seguido del cuerpo.
    salida.str("");
    salida.clear();
    emitir("/* Generado por el compilador de Latino */");
    emitir("#include \"latino.h\"");
    for (const std::string& lib : libsUsadas)
        emitir("#include \"libs/" + lib + ".h\"");
    if (!funcionesExternas.empty())
        emitir("#include <stdint.h>");
    emitir("");

    // PLAN_FFI.md (F5): por cada bloque "externo enlazar \"lib\"", biblioteca
    // de importación adicional. #pragma comment solo lo entiende MSVC; en
    // GNU/Clang la agrega invocador_c.cpp como "-l<lib>" (ver
    // bibliotecasEnlazadas()).
    for (const std::string& lib : bibliotecasEnlazar) {
        emitir("#ifdef _MSC_VER");
        emitir("#pragma comment(lib, \"" + lib + ".lib\")");
        emitir("#endif");
    }

    // Declaraciones "extern" con la firma C real de cada función "externo"
    // (no la firma empaquetada LatValor de una función Latino normal).
    for (auto& s : programa.sentencias) {
        if (auto* ext = dynamic_cast<ExternoBloque*>(s.get())) {
            for (const FuncionExterna& fe : ext->funciones) {
                std::string params;
                for (size_t i = 0; i < fe.parametros.size(); i++) {
                    if (i) params += ", ";
                    params += tipoFFIaC(fe.parametros[i].tipo);
                }
                if (params.empty()) params = "void";
                emitir(std::string("extern ") + tipoFFIaC(fe.tipoRetorno) + " " + fe.nombre +
                       "(" + params + ");");
            }
        }
    }
    if (!funcionesExternas.empty()) emitir("");

    salida << cuerpo;

    return salida.str();
}
