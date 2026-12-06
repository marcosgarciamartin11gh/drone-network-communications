/**
 * @file  paquete.h
 * @brief Formato de los paquetes PING/PONG de enlace_v1 (little-endian).
 *
 *   byte  campo                                    PING  PONG
 *   0     magic (0xA7)                              x     x
 *   1     ver (4 bits altos) | tipo (4 bits bajos)  x     x     tipo: 1 = PING, 2 = PONG
 *   2     cfg_id                                    x     x
 *   3-4   seq (uint16)                              x     x
 *   5     rssi_raw (uint8): RSSI del PING = -raw/2 dBm    x
 *   6     snr_raw (int8): SNR del PING = raw/4 dB         x
 *   7..   relleno (seq + i) & 0xFF hasta la longitud L de la CFG
 *
 * PING y PONG tienen la misma longitud L (decision P6). Cabecera minima: 7 B.
 * rssi_raw/snr_raw son los valores crudos del SX126x, con la misma conversion que RadioLib 7.8.1:
 * getRSSI(true) = -rssiPkt/2 (SX126x.cpp:641-647) y getSNR() = snrPkt/4 con signo (SX126x.cpp:655-669).
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include "config_enlace.h"

namespace enlace {

enum TipoPaquete : uint8_t { TIPO_PING = 1, TIPO_PONG = 2 };

struct Cabecera {
    uint8_t  tipo;
    uint8_t  cfg_id;
    uint16_t seq;
    uint8_t  rssi_raw;   // solo PONG
    int8_t   snr_raw;    // solo PONG
};

enum class Decod : uint8_t { OK, CORTO, MAGIC_MAL, VERSION_MAL, TIPO_MAL, CFG_MAL };

inline const char *decodTexto(Decod d)
{
    switch (d) {
    case Decod::OK:          return "OK";
    case Decod::CORTO:       return "corto";
    case Decod::MAGIC_MAL:   return "magic";
    case Decod::VERSION_MAL: return "version";
    case Decod::TIPO_MAL:    return "tipo";
    case Decod::CFG_MAL:     return "cfg";
    }
    return "?";
}

inline uint8_t rssiARaw(float rssi_dbm)
{
    long v = lroundf(-2.0f * rssi_dbm);
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

inline int8_t snrARaw(float snr_db)
{
    long v = lroundf(4.0f * snr_db);
    return (int8_t)(v < -128 ? -128 : (v > 127 ? 127 : v));
}

inline float rawARssi(uint8_t raw) { return -(float)raw / 2.0f; }
inline float rawASnr(int8_t raw)   { return (float)raw / 4.0f; }

// Escribe el paquete completo (cabecera + relleno) en buf, de longitud len (>= CABECERA_B).
inline void construir(uint8_t *buf, uint8_t len, const Cabecera &c)
{
    buf[0] = MAGIC;
    buf[1] = (uint8_t)((VERSION << 4) | (c.tipo & 0x0F));
    buf[2] = c.cfg_id;
    buf[3] = (uint8_t)(c.seq & 0xFF);
    buf[4] = (uint8_t)(c.seq >> 8);
    buf[5] = (c.tipo == TIPO_PONG) ? c.rssi_raw : 0;
    buf[6] = (c.tipo == TIPO_PONG) ? (uint8_t)c.snr_raw : 0;
    for (uint16_t i = CABECERA_B; i < len; i++) {
        buf[i] = (uint8_t)((c.seq + i) & 0xFF);
    }
}

// Lee la cabecera. No comprueba el relleno (el paquete ya pasó el CRC de LoRa).
inline Decod decodificar(const uint8_t *buf, size_t len, uint8_t cfg_esperada, Cabecera &c)
{
    if (len < CABECERA_B)                return Decod::CORTO;
    if (buf[0] != MAGIC)                 return Decod::MAGIC_MAL;
    if ((buf[1] >> 4) != VERSION)        return Decod::VERSION_MAL;
    c.tipo = buf[1] & 0x0F;
    if (c.tipo != TIPO_PING && c.tipo != TIPO_PONG) return Decod::TIPO_MAL;
    c.cfg_id   = buf[2];
    c.seq      = (uint16_t)(buf[3] | (buf[4] << 8));
    c.rssi_raw = buf[5];
    c.snr_raw  = (int8_t)buf[6];
    if (c.cfg_id != cfg_esperada)        return Decod::CFG_MAL;
    return Decod::OK;
}

}  // namespace enlace
