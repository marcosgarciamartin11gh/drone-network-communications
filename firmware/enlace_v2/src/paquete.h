/**
 * @file  paquete.h
 * @brief Paquetes de enlace_v2 (version 2, 32 B, little-endian) y contadores de bloque del respondedor.
 *
 *   byte   PING (1)            PONG (2)                    CIERRE (3)          RESUMEN (4)
 *   0      magic 0xA7          =                           =                   =
 *   1      version (4 bits altos) | tipo (4 bajos)         =                   =
 *   2-3    bloque              el del PING                 bloque que cierra   el del CIERRE
 *   4-5    seq                 seq del PING                n.o de intento      n.o de intento
 *   6      pot. respuesta      pot. aplicada               pot. respuesta      pot. aplicada    (int8, dBm)
 *   7      0                   RssiPkt del PING            0                   el del CIERRE    (-raw/2 dBm)
 *   8      0                   SnrPkt del PING             0                   el del CIERRE    (int8, raw/4 dB)
 *   9-10   0                   PING recibidos, este incl.  0                   total del bloque
 *   11-12  0                   PONG bloqueados por duty    0                   total del bloque
 *   13     0                   PONG con error de TX        0                   total del bloque
 *   14     0                   contador de arranques       0                   =
 *   15     0                   banderas (FLAG_*)           0                   =
 *   16     0                   SignalRssiPkt del PING      0                   el del CIERRE    (-raw/2 dBm)
 *   17-31  relleno (seq + i) & 0xFF                        =                   =
 *
 * RssiPkt, SnrPkt y SignalRssiPkt son los bytes crudos de GetPacketStatus (datasheet SX1261/2 Rev. 1.2,
 * tablas 13-79 y 13-80). OJO: getRSSI() de RadioLib 7.8.1 devuelve SignalRssiPkt (SX126x.cpp:641-647).
 *
 * Sin dependencias de Arduino ni de RadioLib: pruebas/logica.cpp lo comprueba al compilar (C++14 o posterior).
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "config_enlace.h"

// Arduino-ESP32 compila en C++11, donde una funcion constexpr solo puede tener una sentencia.
#if __cplusplus >= 201402L
#define ENLACE_CX constexpr
#else
#define ENLACE_CX inline
#endif

namespace enlace {

enum TipoPaquete : uint8_t { TIPO_PING = 1, TIPO_PONG = 2, TIPO_CIERRE = 3, TIPO_RESUMEN = 4 };

constexpr uint8_t FLAG_BLOQUE  = 0x01;   // el respondedor ha recibido algun PING de ese bloque
constexpr uint8_t FLAG_BOOSTED = 0x02;   // registro 0x08AC leido = 0x96 en el respondedor
constexpr uint8_t FLAG_NVS     = 0x04;   // SF y contador de arranques guardados bien en la flash

struct Medidas {             // bytes crudos de GetPacketStatus
    uint8_t rssi_raw;        // RssiPkt: senal + ruido
    int8_t  snr_raw;         // SnrPkt
    uint8_t sig_raw;         // SignalRssiPkt: tras el despreading
};

struct Totales {
    uint16_t ping_rx;        // PING validos recibidos en el bloque
    uint16_t pong_duty;      // PONG no emitidos por el duty cycle
    uint8_t  pong_err;       // PONG con error de TX (satura en 255)
};

struct Paquete {
    uint8_t  tipo;
    uint16_t bloque;
    uint16_t seq;            // CIERRE y RESUMEN: numero de intento
    int8_t   pot_dbm;        // PING y CIERRE: potencia pedida para la respuesta; PONG y RESUMEN: la aplicada
    // Solo PONG y RESUMEN:
    Medidas  med;
    Totales  tot;
    uint8_t  arranques;
    uint8_t  flags;
};

ENLACE_CX bool esRespuesta(uint8_t tipo) { return tipo == TIPO_PONG || tipo == TIPO_RESUMEN; }

inline const char *tipoTexto(uint8_t tipo)
{
    switch (tipo) {
    case TIPO_PING:    return "PING";
    case TIPO_PONG:    return "PONG";
    case TIPO_CIERRE:  return "CIERRE";
    case TIPO_RESUMEN: return "RESUMEN";
    }
    return "?";
}

enum class Decod : uint8_t { OK, LONGITUD, MAGIC_MAL, VERSION_MAL, TIPO_MAL, POT_MAL };

inline const char *decodTexto(Decod d)
{
    switch (d) {
    case Decod::OK:          return "OK";
    case Decod::LONGITUD:    return "longitud";
    case Decod::MAGIC_MAL:   return "magic";
    case Decod::VERSION_MAL: return "version";
    case Decod::TIPO_MAL:    return "tipo";
    case Decod::POT_MAL:     return "potencia";
    }
    return "?";
}

// Escribe el paquete completo (LEN_B bytes) en buf.
ENLACE_CX void construir(uint8_t *buf, const Paquete &p)
{
    const bool r = esRespuesta(p.tipo);
    buf[0]  = MAGIC;
    buf[1]  = (uint8_t)((VERSION << 4) | (p.tipo & 0x0F));
    buf[2]  = (uint8_t)(p.bloque & 0xFF);
    buf[3]  = (uint8_t)(p.bloque >> 8);
    buf[4]  = (uint8_t)(p.seq & 0xFF);
    buf[5]  = (uint8_t)(p.seq >> 8);
    buf[6]  = (uint8_t)p.pot_dbm;
    buf[7]  = r ? p.med.rssi_raw : 0;
    buf[8]  = r ? (uint8_t)p.med.snr_raw : 0;
    buf[9]  = r ? (uint8_t)(p.tot.ping_rx & 0xFF) : 0;
    buf[10] = r ? (uint8_t)(p.tot.ping_rx >> 8) : 0;
    buf[11] = r ? (uint8_t)(p.tot.pong_duty & 0xFF) : 0;
    buf[12] = r ? (uint8_t)(p.tot.pong_duty >> 8) : 0;
    buf[13] = r ? p.tot.pong_err : 0;
    buf[14] = r ? p.arranques : 0;
    buf[15] = r ? p.flags : 0;
    buf[16] = r ? p.med.sig_raw : 0;
    for (uint8_t i = 17; i < LEN_B; i++) {
        buf[i] = (uint8_t)((p.seq + i) & 0xFF);
    }
}

// Lee un paquete que ya ha pasado el CRC de LoRa. No comprueba el relleno. Con POT_MAL deja p relleno.
ENLACE_CX Decod decodificar(const uint8_t *buf, size_t len, Paquete &p)
{
    if (len != LEN_B)              return Decod::LONGITUD;
    if (buf[0] != MAGIC)           return Decod::MAGIC_MAL;
    if ((buf[1] >> 4) != VERSION)  return Decod::VERSION_MAL;
    p.tipo = buf[1] & 0x0F;
    if (p.tipo < TIPO_PING || p.tipo > TIPO_RESUMEN) return Decod::TIPO_MAL;
    p.bloque        = (uint16_t)(buf[2] | (buf[3] << 8));
    p.seq           = (uint16_t)(buf[4] | (buf[5] << 8));
    p.pot_dbm       = (int8_t)buf[6];
    p.med.rssi_raw  = buf[7];
    p.med.snr_raw   = (int8_t)buf[8];
    p.tot.ping_rx   = (uint16_t)(buf[9] | (buf[10] << 8));
    p.tot.pong_duty = (uint16_t)(buf[11] | (buf[12] << 8));
    p.tot.pong_err  = buf[13];
    p.arranques     = buf[14];
    p.flags         = buf[15];
    p.med.sig_raw   = buf[16];
    return potValida(p.pot_dbm) ? Decod::OK : Decod::POT_MAL;
}

// Contadores del bloque en curso en el respondedor. SOLO se ponen a cero con el primer PING de un bloque
// nuevo: ni el CIERRE ni un cambio de SF los tocan, asi que los reintentos del CIERRE reciben lo mismo.
struct ContadoresBloque {
    bool     hay    = false;
    uint16_t bloque = 0;
    Totales  tot    = { 0, 0, 0 };

    ENLACE_CX void ping(uint16_t b)
    {
        if (!hay || b != bloque) {
            hay = true;
            bloque = b;
            tot.ping_rx = 0;
            tot.pong_duty = 0;
            tot.pong_err = 0;
        }
        if (tot.ping_rx < 0xFFFF) tot.ping_rx++;
    }
    ENLACE_CX void pongBloqueado() { if (tot.pong_duty < 0xFFFF) tot.pong_duty++; }
    ENLACE_CX void pongError()     { if (tot.pong_err < 0xFF) tot.pong_err++; }

    // Totales del bloque pedido. Si no es el actual, no se ha recibido ningun PING suyo: cero de verdad
    // (salvo reinicio, que delata el contador de arranques).
    constexpr bool conoce(uint16_t b) const { return hay && b == bloque; }
    ENLACE_CX Totales de(uint16_t b) const
    {
        Totales cero = { 0, 0, 0 };
        return conoce(b) ? tot : cero;
    }
};

}  // namespace enlace
