/* abi_probe.c — sondeo de ABI para el backend LLVM (Fase L2 de input/PLAN_LLVM.md).
 *
 * Este archivo no se enlaza ni se ejecuta nunca. Su único propósito es
 * dejar que Clang (el mismo compilador que se usa para construir el backend
 * LLVM) materialice el layout real de `LatValor` y las firmas de las
 * funciones del runtime, para que `GeneradorLLVM` las importe desde el IR
 * resultante (generated/runtime_abi.ll) en vez de reconstruirlas a mano.
 * Reconstruirlas a mano es exactamente el riesgo que este mecanismo evita:
 * la clasificación ABI de `LatValor` (un struct de 16 bytes pasado/devuelto
 * por valor) difiere entre Windows x64 y SysV x86-64, y un desajuste entre
 * lo que asume el generador y lo que espera el `.c` real compilado corrompe
 * memoria en silencio.
 *
 * Build: ver el `add_custom_command` en CMakeLists.txt que invoca a Clang
 * con `-S -emit-llvm -target <triple-real>` sobre este archivo.
 */

#include "latino.h"
#include "libs/archivo.h"
#include "libs/binario.h"
#include "libs/cadena.h"
#include "libs/dic.h"
#include "libs/hilos.h"
#include "libs/ia.h"
#include "libs/lista.h"
#include "libs/mate.h"
#include "libs/paquete.h"
#include "libs/serializacion.h"
#include "libs/sis.h"
#include "libs/tensor.h"
#include "libs/tokenizador.h"

/* Función identidad: fuerza a Clang a materializar el layout completo de
 * LatValor (parámetro y valor de retorno por valor), no solo declararlo. */
LatValor lat_valor_layout_probe(LatValor v) {
    return v;
}

/* Materializa en el ABI importado el símbolo nativo que implementa setjmp
 * y el layout exportado de g_excepcion_buf. */
int lat_abi_probe_setjmp(int indice) {
    return setjmp(g_excepcion_buf[indice]);
}

/* Referencia (sin llamar) todas las funciones del runtime para forzar a
 * Clang a emitir un 'declare' de cada una en el IR resultante — un simple
 * #include no genera 'declare' para símbolos que nunca se referencian. */
void lat_abi_referenciar_todo(void) {
    (void)lat_a_cadena;
    (void)lat_abi_verificar;
    (void)lat_acadena;
    (void)lat_alogico;
    (void)lat_anumero;
    (void)lat_archivo_anexar;
    (void)lat_archivo_borrar;
    (void)lat_archivo_crear;
    (void)lat_archivo_duplicar;
    (void)lat_archivo_ejecutar;
    (void)lat_archivo_eliminar;
    (void)lat_archivo_escribir;
    (void)lat_archivo_existe;
    (void)lat_archivo_leer;
    (void)lat_archivo_lineas;
    (void)lat_archivo_listar;
    (void)lat_archivo_renombrar;
    (void)lat_archivo_tamanio;
    (void)lat_binario_a_cadena;
    (void)lat_binario_copiar;
    (void)lat_binario_crear;
    (void)lat_binario_desde_cadena;
    (void)lat_binario_direccion;
    (void)lat_binario_escribir;
    (void)lat_binario_escribir_f32;
    (void)lat_binario_escribir_f64;
    (void)lat_binario_escribir_i32;
    (void)lat_binario_escribir_i64;
    (void)lat_binario_escribir_u16;
    (void)lat_binario_escribir_u32;
    (void)lat_binario_escribir_u64;
    (void)lat_binario_escribir_u8;
    (void)lat_binario_leer;
    (void)lat_binario_leer_f32;
    (void)lat_binario_leer_f64;
    (void)lat_binario_leer_i32;
    (void)lat_binario_leer_i64;
    (void)lat_binario_leer_u16;
    (void)lat_binario_leer_u32;
    (void)lat_binario_leer_u64;
    (void)lat_binario_leer_u8;
    (void)lat_binario_mapear;
    (void)lat_binario_rebanar;
    (void)lat_binario_tamanio;
    (void)lat_asignar_indice;
    (void)lat_cadena;
    (void)lat_cadena_desde_bytes;
    (void)lat_cadena_ascii_letras;
    (void)lat_cadena_ascii_mayusculas;
    (void)lat_cadena_ascii_minusculas;
    (void)lat_cadena_bytes;
    (void)lat_cadena_capitalizar;
    (void)lat_cadena_char;
    (void)lat_cadena_comparar;
    (void)lat_cadena_concatenar;
    (void)lat_cadena_contar;
    (void)lat_cadena_contiene;
    (void)lat_cadena_digitos;
    (void)lat_cadena_digitos_hex;
    (void)lat_cadena_digitos_oct;
    (void)lat_cadena_encontrar;
    (void)lat_cadena_es_alfa;
    (void)lat_cadena_es_espacio;
    (void)lat_cadena_es_igual;
    (void)lat_cadena_es_numerico;
    (void)lat_cadena_espacios_blancos;
    (void)lat_cadena_esta_vacia;
    (void)lat_cadena_formatear;
    (void)lat_cadena_formato;
    (void)lat_cadena_formato_args;
    (void)lat_cadena_imprimibles;
    (void)lat_cadena_indice;
    (void)lat_cadena_inicia_con;
    (void)lat_cadena_insertar;
    (void)lat_cadena_invertir;
    (void)lat_cadena_longitud;
    (void)lat_cadena_mayusculas;
    (void)lat_cadena_minusculas;
    (void)lat_cadena_palabras_capital;
    (void)lat_cadena_plantilla_sustituir;
    (void)lat_cadena_plantilla_sustituir_seguro;
    (void)lat_cadena_puntuacion;
    (void)lat_cadena_recortar;
    (void)lat_cadena_recortar_der;
    (void)lat_cadena_recortar_izq;
    (void)lat_cadena_reemplazar;
    (void)lat_cadena_regex;
    (void)lat_cadena_regexl;
    (void)lat_cadena_rellenar_derecha;
    (void)lat_cadena_rellenar_izquierda;
    (void)lat_cadena_separar;
    (void)lat_cadena_subcadena;
    (void)lat_cadena_termina_con;
    (void)lat_cadena_titulo;
    (void)lat_cadena_ultimo_indice;
    (void)lat_coincide;
    (void)lat_concatenar;
    (void)lat_dic_actualizar;
    (void)lat_dic_combinar;
    (void)lat_dic_contiene;
    (void)lat_dic_copiar;
    (void)lat_dic_de;
    (void)lat_dic_de_args;
    (void)lat_dic_elementos;
    (void)lat_dic_eliminar;
    (void)lat_dic_llaves;
    (void)lat_dic_longitud;
    (void)lat_dic_valores;
    (void)lat_dic_vals;
    (void)lat_distinto;
    (void)lat_desempaquetar_elem;
    (void)lat_dividir;
    (void)lat_error;
    (void)lat_enum_agregar_miembro;
    (void)lat_enum_obtener;
    (void)lat_enum_valores;
    (void)lat_es_enum;
    (void)lat_es_verdadero;
    (void)lat_escribir;
    (void)lat_hilo_crear;
    (void)lat_hilo_iniciar;
    (void)lat_hilo_esperar;
    (void)lat_hilo_dormir;
    (void)lat_hilo_liberar_recursos;
    (void)lat_hilo_cerrojo;
    (void)lat_hilo_entrar;
    (void)lat_hilo_salir;
    (void)lat_hilo_cerrojo_liberar;
    (void)lat_hilos_crear;
    (void)lat_hilos_esperar;
    (void)lat_hilos_dormir;
    (void)lat_hilos_rendir;
    (void)lat_hilos_cerrojo;
    (void)lat_hilos_entrar;
    (void)lat_hilos_salir;
    (void)lat_hilos_cerrojo_liberar;
    (void)lat_ia_semilla;
    (void)lat_ia_aleatorio;
    (void)lat_ia_aleatorio_normal;
    (void)lat_ia_permutacion;
    (void)lat_ia_configurar_hilos;
    (void)lat_ia_rng_uniforme;
    (void)lat_ia_rng_u64;
    (void)lat_ia_hilos_configurados;
    (void)lat_tensor_crear;
    (void)lat_tensor_ceros;
    (void)lat_tensor_unos;
    (void)lat_tensor_llena;
    (void)lat_tensor_aleatorio;
    (void)lat_tensor_desde_lista;
    (void)lat_tensor_a_lista;
    (void)lat_tensor_forma;
    (void)lat_tensor_grado;
    (void)lat_tensor_tipo;
    (void)lat_tensor_tamanio;
    (void)lat_tensor_es_contiguo;
    (void)lat_tensor_direccion;
    (void)lat_tensor_copiar;
    (void)lat_tensor_rebanar;
    (void)lat_tensor_remodelar;
    (void)lat_tensor_transponer;
    (void)lat_tensor_aplanar;
    (void)lat_tensor_leer;
    (void)lat_tensor_escribir;
    (void)lat_tensor_sumar;
    (void)lat_tensor_restar;
    (void)lat_tensor_multiplicar;
    (void)lat_tensor_multiplicar_escalar;
    (void)lat_tensor_negativo;
    (void)lat_tensor_matmul;
    (void)lat_tensor_suma_total;
    (void)lat_tensor_media;
    (void)lat_tensor_maximo;
    (void)lat_tensor_minimo;
    (void)lat_tensor_relu;
    (void)lat_tensor_sigmoide;
    (void)lat_tensor_tanh;
    (void)lat_tensor_softmax;
    (void)lat_tensor_matmul_retro_a;
    (void)lat_tensor_matmul_retro_b;
    (void)lat_tensor_relu_retro;
    (void)lat_tensor_softmax_retro;
    (void)lat_tensor_entropia_cruzada_retro;
    (void)lat_tensor_normalizacion_capa;
    (void)lat_tensor_normalizacion_capa_retro;
    (void)lat_tensor_suma_total_retro;
    (void)lat_tensor_entropia_cruzada;
    (void)lat_tensor_embedding;
    (void)lat_tensor_atencion_causal_cache;
    (void)lat_tensor_rmsnorm;
    (void)lat_tensor_argmax;
    (void)lat_tensor_muestrear;
    (void)lat_bloque_nuevo;
    (void)lat_lanzar_error;
    (void)lat_memoria_alineada_liberar;
    (void)lat_memoria_alineada_reservar;
    (void)lat_numero_a_tamanio;
    (void)lat_tamanio_multiplicar;
    (void)lat_ffi_verificar_tipo;
    (void)lat_funcion_nueva;
    (void)lat_funcion_nueva_llvm;
    (void)lat_llamar_funcion_llvm_args;
    (void)lat_igual;
    (void)lat_imprimir;
    (void)lat_imprimirf;
    (void)lat_imprimirf_args;
    (void)lat_incluir;
    (void)lat_intentar_push;
    (void)lat_intentar_pop;
    (void)lat_obtener_excepcion;
    (void)lat_lanzar;
    (void)lat_leer;
    (void)lat_limpiar;
    (void)lat_lista_agregar;
    (void)lat_lista_alista;
    (void)lat_lista_comparar;
    (void)lat_lista_concatenar;
    (void)lat_lista_contar;
    (void)lat_lista_contiene;
    (void)lat_lista_crear;
    (void)lat_lista_de;
    (void)lat_lista_de_args;
    (void)lat_arreglo_nuevo;
    (void)lat_arreglo_de;
    (void)lat_arreglo_de_args;
    (void)lat_longitud;
    (void)lat_arreglo_nuevo_multi;
    (void)lat_lista_eliminar;
    (void)lat_lista_eliminar_indice;
    (void)lat_lista_encontrar;
    (void)lat_lista_extender;
    (void)lat_lista_indice;
    (void)lat_lista_insertar;
    (void)lat_lista_invertir;
    (void)lat_lista_longitud;
    (void)lat_lista_ordenar;
    (void)lat_lista_primero;
    (void)lat_lista_rebanada;
    (void)lat_lista_separador;
    (void)lat_lista_ultimo;
    (void)lat_lista_unico;
    (void)lat_logico;
    (void)lat_mate_abs;
    (void)lat_mate_acos;
    (void)lat_mate_acosh;
    (void)lat_mate_aleatorio;
    (void)lat_mate_alt;
    (void)lat_mate_asen;
    (void)lat_mate_asenh;
    (void)lat_mate_atan;
    (void)lat_mate_atan2;
    (void)lat_mate_atanh;
    (void)lat_mate_base;
    (void)lat_mate_cos;
    (void)lat_mate_cosh;
    (void)lat_mate_e;
    (void)lat_mate_es_primo;
    (void)lat_mate_exp;
    (void)lat_mate_factorial;
    (void)lat_mate_fibonacci;
    (void)lat_mate_frexp;
    (void)lat_mate_ldexp;
    (void)lat_mate_log;
    (void)lat_mate_log10;
    (void)lat_mate_max;
    (void)lat_mate_mcd;
    (void)lat_mate_mcm;
    (void)lat_mate_min;
    (void)lat_mate_parte;
    (void)lat_mate_pi;
    (void)lat_mate_piso;
    (void)lat_mate_porc;
    (void)lat_mate_pot;
    (void)lat_mate_raiz;
    (void)lat_mate_raizc;
    (void)lat_mate_redondear;
    (void)lat_mate_sen;
    (void)lat_mate_senh;
    (void)lat_mate_tan;
    (void)lat_mate_tanh;
    (void)lat_mate_tau;
    (void)lat_mate_techo;
    (void)lat_mate_truncar;
    (void)lat_mate_combinaciones;
    (void)lat_mate_copiar_signo;
    (void)lat_mate_distancia;
    (void)lat_mate_erf;
    (void)lat_mate_erfc;
    (void)lat_mate_es_finito;
    (void)lat_mate_es_infinito;
    (void)lat_mate_es_nan;
    (void)lat_mate_expm1;
    (void)lat_mate_gamma;
    (void)lat_mate_grados;
    (void)lat_mate_hipotenusa;
    (void)lat_mate_infinito;
    (void)lat_mate_lgamma;
    (void)lat_mate_log1p;
    (void)lat_mate_log2;
    (void)lat_mate_log_base;
    (void)lat_mate_nan;
    (void)lat_mate_permutaciones;
    (void)lat_mate_radianes;
    (void)lat_mate_raiz_entera;
    (void)lat_mate_residuo;
    (void)lat_mate_siguiente;
    (void)lat_mate_son_cercanos;
    (void)lat_mate_suma_precisa;
    (void)lat_mate_ulp;
    (void)lat_mayor;
    (void)lat_mayor_igual;
    (void)lat_menor;
    (void)lat_menor_igual;
    (void)lat_modulo;
    (void)lat_multiplicar;
    (void)lat_negar;
    (void)lat_nulo;
    (void)lat_numero;
    (void)lat_o;
    (void)lat_obj_es_instancia;
    (void)lat_obj_get;
    (void)lat_obj_get_seguro;
    (void)lat_obj_llamar_metodo;
    (void)lat_obj_llamar_metodo_args;
    (void)lat_obj_llamar_metodo_llvm_args;
    (void)lat_obj_nuevo;
    (void)lat_obj_set;
    (void)lat_obj_set_clase;
    (void)lat_obj_set_metodo;
    (void)lat_obtener_indice;
    (void)lat_obtener_miembro;
    (void)lat_paquete_cargar;
    (void)lat_paquete_llamar;
    (void)lat_paquete_llamar_args;
    (void)lat_serializacion_cargar_checkpoint;
    (void)lat_serializacion_cargar_safetensors;
    (void)lat_serializacion_guardar_checkpoint;
    (void)lat_serializacion_guardar_safetensors;
    (void)lat_serializacion_metadatos;
    (void)lat_potencia;
    (void)lat_puntero;
    (void)lat_restar;
    (void)lat_rango;
    (void)lat_rango_contiene;
    (void)lat_rango_inicio;
    (void)lat_rango_siguiente;
    (void)lat_set_args;
    (void)lat_sis_args;
    (void)lat_sis_cwd;
    (void)lat_sis_dormir;
    (void)lat_sis_dormir_seg;
    (void)lat_sis_ejecutar;
    (void)lat_sis_pipe;
    (void)lat_sis_env;
    (void)lat_sis_fecha;
    (void)lat_sis_iraxy;
    (void)lat_sis_op;
    (void)lat_sis_operativo;
    (void)lat_sis_pid;
    (void)lat_sis_salir;
    (void)lat_sis_tiempo;
    (void)lat_sis_usuario;
    (void)lat_sumar;
    (void)lat_tiempo_ns;
    (void)lat_tipo;
    (void)lat_tokenizador_agregar_especial;
    (void)lat_tokenizador_cargar;
    (void)lat_tokenizador_codificar;
    (void)lat_tokenizador_codificar_bytes;
    (void)lat_tokenizador_decodificar;
    (void)lat_tokenizador_decodificar_bytes;
    (void)lat_tokenizador_entrenar;
    (void)lat_tokenizador_guardar;
    (void)lat_tokenizador_nuevo;
    (void)lat_tokenizador_tokens_especiales;
    (void)lat_tokenizador_vocabulario;
    (void)lat_liberar_todo;
    (void)lat_raices_empujar;
    (void)lat_raices_empujar_temporal;
    (void)lat_raices_sacar;
    (void)lat_raices_sacar_temporal;
    (void)lat_recoger;
    (void)lat_registro_dar_de_baja;
    (void)lat_registro_registrar;
    (void)lat_valor_liberar;
    (void)lat_valor_retener;
    (void)lat_verificar_tipo;
    (void)lat_y;
}
