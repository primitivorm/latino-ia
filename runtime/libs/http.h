/* http.h — librería nativa HTTP/1.1 mínima (input/PLAN_IA.md, IA11).
 *
 * Uso en Latino:
 *   http.escuchar(host, puerto)                  -> id de servidor (puerto 0 = efímero)
 *   http.puerto(servidor)                        -> puerto efectivo vinculado
 *   http.aceptar(servidor)                       -> dic {cliente, metodo, ruta, consulta, version, cabeceras, cuerpo}
 *   http.responder(cliente, estado, cuerpo, cabeceras)
 *   http.responder_json(cliente, estado, cuerpo_json)
 *   http.cerrar(servidor)
 *   http.cerrar_cliente(cliente)
 *   http.peticion(metodo, url, cuerpo, cabeceras) -> dic {estado, razon, cabeceras, cuerpo}
 *   http.parsear_peticion(texto)                 -> dic {metodo, ruta, consulta, version, cabeceras, cuerpo}
 *   http.parsear_respuesta(texto)                -> dic {version, estado, razon, cabeceras, cuerpo}
 *   http.formatear_respuesta(estado, cuerpo, cabeceras) -> cadena HTTP/1.1
 *
 * v1 es monohilo (una petición a la vez) y no soporta TLS ni redirecciones.
 * Todos los errores de red, validación o formato se lanzan con lat_lanzar_error
 * (capturables con intentar/atrapar), liberando antes buffers y sockets.
 */

#ifndef LATINO_HTTP_H
#define LATINO_HTTP_H

#include "latino.h"

LatValor lat_http_escuchar(LatValor host, LatValor puerto);
LatValor lat_http_puerto(LatValor servidor);
LatValor lat_http_aceptar(LatValor servidor);
LatValor lat_http_responder(LatValor cliente, LatValor estado,
                            LatValor cuerpo, LatValor cabeceras);
LatValor lat_http_responder_json(LatValor cliente, LatValor estado,
                                 LatValor cuerpo_json);
LatValor lat_http_cerrar(LatValor servidor);
LatValor lat_http_cerrar_cliente(LatValor cliente);
LatValor lat_http_peticion(LatValor metodo, LatValor url,
                           LatValor cuerpo, LatValor cabeceras);
LatValor lat_http_parsear_peticion(LatValor texto);
LatValor lat_http_parsear_respuesta(LatValor texto);
LatValor lat_http_formatear_respuesta(LatValor estado, LatValor cuerpo,
                                      LatValor cabeceras);

#endif /* LATINO_HTTP_H */
