/* latino.h
 *
 * Biblioteca de soporte (runtime) para los programas Latino transpilados a C.
 * Define el tipo dinámico LatValor y las operaciones que el código generado por
 * el compilador (Fase 5) utiliza.
 *
 * Fase 19: El runtime incorporó conteo de referencias para cadenas, listas y
 * diccionarios; PLAN_PERF conserva esas APIs para las bajas internas y las
 * pruebas, pero el ciclo de vida del código generado se gestiona con el
 * registro global de bloques y el barrido desde raíces descrito más abajo.
 * lat_valor_retener no se usa en el código generado: no mezclar su propiedad
 * con el barrido (este último ignora refs).
 */

#ifndef LATINO_H
#define LATINO_H

#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    LAT_NULO,
    LAT_LOGICO,
    LAT_NUMERO,
    LAT_CADENA,
    LAT_LISTA,
    LAT_DICCIONARIO,
    LAT_OBJETO,
    LAT_FUNCION,
    LAT_MODULO,
    LAT_PUNTERO, /* PLAN_FFI.md (F3): puntero nativo opaco (void*) */
    LAT_ENUM,    /* Enumerador: valor entero con nombre */
    LAT_RANGO,   /* Rango entero lazy (no materializa sus elementos). */
    LAT_ARREGLO, /* Arreglo de tamaño fijo tipado (estilo C#). */
    LAT_BYTES,   /* PLAN_IA.md (IA2): buffer binario con longitud arbitraria. */
    LAT_TENSOR   /* PLAN_IA.md (IA3): tensor numérico con buffer contiguo/vista. */
} LatTipo;

typedef struct LatValor LatValor;
typedef struct LatLista LatLista;
typedef struct LatDic LatDic;
typedef struct LatObjeto LatObjeto;
typedef struct LatModulo LatModulo;
typedef struct LatArreglo LatArreglo;
typedef struct LatBytes LatBytes;
typedef struct LatTensor LatTensor;
typedef struct {
    double inicio;
    double fin;
    double paso;
} LatRango;

/* Enumerador: tipo + miembro + valor. Se declara completo antes de LatValor
 * porque el struct LatValor contiene un puntero a LatEnum y el runtime
 * accede a sus campos (tipo, miembro, valor). */
typedef struct LatEnum {
    const char* tipo;    /* nombre del enumerador, p.ej. "DiasDeLaSemana" */
    const char* miembro; /* nombre del miembro, p.ej. "Lunes" */
    double valor;        /* valor entero */
} LatEnum;

typedef LatValor (*LatFnModulo)(int nargs, LatValor* args);
typedef void (*LatFnLLVM)(LatValor* resultado, int nargs, LatValor* args);

struct LatValor {
    LatTipo tipo;
    union {
        int logico;
        double numero;
        char* cadena;
        LatLista* lista;
        LatDic* dic;
        LatObjeto* objeto;
        LatFnModulo funcion;
        LatModulo* modulo;
        void* puntero;  /* PLAN_FFI.md (F3): opaco, sin ref-conteo */
        LatRango rango;
        LatArreglo* arreglo;
        LatBytes* bytes; /* PLAN_IA.md (IA2): buffer binario */
        LatTensor* tensor; /* PLAN_IA.md (IA3): tensor numérico */
        LatEnum* enu;   /* Enumerador: tipo + miembro + valor (cadenas estaticas) */
    } como;
};

/* Tipo función exportada por módulos dinámicos:
 *   LatValor mi_funcion(int nargs, LatValor* args)
 */

struct LatModulo {
    void* handle;  /* LoadLibrary / dlopen handle */
};

struct LatLista {
    size_t refs;      /* Fase 19: contador de referencias */
    LatValor* datos;
    size_t longitud;
    size_t capacidad;
};

/* Arreglo de tamaño fijo tipado (estilo C#). tipo_elemento guarda el LatTipo
 * esperado para cada elemento; clase_elemento se usa cuando tipo_elemento es
 * LAT_OBJETO. longitud es fija: no hay append ni redimensionado. */
struct LatArreglo {
    size_t refs;
    LatValor* datos;
    size_t longitud;
    int tipo_elemento;
    char* clase_elemento;
};

/* PLAN_IA.md (IA2): buffer de bytes de longitud arbitraria. Cada instancia es
 * un único bloque registrado en el GC (LAT_BLOQUE_BYTES); el buffer crudo
 * `datos` nunca se registra ni se escanea. `propietario` indica quién libera
 * el buffer: LAT_BYTES_MALLOC (reservado con lat_memoria_alineada_reservar,
 * alineado a 64 bytes), LAT_BYTES_MMAP (vista mapeada de archivo, de solo
 * lectura) o LAT_BYTES_PRESTADO (vista sobre otro LatBytes o préstamo
 * externo, nunca libera datos ajenos). Las vistas guardan en `origen` el
 * bloque dueño, que marcar_valor mantiene vivo recursivamente. */
typedef enum {
    LAT_BYTES_PRESTADO = 0,
    LAT_BYTES_MALLOC = 1,
    LAT_BYTES_MMAP = 2
} LatBytesPropietario;

struct LatBytes {
    size_t refs;
    uint8_t* datos;
    size_t longitud;
    int propietario;         /* LatBytesPropietario */
    struct LatBytes* origen; /* vista: dueño que mantiene vivo el buffer */
    void* mapeo;             /* base mapeada (mmap/MapViewOfFile) si es dueño */
    size_t longitud_mapeo;   /* longitud a desmapear (munmap en Unix) */
};

/* PLAN_IA.md (IA3): tipo escalar de un tensor. f32/f64 soportan aritmética y
 * matmul; i32/i64 se usan para tokens, máscaras e índices. */
typedef enum {
    LAT_TENSOR_F32 = 0,
    LAT_TENSOR_F64 = 1,
    LAT_TENSOR_I32 = 2,
    LAT_TENSOR_I64 = 3
} LatTensorTipo;

/* Tensor numérico: cada instancia es un único bloque registrado en el GC
 * (LAT_BLOQUE_TENSOR). El buffer crudo (alineado a 64 bytes, fuera del GC)
 * pertenece solo al tensor propietario (`propietario != NULL`); las vistas
 * (rebanar/remodelar/transponer/aplanar) guardan en `base` al dueño y
 * comparten sus datos con `desplazamiento` y `pasos` en elementos. marcar_valor
 * marca recursivamente `base`; liberar_bloque_shallow solo libera el buffer si
 * este tensor es el propietario. `forma`/`pasos` son arreglos de `grado`
 * elementos (pueden ser NULL cuando grado == 0, tensor escalar). */
struct LatTensor {
    size_t refs;
    int tipo;               /* LatTensorTipo */
    size_t grado;
    size_t* forma;
    size_t* pasos;          /* en elementos, no en bytes */
    size_t desplazamiento;  /* en elementos desde `datos` */
    void* datos;            /* buffer base del dueño */
    void* propietario;      /* buffer propio alineado, o NULL si es vista */
    struct LatTensor* base; /* vista: dueño que mantiene vivo el buffer */
    size_t bytes;           /* bytes del buffer propiedad (0 si es vista) */
};

struct LatDic {
    size_t refs;      /* Fase 19: contador de referencias */
    char** claves;
    LatValor* valores;
    size_t longitud;
    size_t capacidad;
};

/* --- Constructores --- */
LatValor lat_nulo(void);
LatValor lat_logico(int b);
LatValor lat_numero(double n);
LatValor lat_cadena(const char* s);
/* PLAN_IA.md (IA2): crea una cadena con exactamente `largo` bytes copiados
 * literalmente (sin interpretar secuencias de escape). El bloque resultante
 * añade un NUL final por compatibilidad con el resto del runtime. */
LatValor lat_cadena_desde_bytes(const void* datos, size_t largo);
LatValor lat_lista_de(size_t n, ...);            /* n elementos LatValor */
LatValor lat_dic_de(size_t n, ...);              /* n pares: clave, valor (ambos LatValor) */
LatValor lat_lista_de_args(size_t n, const LatValor* args);
LatValor lat_dic_de_args(size_t n, const LatValor* args);

/* PLAN_FFI.md (F3): puntero nativo opaco devuelto/recibido por una función
 * "externo" (p.ej. malloc, un handle de Win32). No es indexable ni legible
 * desde Latino; solo se puede pasar de una llamada FFI a otra o compararse
 * contra "nulo" (== / != -- ver son_iguales en latino.c). Sin ref-conteo:
 * el ciclo de vida de la memoria que apunta es responsabilidad del
 * programador, igual que en un "unsafe" de Rust. */
LatValor lat_puntero(void* p);

/* Rango entero lazy: lat_rango recibe 1-3 LatValor empaquetados en args. */
LatValor lat_rango(size_t nargs, const LatValor* args);
LatValor lat_rango_inicio(LatValor rango);
int lat_rango_contiene(LatValor rango, LatValor actual);
LatValor lat_rango_siguiente(LatValor rango, LatValor actual);

/* --- Arreglos fijos tipados (estilo C#) --- */
LatValor lat_arreglo_nuevo(size_t longitud, int tipo_elemento, const char* clase_elemento);
LatValor lat_arreglo_de(size_t n, int tipo_elemento, const char* clase_elemento, ...);
LatValor lat_arreglo_de_args(size_t n, int tipo_elemento, const char* clase_elemento,
                             const LatValor* args);
/* Multidimensional: dims[0] es la dimensión más externa. tipo_elemento/clase_elemento
 * describen el elemento hoja. */
LatValor lat_arreglo_nuevo_multi(size_t ndims, const size_t* dims, int tipo_elemento_hoja,
                                 const char* clase_elemento_hoja);
LatValor lat_longitud(LatValor v);

/* --- Objetos (POO) --- */
/* Nota: API mínima para soporte POO en el runtime. El compilador usará estas
 * funciones para crear instancias, leer/escribir campos y registrar métodos.
 */
LatValor lat_obj_nuevo(const char* clase);
LatValor lat_obj_get(LatValor objeto, const char* nombre);
LatValor lat_obj_get_seguro(LatValor objeto, const char* nombre);
void     lat_obj_set(LatValor objeto, const char* nombre, LatValor valor);
void     lat_obj_set_metodo(LatValor objeto, const char* nombre, LatValor fn);
LatValor lat_obj_llamar_metodo(LatValor objeto, const char* nombre, int nargs, ...);
LatValor lat_obj_llamar_metodo_args(LatValor objeto, const char* nombre, int nargs,
                                    const LatValor* args);
LatValor lat_obj_llamar_metodo_llvm_args(LatValor objeto, const char* nombre, int nargs,
                                         const LatValor* args);
LatValor lat_funcion_nueva(LatFnModulo fn);
LatValor lat_funcion_nueva_llvm(LatFnLLVM fn);
LatValor lat_llamar_funcion_llvm_args(LatValor fn, int nargs, LatValor* args);
/* Invoca un valor de tipo función (LAT_FUNCION). Si 'fn' no es invocable
 * devuelve lat_nulo(). Se usa para llamar funciones anónimas o cualquier
 * valor funcion almacenado en una variable, lista, etc. */
LatValor lat_llamar_funcion(LatValor fn, int nargs, LatValor* args);
void     lat_obj_set_clase(LatValor objeto, const char* clase);
int      lat_obj_es_instancia(LatValor objeto, const char* clase);

/* --- Excepciones (input/PLAN_EXCEPCIONES.md) --- */
/* Contexto de salto no local para lanzar/atrapar. El código generado emite
 * setjmp directamente (no vía función) para que longjmp desde lat_lanzar()
 * restaure el marco correcto (ver nota en PLAN_EXCEPCIONES.md). */
extern jmp_buf g_excepcion_buf[32];
extern int g_excepcion_tope;

/* Empuja un contexto de salto (incrementa el tope) y retorna el índice.
 * El código generado debe llamar a setjmp(g_excepcion_buf[idx]) directamente. */
int  lat_intentar_push(void);
/* Saca el contexto de salto del tope de la pila. */
void lat_intentar_pop(void);
/* Obtiene el valor de excepción lanzado por lat_lanzar(). */
LatValor lat_obtener_excepcion(void);
/* Lanza una excepción: guarda el valor y salta al contexto de intento más
 * reciente. Si no hay intento activo, termina el programa (o recupera el
 * control si hay una barrera REPL activa, ver PLAN_REPL.md). */
void lat_lanzar(LatValor valor);

/* PLAN_IA.md (IA1): lanza una excepción cuyo valor es una cadena formateada.
 * `formato` usa la sintaxis de printf y el mensaje se construye sin procesar
 * secuencias de escape (a diferencia de lat_cadena). El buffer temporal se
 * libera antes de llamar a lat_lanzar; el valor lanzado es un bloque cadena
 * normal del runtime (registrado en el GC y capturable con intentar/atrapar).
 *
 * Contrato para librerías nativas de IA: validar y liberar cualquier recurso
 * nativo temporal ANTES de llamar aquí; nunca usar abort()/exit() para
 * errores recuperables. Los hilos trabajadores nativos no pueden llamar a
 * esta función (ni tocar LatValor/GC): solo operan sobre buffers crudos. */
void lat_lanzar_error(const char *formato, ...);

/* --- Barrera de recuperación del REPL (input/PLAN_REPL.md, D5) --- */
/* Un error fatal del runtime (lat_error, división entre cero, lanzar sin
 * atrapar, chequeo de tipo, índice inválido, ...) termina hoy el proceso con
 * exit(1). El REPL instala una barrera antes de ejecutar cada celda para que
 * ese error se convierta en un longjmp a su propio marco y la sesión siga
 * viva. Sin barrera, todas estas funciones conservan el comportamiento
 * histórico (mensajes idénticos y exit(1)).
 *
 * Uso por el host (nunca por el código generado):
 *   lat_repl_entrar();
 *   if (setjmp(*lat_repl_buffer()) == 0) {
 *       fnCelda();
 *       lat_repl_salir();
 *   } else {
 *       lat_repl_restaurar();
 *   }
 */
void lat_repl_entrar(void);      /* snapshot de raíces/temporales/excepciones */
jmp_buf *lat_repl_buffer(void);  /* buffer TLS donde el host hace setjmp */
void lat_repl_salir(void);       /* éxito: desactiva la barrera */
void lat_repl_restaurar(void);   /* tras longjmp: desenrolla raíces/temporales */
int  lat_repl_activo(void);      /* 0 en el hilo principal sin barrera y en hilos */

/* Imprime "Error de ejecución: <mensaje>" y recupera/termina. */
void lat_fatal(const char *mensaje);
/* Para los sitios que ya imprimieron su propio mensaje: longjmp si hay una
 * barrera activa, exit(1) si no. No imprime nada. */
void lat_repl_recuperar(void);

#ifdef _WIN32
/* La celda JIT se ejecuta en una fibra porque MSVC no puede hacer longjmp
 * seguro desde un marco generado por LLVM. */
void lat_repl_instalar_fibra(void *fibraHost);
#endif

/* --- Aritmética --- */
LatValor lat_sumar(LatValor a, LatValor b);
LatValor lat_restar(LatValor a, LatValor b);
LatValor lat_multiplicar(LatValor a, LatValor b);
LatValor lat_dividir(LatValor a, LatValor b);
LatValor lat_modulo(LatValor a, LatValor b);
LatValor lat_potencia(LatValor a, LatValor b);
LatValor lat_negar(LatValor a);

/* --- Concatenación --- */
LatValor lat_concatenar(LatValor a, LatValor b);

/* --- Relacionales y lógicos (devuelven un LatValor lógico) --- */
LatValor lat_igual(LatValor a, LatValor b);
LatValor lat_distinto(LatValor a, LatValor b);
LatValor lat_menor(LatValor a, LatValor b);
LatValor lat_mayor(LatValor a, LatValor b);
LatValor lat_menor_igual(LatValor a, LatValor b);
LatValor lat_mayor_igual(LatValor a, LatValor b);
LatValor lat_y(LatValor a, LatValor b);
LatValor lat_o(LatValor a, LatValor b);
LatValor lat_coincide(LatValor a, LatValor b);   /* ~= : coincidencia de patrón (rx_match en latino.c, motor de RegEx propio) */

int lat_es_verdadero(LatValor v);

/* --- Indexación / acceso --- */
LatValor lat_obtener_indice(LatValor cont, LatValor indice);
LatValor lat_obtener_miembro(LatValor cont, LatValor indice);
void lat_asignar_indice(LatValor cont, LatValor indice, LatValor valor);
/* Desempaqueta el i-ésimo valor de retorno de una función (estilo Go).
 * Si 'resultado' es una lista, devuelve datos[indice] (o lat_nulo si está
 * fuera de rango). Si no es lista, devuelve resultado cuando indice == 0 y
 * lat_nulo en cualquier otro índice. */
LatValor lat_desempaquetar_elem(LatValor resultado, size_t indice);

/* --- Conversión a cadena (devuelve memoria en el heap) --- */
char* lat_a_cadena(LatValor v);

/* --- Funciones incorporadas --- */
LatValor lat_escribir(LatValor v);   /* imprime y añade salto de línea */
LatValor lat_imprimir(LatValor v);   /* imprime y añade salto de línea */
LatValor lat_acadena(LatValor v);
LatValor lat_alogico(LatValor v);
LatValor lat_anumero(LatValor v);
LatValor lat_leer(void);
LatValor lat_tipo(LatValor v);
void lat_imprimirf(size_t n, ...);
void lat_imprimirf_args(size_t n, const LatValor* args);
LatValor lat_limpiar(void);
LatValor lat_error(LatValor v);
LatValor lat_incluir(LatValor v);
/* PLAN_MACROS.md: reloj monotónico en nanosegundos, usado por @tiempo. */
LatValor lat_tiempo_ns(void);

/* --- Enumeradores ----------------------------------------------------------
 * Un valor de enumerador (LAT_ENUM) consta de:
 *   - tipo: nombre del enumerador (p.ej. "DiasDeLaSemana")
 *   - miembro: nombre del miembro (p.ej. "Lunes")
 *   - valor: valor entero (double)
 *
 * lat_enum_agregar_miembro registra un miembro de un enumerador (llamado
 * desde el codigo generado al inicio de main). lat_enum_obtener busca un
 * miembro por (tipo, miembro) y lat_enum_valores devuelve la lista de todos
 * los miembros de un enumerador. Las cadenas de tipo/miembro apuntan a
 * literales estaticos del programa generado (registrados en memoria estatica),
 * nunca se liberan, por lo que un LAT_ENUM no requiere rastreo del
 * recolector de bloques.
 */
LatValor lat_enum_agregar_miembro(const char* tipo, const char* miembro, double valor);
LatValor lat_enum_obtener(const char* tipo, const char* miembro);
LatValor lat_enum_valores(const char* tipo);
int lat_es_enum(LatValor v);

/* --- Gestión de memoria por conteo de referencias (Fase 19) ---
 * APIs heredadas: lat_valor_liberar se usa en las bajas internas del runtime
 * y en pruebas; lat_valor_retener queda por compatibilidad de ABI y no debe
 * combinarse con el barrido de PLAN_PERF (que ignora el contador). */
/* Incrementa el contador del valor heap; devuelve el mismo valor. */
LatValor lat_valor_retener(LatValor v);
/* Decrementa el contador; libera la memoria cuando llega a cero. */
void     lat_valor_liberar(LatValor v);

/* --- PLAN_HILOS: cerrojos y manejar de hilo ------------------------
 * `lat_hilo_crear` devuelve un LAT_PUNTERO opaco. La función `fn` debe tener
 * la firma `void* (*)(void*)` (pthread/qthreads) y recibe un `LatHiloArgs*`
 * con la copia privada de los argumentos. Los cerrojos se crean con
 * lat_hilo_cerrojo();
 * lat_hilo_entrar/salir son anidables sobre el mismo cerrojo desde un mismo
 * hilo (como lock/Monitor de C#).
 */
typedef void* (*LatFnHilo)(void*);
typedef struct {
    LatFnHilo fn;
    size_t nargs;
    LatValor* args;
} LatHiloArgs;

LatValor lat_hilo_crear(LatFnHilo fn, LatHiloArgs args);
void lat_hilo_iniciar(LatValor hilo);
void lat_hilo_esperar(LatValor hilo);
void lat_hilo_dormir(double segundos);
/* Libera los recursos TLS del hilo que abandona el código Latino (arreglo de
 * temporales). Lo llama el trampolín al terminar; también lo usa lat_liberar_todo
 * para el hilo principal. */
void lat_hilo_liberar_recursos(void);
LatValor lat_hilo_cerrojo(void);
void lat_hilo_entrar(LatValor cerrojo);
void lat_hilo_salir(LatValor cerrojo);
void lat_hilo_cerrojo_liberar(LatValor cerrojo);

/* --- PLAN_PERF: registro global y recolección por raíces -------------
 * El runtime registra aquí todo bloque heap que posee un LatValor. El código
 * generado publica las celdas que siguen vivas (variables, parámetros y
 * temporales de ámbito) y llama a lat_recoger al final de cada sentencia y
 * antes de cada retorno. Los bloques inalcanzables se liberan de forma
 * determinista; los supervivientes se liberan en lat_liberar_todo (atexit).
 *
 * No se registran LAT_RANGO (valor por copia), LAT_FUNCION (puntero a código)
 * ni LAT_PUNTERO (memoria FFI, propiedad del programador). LAT_MODULO se
 * registra solo para liberar el struct; el handle dlopen/LoadLibrary no se
 * cierra automáticamente.
 *
 * Con hilos (PLAN_HILOS.md), la pila de marcos y los temporales son propios
 * de cada hilo (TLS) y el registro global de bloques está protegido por un
 * mutex. `lat_recoger` solo barre cuando no hay otro hilo Latino activo, para
 * no liberar raíces que otro hilo todavía está usando. Cada marco guarda un
 * puntero al array de celdas que el código generado mantiene vivo mientras la
 * función está en la pila.
 */
typedef enum {
    LAT_BLOQUE_CADENA,
    LAT_BLOQUE_LISTA,
    LAT_BLOQUE_DIC,
    LAT_BLOQUE_OBJETO,
    LAT_BLOQUE_MODULO,
    LAT_BLOQUE_ARREGLO,
    LAT_BLOQUE_BYTES,  /* PLAN_IA.md (IA2): LatBytes + buffer crudo propio */
    LAT_BLOQUE_TENSOR  /* PLAN_IA.md (IA3): LatTensor + buffer crudo propio */
} LatBloqueTipo;

/* --- PLAN_IA.md (IA1): helpers reutilizables para librerías nativas ---
 * Validación en la frontera, memoria alineada y registro de bloques nuevos.
 * Las librerías de IA (binario, tensor, ...) los usan para no duplicar el
 * patrón de validación/registro ni asumir la representación de g_registro. */

/* Alineación mínima de los buffers de datos (bytes): 64. */
#define LAT_ALINEACION_MEMORIA ((size_t)64)

/* Valida que `v` sea un número finito, no negativo, sin parte fraccionaria y
 * representable en size_t. Si no, lanza una excepción capturable cuyo mensaje
 * incluye `contexto` (p. ej. "tensor.crear"). */
size_t lat_numero_a_tamanio(LatValor v, const char *contexto);

/* Multiplica a*b con detección de desbordamiento de size_t. Si desborda,
 * lanza una excepción capturable cuyo mensaje incluye `contexto`. */
size_t lat_tamanio_multiplicar(size_t a, size_t b, const char *contexto);

/* Asignador alineado a LAT_ALINEACION_MEMORIA (64 bytes), simétrico entre
 * plataformas (_aligned_malloc/_aligned_free en Windows, posix_memalign/free
 * en Unix). Devuelve NULL si no hay memoria; un tamaño 0 reserva un bloque
 * mínimo válido. La memoria devuelta no está inicializada. */
void* lat_memoria_alineada_reservar(size_t bytes);
void  lat_memoria_alineada_liberar(void* ptr);

/* Reserva un bloque a cero y lo registra en el GC con `tipo`. Es el punto de
 * entrada para los bloques nuevos de IA (IA2/IA3 agregarán sus LatBloqueTipo
 * y sus casos en liberar_bloque_shallow/marcar_valor). Devuelve NULL si no
 * hay memoria. */
void* lat_bloque_nuevo(size_t bytes, LatBloqueTipo tipo);

void lat_registro_registrar(void* ptr, LatBloqueTipo tipo);
void lat_registro_dar_de_baja(void* ptr);
/* Solo para diagnóstico/pruebas: número de bloques vivos en el registro. */
size_t lat_registro_cantidad(void);

void lat_raices_empujar(LatValor** raices, size_t cantidad);
void lat_raices_empujar_temporal(LatValor* celda);
void lat_raices_sacar_temporal(void);
void lat_raices_sacar(void);

/* 'extra' es una referencia poseída por la sentencia que se está cerrando
 * (normalmente el valor de un retorno). Puede ser lat_nulo(). */
void lat_recoger(LatValor extra);

/* Red de seguridad instalada con atexit; idempotente. */
void lat_liberar_todo(void);

/* --- Fase 26: argumentos de línea de comandos --- */
extern int   lat_argc;
extern char **lat_argv;
void lat_set_args(int argc, char **argv);

/* --- Tipado gradual: verificación de tipo en asignación/parámetro ---
 * Verifica que v.tipo == tipo_esperado (valor LatTipo).
 * Si no coincide, imprime un mensaje de error a stderr y termina con exit(1).
 * Devuelve v sin modificarlo si la verificación pasa.
 * nombre_var y linea se usan solo para el mensaje de error.
 */
LatValor lat_verificar_tipo(LatValor v, int tipo_esperado,
                             const char *nombre_var, int linea);

/* --- FFI con C (PLAN_FFI.md): verificación dinámica de marshalling ---
 * Usada por el código generado para una llamada a una función "externo"
 * cuando el compilador no pudo verificar en compilación el tipo de un
 * argumento (ver AnalizadorSemantico, F4). tipo_esperado es el LatTipo que
 * le corresponde al TipoFFI declarado en la firma (LAT_NUMERO para
 * numero/entero-N/natural-N -- el ancho exacto se aplica al convertir a C,
 * no aquí -- LAT_LOGICO, LAT_CADENA o LAT_PUNTERO). Si no coincide, imprime
 * un mensaje de error a stderr y termina con exit(1); si coincide, devuelve
 * v sin modificar. nombre_fn e indice_arg (basado en 1) son solo para el
 * mensaje de error.
 */
LatValor lat_ffi_verificar_tipo(LatValor v, int tipo_esperado,
                                 const char *nombre_fn, int indice_arg);

/* --- Backend LLVM: verificación de ABI (Fase L2 de input/PLAN_LLVM.md) ---
 * GeneradorLLVM deriva el tamaño, la alineación y el offset del campo
 * 'tipo' de LatValor a partir de generated/runtime_abi.ll (generado por
 * Clang) y los incrusta como constantes en el 'main' de cada programa
 * compilado con --backend=llvm. lat_abi_verificar() comprueba en runtime
 * que ese ABI derivado por Clang coincide con el que usó el compilador de C
 * que construyó ESTE runtime.c (pueden ser toolchains distintos). Si no
 * coinciden, termina con un mensaje claro en vez de corromper memoria en
 * silencio.
 */
void lat_abi_verificar(size_t tam_esperado, size_t alineacion_esperada,
                        size_t offset_tipo_esperado);

#endif /* LATINO_H */
