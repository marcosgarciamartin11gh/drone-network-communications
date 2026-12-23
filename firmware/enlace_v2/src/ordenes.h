/**
 * @file  ordenes.h
 * @brief Orden CFG del iniciador: CFG,<bloque>,<sf>,<p_dBm>,<p_resp_dBm>,<n>
 *        Frecuencia, BW, CR y longitud son fijos (config_enlace.h).
 */
#pragma once
#include <stddef.h>
#include "config_enlace.h"

namespace enlace {

struct ConfigBloque {
    uint16_t bloque;
    uint8_t  sf;
    int8_t   pot_dbm;        // de los PING
    int8_t   pot_resp_dbm;   // la que se pide para los PONG
    uint32_t n;
};

// args: texto tras "CFG," (se modifica). Si falla, deja en err "<codigo>,<texto>".
bool parsearCfg(char *args, ConfigBloque &c, char *err, size_t errLen);

}  // namespace enlace
