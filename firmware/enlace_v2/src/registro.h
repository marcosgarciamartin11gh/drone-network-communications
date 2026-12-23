/**
 * @file  registro.h
 * @brief Eventos EV por serie, comunes a los dos roles. Se encolan y se imprimen fuera de las ventanas criticas.
 *
 * EV,ms,rol,bloque,seq,dir,tipo,res,rssi_pkt,snr,sig_rssi,rem_rssi_pkt,rem_snr,rem_sig_rssi,
 *    ping_rx,pong_duty,pong_err,arranques,flags,pot,toa_med_us,toa_teo_us,prep_us,rtt_us,turn_us,rxon_us,len
 *  - rssi_pkt, snr, sig_rssi: con que ha recibido ESTA placa el paquete (RssiPkt, SnrPkt y SignalRssiPkt).
 *  - rem_*: lo mismo, medido por el respondedor y traido en el PONG o el RESUMEN.
 *  - ping_rx..flags: contadores del respondedor (en el iniciador, los que trae el paquete).
 *  - pot: potencia configurada con que se transmitio el paquete (TX: la de esta placa; RX: la que dice el paquete).
 * Los campos sin valor van vacios.
 */
#pragma once
#include "radio_enlace.h"

namespace enlace {

constexpr int64_t VACIO = -1;

struct Ev {
    int64_t        t_us;
    int32_t        bloque, seq;      // -1 = vacio
    const char    *dir, *tipo;
    char           res[24];
    const Medidas *med;              // nullptr = vacio (solo se usa dentro de evEncolar)
    const Paquete *resp;             // PONG o RESUMEN: medidas remotas y contadores
    bool           hayPot;
    int8_t         pot;
    int64_t        toaMed, toaTeo, prep, rtt, turn, rxon;
    int32_t        len;
};

Ev   evNuevo(int64_t t_us, int32_t bloque, int32_t seq, const char *dir, const char *tipo, const char *res);
void evEncolar(char rol, const Ev &e);
void encolar(const char *linea);
void vaciarUna();                    // imprime como mucho una linea

// Lee una linea de Serial sin bloquear. true si hay una completa en 'linea' ("" si era demasiado larga).
bool leerLinea(char *&linea);

}  // namespace enlace
