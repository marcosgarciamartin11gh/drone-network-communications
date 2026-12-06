/**
 * @file  radio_enlace.h
 * @brief Capa fina sobre RadioLib 7.8.1 (SX1262) para enlace_v1. Ninguna funcion de aqui transmite
 *        salvo radioTransmitir(), que solo llama main.cpp tras validar la CFG y el duty cycle.
 */
#pragma once
#include <RadioLib.h>
#include "ordenes.h"

namespace enlace {

extern SX1262 radio;

struct InicioRadio {
    int16_t begin_state;   // codigo de radio.begin()
    int16_t estado;        // primer error tras begin() (0 si todo bien)
    float   tcxo_v;        // tension que usa RadioLib (0 si ha caido a XTAL)
    bool    xtal;          // true si RadioLib ha caido a XTAL (SX126x.cpp:1447-1457)
};

struct ResTx {
    int16_t estado;        // codigo de startTransmit()
    int64_t t_a_us;        // antes de startTransmit()
    int64_t t_b_us;        // al volver de startTransmit() (SetTx enviado y BUSY a nivel bajo)
};

// begin() con la CFG por defecto (869,525 MHz, BW 125, SF7, CR 4/5, 13 dBm): NO transmite.
InicioRadio radioIniciar();

// Aplica una CFG ya validada (radio en standby). Devuelve el primer codigo de error de RadioLib.
int16_t radioAplicar(const ConfigEnlace &c);

// standby() + startTransmit(); toma t_a y t_b. El fin de la TX llega por la ISR de DIO1.
ResTx radioTransmitir(const uint8_t *buf, size_t len);

// Recepcion continua con DIO1 en RX_DONE y HEADER_ERR (decision P7).
int16_t radioEscuchar();

// Si la ISR de DIO1 ha saltado, devuelve true, su instante (us) y borra la bandera.
bool radioTomarIrq(int64_t &t_us);

// LDRO que pondra RadioLib en automatico: T_sym = 2^SF / BW >= 16 ms (SX126x_commands.cpp:222-228).
bool ldroAuto(uint8_t sf, uint16_t bw_khz);

}  // namespace enlace
