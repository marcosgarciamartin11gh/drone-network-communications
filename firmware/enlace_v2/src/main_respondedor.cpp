/**
 * @file  main_respondedor.cpp
 * @brief enlace_v2, respondedor autonomo (N2): sin PC, con bateria. TFG MASI, UC3M.
 *
 *  - Arranca en RX con el ultimo SF guardado (SF7 si falta o no es 7 ni 10).
 *  - UNICA ruta de transmision: responder(), a la que solo se llega con un PING o un CIERRE valido y si el
 *    limitador de duty cycle lo permite. Ni el boton ni el puerto serie pueden provocar una TX.
 *  - PRG 2 s: alterna SF7 y SF10. Un toque corto no hace nada.
 *  - Los contadores solo se ponen a cero con el primer PING de un bloque nuevo (paquete.h).
 *  - Si falla la radio o Rx Boosted no se lee como 0x96: ERROR en la OLED y sin TX.
 *
 * Por serie (opcional): eventos EV (registro.h) y las ordenes de consulta ID? y STATUS?
 */
#include <Arduino.h>

// La V3 saca el puerto serie por un CP2102 (UART0). Con CDC on boot, Serial iria al USB nativo.
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
#error "ARDUINO_USB_CDC_ON_BOOT activo: la Heltec V3 usa CP2102 (UART0); no definirlo"
#endif

#include <Preferences.h>
#include <SSD1306Wire.h>
#include <esp_timer.h>
#include "board_heltec_v3.h"
#include "boton.h"
#include "duty.h"
#include "registro.h"

using namespace enlace;

enum class Estado : uint8_t { ERROR_RADIO, RX, GUARDA, TX };

static Estado           estado = Estado::ERROR_RADIO;
static uint8_t          sf = SF_A;
static uint32_t         toaUs = 0;
static uint8_t          arranques = 0;
static bool             nvsOk = false;
static bool             boostedOk = false;
static bool             reintentarRx = false;
static LimitadorDuty    duty;
static ContadoresBloque cont;
static BotonLargo       boton;
static Preferences      prefs;
static char             macStr[18];

// Paquete al que se esta respondiendo
static Paquete peticion;            // PING o CIERRE
static Medidas medPeticion;
static Paquete respuesta;
static int64_t tRxPeticion = 0, tTxA = 0, tTxB = 0;

// OLED
static SSD1306Wire  oled(0x3c, PIN_OLED_SDA, PIN_OLED_SCL);
static bool         pintar = false;
static bool         hayMedida = false;
static Medidas      ultimaMedida;   // del ultimo PING
static int64_t      tUltimoPing = 0;
static bool         avisoSinPing = false;
static uint32_t     pintadoMaxUs = 0;
static constexpr int64_t SIN_PING_US = 10 * 1000000LL;

static inline int64_t ahoraUs() { return esp_timer_get_time(); }

// ---------------------------------------------------------------------------------------------
// OLED: SF en grande. Solo se dibuja al empezar una TX (el micro espera a TxDone) o sin trafico.
// ---------------------------------------------------------------------------------------------
static void dibujar()
{
    const int64_t t0 = ahoraUs();
    char l[32];
    oled.clear();
    oled.setTextAlignment(TEXT_ALIGN_LEFT);
    oled.setFont(ArialMT_Plain_24);
    if (estado == Estado::ERROR_RADIO) {
        oled.drawString(0, 0, "ERROR");
        oled.setFont(ArialMT_Plain_10);
        oled.drawString(0, 28, boostedOk ? "radio: sin TX" : "radio o Rx Boosted: sin TX");
        oled.drawString(0, 40, "Pulsar RST y mirar el log");
    } else {
        snprintf(l, sizeof(l), "SF%u", (unsigned)sf);
        oled.drawString(0, 0, l);
        oled.setFont(ArialMT_Plain_10);
        if (cont.hay) {
            snprintf(l, sizeof(l), "Bl. %u", (unsigned)cont.bloque);
        } else {
            snprintf(l, sizeof(l), "Bl. -");
        }
        oled.drawString(66, 0, l);
        snprintf(l, sizeof(l), "PING %u", (unsigned)cont.tot.ping_rx);
        oled.drawString(66, 12, l);
        snprintf(l, sizeof(l), "Duty %u   Arranques %u", (unsigned)cont.tot.pong_duty, (unsigned)arranques);
        oled.drawString(0, 28, l);
        if (hayMedida) {
            snprintf(l, sizeof(l), "RSSI %.1f SNR %.2f", -ultimaMedida.rssi_raw / 2.0, ultimaMedida.snr_raw / 4.0);
        } else {
            snprintf(l, sizeof(l), "RSSI -  SNR -");
        }
        oled.drawString(0, 40, l);
        oled.drawString(0, 52, avisoSinPing ? "SIN PING" : (nvsOk ? "RX Boosted" : "RX Boosted, FALLO FLASH"));
    }
    oled.display();
    pintar = false;
    const uint32_t us = (uint32_t)(ahoraUs() - t0);
    if (us > pintadoMaxUs) {
        pintadoMaxUs = us;
        snprintf(l, sizeof(l), "#OLED max %lu us", (unsigned long)us);
        encolar(l);
    }
}

// ---------------------------------------------------------------------------------------------
// Radio
// ---------------------------------------------------------------------------------------------
static void escuchar()
{
    const int16_t st = radioEscuchar();
    reintentarRx = (st != RADIOLIB_ERR_NONE);
    if (reintentarRx) {
        char r[24];
        snprintf(r, sizeof(r), "ERR_RX:%d", (int)st);
        evEncolar('R', evNuevo(ahoraUs(), -1, -1, "RX", "?", r));
    }
    estado = Estado::RX;
}

static void recibir(int64_t tIrq)
{
    const uint32_t irq = radioIrq();
    if (!(irq & RADIOLIB_SX126X_IRQ_RX_DONE)) {
        char r[24];
        if (irq & RADIOLIB_SX126X_IRQ_HEADER_ERR) {
            snprintf(r, sizeof(r), "ERR_RX:HDR");
        } else {
            snprintf(r, sizeof(r), "ERR_RX:IRQ_%04lX", (unsigned long)irq);
        }
        evEncolar('R', evNuevo(tIrq, -1, -1, "RX", "?", r));
        escuchar();
        return;
    }

    const Rx r = radioLeer();
    const bool valido = r.estado == RADIOLIB_ERR_NONE && r.decod == Decod::OK &&
                        (r.paq.tipo == TIPO_PING || r.paq.tipo == TIPO_CIERRE);
    if (!valido) {      // sin respuesta
        char res[24];
        if (r.estado == RADIOLIB_ERR_CRC_MISMATCH) {
            snprintf(res, sizeof(res), "CRC");
        } else if (r.estado != RADIOLIB_ERR_NONE) {
            snprintf(res, sizeof(res), "ERR_RX:%d", (int)r.estado);
        } else {
            snprintf(res, sizeof(res), "AJENO:%s", r.decod == Decod::OK ? "tipo" : decodTexto(r.decod));
        }
        Ev e = evNuevo(tIrq, -1, -1, "RX", "?", res);
        e.med = &r.med;
        e.len = (int32_t)r.len;
        evEncolar('R', e);
        escuchar();
        return;
    }

    peticion    = r.paq;
    medPeticion = r.med;
    tRxPeticion = tIrq;
    if (peticion.tipo == TIPO_PING) {       // el CIERRE no cuenta ni cambia lo que muestra la OLED
        cont.ping(peticion.bloque);
        ultimaMedida = r.med;
        hayMedida    = true;
        tUltimoPing  = tIrq;
        avisoSinPing = false;
    }
    Ev e = evNuevo(tIrq, peticion.bloque, peticion.seq, "RX", tipoTexto(peticion.tipo), "OK");
    e.med = &r.med;
    e.len = (int32_t)r.len;
    evEncolar('R', e);
    estado = Estado::GUARDA;
}

// UNICA funcion que transmite. Solo se llama desde Estado::GUARDA.
static void responder(int64_t t)
{
    const bool esPing = peticion.tipo == TIPO_PING;
    respuesta.tipo      = esPing ? TIPO_PONG : TIPO_RESUMEN;
    respuesta.bloque    = peticion.bloque;
    respuesta.seq       = peticion.seq;
    respuesta.pot_dbm   = peticion.pot_dbm;     // ya validada en decodificar(): -9 a 13 dBm
    respuesta.med       = medPeticion;
    respuesta.arranques = arranques;

    if (!duty.permitido(SUBBANDA, toaUs, t)) {
        if (esPing) {
            cont.pongBloqueado();
        }
        Ev e = evNuevo(t, respuesta.bloque, respuesta.seq, "TX", tipoTexto(respuesta.tipo), "DUTY");
        e.toaTeo = toaUs;
        evEncolar('R', e);
        escuchar();
        return;
    }

    respuesta.tot   = cont.de(peticion.bloque);
    respuesta.flags = (uint8_t)((cont.conoce(peticion.bloque) ? FLAG_BLOQUE : 0) |
                                (boostedOk ? FLAG_BOOSTED : 0) | (nvsOk ? FLAG_NVS : 0));
    uint8_t buf[LEN_B];
    construir(buf, respuesta);
    const ResTx r = radioTransmitir(buf, respuesta.pot_dbm);
    duty.registrar(SUBBANDA, r.t_a_us, toaUs);      // aunque falle: criterio conservador
    tTxA = r.t_a_us;
    tTxB = r.t_b_us;
    if (r.estado != RADIOLIB_ERR_NONE) {
        radioFinTx();
        if (esPing) {
            cont.pongError();
        }
        char res[24];
        snprintf(res, sizeof(res), "ERR_TX:%d", (int)r.estado);
        evEncolar('R', evNuevo(r.t_b_us, respuesta.bloque, respuesta.seq, "TX", tipoTexto(respuesta.tipo), res));
        escuchar();
        return;
    }
    estado = Estado::TX;
    pintar = true;          // la OLED se dibuja mientras dura la TX
}

static void finTx(int64_t t, bool ok)
{
    radioFinTx();
    Ev e = evNuevo(t, respuesta.bloque, respuesta.seq, "TX", tipoTexto(respuesta.tipo), ok ? "OK" : "ERR_TX:VIGILANTE");
    if (ok) {
        const uint32_t toaMed = (uint32_t)(t - tTxB);
        duty.corregirToa(SUBBANDA, toaMed);
        e.toaMed = toaMed;
        e.turn   = tTxB - tRxPeticion;
    } else if (respuesta.tipo == TIPO_PONG) {
        cont.pongError();
    }
    e.resp   = &respuesta;
    e.hayPot = true;
    e.pot    = respuesta.pot_dbm;
    e.toaTeo = toaUs;
    e.prep   = tTxB - tTxA;
    e.len    = LEN_B;
    escuchar();             // antes que formatear el evento
    evEncolar('R', e);
}

static void pasoRadio()
{
    int64_t tIrq = 0;
    const int64_t t = ahoraUs();
    switch (estado) {
    case Estado::RX:
        if (reintentarRx) {
            escuchar();
        }
        if (radioTomarIrq(tIrq)) {
            recibir(tIrq);
        }
        break;
    case Estado::GUARDA:
        if (t >= tRxPeticion + (int64_t)GUARDA_MS * 1000) {
            responder(t);
        }
        break;
    case Estado::TX:
        if (radioTomarIrq(tIrq)) {
            finTx(tIrq, true);
        } else if (t - tTxB > (int64_t)VIGILANTE_TX_MS * 1000 + 5LL * toaUs) {
            finTx(t, false);
        }
        break;
    case Estado::ERROR_RADIO:
        break;
    }
}

// ---------------------------------------------------------------------------------------------
// Cambio de SF con PRG (solo en RX). No toca los contadores ni el limitador de duty cycle.
// ---------------------------------------------------------------------------------------------
static void cambiarSf()
{
    const uint8_t nuevo = (sf == SF_A) ? SF_B : SF_A;
    const int16_t st = radioFijarSf(nuevo);
    const uint8_t gan = radioLeerRxGain();
    boostedOk = (gan == RXGAIN_BOOSTED);
    if (st != RADIOLIB_ERR_NONE || !boostedOk) {
        radioStandby();
        estado = Estado::ERROR_RADIO;
        Serial.printf("#ERROR al cambiar a SF%u (codigo %d, RXGAIN 0x%02X): no se transmitira nada\n",
                      (unsigned)nuevo, (int)st, (unsigned)gan);
        dibujar();
        return;
    }
    sf = nuevo;
    toaUs = radioToaUs();
    escuchar();
    if (prefs.putUChar("sf", sf) != 1) {
        nvsOk = false;
        Serial.println("#ERROR no se ha podido guardar el SF en la flash");
    }
    Serial.printf("#SF%u por PRG; ToA=%lu us; RXGAIN 0x%02X\n", (unsigned)sf, (unsigned long)toaUs, (unsigned)gan);
    pintar = true;
}

static void ordenSerie(const char *l)
{
    if (strcmp(l, "ID?") == 0) {
        Serial.printf("#ID,mac=%s,fw=enlace_v2,rol=respondedor\n", macStr);
    } else if (strcmp(l, "STATUS?") == 0) {
        Serial.printf("#STATUS,sf=%u,rxgain=0x%02X,arranques=%u,nvs=%s,bloque=%ld,ping_rx=%u,pong_duty=%u,pong_err=%u\n",
                      (unsigned)sf, (unsigned)radioLeerRxGain(), (unsigned)arranques, nvsOk ? "OK" : "ERROR",
                      cont.hay ? (long)cont.bloque : -1L, (unsigned)cont.tot.ping_rx,
                      (unsigned)cont.tot.pong_duty, (unsigned)cont.tot.pong_err);
    } else {
        Serial.println("ERR,?,E_CMD,el respondedor solo admite ID? y STATUS?");
    }
}

// ---------------------------------------------------------------------------------------------
void setup()
{
    boardInit();            // imprime "EFUSE MAC: ..."
    pinMode(PIN_BUTTON, INPUT_PULLUP);

    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    // Contador de arranques y SF guardados (Preferences.h:32, :39 y :58)
    nvsOk = prefs.begin("enlace_v2", false);
    if (nvsOk) {
        arranques = (uint8_t)(prefs.getUChar("arranques", 0) + 1);
        nvsOk = prefs.putUChar("arranques", arranques) == 1;
        const uint8_t guardado = prefs.getUChar("sf", 0);
        sf = sfValido(guardado) ? guardado : SF_A;
    }
    Serial.printf("[NVS] %s arranques=%u SF%u\n", nvsOk ? "OK" : "ERROR", (unsigned)arranques, (unsigned)sf);

    if (!oled.init()) {
        Serial.println("#AVISO la OLED no se ha iniciado");
    }
    oled.flipScreenVertically();

    const InicioRadio ir = radioIniciar(sf);
    radioImprimirInicio(ir);
    boostedOk = ir.rxgain == RXGAIN_BOOSTED;
    duty.iniciar(ahoraUs());
    if (!ir.ok()) {
        dibujar();          // ERROR; estado se queda en ERROR_RADIO
        return;
    }
    toaUs = radioToaUs();
    Serial.printf("[EU868] rol=R f=%lu.%03lu MHz BW=%u kHz SF%u CR4/%u pre%u CRC on sync=0x%02X P=la que pida el "
                  "PING, %d a %d dBm | subbanda=%s dc<=%s | L=%u B ToA=%lu us | factor=%u\n",
                  (unsigned long)(F_KHZ / 1000), (unsigned long)(F_KHZ % 1000), (unsigned)BW_KHZ, (unsigned)sf,
                  (unsigned)CR_DEN, (unsigned)PREAMBULO, (unsigned)SYNC_WORD, (int)POT_MIN_DBM, (int)POT_MAX_DBM,
                  SUBBANDAS[SUBBANDA].nombre, SUBBANDAS[SUBBANDA].dc, (unsigned)LEN_B, (unsigned long)toaUs,
                  (unsigned)SUBBANDAS[SUBBANDA].factor);
    Serial.println("#enlace_v2 respondedor listo: en RX; solo transmite como respuesta a un PING o CIERRE valido");
    estado = Estado::RX;
    dibujar();
    tUltimoPing = ahoraUs();
    escuchar();
}

void loop()
{
    pasoRadio();

    static bool pideCambio = false;
    if (boton.muestra(digitalRead(PIN_BUTTON) == LOW, millis())) {
        pideCambio = true;
    }
    // Primero el paquete que ya haya llegado; despues, el boton
    if (pideCambio && estado == Estado::RX && !radioIrqPendiente()) {
        pideCambio = false;
        cambiarSf();
    }

    if (estado == Estado::RX && !avisoSinPing && ahoraUs() - tUltimoPing > SIN_PING_US) {
        avisoSinPing = true;
        pintar = true;
    }
    if (pintar && (estado == Estado::TX || (estado == Estado::RX && !radioIrqPendiente()))) {
        dibujar();
    }

    if (estado != Estado::GUARDA) {     // no retrasar la respuesta escribiendo por serie
        vaciarUna();
        char *l = nullptr;
        if (estado != Estado::TX && leerLinea(l)) {
            ordenSerie(l);
        }
    }
}
