// test_lib_tokenizador.cpp — PLAN_IA.md (IA7).
//
// Pruebas directas del runtime y de la librería nativa `tokenizador`:
//   - Tokenizador base (256 tokens byte-level), vocabulario y especiales.
//   - Entrenamiento BPE byte-level sobre el corpus versionado
//     ejemplos/datos/corpus_es.txt (acentos/emoji) y repetición determinista.
//   - Round-trip exacto de codificar/decodificar con texto UTF-8 y con bytes
//     crudos que contienen NUL interior y bytes no UTF-8.
//   - Tokens especiales: coincidencia más larga, no se fusionan con BPE,
//     duplicados/vacíos rechazados y reconocimiento en codificar_bytes.
//   - Serialización LTOK (guardar/cargar), estabilidad byte a byte y rechazo
//     capturable de archivos ausentes/truncados/corruptos o con versión mala.
//   - Validación de tipos, rangos de ids (tensor i32/i64 y listas), y errores
//     recuperables vía lat_lanzar_error en todas las fronteras.
//   - Conservación en GC de los LatBytes devueltos por entrenar/cargar.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
#include "latino.h"
#include "libs/binario.h"
#include "libs/tensor.h"
#include "libs/tokenizador.h"
}

namespace fs = std::filesystem;

static int g_fallos = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_fallos;                                                        \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                      \
    } while (0)

static bool g_capturado = false;
static std::string g_mensaje;

static void capturar(const std::function<void()>& accion) {
    g_capturado = false;
    g_mensaje.clear();
    int indice = lat_intentar_push();
    if (indice < 0) {
        CHECK(false, "no se pudo empujar un contexto de intento");
        return;
    }
    if (setjmp(g_excepcion_buf[indice]) == 0) {
        accion();
    } else {
        g_capturado = true;
        char* s = lat_a_cadena(lat_obtener_excepcion());
        if (s) {
            g_mensaje = s;
            std::free(s);
        }
    }
    lat_intentar_pop();
}

static void probar_error(const std::function<void()>& accion,
                         const char* fragmento, const char* descripcion) {
    capturar(accion);
    CHECK(g_capturado, descripcion << ": debe lanzar una excepcion capturable");
    if (g_capturado) {
        CHECK(g_mensaje.find(fragmento) != std::string::npos,
              descripcion << ": mensaje inesperado '" << g_mensaje
                          << "' (se esperaba fragmento '" << fragmento << "')");
    }
}

static void limpiar() {
    lat_liberar_todo();
    g_capturado = false;
    g_mensaje.clear();
}

static LatValor bytes_desde(const std::vector<uint8_t>& raw) {
    LatValor b = lat_binario_crear(lat_numero((double)raw.size()));
    for (size_t i = 0; i < raw.size(); i++) {
        lat_binario_escribir_u8(b, lat_numero((double)i),
                                lat_numero((double)raw[i]));
    }
    return b;
}

static std::vector<uint8_t> bytes_a_vector(LatValor b) {
    std::vector<uint8_t> out;
    if (b.tipo != LAT_BYTES || !b.como.bytes) return out;
    const LatBytes* lb = b.como.bytes;
    out.assign(lb->datos, lb->datos + lb->longitud);
    return out;
}

static std::vector<int32_t> ids_de_tensor(LatValor t) {
    std::vector<int32_t> out;
    if (t.tipo != LAT_TENSOR || !t.como.tensor) return out;
    const LatTensor* lt = t.como.tensor;
    if (lt->tipo != LAT_TENSOR_I32 || lt->grado != 1) return out;
    size_t n = lt->forma[0];
    const int32_t* p = (const int32_t*)lt->datos;
    out.assign(p, p + n);
    return out;
}

static std::string leer_archivo(const std::string& ruta) {
    std::ifstream f(ruta, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void escribir_archivo(const std::string& ruta, const std::string& datos) {
    std::ofstream f(ruta, std::ios::binary | std::ios::trunc);
    f.write(datos.data(), (std::streamsize)datos.size());
}

/* -------------------------------------------------------------------------
 * 1. Tokenizador base: 256 bytes crudos, round-trip UTF-8 y NUL interior
 * ---------------------------------------------------------------------- */
static void probar_nuevo_y_roundtrip() {
    LatValor tok = lat_tokenizador_nuevo();
    CHECK(tok.tipo == LAT_BYTES && tok.como.bytes, "nuevo devuelve bytes");
    CHECK(lat_tokenizador_vocabulario(tok).tipo == LAT_NUMERO &&
              lat_tokenizador_vocabulario(tok).como.numero == 256.0,
          "vocabulario base = 256");
    LatValor esp = lat_tokenizador_tokens_especiales(tok);
    CHECK(esp.tipo == LAT_LISTA && esp.como.lista->longitud == 0,
          "sin tokens especiales al inicio");

    const char* texto = "Hola, ni\xC3\xB1o \xF0\x9F\x98\x80!";
    LatValor ids = lat_tokenizador_codificar(tok, lat_cadena(texto));
    CHECK(ids.tipo == LAT_TENSOR && ids.como.tensor->tipo == LAT_TENSOR_I32 &&
              ids.como.tensor->grado == 1 &&
              ids.como.tensor->forma[0] == std::strlen(texto),
          "codificar base produce tensor i32 [bytes]");
    std::vector<int32_t> v = ids_de_tensor(ids);
    bool bytes_ok = v.size() == std::strlen(texto);
    for (size_t i = 0; i < v.size() && bytes_ok; i++)
        bytes_ok = v[i] == (unsigned char)texto[i];
    CHECK(bytes_ok, "sin merges, cada id es el byte crudo");

    LatValor dec = lat_tokenizador_decodificar(tok, ids);
    CHECK(dec.tipo == LAT_CADENA && dec.como.cadena &&
              std::strcmp(dec.como.cadena, texto) == 0,
          "round-trip UTF-8 con acentos/emoji");

    // Bytes crudos con NUL interior y bytes que no son UTF-8.
    std::vector<uint8_t> raw = {'a', 0, 0xFF, 0x80, 'z', 0,
                                'e', 0xC3, 0xA9, 0xF0, 0x9F, 0x98, 0x80};
    LatValor b = bytes_desde(raw);
    LatValor idsb = lat_tokenizador_codificar_bytes(tok, b);
    std::vector<int32_t> vb = ids_de_tensor(idsb);
    CHECK(vb.size() == raw.size(), "codificar_bytes conserva el tamaño");
    bool okb = vb.size() == raw.size();
    for (size_t i = 0; i < vb.size() && okb; i++)
        okb = vb[i] == (int32_t)raw[i];
    CHECK(okb, "codificar_bytes conserva bytes NUL y no UTF-8");

    LatValor decb = lat_tokenizador_decodificar_bytes(tok, idsb);
    CHECK(bytes_a_vector(decb) == raw,
          "decodificar_bytes round-trip exacto con NUL interior");

    // codificar tambien acepta LAT_BYTES directamente.
    LatValor idsb2 = lat_tokenizador_codificar(tok, b);
    CHECK(ids_de_tensor(idsb2) == vb, "codificar acepta LAT_BYTES");

    // decodificar (cadena) rechaza NUL interior de forma capturable.
    probar_error([&] { lat_tokenizador_decodificar(tok, idsb); }, "NUL",
                 "decodificar rechaza NUL interior");

    // decodificar (cadena) rechaza bytes sueltos que no forman UTF-8 válido.
    LatValor id_invalido = lat_tokenizador_codificar_bytes(
        tok, bytes_desde(std::vector<uint8_t>({0xFF})));
    probar_error([&] { lat_tokenizador_decodificar(tok, id_invalido); }, "UTF-8",
                 "decodificar rechaza UTF-8 invalido");

    // Texto vacío.
    LatValor vacio = lat_tokenizador_codificar(tok, lat_cadena(""));
    CHECK(vacio.tipo == LAT_TENSOR && vacio.como.tensor->forma[0] == 0,
          "codificar cadena vacia da tensor [0]");
    LatValor dec_vacio = lat_tokenizador_decodificar(tok, vacio);
    CHECK(dec_vacio.tipo == LAT_CADENA && dec_vacio.como.cadena[0] == '\0',
          "decodificar tensor vacio da cadena vacia");
    LatValor dec_vacio_b = lat_tokenizador_decodificar_bytes(tok, vacio);
    CHECK(dec_vacio_b.tipo == LAT_BYTES && dec_vacio_b.como.bytes->longitud == 0,
          "decodificar_bytes tensor vacio da bytes vacios");
}

/* -------------------------------------------------------------------------
 * 2. Entrenamiento BPE con corpus versionado, determinismo y límites
 * ---------------------------------------------------------------------- */
static void probar_entrenamiento(const std::string& corpus) {
    LatValor tok1 = lat_tokenizador_entrenar(lat_cadena(corpus.c_str()),
                                             lat_numero(300));
    CHECK(tok1.tipo == LAT_BYTES, "entrenar devuelve tokenizador");
    double vocab = lat_tokenizador_vocabulario(tok1).como.numero;
    CHECK(vocab > 256.0 && vocab <= 300.0,
          "entrenar aprende merges sin superar el objetivo");

    LatValor ids = lat_tokenizador_codificar(tok1, lat_cadena(corpus.c_str()));
    std::vector<int32_t> v = ids_de_tensor(ids);
    CHECK(!v.empty() && v.size() < corpus.size(),
          "el BPE comprime el corpus entrenado");
    bool en_rango = !v.empty();
    for (int32_t id : v)
        if (id < 0 || (double)id >= vocab) en_rango = false;
    CHECK(en_rango, "todos los ids codificados estan en el vocabulario");
    LatValor dec = lat_tokenizador_decodificar(tok1, ids);
    CHECK(dec.tipo == LAT_CADENA && dec.como.cadena &&
              corpus == dec.como.cadena,
          "round-trip exacto del corpus con acentos/emoji");

    // Mismo corpus objetivo -> mismo resultado (entrenamiento determinista).
    LatValor tok2 = lat_tokenizador_entrenar(lat_cadena(corpus.c_str()),
                                             lat_numero(300));
    LatValor ids2 = lat_tokenizador_codificar(tok2, lat_cadena(corpus.c_str()));
    CHECK(ids_de_tensor(ids2) == v, "entrenamiento determinista");

    // Bytes con NUL después de entrenar.
    std::vector<uint8_t> raw = {'l', 'a', 0, ' ', 0xC3, 0xB1, 0,
                                'x', 'y', 0, 0xF0, 0x9F, 0x98, 0x80};
    LatValor b = bytes_desde(raw);
    LatValor idsb = lat_tokenizador_codificar_bytes(tok1, b);
    LatValor decb = lat_tokenizador_decodificar_bytes(tok1, idsb);
    CHECK(bytes_a_vector(decb) == raw,
          "round-trip con NUL tras entrenar BPE");

    // Objetivo 256 = sin merges; corpus vacío también.
    LatValor base = lat_tokenizador_entrenar(lat_cadena("abcabcabc"),
                                             lat_numero(256));
    CHECK(lat_tokenizador_vocabulario(base).como.numero == 256.0,
          "objetivo 256 no aprende merges");
    LatValor vacio = lat_tokenizador_entrenar(lat_cadena(""), lat_numero(400));
    CHECK(lat_tokenizador_vocabulario(vacio).como.numero == 256.0,
          "corpus vacio deja vocabulario base");
    LatValor ids_vacio = lat_tokenizador_codificar(vacio, lat_cadena("hola"));
    CHECK(ids_vacio.tipo == LAT_TENSOR && ids_vacio.como.tensor->forma[0] == 4,
          "tokenizador sin merges codifica byte a byte");

    // Objetivo grande pero corpus corto: aprende lo posible y respeta límite.
    LatValor grande = lat_tokenizador_entrenar(lat_cadena("ababab"),
                                               lat_numero(10000));
    double vg = lat_tokenizador_vocabulario(grande).como.numero;
    CHECK(vg > 256.0 && vg <= 10000.0, "objetivo grande respeta el maximo");

    // Errores capturables de entrenar.
    probar_error([&] {
        lat_tokenizador_entrenar(lat_cadena("abc"), lat_numero(255));
    }, "tam_vocabulario", "objetivo < 256");
    probar_error([&] {
        lat_tokenizador_entrenar(lat_cadena("abc"), lat_numero(1000001));
    }, "tam_vocabulario", "objetivo > limite");
    probar_error([&] {
        lat_tokenizador_entrenar(lat_cadena("abc"), lat_numero(300.5));
    }, "entero", "objetivo fraccionario");
    probar_error([&] {
        lat_tokenizador_entrenar(lat_cadena("abc"), lat_numero(-1));
    }, "negativos", "objetivo negativo");
    probar_error([&] {
        lat_tokenizador_entrenar(lat_cadena("abc"), lat_cadena("300"));
    }, "número", "objetivo no numerico");
    probar_error([&] {
        lat_tokenizador_entrenar(lat_numero(1), lat_numero(300));
    }, "cadena o bytes", "corpus de tipo invalido");
}

/* -------------------------------------------------------------------------
 * 3. Tokens especiales
 * ---------------------------------------------------------------------- */
static void probar_especiales() {
    LatValor tok = lat_tokenizador_nuevo();
    LatValor tok2 = lat_tokenizador_agregar_especial(tok, lat_cadena("<eos>"));
    LatValor tok3 = lat_tokenizador_agregar_especial(tok2, lat_cadena("<e>"));
    CHECK(lat_tokenizador_vocabulario(tok3).como.numero == 258.0,
          "dos especiales -> 258 tokens");
    LatValor esp = lat_tokenizador_tokens_especiales(tok3);
    CHECK(esp.tipo == LAT_LISTA && esp.como.lista->longitud == 2,
          "tokens_especiales devuelve lista de 2");
    if (esp.tipo == LAT_LISTA && esp.como.lista->longitud == 2) {
        CHECK(esp.como.lista->datos[0].tipo == LAT_CADENA &&
                  std::strcmp(esp.como.lista->datos[0].como.cadena, "<eos>") == 0,
              "primer especial conserva orden");
        CHECK(esp.como.lista->datos[1].tipo == LAT_CADENA &&
                  std::strcmp(esp.como.lista->datos[1].como.cadena, "<e>") == 0,
              "segundo especial conserva orden");
    }

    // Coincidencia más larga: "<eos>" gana a "<e>"; los bytes fuera de los
    // especiales se codifican sin fusionarlos entre sí.
    LatValor ids = lat_tokenizador_codificar(tok3, lat_cadena("ab<eos>cd<e>"));
    std::vector<int32_t> esperado = {97, 98, 256, 99, 100, 257};
    CHECK(ids_de_tensor(ids) == esperado,
          "especiales con coincidencia mas larga y sin merges");
    LatValor dec = lat_tokenizador_decodificar(tok3, ids);
    CHECK(dec.tipo == LAT_CADENA &&
              std::strcmp(dec.como.cadena, "ab<eos>cd<e>") == 0,
          "round-trip con especiales");

    // Especial al inicio y repetido contiguo.
    LatValor ids2 = lat_tokenizador_codificar(tok3, lat_cadena("<e><e><eos>"));
    std::vector<int32_t> esperado2 = {257, 257, 256};
    CHECK(ids_de_tensor(ids2) == esperado2, "especiales contiguos/repetidos");

    // Especials con NUL interior vía bytes: no deben confundirse con texto.
    std::vector<uint8_t> esp_bytes = {'<', 0, '>'};
    LatValor tok4 = lat_tokenizador_agregar_especial(tok3, bytes_desde(esp_bytes));
    std::vector<uint8_t> raw = {'a', '<', 0, '>', 'b'};
    LatValor idsb = lat_tokenizador_codificar_bytes(tok4, bytes_desde(raw));
    std::vector<int32_t> esperado4 = {97, 258, 98};
    CHECK(ids_de_tensor(idsb) == esperado4,
          "especial binario con NUL se reconoce en codificar_bytes");
    CHECK(bytes_a_vector(lat_tokenizador_decodificar_bytes(tok4, idsb)) == raw,
          "round-trip de especial binario con NUL");

    // Entrenado + especial: conserva los merges y añade el id al final.
    LatValor entrenado = lat_tokenizador_entrenar(
        lat_cadena("la niña canta la canción de la niña"), lat_numero(300));
    double v_antes = lat_tokenizador_vocabulario(entrenado).como.numero;
    LatValor con_esp =
        lat_tokenizador_agregar_especial(entrenado, lat_cadena("</s>"));
    CHECK(lat_tokenizador_vocabulario(con_esp).como.numero == v_antes + 1.0,
          "agregar_especial incrementa el vocabulario en 1");
    const char* texto = "la niña </s> canta";
    LatValor ids3 = lat_tokenizador_codificar(con_esp, lat_cadena(texto));
    bool contiene_id = false;
    for (int32_t id : ids_de_tensor(ids3))
        if ((double)id == v_antes) contiene_id = true;
    CHECK(contiene_id, "id del especial es el ultimo del vocabulario");
    LatValor dec3 = lat_tokenizador_decodificar(con_esp, ids3);
    CHECK(dec3.tipo == LAT_CADENA && std::strcmp(dec3.como.cadena, texto) == 0,
          "round-trip entrenado + especial");

    // Errores de agregar_especial.
    probar_error([&] {
        lat_tokenizador_agregar_especial(tok2, lat_cadena("<eos>"));
    }, "ya existe", "especial duplicado");
    probar_error([&] {
        lat_tokenizador_agregar_especial(tok, lat_cadena(""));
    }, "vacío", "especial vacio");
    probar_error([&] {
        lat_tokenizador_agregar_especial(tok, lat_numero(1));
    }, "cadena o bytes", "especial de tipo invalido");
    probar_error([&] {
        lat_tokenizador_agregar_especial(lat_numero(1), lat_cadena("x"));
    }, "tokenizador", "base de agregar_especial invalida");
}

/* -------------------------------------------------------------------------
 * 4. Guardar/cargar, versión y corrupción
 * ---------------------------------------------------------------------- */
static void probar_serializacion(const std::string& tmp_dir,
                                 const std::string& corpus) {
    std::string directorio = tmp_dir;
#ifdef _WIN32
    for (char& c : directorio)
        if (c == '\\') c = '/';
#endif
    const std::string ruta = directorio + "/_test_tokenizador.ltok";
    const std::string ruta2 = directorio + "/_test_tokenizador2.ltok";
    std::remove(ruta.c_str());
    std::remove(ruta2.c_str());

    LatValor tok = lat_tokenizador_entrenar(lat_cadena(corpus.c_str()),
                                            lat_numero(320));
    tok = lat_tokenizador_agregar_especial(tok, lat_cadena("<pad>"));
    tok = lat_tokenizador_agregar_especial(tok, lat_cadena("<unk>"));
    double vocab = lat_tokenizador_vocabulario(tok).como.numero;
    LatValor ids_orig =
        lat_tokenizador_codificar(tok, lat_cadena("la niña <pad> canta <unk>"));
    std::vector<int32_t> ids_v = ids_de_tensor(ids_orig);

    LatValor g = lat_tokenizador_guardar(tok, lat_cadena(ruta.c_str()));
    CHECK(g.tipo == LAT_NULO, "guardar devuelve nulo");
    std::string blob = leer_archivo(ruta);
    CHECK(blob.size() > 12 && blob.compare(0, 4, "LTOK") == 0,
          "archivo guardado con firma LTOK");

    LatValor cargado = lat_tokenizador_cargar(lat_cadena(ruta.c_str()));
    CHECK(cargado.tipo == LAT_BYTES, "cargar devuelve tokenizador");
    CHECK(lat_tokenizador_vocabulario(cargado).como.numero == vocab,
          "vocabulario preservado tras cargar");
    LatValor esp = lat_tokenizador_tokens_especiales(cargado);
    CHECK(esp.tipo == LAT_LISTA && esp.como.lista->longitud == 2 &&
              std::strcmp(esp.como.lista->datos[0].como.cadena, "<pad>") == 0 &&
              std::strcmp(esp.como.lista->datos[1].como.cadena, "<unk>") == 0,
          "especiales preservados tras cargar");
    LatValor ids_cargado =
        lat_tokenizador_codificar(cargado, lat_cadena("la niña <pad> canta <unk>"));
    CHECK(ids_de_tensor(ids_cargado) == ids_v,
          "codificar tras cargar da los mismos ids");
    LatValor dec = lat_tokenizador_decodificar(cargado, ids_cargado);
    CHECK(dec.tipo == LAT_CADENA &&
              std::strcmp(dec.como.cadena, "la niña <pad> canta <unk>") == 0,
          "decodificar tras cargar conserva el texto");

    // Guardar el recargado produce exactamente los mismos bytes.
    lat_tokenizador_guardar(cargado, lat_cadena(ruta2.c_str()));
    CHECK(leer_archivo(ruta2) == blob, "guardar(cargar(x)) es estable byte a byte");

    // Conservación en GC de los LatBytes cargados/entrenados: registrar como
    // raíces explícitas durante una recolección.
    LatValor* raices[2] = {&cargado, &tok};
    lat_raices_empujar(raices, 2);
    lat_recoger(lat_nulo());
    LatValor ids_post = lat_tokenizador_codificar(
        cargado, lat_cadena("la niña <unk>"));
    CHECK(ids_de_tensor(ids_post) ==
              ids_de_tensor(lat_tokenizador_codificar(
                  tok, lat_cadena("la niña <unk>"))),
          "estado sobrevive a lat_recoger");
    lat_raices_sacar();

    // Errores de E/S y tipos. Las rutas se precomputan fuera de las lambdas
    // para que longjmp (en lat_lanzar) no cruce temporales C++ con destructor:
    // con /Ob2 el marco de limpieza podria destruirlos dos veces.
    const std::string rutaNoExiste = directorio + "/_no_existe_tokenizador.ltok";
    const std::string rutaDirNoExiste = directorio + "/_dir_inexistente_xyz/t.ltok";
    probar_error([&] {
        lat_tokenizador_cargar(lat_cadena(rutaNoExiste.c_str()));
    }, "no se pudo abrir", "cargar archivo inexistente");
    probar_error([&] {
        lat_tokenizador_cargar(lat_numero(1));
    }, "cadena", "cargar ruta no cadena");
    probar_error([&] {
        lat_tokenizador_guardar(tok, lat_numero(1));
    }, "cadena", "guardar ruta no cadena");
    probar_error([&] {
        lat_tokenizador_guardar(lat_numero(1), lat_cadena(ruta.c_str()));
    }, "tokenizador", "guardar tokenizador invalido");
    probar_error([&] {
        lat_tokenizador_guardar(tok, lat_cadena(rutaDirNoExiste.c_str()));
    }, "no se pudo abrir", "guardar en directorio inexistente");

    // Archivos corruptos: cabecera, version, truncados y bytes extra.
    // Se escribe el archivo antes de cada prueba (fuera del lambda que lanza).
    const std::string corrupto = directorio + "/_test_corrupto.ltok";
    escribir_archivo(corrupto, "");
    probar_error([&] { lat_tokenizador_cargar(lat_cadena(corrupto.c_str())); },
                 "truncado", "archivo vacio");
    {
        std::string datos = "XXXX" + blob.substr(4);
        escribir_archivo(corrupto, datos);
        probar_error([&] { lat_tokenizador_cargar(lat_cadena(corrupto.c_str())); },
                     "firma", "firma invalida");
    }
    {
        std::string v2 = blob;
        v2[4] = 2;  // version 2 little-endian
        v2[5] = 0; v2[6] = 0; v2[7] = 0;
        escribir_archivo(corrupto, v2);
        probar_error([&] { lat_tokenizador_cargar(lat_cadena(corrupto.c_str())); },
                     "versi", "version no soportada");
    }
    {
        std::string datos = blob + "x";
        escribir_archivo(corrupto, datos);
        probar_error([&] { lat_tokenizador_cargar(lat_cadena(corrupto.c_str())); },
                     "sobrantes", "datos sobrantes al final");
    }
    for (size_t corte : {size_t(0), size_t(4), size_t(8), size_t(11),
                         size_t(12), size_t(16), size_t(100),
                         blob.size() / 2, blob.size() - 1}) {
        std::string truncado = blob.substr(0, corte);
        escribir_archivo(corrupto, truncado);
        probar_error([&] { lat_tokenizador_cargar(lat_cadena(corrupto.c_str())); },
                     "truncad", "archivo truncado");
    }
    // Token base alterado: id 65 debe contener el byte 65.
    {
        // Cabecera 12 bytes; cada token base ocupa 4 (len=1) + 1 byte.
        std::string bad = blob;
        size_t pos_byte65 = 12 + 65 * 5 + 4;
        bad[pos_byte65] = 'X';
        escribir_archivo(corrupto, bad);
        probar_error([&] { lat_tokenizador_cargar(lat_cadena(corrupto.c_str())); },
                     "token base", "token base corrupto");
    }
    // Longitud de token base distinta de 1.
    {
        std::string bad = blob;
        bad[12 + 4] = 2;  // len del token 0
        escribir_archivo(corrupto, bad);
        probar_error([&] { lat_tokenizador_cargar(lat_cadena(corrupto.c_str())); },
                     "token base", "longitud de token base corrupta");
    }
    // Version/vocab absurdo (n_vocab < 256 o gigante).
    {
        std::string bad = blob;
        bad[8] = (char)0xFF; bad[9] = 0; bad[10] = 0; bad[11] = 0;
        escribir_archivo(corrupto, bad);
        probar_error([&] { lat_tokenizador_cargar(lat_cadena(corrupto.c_str())); },
                     "vocabulario", "n_vocab corrupto");
    }
    // Estado LTOK manipulado pasado como tokenizador a las operaciones.
    LatValor falso = bytes_desde(std::vector<uint8_t>(blob.begin(), blob.end() - 1));
    probar_error([&] { lat_tokenizador_codificar(falso, lat_cadena("x")); },
                 "válido", "bytes LTOK corruptos como tokenizador");
    LatValor no_ltok = bytes_desde({'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h',
                                    'i', 'j', 'k', 'l'});
    probar_error([&] { lat_tokenizador_vocabulario(no_ltok); }, "firma",
                 "bytes arbitrarios como tokenizador");

    std::remove(ruta.c_str());
    std::remove(ruta2.c_str());
    std::remove(corrupto.c_str());
}

/* -------------------------------------------------------------------------
 * 5. Validación de ids, tipos y entradas
 * ---------------------------------------------------------------------- */
static void probar_errores_y_entradas() {
    LatValor tok = lat_tokenizador_entrenar(
        lat_cadena("hola mundo hola mundo"), lat_numero(280));

    // Acepta tensor i64 y lista de enteros.
    LatValor t64 = lat_tensor_desde_lista(
        lat_lista_de(3, lat_numero(104), lat_numero(105), lat_numero(33)),
        lat_cadena("i64"));
    LatValor d64 = lat_tokenizador_decodificar(tok, t64);
    CHECK(d64.tipo == LAT_CADENA && std::strcmp(d64.como.cadena, "hi!") == 0,
          "decodificar acepta tensor i64");
    LatValor lista = lat_lista_de(3, lat_numero(104), lat_numero(105),
                                  lat_numero(33));
    LatValor dl = lat_tokenizador_decodificar(tok, lista);
    CHECK(dl.tipo == LAT_CADENA && std::strcmp(dl.como.cadena, "hi!") == 0,
          "decodificar acepta lista de enteros");
    LatValor db = lat_tokenizador_decodificar_bytes(tok, lista);
    CHECK(db.tipo == LAT_BYTES && bytes_a_vector(db) ==
              std::vector<uint8_t>({'h', 'i', '!'}),
          "decodificar_bytes acepta lista");

    // Índice inválido en tensor: fuera de rango, negativo (i32).
    LatValor malo = lat_lista_de(1, lat_numero(999));
    probar_error([&] { lat_tokenizador_decodificar(tok, malo); },
                 "fuera de rango", "id fuera de rango en lista");
    LatValor neg = lat_lista_de(1, lat_numero(-1));
    probar_error([&] { lat_tokenizador_decodificar(tok, neg); },
                 "fuera de rango", "id negativo en lista");
    LatValor frac = lat_lista_de(1, lat_numero(1.5));
    probar_error([&] { lat_tokenizador_decodificar(tok, frac); },
                 "entero", "id fraccionario en lista");
    LatValor strlist = lat_lista_de(1, lat_cadena("1"));
    probar_error([&] { lat_tokenizador_decodificar(tok, strlist); },
                 "entero", "id no numerico en lista");
    LatValor tf = lat_tensor_desde_lista(
        lat_lista_de(1, lat_numero(1)), lat_cadena("f32"));
    probar_error([&] { lat_tokenizador_decodificar(tok, tf); },
                 "i32 o i64", "tensor f32 rechazado");
    LatValor ti32malo = lat_tensor_desde_lista(
        lat_lista_de(2, lat_numero(1), lat_numero(-5)), lat_cadena("i32"));
    probar_error([&] { lat_tokenizador_decodificar(tok, ti32malo); },
                 "fuera de rango", "id negativo en tensor i32");
    probar_error([&] { lat_tokenizador_decodificar(tok, lat_numero(1)); },
                 "tensor i32/i64 o una lista", "decodificar tipo invalido");

    // Tipos inválidos en codificar / fronteras.
    probar_error([&] { lat_tokenizador_codificar(tok, lat_numero(5)); },
                 "cadena o bytes", "codificar texto no cadena");
    probar_error([&] { lat_tokenizador_codificar(lat_numero(5), lat_cadena("x")); },
                 "tokenizador", "codificar tokenizador invalido");
    probar_error([&] { lat_tokenizador_codificar_bytes(tok, lat_cadena("x")); },
                 "bytes", "codificar_bytes exige LAT_BYTES");
    probar_error([&] { lat_tokenizador_decodificar_bytes(tok, lat_numero(5)); },
                 "tensor i32/i64 o una lista",
                 "decodificar_bytes tipo invalido");
    probar_error([&] { lat_tokenizador_vocabulario(lat_numero(1)); },
                 "tokenizador", "vocabulario tipo invalido");
    probar_error([&] { lat_tokenizador_tokens_especiales(lat_cadena("x")); },
                 "tokenizador", "tokens_especiales tipo invalido");
}

int main(int argc, char* argv[]) {
    if (argc < 3) {
        std::cerr << "Uso: " << argv[0] << " <datos_dir> <tmp_dir>\n";
        return 2;
    }
    const std::string datos_dir = argv[1];
    const std::string tmp_dir = argv[2];
    const std::string corpus = leer_archivo(datos_dir + "/corpus_es.txt");
    if (corpus.empty()) {
        std::cerr << "No se pudo leer el corpus fixture en " << datos_dir << "\n";
        return 2;
    }

    probar_nuevo_y_roundtrip();
    limpiar();
    probar_entrenamiento(corpus);
    limpiar();
    probar_especiales();
    limpiar();
    probar_serializacion(tmp_dir, corpus);
    limpiar();
    probar_errores_y_entradas();
    limpiar();

    if (g_fallos == 0) {
        std::cout << "test_lib_tokenizador: " << g_checks
                  << " comprobaciones OK\n";
        return 0;
    }
    std::cerr << "test_lib_tokenizador: " << g_fallos << " fallos de "
              << g_checks << " comprobaciones\n";
    return 1;
}
