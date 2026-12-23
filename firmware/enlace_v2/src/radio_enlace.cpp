/**
 * @file  radio_enlace.cpp
 * @brief Capa de radio de enlace_v2. Referencias: RadioLib 7.8.1 (.pio/libdeps/<env>/RadioLib/src).
 */
#include "radio_enlace.h"
#include "board_heltec_v3.h"
#include <esp_timer.h>
#include <math.h>

namespace enlace {

// Se guarda el puntero al Module: SPIreadRegister() y SPIreadStream() son publicas (Module.h:295 y :337),
// mientras que SX126x::readRegister() y getPacketStatus() son protected (SX126x.h:866-895).
static Module *const modulo = new Module(PIN_LORA_NSS, PIN_LORA_DIO1, PIN_LORA_RST, PIN_LORA_BUSY);
static SX1262 radio = modulo;

static volatile bool    g_irq  = false;
static volatile int64_t g_tIrq = 0;

static void ARDUINO_ISR_ATTR isrDio1()
{
    g_tIrq = esp_timer_get_time();
    g_irq  = true;
}

bool radioIrqPendiente() { return g_irq; }

bool radioTomarIrq(int64_t &t_us)
{
    if (!g_irq) {
        return false;
    }
    t_us  = g_tIrq;
    g_irq = false;
    return true;
}

uint8_t radioLeerRxGain() { return modulo->SPIreadRegister(RADIOLIB_SX126X_REG_RX_GAIN); }   // 0x08AC

static int16_t configurar(uint8_t sf, InicioRadio &r)
{
    int16_t st;
    // SX1262::begin(freq, bw, sf, cr, syncWord, power, preambleLength, tcxoVoltage): SX1262.h:58. No transmite.
    r.begin_state = radio.begin((float)F_KHZ / 1000.0f, (float)BW_KHZ, sf, CR_DEN, SYNC_WORD, POT_MIN_DBM,
                                PREAMBULO, TCXO_VOLTAGE_V);
    r.tcxo_v = radio.tcxoVoltage;
    if (r.begin_state != RADIOLIB_ERR_NONE) return r.begin_state;
    r.xtal = fabsf(radio.tcxoVoltage - TCXO_VOLTAGE_V) > 0.01f;

    if ((st = radio.setCRC(true)) != RADIOLIB_ERR_NONE)                      return st;   // SX126x.h:521
    if ((st = radio.setCurrentLimit(CORRIENTE_MAX_MA)) != RADIOLIB_ERR_NONE) return st;   // SX126x.h:422
    if ((st = radio.setStandbyXOSC(true)) != RADIOLIB_ERR_NONE)              return st;   // SX126x.h:864
    // begin() NO activa Rx Boosted: siempre despues. SX126x.h:489, SX126x_config.cpp:399-415
    if ((st = radio.setRxBoostedGainMode(true)) != RADIOLIB_ERR_NONE)        return st;
    r.rxgain = radioLeerRxGain();
    radio.setDio1Action(isrDio1);                                                         // SX126x.h:257
    return RADIOLIB_ERR_NONE;
}

InicioRadio radioIniciar(uint8_t sf)
{
    InicioRadio r = { RADIOLIB_ERR_UNKNOWN, RADIOLIB_ERR_UNKNOWN, 0.0f, false, 0 };
    r.estado = configurar(sf, r);
    radio.standby();
    return r;
}

void radioImprimirInicio(const InicioRadio &ir)
{
    Serial.printf("[Radio] begin() = %d\n", (int)ir.begin_state);
    Serial.printf("[TCXO] solicitado %.2f V, RadioLib usa %.2f V\n", (double)TCXO_VOLTAGE_V, (double)ir.tcxo_v);
    if (ir.xtal) {
        Serial.println("[TCXO] AVISO: RadioLib ha caido a XTAL");
    }
    Serial.printf("[RXGAIN] registro 0x08AC = 0x%02X (%s\n", (unsigned)ir.rxgain,
                  ir.rxgain == RXGAIN_BOOSTED ? "Boosted) OK" : "se esperaba 0x96, Boosted) ERROR");
    if (!ir.ok()) {
        Serial.printf("#ERROR radio no valida (codigo %d, RXGAIN 0x%02X): no se transmitira nada\n",
                      (int)ir.estado, (unsigned)ir.rxgain);
    }
}

int16_t radioFijarSf(uint8_t sf)
{
    if (!sfValido(sf)) return RADIOLIB_ERR_INVALID_SPREADING_FACTOR;
    int16_t st = radio.standby();
    if (st != RADIOLIB_ERR_NONE) return st;
    g_irq = false;
    return radio.setSpreadingFactor(sf);      // SX126x_config.cpp:95-106
}

uint32_t radioToaUs() { return (uint32_t)radio.getTimeOnAir(LEN_B); }   // SX126x.cpp:812, en us

ResTx radioTransmitir(const uint8_t *buf, int8_t pot_dbm)
{
    ResTx r;
    radio.standby();        // no escribir el bufer con la radio en RX (como SX126x::transmit())
    g_irq = false;
    r.t_a_us = r.t_b_us = esp_timer_get_time();
    // Ultima barrera: la potencia ya se ha validado al decodificar el paquete o la CFG.
    r.estado = potValida(pot_dbm) ? radio.setOutputPower(pot_dbm) : RADIOLIB_ERR_INVALID_OUTPUT_POWER;  // SX1262.cpp:191
    if (r.estado != RADIOLIB_ERR_NONE) {
        return r;           // no se ha transmitido
    }
    r.t_a_us = esp_timer_get_time();
    r.estado = radio.startTransmit(buf, LEN_B);     // PhysicalLayer.cpp:160
    r.t_b_us = esp_timer_get_time();
    return r;
}

void radioFinTx()   { radio.finishTransmit(); }     // SX126x.cpp:452-459
void radioStandby() { radio.standby(); g_irq = false; }
uint32_t radioIrq() { return radio.getIrqFlags(); } // SX126x.cpp:886

int16_t radioEscuchar()
{
    g_irq = false;
    return radio.startReceive(RADIOLIB_SX126X_RX_TIMEOUT_INF, RADIOLIB_IRQ_RX_DEFAULT_FLAGS,
                              (1UL << RADIOLIB_IRQ_RX_DONE) | (1UL << RADIOLIB_IRQ_HEADER_ERR), 0);
}

Rx radioLeer()
{
    static uint8_t buf[256];        // readData(buf, 0) puede copiar hasta 255 B (SX126x.cpp:537-575)
    Rx r;
    memset(&r, 0, sizeof(r));
    r.len    = radio.getPacketLength();
    r.estado = radio.readData(buf, 0);
    r.decod  = Decod::LONGITUD;
    // GetPacketStatus en LoRa: RssiPkt, SnrPkt, SignalRssiPkt (datasheet Rev. 1.2, tabla 13-79).
    // SPIreadStream() ya descarta el byte de estado (Module.cpp:422-425).
    uint8_t d[3] = { 0, 0, 0 };
    modulo->SPIreadStream(RADIOLIB_SX126X_CMD_GET_PACKET_STATUS, d, 3);
    r.med.rssi_raw = d[0];
    r.med.snr_raw  = (int8_t)d[1];
    r.med.sig_raw  = d[2];
    if (r.estado == RADIOLIB_ERR_NONE) {
        r.decod = decodificar(buf, r.len, r.paq);
    }
    return r;
}

}  // namespace enlace
