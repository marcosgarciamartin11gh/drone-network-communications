/**
 * @file  config_enlace.h
 * @brief Constantes y limites de enlace_v1 (TFG MASI). Las comprueba el firmware en cada CFG
 *        que llega del PC; nada de lo que se salga de aqui llega a la radio.
 *
 * Decisiones (C:\dev\CLAUDE.md, 2026-12-06):
 *  - D-FW3: sub-banda mixta. 869,525 MHz (869,40-869,65 MHz, <= 10 %, periodo 12 x ToA) por defecto;
 *    868,1/868,3/868,5 MHz con BW 125 kHz y 868,3 MHz con BW 250 kHz (868,0-868,6 MHz, <= 1 %,
 *    periodo 120 x ToA). Potencia maxima 13 dBm en las dos.
 *  - 868,3 MHz con BW 500 kHz QUITADO de la lista blanca: pendiente de verificar en ERC/REC 70-03.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace enlace {

// --- Parametros fijos de radio ---------------------------------------------------------------
constexpr uint8_t  SYNC_WORD  = 0xAB;  // la misma que fw-validacion-v3 (validacion_v3/src/main.cpp:212, :274)
constexpr uint16_t PREAMBULO  = 8;     // simbolos
constexpr float    CORRIENTE_MAX_MA = 140.0f;  // OCP, igual que validacion_v3/src/main.cpp:293

// --- Limites de la CFG ------------------------------------------------------------------------
constexpr int8_t   POT_MAX_DBM = 13;   // D-FW3 (13 dBm en las dos sub-bandas)
constexpr int8_t   POT_MIN_DBM = -9;   // minimo de SX1262::checkOutputPower (RadioLib 7.8.1, SX1262.cpp:212)
constexpr uint8_t  SF_MIN = 7,  SF_MAX = 12;
constexpr uint8_t  CR_MIN = 5,  CR_MAX = 8;    // denominador: 4/5..4/8 (setCodingRate admite 4, aqui no)
constexpr uint8_t  CABECERA_B = 7;     // cabecera del PONG (ver paquete.h); longitud minima
constexpr uint16_t LEN_MAX = 255;      // RADIOLIB_SX126X_MAX_PACKET_LENGTH (SX126x.h:19)
constexpr uint32_t N_MAX = 65535;      // seq es uint16
constexpr uint32_t GAP_MAX_MS = 600000;
constexpr uint32_t GUARDA_MAX_MS = 1000;

// --- Paquete ----------------------------------------------------------------------------------
constexpr uint8_t  MAGIC   = 0xA7;
constexpr uint8_t  VERSION = 1;

// --- Tiempos (ver plan: espera del PONG y ciclo del iniciador) ---------------------------------
constexpr uint32_t T_PREP_MS       = 10;   // preparacion del PONG en el respondedor (a calibrar con turn_us)
constexpr uint32_t MARGEN_PONG_MS  = 50;   // + 10 % del ToA
constexpr uint32_t MARGEN_CICLO_MS = 100;  // margen sobre factor x ToA entre PINGs
constexpr uint32_t VIGILANTE_TX_MS = 5;    // + 5 x ToA, como SX126x::transmit() (SX126x.cpp:236)

// --- Sub-bandas y lista blanca ----------------------------------------------------------------
struct SubBanda {
    uint32_t    ini_khz;
    uint32_t    fin_khz;
    uint16_t    factor;     // periodo minimo entre inicios de TX = factor x ToA
    const char *nombre;
    const char *dc;
};
constexpr SubBanda SUBBANDAS[2] = {
    { 868000, 868600, 120, "868.0-868.6",   "1%"  },   // 0
    { 869400, 869650,  12, "869.40-869.65", "10%" },   // 1
};
constexpr uint8_t N_SUBBANDAS = 2;

struct ParPermitido {
    uint32_t f_khz;
    uint16_t bw_khz;
    uint8_t  subbanda;
};
constexpr ParPermitido LISTA_BLANCA[] = {
    { 869525, 125, 1 },
    { 868100, 125, 0 },
    { 868300, 125, 0 },
    { 868500, 125, 0 },
    { 868300, 250, 0 },
    // { 868300, 500, 0 },  QUITADO: pendiente de verificar en ERC/REC 70-03 (2026-12-06)
};
constexpr size_t N_PARES = sizeof(LISTA_BLANCA) / sizeof(LISTA_BLANCA[0]);

// Comprobaciones en compilacion (C++11: funciones constexpr de una sola sentencia)
constexpr bool cabe(const ParPermitido &p)
{
    return 2 * p.f_khz - p.bw_khz >= 2 * SUBBANDAS[p.subbanda].ini_khz &&
           2 * p.f_khz + p.bw_khz <= 2 * SUBBANDAS[p.subbanda].fin_khz;
}
constexpr bool todos_caben(size_t i)
{
    return i >= N_PARES ? true : (LISTA_BLANCA[i].subbanda < N_SUBBANDAS && cabe(LISTA_BLANCA[i]) && todos_caben(i + 1));
}
constexpr bool ninguno_bw500(size_t i)
{
    return i >= N_PARES ? true : (LISTA_BLANCA[i].bw_khz != 500 && ninguno_bw500(i + 1));
}
static_assert(todos_caben(0), "algun par (f, BW) se sale de su sub-banda: f - BW/2 y f + BW/2 deben caber");
static_assert(ninguno_bw500(0), "BW 500 kHz no esta autorizado (pendiente de verificar en ERC/REC 70-03)");
static_assert(POT_MAX_DBM <= 13, "D-FW3: potencia maxima 13 dBm");
static_assert(POT_MIN_DBM >= -9, "SX1262: potencia minima -9 dBm (SX1262.cpp:212)");
static_assert(LEN_MAX <= 255 && CABECERA_B >= 7, "longitudes fuera de rango");

}  // namespace enlace
