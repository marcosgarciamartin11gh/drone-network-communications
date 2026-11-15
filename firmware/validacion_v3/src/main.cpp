/**
 * @file      T3S3Factory.ino
 * @author    Lewis He (lewishe@outlook.com)
 * @license   MIT
 * @copyright Copyright (c) 2023  Shenzhen Xin Yuan Electronic Technology Co., Ltd
 * @date      2023-05-13
 *
 * Modificado 2026 para Heltec WiFi LoRa 32 V3 — TFG MASI (UC3M).
 * Origen: LilyGo-LoRa-Series, examples/T3S3Factory/T3S3Factory.ino, rama tfg-eu868 (c130bee).
 * Cambios respecto a tfg-eu868 (la lógica EU868 se mantiene sin cambios):
 *  - Placa: utilities.h/LoRaBoards.* sustituidos por board_heltec_v3.h.
 *  - Solo SX1262. Eliminadas las ramas SX1276/78/1280/LR1121 y RADIO_TX_CW (portadora continua).
 *  - changeFreq() se queda solo con la guarda EU868. Se elimina su cuerpo, que era inalcanzable
 *    (contenía otro transmit() y setFrequency(433..923)), y la tabla factory_freq[].
 *  - radio.begin() recibe los parámetros EU868 y TCXO_VOLTAGE_V. Su código de retorno se muestra
 *    por serie y en el OLED, y se avisa si RadioLib cae a XTAL.
 *  - Sin SD, PMU, GPS, sensores, BLE, WiFi, batería ni deep sleep.
 *  - 2026-11-15: CRC activado (setCRC(true); en LoRa cualquier len > 0 = CRC on, SX126x_config.cpp:544-545).
 *    El ToA con PL = 4 B no cambia (247808 us): con LDRO off el CRC cabe en los mismos símbolos de carga.
 *    Se registra la SNR (getSNR(), SX126x.h:567) por serie y en la pantalla RX, y RSSI/SNR de los
 *    paquetes con error de CRC. El resto de parámetros de radio no cambia.
 *  - 2026-11-15: correcciones de registro (sin cambios de radio): prefijos [RSSI-CRC]/[SNR-CRC] en los
 *    paquetes con error de CRC; readData() a un búfer temporal y copia a recvCounter solo si el paquete
 *    es válido; "[Radio] Starting to listen ... " termina con "success!" o con el mensaje de error.
 * Ver NOTICE.md.
 */

#include <Arduino.h>

// La V3 saca el puerto serie por un CP2102 (UART0). Con CDC on boot, Serial iría al USB nativo.
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
#error "ARDUINO_USB_CDC_ON_BOOT activo: la Heltec V3 usa CP2102 (UART0); no definirlo"
#endif

#include <Wire.h>
#include <SSD1306Wire.h>
#include "OLEDDisplayUi.h"
#include <RadioLib.h>
#include <AceButton.h>
#include <math.h>
#include "board_heltec_v3.h"

using namespace ace_button;

void radioTx(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y);
void radioRx(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y);
void hwInfo(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y);

#define RADIO_TYPE_STR  "SX1262"

// TFG MASI: EU868, sub-banda 868,0-868,6 MHz (25 mW PRA, duty cycle <= 1 %).
// Potencia conducida: P <= 16,15 dBm PIRE - G_ant + perdidas; G_ant supuesta <= 3 dBi -> 13 dBm.
#define CONFIG_RADIO_FREQ           868.1
#define CONFIG_RADIO_OUTPUT_POWER   13
#define CONFIG_RADIO_BW             125.0
#define TFG_EU868_GUARD
static_assert(CONFIG_RADIO_OUTPUT_POWER <= 13, "EU868: potencia > 13 dBm");
static_assert(CONFIG_RADIO_BW <= 125.0, "EU868: BW > 125 kHz");
static_assert(CONFIG_RADIO_FREQ - CONFIG_RADIO_BW / 2000.0 >= 868.0 &&
              CONFIG_RADIO_FREQ + CONFIG_RADIO_BW / 2000.0 <= 868.6,
              "EU868: el espectro se sale de 868,0-868,6 MHz");

SX1262 radio = new Module(PIN_LORA_NSS, PIN_LORA_DIO1, PIN_LORA_RST, PIN_LORA_BUSY);

enum TransmissionDirection {
    LORA_NONE = 0,
    TRANSMISSION = 1,
    RECEIVE = 2,
};

// save transmission state between loops
int             transmissionState = RADIOLIB_ERR_NONE;
bool            transmittedFlag = false;
uint32_t        transmissionCounter = 0;
uint32_t        recvCounter = 0;
float           radioRSSI   =   0;
float           radioSNR    =   0;      // TFG MASI: SNR del último paquete válido (getSNR(), SX126x.h:567)

bool            isRadioOnline = false;
int16_t         radioBeginState = RADIOLIB_ERR_UNKNOWN;   // código devuelto por radio.begin()
bool            tcxoFallbackXtal = false;                 // RadioLib ha caído a XTAL (SX126x.cpp:1447-1457)
uint32_t        radioRunInterval = 0;

SSD1306Wire     display(0x3c, PIN_OLED_SDA, PIN_OLED_SCL);
OLEDDisplayUi   ui( &display );
FrameCallback   frames[] = { hwInfo,  radioTx, radioRx};
AceButton       button;
TransmissionDirection  transmissionDirection = LORA_NONE;

// TFG MASI: control de duty cycle. Unica ruta de transmision: txEU868().
// Periodo minimo entre inicios de TX = TX_DUTY_FACTOR x ToA (120 -> ~0,83 %).
#define TX_DUTY_FACTOR  120UL
#define TX_PAYLOAD_LEN  sizeof(transmissionCounter)   // 4 B
static uint32_t txMinPeriodMs = 0;      // calculado en setup() con radio.getTimeOnAir()
static uint32_t lastTxStartMs = 0;
static bool     txEverSent    = false;

static bool txEU868()
{
    if (txEverSent && (millis() - lastTxStartMs < txMinPeriodMs)) {
        return false;                   // bloqueado por duty cycle
    }
    lastTxStartMs = millis();
    txEverSent = true;
    transmissionState = radio.transmit((uint8_t *)&transmissionCounter, TX_PAYLOAD_LEN);
    return true;
}


void setFlag(void)
{
    // we got a packet, set the flag
    transmittedFlag = true;
}

void changeFreq()
{
#if defined(TFG_EU868_GUARD)
    Serial.println("[EU868] changeFreq() desactivado: frecuencia fija 868.1 MHz");
    return;
#endif
    // TFG MASI: aquí estaba el barrido 433-923 MHz de LilyGO (inalcanzable con TFG_EU868_GUARD); eliminado.
}

void handleEvent(AceButton *button, uint8_t eventType, uint8_t buttonState)
{
    int state ;
    static uint8_t frameCounter = 1;
    switch (eventType) {
    case AceButton::kEventClicked:
        Serial.printf("frameCounter : %d\n", frameCounter);
        switch (frameCounter) {
        case 0:
            break;
        case 1:
            Serial.println("Start transmit");
            if (!txEU868()) {
                Serial.println(F("[EU868] TX bloqueada por duty cycle; el bucle TX enviara cuando toque"));
            } else if (transmissionState != RADIOLIB_ERR_NONE) {
                Serial.println(F("[Radio] transmit packet failed!"));
            }
            break;
        case 2:
            Serial.println("Start receive");
            state = radio.startReceive();
            if (state != RADIOLIB_ERR_NONE) {
                Serial.println(F("[Radio] Received packet failed!"));
            }
            break;
        default:
            break;
        }
        frameCounter++;
        ui.nextFrame();
        frameCounter %= sizeof(frames) / sizeof(frames[0]);
        transmissionDirection = static_cast<TransmissionDirection>(frameCounter);
        break;
    case AceButton::kEventLongPressed:
        // TFG MASI: deep sleep eliminado en el port a Heltec V3
        Serial.println("Long pressed! (deep sleep desactivado)");
        break;
    case AceButton::kEventDoubleClicked:
        changeFreq();
        break;
    }
}

void setup()
{
    boardInit();

    delay(1000);

    const uint8_t btn_num = PIN_BUTTON;
    pinMode(PIN_BUTTON, INPUT_PULLUP);
    button.init(btn_num);
    ButtonConfig *buttonConfig = button.getButtonConfig();
    buttonConfig->setEventHandler(handleEvent);
    buttonConfig->setFeature(ButtonConfig::kFeatureSuppressClickBeforeDoubleClick);
    buttonConfig->setFeature(ButtonConfig::kFeatureDoubleClick);
    buttonConfig->setFeature(ButtonConfig::kFeatureLongPress);

    // Initialising the UI will init the display too.
    ui.setTargetFPS(60);

    // You can change this to
    // TOP, LEFT, BOTTOM, RIGHT
    ui.setIndicatorPosition(BOTTOM);

    // Defines where the first frame is located in the bar.
    ui.setIndicatorDirection(LEFT_RIGHT);

    // You can change the transition that is used
    // SLIDE_LEFT, SLIDE_RIGHT, SLIDE_UP, SLIDE_DOWN
    ui.setFrameAnimation(SLIDE_LEFT);

    // Add frames
    ui.setFrames(frames, sizeof(frames) / sizeof(frames[0]));

    ui.disableAutoTransition();

    // Initialising the UI will init the display too.
    ui.init();

    display.flipScreenVertically();

    Serial.printf("[%s]:", RADIO_TYPE_STR);
    Serial.print(F("Radio Initializing ... "));
    // TFG MASI: begin() recibe directamente los parámetros EU868 (no los de por defecto, 434 MHz / 10 dBm)
    // y la tensión del TCXO por DIO3. Firma: SX1262.h:58 (RadioLib 7.8.1).
    // DIO2 como RF switch lo activa RadioLib dentro de begin() (SX126x.cpp:57).
    int  state = radio.begin(CONFIG_RADIO_FREQ, CONFIG_RADIO_BW, 10, 6, 0xAB,
                             CONFIG_RADIO_OUTPUT_POWER, 12, TCXO_VOLTAGE_V);
    radioBeginState = state;
    if ( state == RADIOLIB_ERR_NONE) {
        Serial.println(F("success!"));
    } else {
        Serial.println(F("failed!"));
    }
    Serial.printf("[Radio] begin() = %d\n", (int)radioBeginState);
    isRadioOnline = state == RADIOLIB_ERR_NONE;

    // TFG MASI: si el TCXO no arranca, RadioLib pone tcxoVoltage = 0 y reintenta con XTAL sin avisar
    // (SX126x.cpp:1447-1457), y begin() puede devolver 0 igualmente. Aquí se detecta.
    Serial.printf("[TCXO] solicitado %.2f V, RadioLib usa %.2f V\n",
                  (double)TCXO_VOLTAGE_V, (double)radio.tcxoVoltage);
    if (isRadioOnline && fabsf(radio.tcxoVoltage - TCXO_VOLTAGE_V) > 0.01f) {
        tcxoFallbackXtal = true;
        Serial.println(F("[TCXO] AVISO: RadioLib ha caido a XTAL"));
    }

    /*
     *   Sets carrier frequency.
     *   SX1268/SX1262 : Allowed values are in range from 150.0 to 960.0 MHz.
     * * * */

    if (radio.setFrequency(CONFIG_RADIO_FREQ) == RADIOLIB_ERR_INVALID_FREQUENCY) {
        Serial.println(F("Selected frequency is invalid for this module!"));
        while (true);
    }

    /*
    *   Sets LoRa link bandwidth.
    *   SX1268/SX1262 : Allowed values are 7.8, 10.4, 15.6, 20.8, 31.25, 41.7, 62.5, 125.0, 250.0 and 500.0 kHz.
    * * * */
    if (radio.setBandwidth(CONFIG_RADIO_BW) == RADIOLIB_ERR_INVALID_BANDWIDTH) {
        Serial.println(F("Selected bandwidth is invalid for this module!"));
        while (true);
    }


    /*
    * Sets LoRa link spreading factor.
    * SX1262        :  Allowed values range from 5 to 12.
    * * * */
    if (radio.setSpreadingFactor(10) == RADIOLIB_ERR_INVALID_SPREADING_FACTOR) {
        Serial.println(F("Selected spreading factor is invalid for this module!"));
        while (true);
    }

    /*
    * Sets LoRa coding rate denominator.
    * SX1278/SX1276/SX1268/SX1262 : Allowed values range from 5 to 8. Only available in LoRa mode.
    * * * */
    if (radio.setCodingRate(6) == RADIOLIB_ERR_INVALID_CODING_RATE) {
        Serial.println(F("Selected coding rate is invalid for this module!"));
        while (true);
    }

    /*
    * Sets LoRa sync word.
    * SX1278/SX1276/SX1268/SX1262/SX1280 : Sets LoRa sync word. Only available in LoRa mode.
    * * */
    if (radio.setSyncWord(0xAB) != RADIOLIB_ERR_NONE) {
        Serial.println(F("Unable to set sync word!"));
        while (true);
    }

    /*
    * Sets transmission output power.
    * SX1262        :  Allowed values are in range from -9 to 22 dBm. This method is virtual to allow override from the SX1261 class.
    * * * */
    if (radio.setOutputPower(CONFIG_RADIO_OUTPUT_POWER) == RADIOLIB_ERR_INVALID_OUTPUT_POWER) {
        Serial.println(F("Selected output power is invalid for this module!"));
        while (true);
    }

    /*
    * Sets current limit for over current protection at transmitter amplifier.
    * SX1262/SX1268 : Allowed values range from 45 to 120 mA in 2.5 mA steps and 120 to 240 mA in 10 mA steps.
    * NOTE: set value to 0 to disable overcurrent protection
    * * * */
    if (radio.setCurrentLimit(140) == RADIOLIB_ERR_INVALID_CURRENT_LIMIT) {
        Serial.println(F("Selected current limit is invalid for this module!"));
        while (true);
    }

    /*
    * Sets preamble length for LoRa or FSK modem.
    * SX1262/SX1268 : Allowed values range from 1 to 65535.
    * * */
    if (radio.setPreambleLength(12) == RADIOLIB_ERR_INVALID_PREAMBLE_LENGTH) {
        Serial.println(F("Selected preamble length is invalid for this module!"));
        while (true);
    }

    // Enables or disables CRC check of received packets.
    // TFG MASI (2026-11-15): CRC activado. Firma setCRC(uint8_t len, ...) (SX126x.h:521): true -> len 1 -> CRC on en LoRa.
    if (radio.setCRC(true) == RADIOLIB_ERR_INVALID_CRC_CONFIGURATION) {
        Serial.println(F("Selected CRC is invalid for this module!"));
        while (true);
    }

    // TFG MASI: periodo minimo entre TX a partir del ToA real (RadioLib devuelve microsegundos)
    {
        RadioLibTime_t toa_us = radio.getTimeOnAir(TX_PAYLOAD_LEN);
        txMinPeriodMs = (toa_us * TX_DUTY_FACTOR + 999UL) / 1000UL;   // us x factor -> ms, redondeo hacia arriba
        Serial.printf("[EU868] f=%.1f MHz P=%d dBm BW=%.1f kHz SF10 CR4/6 pre12 CRC on | PL=%u B ToA=%lu us | "
                      "factor=%lu periodo min=%lu ms\n",
                      CONFIG_RADIO_FREQ, CONFIG_RADIO_OUTPUT_POWER, CONFIG_RADIO_BW,
                      (unsigned)TX_PAYLOAD_LEN, (unsigned long)toa_us,
                      TX_DUTY_FACTOR, (unsigned long)txMinPeriodMs);
    }

    // set the function that will be called
    // when new packet is received
    radio.setPacketReceivedAction(setFlag);

    // start listening for LoRa packets
    Serial.print(F("[Radio] Starting to listen ... "));
    state = radio.startReceive();
    if (state == RADIOLIB_ERR_NONE) {
        Serial.println(F("success!"));
    } else {
        Serial.println(F("[Radio] Received packet failed!"));
    }

}

void loop()
{
    button.check();
    ui.update();
    delay(2);
}




void radioTx(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y)
{
    display->setTextAlignment(TEXT_ALIGN_LEFT);

    if (millis() - radioRunInterval > 1000) {

        if (transmittedFlag) {
            // reset flag
            transmittedFlag = false;
            if (transmissionState == RADIOLIB_ERR_NONE) {
                // packet was successfully sent
                Serial.println(F("transmission finished!"));

                // NOTE: when using interrupt-driven transmit method,
                //       it is not possible to automatically measure
                //       transmission data rate using getDataRate()

            } else {
                Serial.print(F("failed, code "));
                Serial.println(transmissionState);

            }

            // clean up after transmission is finished
            // this will ensure transmitter is disabled,
            // RF switch is powered down etc.
            radio.finishTransmit();
        }

        // TFG MASI: el envio ya no depende de transmittedFlag; lo decide txEU868() (duty cycle)
        if (txEU868()) {
            Serial.printf("[Radio] Packet #%lu sent, state %d\n",
                          (unsigned long)transmissionCounter, transmissionState);
            transmissionCounter++;
            digitalWrite(PIN_LED, 1 - digitalRead(PIN_LED));
        }

        radioRunInterval = millis();

    }
    display->drawString(0 + x, 0 + y, "Radio Tx");
    display->drawString(0 + x, 12 + y, "FREQ :" + String(CONFIG_RADIO_FREQ));
    display->drawString(0 + x, 24 + y, "TX :" + String(transmissionCounter));
    display->drawString(0 + x, 36 + y, "BW :" + String(CONFIG_RADIO_BW));

}


void radioRx(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y)
{
    display->setFont(ArialMT_Plain_10);
    // The coordinates define the left starting point of the text
    display->setTextAlignment(TEXT_ALIGN_LEFT);

    // check if the flag is set
    if (transmittedFlag) {
        Serial.println("Radio RX done !");

        digitalWrite(PIN_LED, 1 - digitalRead(PIN_LED));

        // reset flag
        transmittedFlag = false;

        // TFG MASI: se lee a un búfer temporal; readData() copia el payload incluso con error de CRC
        // (SX126x.cpp:565-572), así que solo se pasa a recvCounter si el paquete es válido.
        uint8_t rxBuf[sizeof(recvCounter)] = { 0 };     // 4 B
        int state = radio.readData(rxBuf, sizeof(rxBuf));

        if (state == RADIOLIB_ERR_NONE) {
            // packet was successfully received
            memcpy(&recvCounter, rxBuf, sizeof(recvCounter));
            radioRSSI = radio.getRSSI();
            radioSNR  = radio.getSNR();

            Serial.println(F("[Radio] Received packet!"));
            Serial.print(F("[Payload]  ")); Serial.println(recvCounter);
            Serial.print(F("[RSSI]  ")); Serial.println(radioRSSI);
            Serial.print(F("[SNR]  ")); Serial.println(radioSNR);

        } else if (state == RADIOLIB_ERR_CRC_MISMATCH) {
            // packet was received, but is malformed
            Serial.println(F("[Radio] CRC error!"));
            // TFG MASI: RSSI/SNR del paquete corrupto (estado del último paquete, getPacketStatus()),
            // con prefijo -CRC para que [RSSI]/[SNR] solo aparezcan en paquetes válidos.
            // No se copian a radioRSSI/radioSNR ni a recvCounter: la OLED sigue mostrando el último paquete válido.
            Serial.print(F("[RSSI-CRC]  ")); Serial.println(radio.getRSSI());
            Serial.print(F("[SNR-CRC]  ")); Serial.println(radio.getSNR());

        } else {
            // some other error occurred
            Serial.print(F("[Radio] Failed, code "));
            Serial.println(state);
        }

        // put module back to listen mode
        radio.startReceive();

    }

    display->drawString(0 + x, 0 + y, "Radio Rx");
    display->drawString(0 + x, 10 + y, "FREQ :" + String(CONFIG_RADIO_FREQ));
    // TFG MASI: SNR en la misma línea. Peor caso "RSSI:-127.50 SNR:-32.00" = 120 px (ArialMT_Plain_10) <= 128.
    display->drawString(0 + x, 22 + y, "RSSI:" + String(radioRSSI) + " SNR:" + String(radioSNR));
    display->drawString(0 + x, 36 + y, "RX :" + String(recvCounter));


}

void hwInfo(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y)
{
    // TFG MASI: sin SD ni batería. Se muestran el código de radio.begin() y el estado del TCXO.
    display->setFont(ArialMT_Plain_10);
    display->setTextAlignment(TEXT_ALIGN_LEFT);
    display->drawString(0 + x, 0 + y, "Heltec V3");
    display->drawString(0 + x, 10 + y, "Radio  ");
    display->drawString(50 + x, 10 + y, isRadioOnline & 1 ? RADIO_TYPE_STR : "NA");
    display->drawString(0 + x, 20 + y, "begin:");
    display->drawString(50 + x, 20 + y, String(radioBeginState));
    display->drawString(0 + x, 30 + y, "TCXO:");
    display->drawString(50 + x, 30 + y, tcxoFallbackXtal ? "XTAL!" : String(radio.tcxoVoltage, 1) + " V");
}
