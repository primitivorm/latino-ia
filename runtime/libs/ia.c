/* ia.c — implementación mínima de la librería de IA (PLAN_IA.md, IA1). */

#include "ia.h"

#include <stdint.h>

static uint64_t g_iaSemilla = 0;

LatValor lat_ia_semilla(LatValor n) {
    size_t semilla = lat_numero_a_tamanio(n, "ia.semilla");
    g_iaSemilla = (uint64_t)semilla;
    return lat_nulo();
}
