// ===========================================================================================
// COPIA LITERAL (decision P3, 2026-12-06) de firmware/validacion_v3/src/board_heltec_v3.h,
// etiqueta fw-validacion-v3 (commit 2f43ad0). Desde esta linea hacia abajo, sin cambios.
// SHA-256 del original: 3d773c4383968518acf9eef2abb956e04231ca9587110abe7b8a3179f438a97f
// No editar aqui: si cambia la placa, cambiar el original y volver a copiar (y actualizar el hash).
// ===========================================================================================
/**
 * @file      board_heltec_v3.h
 * @brief     Inicialización mínima de la Heltec WiFi LoRa 32 V3 (TFG MASI).
 *
 * Sustituye a utilities.h + LoRaBoards.cpp/.h de LilyGo-LoRa-Series. Solo se reescriben,
 * de forma mínima, Serial.begin, SPI.begin, el LED y la impresión de la MAC
 * (getChipInfo() de LoRaBoards.cpp, MIT, (c) 2024 ShenZhen XinYuan Electronic Technology Co., Ltd).
 * Ver NOTICE.md.
 *
 * Origen de los pines:
 *  - Símbolos de la variante PlatformIO: framework-arduinoespressif32 3.20017.241212,
 *    variants/heltec_wifi_lora_32_V3/pins_arduino.h. Cada pin se comprueba al compilar con static_assert.
 *  - Contrastados con la tabla de C:\dev\CLAUDE.md y con el esquema oficial V3.2
 *    (docs/esquema_heltec_v3.md). Nuestras placas son de la revisión V3.4, que no tiene esquema publicado.
 */
#pragma once

#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <esp_mac.h>

// ---------------------------------------------------------------------------
// SX1262 (SPI)                     variante          CLAUDE.md / esquema V3.2
// ---------------------------------------------------------------------------
constexpr uint8_t PIN_LORA_NSS  = 8;   // SS = 8            8
constexpr uint8_t PIN_LORA_SCK  = 9;   // SCK = 9           9
constexpr uint8_t PIN_LORA_MOSI = 10;  // MOSI = 10         10
constexpr uint8_t PIN_LORA_MISO = 11;  // MISO = 11         11
constexpr uint8_t PIN_LORA_RST  = 12;  // RST_LoRa = 12     12
constexpr uint8_t PIN_LORA_BUSY = 13;  // BUSY_LoRa = 13    13
constexpr uint8_t PIN_LORA_DIO1 = 14;  // DIO0 = 14 (*)     14
// (*) La variante llama "DIO0" a este pin, pero el SX1262 no tiene DIO0: es DIO1 (IRQ).
//     Solo se compara su valor; ese símbolo no se usa en el código.

static_assert(PIN_LORA_NSS  == SS,        "NSS no coincide con pins_arduino.h");
static_assert(PIN_LORA_SCK  == SCK,       "SCK no coincide con pins_arduino.h");
static_assert(PIN_LORA_MOSI == MOSI,      "MOSI no coincide con pins_arduino.h");
static_assert(PIN_LORA_MISO == MISO,      "MISO no coincide con pins_arduino.h");
static_assert(PIN_LORA_RST  == RST_LoRa,  "RST no coincide con pins_arduino.h");
static_assert(PIN_LORA_BUSY == BUSY_LoRa, "BUSY no coincide con pins_arduino.h");
static_assert(PIN_LORA_DIO1 == DIO0,      "DIO1 no coincide con pins_arduino.h (DIO0)");

// ---------------------------------------------------------------------------
// Radio: DIO2 / DIO3 (pines del SX1262, no del ESP32; solo documentación)
// ---------------------------------------------------------------------------
// DIO2 -> controla el conmutador de antena (red ANT_SW_CTRL, esquema V3.2).
//         RadioLib 7.8.1 lo activa dentro de begin(): SX1262::begin() -> SX126x::begin()
//         -> setDio2AsRfSwitch(true) (SX126x.cpp:57, con RADIOLIB_ASSERT en :58).
//         Si falla, begin() devuelve el código de error, que se muestra al arrancar.
// DIO3 -> alimenta el TCXO de 32 MHz (salida a XTA, XTB sin conectar; esquema V3.2,
//         sin tensión nominal indicada).

// 1,8 V: valor de MeshCore para heltec_v3; topología verificada en el esquema V3.2; tensión nominal pendiente de confirmar con Heltec para la V3.4
constexpr float TCXO_VOLTAGE_V = 1.8f;

// ---------------------------------------------------------------------------
// OLED SSD1306 (I2C) y alimentación   variante          CLAUDE.md / esquema V3.2
// ---------------------------------------------------------------------------
constexpr uint8_t PIN_OLED_SDA = 17;  // SDA_OLED = 17   17  (ojo: SDA/SCL por defecto de la variante = 41/42)
constexpr uint8_t PIN_OLED_SCL = 18;  // SCL_OLED = 18   18
constexpr uint8_t PIN_OLED_RST = 21;  // RST_OLED = 21   21
constexpr uint8_t PIN_VEXT     = 36;  // Vext = 36       36, activo a nivel BAJO (esquema V3.2)
constexpr uint8_t PIN_LED      = 35;  // LED_BUILTIN=35  35

static_assert(PIN_OLED_SDA == SDA_OLED,    "SDA OLED no coincide con pins_arduino.h");
static_assert(PIN_OLED_SCL == SCL_OLED,    "SCL OLED no coincide con pins_arduino.h");
static_assert(PIN_OLED_RST == RST_OLED,    "RST OLED no coincide con pins_arduino.h");
static_assert(PIN_VEXT     == Vext,        "Vext no coincide con pins_arduino.h");
static_assert(PIN_LED      == LED_BUILTIN, "LED no coincide con pins_arduino.h");

// Botón PRG: la variante no lo define. GPIO 0 sale de CLAUDE.md, pero en el esquema
// V3.2 la red USER_Key no está trazada hasta el GPIO 0. PENDIENTE.
constexpr uint8_t PIN_BUTTON = 0;

// ---------------------------------------------------------------------------
// Batería: DESACTIVADA (ni lectura ni pantalla)
// ---------------------------------------------------------------------------
// El factor x2 del test de LilyGO (analogReadMilliVolts(ADC_PIN) * 2) NO vale para esta placa.
// Datos verificados en el esquema V3.2 (todavía sin usar):
//   - ADC_Ctrl = GPIO 37, activo a nivel ALTO (NPN S9013 -> PMOS AO3401): hay que activarlo para medir.
//   - Divisor 390k/100k -> V_BAT = 4,9 x V_ADC.
//   - El GPIO de ADC_IN no está trazado en el esquema (ESPHome indica GPIO 1).

// ---------------------------------------------------------------------------
// Inicialización mínima de la placa
// ---------------------------------------------------------------------------
static inline void boardInit()
{
    Serial.begin(115200);
    Serial.println("boardInit (Heltec WiFi LoRa 32 V3)");

    // MAC para etiquetar las placas N1-N4 (como getChipInfo() de LoRaBoards.cpp)
    uint8_t mac[6];
    char macStr[18] = { 0 };
    esp_efuse_mac_get_default(mac);
    snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    Serial.print("EFUSE MAC: ");
    Serial.println(macStr);

    // Bus SPI de la radio
    SPI.begin(PIN_LORA_SCK, PIN_LORA_MISO, PIN_LORA_MOSI);

    // LED (encendido al arrancar, como en el test de LilyGO)
    pinMode(PIN_LED, OUTPUT);
    digitalWrite(PIN_LED, HIGH);

    // Vext a nivel BAJO -> alimenta el OLED. Hay que hacerlo antes de iniciarlo.
    pinMode(PIN_VEXT, OUTPUT);
    digitalWrite(PIN_VEXT, LOW);
    delay(50);

    // Pulso de reset del OLED (misma secuencia que LoRaBoards.cpp:745-748)
    pinMode(PIN_OLED_RST, OUTPUT);
    digitalWrite(PIN_OLED_RST, HIGH); delay(20);
    digitalWrite(PIN_OLED_RST, LOW);  delay(20);
    digitalWrite(PIN_OLED_RST, HIGH); delay(20);

    // I2C del OLED, explícito (SDA 17, SCL 18)
    Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL);
}
