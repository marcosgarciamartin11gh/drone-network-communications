/**
 * @file  boton.h
 * @brief Pulsacion larga de PRG (2 s) con antirrebote. Un toque corto no hace nada.
 *        Si el boton esta pulsado al arrancar, se ignora hasta verlo suelto.
 *        Sin dependencias de Arduino: pruebas/logica.cpp lo comprueba al compilar.
 */
#pragma once
#include <stdint.h>
#include "paquete.h"   // ENLACE_CX

namespace enlace {

constexpr uint32_t REBOTE_MS = 30;
constexpr uint32_t LARGA_MS  = 2000;

class BotonLargo {
public:
    // Devuelve true una sola vez por pulsacion, al cumplirse LARGA_MS. Hay que llamarla a menudo.
    ENLACE_CX bool muestra(bool pulsado, uint32_t ms)
    {
        if (!iniciado_ || pulsado != crudo_) {
            iniciado_ = true;
            crudo_ = pulsado;
            t_cambio_ = ms;
            return false;
        }
        const uint32_t dt = ms - t_cambio_;
        if (!crudo_) {
            if (dt >= REBOTE_MS) armado_ = true;     // suelto y estable: lista para otra pulsacion
            return false;
        }
        if (armado_ && dt >= LARGA_MS) {
            armado_ = false;                         // exige soltar antes de otro cambio
            return true;
        }
        return false;
    }

private:
    bool     iniciado_ = false;
    bool     crudo_    = false;
    bool     armado_   = false;
    uint32_t t_cambio_ = 0;
};

}  // namespace enlace
