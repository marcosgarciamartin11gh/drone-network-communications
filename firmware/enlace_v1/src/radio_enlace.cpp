/**
 * @file  radio_enlace.cpp
 * @brief Capa de radio de enlace_v1. Referencias: RadioLib 7.8.1 en .pio/libdeps/heltec_v3/RadioLib/src.
 */
#include "radio_enlace.h"
#include "board_heltec_v3.h"
#include "config_enlace.h"
#include <esp_timer.h>
#include <math.h>

namespace enlace {

SX1262 radio = new Module(PIN_LORA_NSS, PIN_LORA_DIO1, PIN_LORA_RST, PIN_LORA_BUSY);

// La ISR guarda el instante y levanta la bandera. DIO1 se engancha en flanco de subida
// (SX126x_config.cpp:12-14) y sigue alto hasta que se borran las IRQ del chip, asi que no puede
// volver a saltar mientras main.cpp lee g_tIrq.
static volatile bool    g_irq  = false;
static volatile int64_t g_tIrq = 0;

static void ARDUINO_ISR_ATTR isrDio1()
{
    g_tIrq = esp_timer_get_time();   // esp_timer.h:198; micros() la usa en ISR (esp32-hal-misc.c:166-169)
    g_irq  = true;
}

bool radioTomarIrq(int64_t &t_us)
{
    if (!g_irq) {
        return false;
    }
    t_us  = g_tIrq;
    g_irq = false;
    return true;
}

bool ldroAuto(uint8_t sf, uint16_t bw_khz)
{
    return (float)(1UL << sf) / (float)bw_khz >= 16.0f;
}

InicioRadio radioIniciar()
{
    InicioRadio r = { RADIOLIB_ERR_UNKNOWN, RADIOLIB_ERR_UNKNOWN, 0.0f, false };

    // SX1262::begin(freq, bw, sf, cr, syncWord, power, preambleLength, tcxoVoltage, useRegulatorLDO):
    // SX1262.h:58 / SX1262.cpp:71. Solo configura; no transmite.
    r.begin_state = radio.begin(869.525f, 125.0f, 7, 5, SYNC_WORD, 13, PREAMBULO, TCXO_VOLTAGE_V);
    r.tcxo_v = radio.tcxoVoltage;
    r.xtal = (r.begin_state == RADIOLIB_ERR_NONE) && (fabsf(radio.tcxoVoltage - TCXO_VOLTAGE_V) > 0.01f);
    if (r.begin_state != RADIOLIB_ERR_NONE) {
        r.estado = r.begin_state;
        return r;
    }

    int16_t st;
    if ((st = radio.setSyncWord(SYNC_WORD)) != RADIOLIB_ERR_NONE)          { r.estado = st; return r; }  // SX126x.h:415
    if ((st = radio.setPreambleLength(PREAMBULO)) != RADIOLIB_ERR_NONE)    { r.estado = st; return r; }  // SX126x.h:439
    if ((st = radio.setCRC(true)) != RADIOLIB_ERR_NONE)                     { r.estado = st; return r; }  // SX126x.h:521
    if ((st = radio.setCurrentLimit(CORRIENTE_MAX_MA)) != RADIOLIB_ERR_NONE) { r.estado = st; return r; }  // SX126x.h:422
    // P1 (c): standby con XOSC, el TCXO sigue encendido entre TX y RX (SX126x_config.cpp:747-758).
    if ((st = radio.setStandbyXOSC(true)) != RADIOLIB_ERR_NONE)            { r.estado = st; return r; }  // SX126x.h:864

    radio.setDio1Action(isrDio1);   // SX126x.h:257
    r.estado = RADIOLIB_ERR_NONE;
    return r;
}

int16_t radioAplicar(const ConfigEnlace &c)
{
    int16_t st;
    if ((st = radio.standby()) != RADIOLIB_ERR_NONE)                              return st;  // SX126x_commands.cpp:67
    if ((st = radio.setFrequency((float)c.f_khz / 1000.0f)) != RADIOLIB_ERR_NONE) return st;  // SX1262.cpp:174-189
    if ((st = radio.setBandwidth((float)c.bw_khz)) != RADIOLIB_ERR_NONE)          return st;  // SX126x_config.cpp:44-93
    if ((st = radio.setSpreadingFactor(c.sf)) != RADIOLIB_ERR_NONE)               return st;  // SX126x_config.cpp:95-106
    if ((st = radio.setCodingRate(c.cr, false)) != RADIOLIB_ERR_NONE)             return st;  // SX126x_config.cpp:108-137
    if ((st = radio.setOutputPower(c.pot_dbm)) != RADIOLIB_ERR_NONE)              return st;  // SX1262.cpp:191-206
    return RADIOLIB_ERR_NONE;
}

ResTx radioTransmitir(const uint8_t *buf, size_t len)
{
    ResTx r;
    // stageMode(TX) no pasa a standby (SX126x.cpp:996-1097): se hace aqui, como transmit() (SX126x.cpp:216),
    // para no escribir el buffer con la radio en RX.
    radio.standby();
    g_irq = false;
    r.t_a_us = esp_timer_get_time();
    // PhysicalLayer.cpp:160-172 -> stageMode (DIO1 = TX_DONE, SX126x.cpp:1034) + launchMode
    // (SetTx y espera a BUSY bajo = fin de la rampa del PA, SX126x.cpp:1115-1124)
    r.estado = radio.startTransmit(buf, len);
    r.t_b_us = esp_timer_get_time();
    return r;
}

int16_t radioEscuchar()
{
    g_irq = false;
    // PhysicalLayer.h:501 / PhysicalLayer.cpp:135-148. stageMode(RX) pasa a standby, borra las IRQ
    // (SX126x.cpp:960-976) y launchMode pone RX continuo (RX_TIMEOUT_INF, SX126x_commands.h:78).
    return radio.startReceive(RADIOLIB_SX126X_RX_TIMEOUT_INF, RADIOLIB_IRQ_RX_DEFAULT_FLAGS,
                              (1UL << RADIOLIB_IRQ_RX_DONE) | (1UL << RADIOLIB_IRQ_HEADER_ERR), 0);
}

}  // namespace enlace
