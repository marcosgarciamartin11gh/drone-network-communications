/**
 * @file  config_enlace.h
 * @brief Constantes y limites de enlace_v2 (TFG MASI). Adaptado de enlace_v1/src/config_enlace.h.
 *
 * La radio es fija salvo el SF (7 o 10) y la potencia (-9 a 13 dBm configurados):
 * 869,525 MHz, BW 125 kHz (sub-banda 869,40-869,65 MHz, <= 10 %, periodo minimo 12 x ToA).
 */
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace enlace {

// --- Radio (fija) -----------------------------------------------------------------------------
constexpr uint32_t F_KHZ     = 869525;
constexpr uint16_t BW_KHZ    = 125;
constexpr uint8_t  CR_DEN    = 5;      // 4/5
constexpr uint8_t  LEN_B     = 32;     // los cuatro tipos de paquete miden lo mismo
constexpr uint8_t  SYNC_WORD = 0xAB;   // la misma que enlace_v1 y validacion_v3
constexpr uint16_t PREAMBULO = 8;      // simbolos
constexpr float    CORRIENTE_MAX_MA = 140.0f;   // OCP, como enlace_v1

// --- Limites ----------------------------------------------------------------------------------
constexpr uint8_t SF_A = 7, SF_B = 10;
constexpr int8_t  POT_MIN_DBM = -9;    // minimo de SX1262::checkOutputPower (RadioLib 7.8.1, SX1262.cpp:212)
constexpr int8_t  POT_MAX_DBM = 13;    // limite de nuestro codigo; el de la sub-banda es 500 mW PRA (27 dBm)
constexpr uint32_t N_MAX = 1000;       // PING por bloque
constexpr bool sfValido(long sf)   { return sf == SF_A || sf == SF_B; }
constexpr bool potValida(long dbm) { return dbm >= POT_MIN_DBM && dbm <= POT_MAX_DBM; }

// --- Cierre del bloque ------------------------------------------------------------------------
// En un bloque a 13 dBm el cierre NO tiene margen extra: va a la misma potencia que el bloque.
constexpr int8_t  POT_CIERRE_DBM  = 13;
constexpr uint8_t CIERRE_INTENTOS = 5;

// --- Ganancia de recepcion (datasheet SX1261/2 Rev. 1.2, tabla 9-3) ---------------------------
constexpr uint8_t RXGAIN_BOOSTED = 0x96;   // 0x94 = ahorro (valor por defecto)

// --- Paquete ----------------------------------------------------------------------------------
constexpr uint8_t MAGIC   = 0xA7;
constexpr uint8_t VERSION = 2;

// --- Tiempos (los de enlace_v1) ---------------------------------------------------------------
constexpr uint32_t GUARDA_MS       = 20;   // RxDone(PING) -> inicio de la respuesta
constexpr uint32_t T_PREP_MS       = 10;
constexpr uint32_t MARGEN_PONG_MS  = 50;   // + 10 % del ToA
constexpr uint32_t MARGEN_CICLO_MS = 100;  // margen sobre 12 x ToA entre envios del iniciador
constexpr uint32_t VIGILANTE_TX_MS = 5;    // + 5 x ToA

// --- Sub-bandas: la tabla que espera duty.h (copia literal de enlace_v1). Solo se usa SUBBANDA. -
struct SubBanda {
    uint32_t    ini_khz;
    uint32_t    fin_khz;
    uint16_t    factor;     // periodo minimo entre inicios de TX = factor x ToA
    const char *nombre;
    const char *dc;
};
constexpr SubBanda SUBBANDAS[1] = {
    { 869400, 869650, 12, "869.40-869.65", "10%" },
};
constexpr uint8_t N_SUBBANDAS = 1;
constexpr uint8_t SUBBANDA    = 0;

static_assert(2 * F_KHZ - BW_KHZ >= 2 * SUBBANDAS[SUBBANDA].ini_khz &&
              2 * F_KHZ + BW_KHZ <= 2 * SUBBANDAS[SUBBANDA].fin_khz,
              "EU868: el espectro se sale de 869,40-869,65 MHz");
static_assert(BW_KHZ == 125, "869,525 MHz solo esta autorizado con BW 125 kHz");
static_assert(SUBBANDAS[SUBBANDA].factor >= 12, "duty cycle: periodo minimo 12 x ToA en 869,40-869,65 MHz");
static_assert(POT_MAX_DBM <= 13, "13 dBm configurados: limite de nuestro codigo, no el legal de 869,40-869,65 MHz (500 mW PRA)");
static_assert(POT_MIN_DBM >= -9, "SX1262: potencia minima -9 dBm (SX1262.cpp:212)");
static_assert(POT_CIERRE_DBM >= POT_MIN_DBM && POT_CIERRE_DBM <= POT_MAX_DBM, "potencia del cierre fuera de rango");

}  // namespace enlace
