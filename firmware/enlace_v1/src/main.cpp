/**
 * @file  main.cpp
 * @brief enlace_v1 (TFG MASI, UC3M): ping-pong LoRa entre dos Heltec WiFi LoRa 32 V3, controlado por el PC.
 *
 * Decisiones (C:\dev\CLAUDE.md, 2026-12-06):
 *  - D-FW1: el iniciador envia PING(seq); el respondedor contesta PONG con el seq y el RSSI/SNR con que
 *    recibio el PING. El iniciador mide el RTT y registra el RSSI/SNR del PONG.
 *  - D-FW2: el PC manda CFG y START por serie. Al arrancar NO se transmite: hace falta una CFG valida
 *    (ordenes.cpp) y la orden START.
 *  - D-FW3: lista blanca de (f, BW), 13 dBm max., periodo minimo 120 o 12 x ToA segun la sub-banda,
 *    aplicado por cada placa a sus propias TX (duty.h), aunque el PC pida ir mas rapido.
 *  - P1 (c): standby XOSC + guarda en el respondedor; P2 (a): espera inicial tras el arranque;
 *    P6 (a): PONG de la misma longitud que el PING; P7 (a): HEADER_ERR en DIO1.
 *
 * Ordenes (una por linea): ID?  STATUS?  CFG,...  START  STOP
 * Salida: OK,... / ERR,... / EV,... / END,... / #comentario / [EU868] ... (antes de la primera TX)
 *
 * EV,ms,rol,cfg,seq,dir,tipo,res,rssi,snr,rssi_rem,snr_rem,toa_med_us,toa_teo_us,prep_us,rtt_us,turn_us,rxon_us,len
 *  - toa_med_us = ISR TxDone - vuelta de startTransmit(); prep_us = duracion de startTransmit().
 *  - rtt_us (iniciador) = vuelta de startTransmit(PING) -> ISR RxDone(PONG).
 *  - turn_us (respondedor) = ISR RxDone(PING) -> vuelta de startTransmit(PONG); incluye guarda_ms.
 *  - rxon_us (iniciador) = ISR TxDone(PING) -> vuelta de startReceive(). La guarda basta si
 *    turn_us - prep_us(PONG) es claramente mayor que rxon_us.
 */
#include <Arduino.h>

// La V3 saca el puerto serie por un CP2102 (UART0). Con CDC on boot, Serial iria al USB nativo.
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
#error "ARDUINO_USB_CDC_ON_BOOT activo: la Heltec V3 usa CP2102 (UART0); no definirlo"
#endif

#include <RadioLib.h>
#include <esp_timer.h>
#include <stdarg.h>
#include "board_heltec_v3.h"
#include "config_enlace.h"
#include "paquete.h"
#include "duty.h"
#include "ordenes.h"
#include "radio_enlace.h"

using namespace enlace;

// ---------------------------------------------------------------------------------------------
// Estado
// ---------------------------------------------------------------------------------------------
enum class Estado : uint8_t { IDLE, CONFIGURADO, INI_ESPERA, INI_TX, INI_RX, RESP_RX, RESP_GUARDA, RESP_TX };

static const char *estadoTexto(Estado e)
{
    switch (e) {
    case Estado::IDLE:        return "IDLE";
    case Estado::CONFIGURADO: return "CONFIGURADO";
    case Estado::INI_ESPERA:  return "INI_ESPERA";
    case Estado::INI_TX:      return "INI_TX";
    case Estado::INI_RX:      return "INI_RX";
    case Estado::RESP_RX:     return "RESP_RX";
    case Estado::RESP_GUARDA: return "RESP_GUARDA";
    case Estado::RESP_TX:     return "RESP_TX";
    }
    return "?";
}

static Estado        estado   = Estado::IDLE;
static bool          cfgValida = false;
static ConfigEnlace  cfg;
static uint32_t      toaUs        = 0;   // getTimeOnAir(L) de la CFG en curso
static uint32_t      periodoMs    = 0;   // factor x ToA, redondeado hacia arriba
static uint32_t      esperaPongMs = 0;
static LimitadorDuty duty;
static uint8_t       buf[LEN_MAX + 1];
static char          macStr[18];
static bool          reintentarRx = false;
static bool          radioOk = false;

// Iniciador
static uint32_t seqActual = 0, enviados = 0, pongOk = 0;
static bool     hayPingAnterior = false;
static int64_t  tPingAnteriorB = 0, finIntercambio = 0, limiteRx = 0, tTxA = 0, tTxB = 0;

// Respondedor
static Cabecera pingRx;
static int64_t  tRxPing = 0, tTxObjetivo = 0;
static uint8_t  rssiRawPing = 0;
static int8_t   snrRawPing = 0;

static inline int64_t ahoraUs() { return esp_timer_get_time(); }
static inline bool enMarcha() { return estado != Estado::IDLE && estado != Estado::CONFIGURADO; }

// ---------------------------------------------------------------------------------------------
// Cola de lineas: los eventos se imprimen fuera de las ventanas criticas (TxDone -> startReceive en
// el iniciador; RxDone -> PONG en el respondedor) para que Serial no retrase la radio.
// ---------------------------------------------------------------------------------------------
static constexpr uint8_t COLA_N = 16;
static constexpr size_t  COLA_L = 200;
static char     cola[COLA_N][COLA_L];
static uint8_t  colaIni = 0, colaNum = 0;
static uint32_t colaPerdidas = 0;

static void encolar(const char *s)
{
    if (colaNum == COLA_N) {
        colaPerdidas++;
        return;
    }
    char *d = cola[(colaIni + colaNum) % COLA_N];
    strncpy(d, s, COLA_L - 1);
    d[COLA_L - 1] = '\0';
    colaNum++;
}

static void vaciarUna()
{
    if (colaNum > 0) {
        Serial.println(cola[colaIni]);
        colaIni = (colaIni + 1) % COLA_N;
        colaNum--;
    } else if (colaPerdidas > 0) {
        Serial.printf("#AVISO cola de eventos llena: %lu lineas perdidas\n", (unsigned long)colaPerdidas);
        colaPerdidas = 0;
    }
}

// ---------------------------------------------------------------------------------------------
// Eventos EV
// ---------------------------------------------------------------------------------------------
static constexpr int64_t VACIO = -1;

struct Ev {
    int64_t     t_us;
    int32_t     seq;          // -1 = vacio
    const char *dir;          // TX / RX
    const char *tipo;         // PING / PONG / ?
    char        res[32];      // OK, CRC, TIMEOUT, DUTY, AJENO:<motivo>, ERR_TX:<codigo>, ERR_RX:<codigo|HDR>
    bool        hayRs;
    float       rssi, snr;
    bool        hayRem;
    float       rssiRem, snrRem;
    int64_t     toaMed, toaTeo, prep, rtt, turn, rxon;
    int32_t     len;
};

static Ev evNuevo(int64_t t, int32_t seq, const char *dir, const char *tipo, const char *res)
{
    Ev e;
    memset(&e, 0, sizeof(e));
    e.t_us = t;
    e.seq = seq;
    e.dir = dir;
    e.tipo = tipo;
    strncpy(e.res, res, sizeof(e.res) - 1);
    e.toaMed = e.toaTeo = e.prep = e.rtt = e.turn = e.rxon = VACIO;
    e.len = -1;
    return e;
}

static void __attribute__((format(printf, 3, 4))) anadir(char *l, size_t &n, const char *fmt, ...)
{
    if (n >= COLA_L) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(l + n, COLA_L - n, fmt, ap);
    va_end(ap);
    if (k > 0) {
        n += (size_t)k;
        if (n >= COLA_L) {
            n = COLA_L - 1;
        }
    }
}

static void anadirEntero(char *l, size_t &n, int64_t v)
{
    if (v == VACIO) {
        anadir(l, n, ",");
    } else {
        anadir(l, n, ",%ld", (long)v);
    }
}

static void evEncolar(const Ev &e)
{
    char l[COLA_L];
    size_t n = 0;
    l[0] = '\0';
    anadir(l, n, "EV,%lu,%c,%u,", (unsigned long)(e.t_us / 1000), cfg.rol, (unsigned)cfg.id);
    if (e.seq >= 0) {
        anadir(l, n, "%ld", (long)e.seq);
    }
    anadir(l, n, ",%s,%s,%s", e.dir, e.tipo, e.res);
    if (e.hayRs) {
        anadir(l, n, ",%.1f,%.2f", (double)e.rssi, (double)e.snr);
    } else {
        anadir(l, n, ",,");
    }
    if (e.hayRem) {
        anadir(l, n, ",%.1f,%.2f", (double)e.rssiRem, (double)e.snrRem);
    } else {
        anadir(l, n, ",,");
    }
    anadirEntero(l, n, e.toaMed);
    anadirEntero(l, n, e.toaTeo);
    anadirEntero(l, n, e.prep);
    anadirEntero(l, n, e.rtt);
    anadirEntero(l, n, e.turn);
    anadirEntero(l, n, e.rxon);
    anadirEntero(l, n, e.len < 0 ? VACIO : (int64_t)e.len);
    encolar(l);
}

// ---------------------------------------------------------------------------------------------
// Utilidades de radio
// ---------------------------------------------------------------------------------------------
static uint32_t vigilanteTxUs() { return VIGILANTE_TX_MS * 1000UL + 5UL * toaUs; }

// Vuelve a poner la radio en recepcion continua. Si falla, lo registra y se reintenta en loop().
static void escuchar(int64_t t)
{
    int16_t st = radioEscuchar();
    reintentarRx = (st != RADIOLIB_ERR_NONE);
    if (reintentarRx) {
        char r[32];
        snprintf(r, sizeof(r), "ERR_RX:%d", (int)st);
        evEncolar(evNuevo(t, -1, "RX", "?", r));
    }
}

// Paquete recibido: lee los datos y clasifica. Devuelve el codigo de readData().
struct Rx {
    int16_t  estado;
    size_t   len;
    float    rssi, snr;
    Decod    decod;
    Cabecera cab;
};

static Rx leerPaquete()
{
    Rx r;
    memset(&r, 0, sizeof(r));
    r.len    = radio.getPacketLength();            // SX126x.h:585
    r.estado = radio.readData(buf, 0);             // SX126x.cpp:537-575 (len 0 = todo el paquete, <= 255)
    r.rssi   = radio.getRSSI();                    // SX126x.cpp:637-647
    r.snr    = radio.getSNR();                     // SX126x.cpp:655-669
    r.decod  = Decod::CORTO;
    if (r.estado == RADIOLIB_ERR_NONE) {
        r.decod = decodificar(buf, r.len, cfg.id, r.cab);
    }
    return r;
}

// ---------------------------------------------------------------------------------------------
// Iniciador
// ---------------------------------------------------------------------------------------------
static void terminarIntercambio(int64_t t)
{
    finIntercambio = t;
    seqActual++;
    if (seqActual >= cfg.n) {
        char l[COLA_L];
        snprintf(l, sizeof(l), "END,%u,enviados=%lu,pong_ok=%lu", (unsigned)cfg.id,
                 (unsigned long)enviados, (unsigned long)pongOk);
        encolar(l);
        radio.standby();
        estado = Estado::CONFIGURADO;
    } else {
        estado = Estado::INI_ESPERA;
    }
}

static void pasoIniciador(int64_t t)
{
    int64_t tIrq = 0;

    switch (estado) {
    case Estado::INI_ESPERA: {
        int64_t objetivo = finIntercambio + (int64_t)cfg.gap_ms * 1000;
        if (hayPingAnterior) {
            int64_t ciclo = tPingAnteriorB + (int64_t)SUBBANDAS[cfg.subbanda].factor * toaUs +
                            (int64_t)MARGEN_CICLO_MS * 1000;
            objetivo = max(objetivo, ciclo);
        }
        objetivo = max(objetivo, duty.permitidoDesde(cfg.subbanda, toaUs));
        if (t < objetivo) {
            return;
        }
        Cabecera c = { TIPO_PING, cfg.id, (uint16_t)seqActual, 0, 0 };
        construir(buf, (uint8_t)cfg.len, c);
        ResTx r = radioTransmitir(buf, cfg.len);
        // Inicio de la TX = t_a (antes de startTransmit): la emision empieza durante la rampa del PA,
        // antes de t_b. Criterio conservador del limitador (duty.h).
        duty.registrar(cfg.subbanda, r.t_a_us, toaUs);
        if (r.estado != RADIOLIB_ERR_NONE) {
            radio.finishTransmit();
            char res[32];
            snprintf(res, sizeof(res), "ERR_TX:%d", (int)r.estado);
            Ev e = evNuevo(r.t_b_us, (int32_t)seqActual, "TX", "PING", res);
            e.prep = r.t_b_us - r.t_a_us;
            e.toaTeo = toaUs;
            e.len = cfg.len;
            evEncolar(e);
            terminarIntercambio(r.t_b_us);
            return;
        }
        tTxA = r.t_a_us;
        tTxB = r.t_b_us;
        tPingAnteriorB = tTxB;
        hayPingAnterior = true;
        estado = Estado::INI_TX;
        return;
    }

    case Estado::INI_TX:
        if (radioTomarIrq(tIrq)) {
            // Ventana critica: pasar a RX cuanto antes (el PONG llega tras guarda_ms)
            radio.finishTransmit();                 // SX126x.cpp:452-459
            int16_t st = radioEscuchar();
            int64_t tOn = ahoraUs();
            uint32_t toaMed = (uint32_t)(tIrq - tTxB);
            duty.corregirToa(cfg.subbanda, toaMed);
            enviados++;
            Ev e = evNuevo(tIrq, (int32_t)seqActual, "TX", "PING", "OK");
            e.toaMed = toaMed;
            e.toaTeo = toaUs;
            e.prep = tTxB - tTxA;
            e.rxon = tOn - tIrq;
            e.len = cfg.len;
            evEncolar(e);
            limiteRx = tIrq + (int64_t)esperaPongMs * 1000;
            estado = Estado::INI_RX;
            reintentarRx = (st != RADIOLIB_ERR_NONE);
            if (reintentarRx) {
                char r[32];
                snprintf(r, sizeof(r), "ERR_RX:%d", (int)st);
                evEncolar(evNuevo(tOn, (int32_t)seqActual, "RX", "PONG", r));
            }
        } else if (t - tTxB > (int64_t)vigilanteTxUs()) {
            radio.finishTransmit();
            Ev e = evNuevo(t, (int32_t)seqActual, "TX", "PING", "ERR_TX:VIGILANTE");
            e.toaTeo = toaUs;
            e.prep = tTxB - tTxA;
            e.len = cfg.len;
            evEncolar(e);
            terminarIntercambio(t);
        }
        return;

    case Estado::INI_RX:
        if (reintentarRx) {
            escuchar(t);
        }
        if (radioTomarIrq(tIrq)) {
            uint32_t irq = radio.getIrqFlags();     // SX126x.cpp:886-890 (bits: SX126x_commands.h:137-143)
            if (irq & RADIOLIB_SX126X_IRQ_RX_DONE) {
                Rx r = leerPaquete();
                if (r.estado == RADIOLIB_ERR_NONE && r.decod == Decod::OK && r.cab.tipo == TIPO_PONG &&
                    r.cab.seq == (uint16_t)seqActual) {
                    pongOk++;
                    Ev e = evNuevo(tIrq, (int32_t)seqActual, "RX", "PONG", "OK");
                    e.hayRs = true;  e.rssi = r.rssi;  e.snr = r.snr;
                    e.hayRem = true; e.rssiRem = rawARssi(r.cab.rssi_raw); e.snrRem = rawASnr(r.cab.snr_raw);
                    e.rtt = tIrq - tTxB;
                    e.len = (int32_t)r.len;
                    evEncolar(e);
                    radio.standby();
                    terminarIntercambio(tIrq);
                    return;
                }
                if (r.estado == RADIOLIB_ERR_CRC_MISMATCH) {
                    // Cabecera no fiable: se anota con el seq esperado
                    Ev e = evNuevo(tIrq, (int32_t)seqActual, "RX", "PONG", "CRC");
                    e.hayRs = true; e.rssi = r.rssi; e.snr = r.snr;
                    e.len = (int32_t)r.len;
                    evEncolar(e);
                    radio.standby();
                    terminarIntercambio(tIrq);
                    return;
                }
                char res[32];
                Ev e = evNuevo(tIrq, -1, "RX", "?", "");
                if (r.estado != RADIOLIB_ERR_NONE) {
                    snprintf(res, sizeof(res), "ERR_RX:%d", (int)r.estado);
                } else {
                    // Paquete valido pero no es el PONG esperado
                    snprintf(res, sizeof(res), "AJENO:%s", r.decod == Decod::OK ? "seq_o_tipo" : decodTexto(r.decod));
                    if (r.decod == Decod::OK || r.decod == Decod::CFG_MAL) {
                        e.seq = r.cab.seq;
                        e.tipo = (r.cab.tipo == TIPO_PING) ? "PING" : "PONG";
                    }
                    e.hayRs = true; e.rssi = r.rssi; e.snr = r.snr;
                }
                strncpy(e.res, res, sizeof(e.res) - 1);
                e.len = (int32_t)r.len;
                evEncolar(e);
            } else if (irq & RADIOLIB_SX126X_IRQ_HEADER_ERR) {
                evEncolar(evNuevo(tIrq, (int32_t)seqActual, "RX", "PONG", "ERR_RX:HDR"));
            } else {
                char res[32];
                snprintf(res, sizeof(res), "ERR_RX:IRQ_%04lX", (unsigned long)irq);
                evEncolar(evNuevo(tIrq, (int32_t)seqActual, "RX", "?", res));
            }
            // Seguir esperando el PONG: volver a RX (borra las IRQ en stageMode, SX126x.cpp:975)
            escuchar(ahoraUs());
        }
        if (ahoraUs() > limiteRx) {
            radio.standby();
            evEncolar(evNuevo(limiteRx, (int32_t)seqActual, "RX", "PONG", "TIMEOUT"));
            terminarIntercambio(ahoraUs());
        }
        return;

    default:
        return;
    }
}

// ---------------------------------------------------------------------------------------------
// Respondedor
// ---------------------------------------------------------------------------------------------
static void pasoRespondedor(int64_t t)
{
    int64_t tIrq = 0;

    switch (estado) {
    case Estado::RESP_RX:
        if (reintentarRx) {
            escuchar(t);
        }
        if (radioTomarIrq(tIrq)) {
            uint32_t irq = radio.getIrqFlags();
            if (irq & RADIOLIB_SX126X_IRQ_RX_DONE) {
                Rx r = leerPaquete();
                if (r.estado == RADIOLIB_ERR_NONE && r.decod == Decod::OK && r.cab.tipo == TIPO_PING) {
                    tRxPing = tIrq;
                    pingRx = r.cab;
                    rssiRawPing = rssiARaw(r.rssi);
                    snrRawPing = snrARaw(r.snr);
                    tTxObjetivo = tIrq + (int64_t)cfg.guarda_ms * 1000;
                    Ev e = evNuevo(tIrq, (int32_t)r.cab.seq, "RX", "PING", "OK");
                    e.hayRs = true; e.rssi = r.rssi; e.snr = r.snr;
                    e.len = (int32_t)r.len;
                    evEncolar(e);
                    estado = Estado::RESP_GUARDA;
                    return;
                }
                char res[32];
                Ev e = evNuevo(tIrq, -1, "RX", "?", "");
                if (r.estado == RADIOLIB_ERR_CRC_MISMATCH) {
                    snprintf(res, sizeof(res), "CRC");
                    e.tipo = "PING";
                    e.hayRs = true; e.rssi = r.rssi; e.snr = r.snr;
                } else if (r.estado != RADIOLIB_ERR_NONE) {
                    snprintf(res, sizeof(res), "ERR_RX:%d", (int)r.estado);
                } else {
                    snprintf(res, sizeof(res), "AJENO:%s", r.decod == Decod::OK ? "tipo" : decodTexto(r.decod));
                    if (r.decod == Decod::OK || r.decod == Decod::CFG_MAL) {
                        e.seq = r.cab.seq;
                        e.tipo = (r.cab.tipo == TIPO_PING) ? "PING" : "PONG";
                    }
                    e.hayRs = true; e.rssi = r.rssi; e.snr = r.snr;
                }
                strncpy(e.res, res, sizeof(e.res) - 1);
                e.len = (int32_t)r.len;
                evEncolar(e);
            } else if (irq & RADIOLIB_SX126X_IRQ_HEADER_ERR) {
                evEncolar(evNuevo(tIrq, -1, "RX", "PING", "ERR_RX:HDR"));
            } else {
                char res[32];
                snprintf(res, sizeof(res), "ERR_RX:IRQ_%04lX", (unsigned long)irq);
                evEncolar(evNuevo(tIrq, -1, "RX", "?", res));
            }
            // Siempre de vuelta a RX: no se depende de que el chip siga en RX tras un error
            escuchar(ahoraUs());
        }
        return;

    case Estado::RESP_GUARDA: {
        if (t < tTxObjetivo) {
            return;
        }
        if (!duty.permitido(cfg.subbanda, toaUs, t)) {
            Ev e = evNuevo(t, (int32_t)pingRx.seq, "TX", "PONG", "DUTY");
            e.toaTeo = toaUs;
            e.len = cfg.len;
            evEncolar(e);
            escuchar(t);
            estado = Estado::RESP_RX;
            return;
        }
        Cabecera c = { TIPO_PONG, cfg.id, pingRx.seq, rssiRawPing, snrRawPing };
        construir(buf, (uint8_t)cfg.len, c);
        ResTx r = radioTransmitir(buf, cfg.len);
        duty.registrar(cfg.subbanda, r.t_a_us, toaUs);   // inicio = t_a (conservador, ver duty.h)
        if (r.estado != RADIOLIB_ERR_NONE) {
            radio.finishTransmit();
            char res[32];
            snprintf(res, sizeof(res), "ERR_TX:%d", (int)r.estado);
            Ev e = evNuevo(r.t_b_us, (int32_t)pingRx.seq, "TX", "PONG", res);
            e.prep = r.t_b_us - r.t_a_us;
            e.toaTeo = toaUs;
            e.len = cfg.len;
            evEncolar(e);
            escuchar(ahoraUs());
            estado = Estado::RESP_RX;
            return;
        }
        tTxA = r.t_a_us;
        tTxB = r.t_b_us;
        estado = Estado::RESP_TX;
        return;
    }

    case Estado::RESP_TX:
        if (radioTomarIrq(tIrq)) {
            radio.finishTransmit();
            uint32_t toaMed = (uint32_t)(tIrq - tTxB);
            duty.corregirToa(cfg.subbanda, toaMed);
            Ev e = evNuevo(tIrq, (int32_t)pingRx.seq, "TX", "PONG", "OK");
            e.toaMed = toaMed;
            e.toaTeo = toaUs;
            e.prep = tTxB - tTxA;
            e.turn = tTxB - tRxPing;
            e.len = cfg.len;
            evEncolar(e);
            escuchar(ahoraUs());
            estado = Estado::RESP_RX;
        } else if (t - tTxB > (int64_t)vigilanteTxUs()) {
            radio.finishTransmit();
            Ev e = evNuevo(t, (int32_t)pingRx.seq, "TX", "PONG", "ERR_TX:VIGILANTE");
            e.toaTeo = toaUs;
            e.prep = tTxB - tTxA;
            e.len = cfg.len;
            evEncolar(e);
            escuchar(ahoraUs());
            estado = Estado::RESP_RX;
        }
        return;

    default:
        return;
    }
}

// ---------------------------------------------------------------------------------------------
// Ordenes
// ---------------------------------------------------------------------------------------------
static void imprimirEU868()
{
    const SubBanda &sb = SUBBANDAS[cfg.subbanda];
    Serial.printf("[EU868] cfg=%u rol=%c f=%lu.%03lu MHz P=%d dBm BW=%u kHz SF%u CR4/%u pre%u CRC on sync=0x%02X | "
                  "subbanda=%s dc<=%s | L=%u B ToA=%lu us | factor=%u periodo min=%lu ms\n",
                  (unsigned)cfg.id, cfg.rol, (unsigned long)(cfg.f_khz / 1000), (unsigned long)(cfg.f_khz % 1000),
                  (int)cfg.pot_dbm, (unsigned)cfg.bw_khz, (unsigned)cfg.sf, (unsigned)cfg.cr, (unsigned)PREAMBULO,
                  (unsigned)SYNC_WORD, sb.nombre, sb.dc, (unsigned)cfg.len, (unsigned long)toaUs,
                  (unsigned)sb.factor, (unsigned long)periodoMs);
}

static void ordenCfg(char *args)
{
    ConfigEnlace nueva;
    ErrorCfg e;
    if (!radioOk) {
        Serial.println("ERR,CFG,?,E_RADIO,la radio no se inicio al arrancar: no se acepta ninguna CFG");
        return;
    }
    if (enMarcha()) {
        Serial.printf("ERR,CFG,?,E_ESTADO,prueba en marcha (estado %s): enviar STOP antes de CFG\n", estadoTexto(estado));
        return;
    }
    if (!parsearCfg(args, nueva, e)) {
        Serial.printf("ERR,CFG,%s,%s,%s\n", e.id_txt, e.codigo, e.texto);
        return;
    }
    int16_t st = radioAplicar(nueva);
    if (st != RADIOLIB_ERR_NONE) {
        cfgValida = false;
        estado = Estado::IDLE;
        Serial.printf("ERR,CFG,%u,E_RADIO,%d,RadioLib rechazo la configuracion (radio en standby)\n", (unsigned)nueva.id, (int)st);
        return;
    }
    cfg = nueva;
    toaUs = (uint32_t)radio.getTimeOnAir(cfg.len);   // SX126x.h:634 / SX126x.cpp:812 (us)
    const uint16_t factor = SUBBANDAS[cfg.subbanda].factor;
    periodoMs = (uint32_t)(((uint64_t)toaUs * factor + 999ULL) / 1000ULL);
    esperaPongMs = cfg.guarda_ms + T_PREP_MS + (toaUs + 999UL) / 1000UL + MARGEN_PONG_MS + (toaUs + 9999UL) / 10000UL;
    cfgValida = true;
    estado = Estado::CONFIGURADO;
    Serial.printf("OK,CFG,%u,toa_us=%lu,factor=%u,periodo_ms=%lu,subbanda=%s,ldro=%s,espera_pong_ms=%lu\n",
                  (unsigned)cfg.id, (unsigned long)toaUs, (unsigned)factor, (unsigned long)periodoMs,
                  SUBBANDAS[cfg.subbanda].nombre, ldroAuto(cfg.sf, cfg.bw_khz) ? "on" : "off",
                  (unsigned long)esperaPongMs);
}

static void ordenStart()
{
    if (!cfgValida) {
        Serial.println("ERR,START,E_ESTADO,no hay CFG valida: enviar CFG antes de START");
        return;
    }
    if (enMarcha()) {
        Serial.printf("ERR,START,E_ESTADO,prueba ya en marcha (estado %s)\n", estadoTexto(estado));
        return;
    }
    Serial.printf("OK,START,%u\n", (unsigned)cfg.id);
    imprimirEU868();    // siempre antes de la primera TX
    int64_t t = ahoraUs();
    int64_t desde = duty.permitidoDesde(cfg.subbanda, toaUs);
    if (desde > t) {
        Serial.printf("#DUTY primera TX permitida dentro de %ld ms\n", (long)((desde - t) / 1000));
    }
    reintentarRx = false;
    if (cfg.rol == 'I') {
        seqActual = 0;
        enviados = 0;
        pongOk = 0;
        hayPingAnterior = false;
        finIntercambio = t;
        estado = Estado::INI_ESPERA;
    } else {
        escuchar(t);
        estado = Estado::RESP_RX;
    }
}

static void ordenStop()
{
    radio.standby();
    reintentarRx = false;
    estado = cfgValida ? Estado::CONFIGURADO : Estado::IDLE;
    Serial.printf("OK,STOP,seq=%lu\n", (unsigned long)seqActual);
}

static void procesarLinea(char *l)
{
    if (strcmp(l, "ID?") == 0) {
        Serial.printf("#ID,mac=%s,fw=enlace_v1,estado=%s\n", macStr, estadoTexto(estado));
    } else if (strcmp(l, "STATUS?") == 0) {
        if (cfgValida) {
            Serial.printf("#STATUS,estado=%s,cfg=%u,seq=%lu\n", estadoTexto(estado), (unsigned)cfg.id, (unsigned long)seqActual);
        } else {
            Serial.printf("#STATUS,estado=%s,cfg=-,seq=-\n", estadoTexto(estado));
        }
    } else if (strncmp(l, "CFG,", 4) == 0) {
        ordenCfg(l + 4);
    } else if (strcmp(l, "START") == 0) {
        ordenStart();
    } else if (strcmp(l, "STOP") == 0) {
        ordenStop();
    } else {
        Serial.printf("ERR,?,E_CMD,orden desconocida: '%s' (ordenes: ID? STATUS? CFG,... START STOP)\n", l);
    }
}

static char   linea[200];
static size_t lineaLen = 0;
static bool   lineaLarga = false;

static void leerSerie()
{
    while (Serial.available() > 0) {
        char ch = (char)Serial.read();
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            linea[lineaLen] = '\0';
            if (lineaLarga) {
                Serial.println("ERR,?,E_FMT,linea demasiado larga");
            } else if (lineaLen > 0) {
                procesarLinea(linea);
            }
            lineaLen = 0;
            lineaLarga = false;
            return;     // una orden por vuelta de loop()
        }
        if (lineaLen < sizeof(linea) - 1) {
            linea[lineaLen++] = ch;
        } else {
            lineaLarga = true;
        }
    }
}

// Ventanas en las que se puede escribir por serie sin retrasar la radio
static bool ventanaSegura()
{
    return estado != Estado::INI_TX && estado != Estado::RESP_GUARDA;
}

// ---------------------------------------------------------------------------------------------
// setup / loop
// ---------------------------------------------------------------------------------------------
void setup()
{
    boardInit();    // imprime "EFUSE MAC: ..." (board_heltec_v3.h)

    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    InicioRadio ir = radioIniciar();
    Serial.printf("[Radio] begin() = %d\n", (int)ir.begin_state);
    Serial.printf("[TCXO] solicitado %.2f V, RadioLib usa %.2f V\n", (double)TCXO_VOLTAGE_V, (double)ir.tcxo_v);
    if (ir.xtal) {
        Serial.println("[TCXO] AVISO: RadioLib ha caido a XTAL");
    }
    if (ir.estado != RADIOLIB_ERR_NONE) {
        Serial.printf("#ERROR radio no iniciada (codigo %d): no se aceptara CFG\n", (int)ir.estado);
    }
    radioOk = (ir.estado == RADIOLIB_ERR_NONE);
    radio.standby();
    duty.iniciar(ahoraUs());
    Serial.println("#enlace_v1 listo: radio en standby, sin TX hasta recibir una CFG valida y START");
    Serial.println("#ordenes: ID? STATUS? CFG,<id>,<I|R>,<f_kHz>,<bw_kHz>,<sf>,<cr>,<p_dBm>,<L>,<N>,<gap_ms>,<guarda_ms> START STOP");
    if (ir.estado != RADIOLIB_ERR_NONE) {
        // Sin radio no hay nada que hacer: solo se responde a ID? y STATUS?
        while (true) {
            if (Serial.available() > 0) {
                leerSerie();
            }
            delay(10);
        }
    }
}

void loop()
{
    int64_t t = ahoraUs();

    if (enMarcha()) {
        if (cfg.rol == 'I') {
            pasoIniciador(t);
        } else {
            pasoRespondedor(t);
        }
    }

    if (ventanaSegura()) {
        vaciarUna();
        leerSerie();
    }
}
