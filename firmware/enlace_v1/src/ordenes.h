/**
 * @file  ordenes.h
 * @brief Validacion de la orden CFG que llega del PC por serie (D-FW2). Todo lo que no pase estas
 *        comprobaciones se rechaza con un error explicado y no llega a la radio.
 *
 * Formato: CFG,<id>,<I|R>,<f_kHz>,<bw_kHz>,<sf>,<cr>,<p_dBm>,<L>,<N>,<gap_ms>,<guarda_ms>
 * (11 campos tras "CFG,"; cr es el denominador: 5..8 -> 4/5..4/8).
 */
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace enlace {

struct ConfigEnlace {
    uint8_t  id;
    char     rol;        // 'I' (iniciador) o 'R' (respondedor)
    uint32_t f_khz;
    uint16_t bw_khz;
    uint8_t  sf;
    uint8_t  cr;         // denominador (5..8)
    int8_t   pot_dbm;
    uint16_t len;        // longitud de PING y PONG (B)
    uint32_t n;          // intercambios (solo iniciador)
    uint32_t gap_ms;     // separacion minima pedida por el PC (el duty cycle manda si es mayor)
    uint32_t guarda_ms;  // espera del respondedor entre recibir el PING y transmitir el PONG
    uint8_t  subbanda;   // indice en SUBBANDAS[]
};

struct ErrorCfg {
    char id_txt[8];      // el id tal como llego (para la respuesta ERR,CFG,<id>,...)
    const char *codigo;  // E_FMT, E_ROL, E_FBW, E_POT, E_SF, E_CR, E_LEN, E_N
    char texto[160];
};

// args: texto tras "CFG," (se modifica). Devuelve true si la configuracion es valida.
bool parsearCfg(char *args, ConfigEnlace &c, ErrorCfg &e);

}  // namespace enlace
