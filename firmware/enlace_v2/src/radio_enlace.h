/**
 * @file  radio_enlace.h
 * @brief Capa fina sobre RadioLib 7.8.1 (SX1262) para enlace_v2, adaptada de enlace_v1. Ninguna funcion de
 *        aqui transmite salvo radioTransmitir().
 */
#pragma once
#include <RadioLib.h>
#include "paquete.h"

namespace enlace {

struct InicioRadio {
    int16_t begin_state;   // codigo de radio.begin()
    int16_t estado;        // primer error (0 si todo bien)
    float   tcxo_v;        // tension que usa RadioLib (0 si ha caido a XTAL)
    bool    xtal;          // true si RadioLib ha caido a XTAL
    uint8_t rxgain;        // registro 0x08AC leido tras activar Rx Boosted
    bool ok() const { return estado == RADIOLIB_ERR_NONE && rxgain == RXGAIN_BOOSTED; }
};

struct ResTx {
    int16_t estado;        // primer error de setOutputPower() o startTransmit()
    int64_t t_a_us;        // antes de startTransmit()
    int64_t t_b_us;        // al volver de startTransmit()
};

struct Rx {
    int16_t estado;        // codigo de readData()
    size_t  len;
    Decod   decod;
    Paquete paq;
    Medidas med;           // con que se ha recibido ESTE paquete
};

// begin() con el SF pedido, Rx Boosted activado y leido. NO transmite.
InicioRadio radioIniciar(uint8_t sf);
void radioImprimirInicio(const InicioRadio &ir);   // lineas [Radio], [TCXO] y [RXGAIN]

uint8_t  radioLeerRxGain();                 // registro 0x08AC
int16_t  radioFijarSf(uint8_t sf);          // pasa a standby
uint32_t radioToaUs();                      // ToA teorico de LEN_B con el SF actual

// standby + setOutputPower + startTransmit. El fin de la TX llega por la ISR de DIO1.
ResTx   radioTransmitir(const uint8_t *buf, int8_t pot_dbm);
void    radioFinTx();
void    radioStandby();
int16_t radioEscuchar();                    // RX continuo; DIO1 en RX_DONE y HEADER_ERR
uint32_t radioIrq();                        // banderas de IRQ del SX1262
Rx      radioLeer();                        // paquete recibido, con sus tres medidas crudas

bool radioTomarIrq(int64_t &t_us);          // si la ISR ha saltado: true, su instante y borra la bandera
bool radioIrqPendiente();

}  // namespace enlace
