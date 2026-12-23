// ===========================================================================================
// COPIA LITERAL de firmware/enlace_v1/src/duty.h (commit 2e910a0). Desde la linea siguiente a este
// bloque, sin cambios. SHA-256 del original: 36fb854a334481b4239a96fc4c70c49d9d10222107393706b1289cb46f9ed5d8
// ===========================================================================================
/**
 * @file  duty.h
 * @brief Limitador de duty cycle de enlace_v1: lo aplica cada placa a sus propias transmisiones.
 *
 * Regla, por sub-banda b: una TX puede empezar si ahora - t_ini_b >= factor_b x ToA_b, con
 *   - t_ini_b = inicio de la ultima TX en b y ToA_b = su ToA (el mayor de teorico y medido).
 *     Como inicio se toma SIEMPRE t_a, el instante justo antes de startTransmit(), tambien cuando la
 *     TX va bien: la emision empieza durante la rampa del PA, antes de que startTransmit() vuelva (t_b).
 *     Tomar t_a adelanta el inicio registrado y hace el limitador conservador;
 *   - tras el arranque (decision P2 (a)): t_ini_b = instante de arranque y ToA_b = ToA de la CFG en
 *     curso. Asi la primera TX de cada sub-banda tambien respeta el periodo, aunque la placa se haya
 *     reiniciado justo despues de transmitir.
 * El estado no se reinicia con CFG ni con STOP: solo con un reinicio de la placa.
 * Tiempos en us de 64 bits (esp_timer_get_time(), esp_timer.h:198): sin desbordamiento en la practica.
 */
#pragma once
#include <stdint.h>
#include "config_enlace.h"

namespace enlace {

class LimitadorDuty {
public:
    void iniciar(int64_t t_arranque_us)
    {
        for (uint8_t b = 0; b < N_SUBBANDAS; b++) {
            t_ini_us_[b]  = t_arranque_us;
            toa_us_[b]    = 0;
            tx_hecha_[b]  = false;
        }
    }

    // Primer instante (us) en que se puede empezar una TX en la sub-banda b con un paquete de ToA toa_us.
    int64_t permitidoDesde(uint8_t b, uint32_t toa_actual_us) const
    {
        uint32_t toa = tx_hecha_[b] ? toa_us_[b] : toa_actual_us;
        return t_ini_us_[b] + (int64_t)SUBBANDAS[b].factor * (int64_t)toa;
    }

    bool permitido(uint8_t b, uint32_t toa_actual_us, int64_t ahora_us) const
    {
        return ahora_us >= permitidoDesde(b, toa_actual_us);
    }

    // Se llama en cuanto se ha intentado una TX (aunque haya fallado: criterio conservador),
    // con t_ini_us = t_a (antes de startTransmit()).
    void registrar(uint8_t b, int64_t t_ini_us, uint32_t toa_us)
    {
        t_ini_us_[b] = t_ini_us;
        toa_us_[b]   = toa_us;
        tx_hecha_[b] = true;
    }

    // Corrige el ToA de la ultima TX con el medido, si es mayor que el teorico.
    void corregirToa(uint8_t b, uint32_t toa_medido_us)
    {
        if (toa_medido_us > toa_us_[b]) {
            toa_us_[b] = toa_medido_us;
        }
    }

private:
    int64_t  t_ini_us_[N_SUBBANDAS];
    uint32_t toa_us_[N_SUBBANDAS];
    bool     tx_hecha_[N_SUBBANDAS];
};

}  // namespace enlace
