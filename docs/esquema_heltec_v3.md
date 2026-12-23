# Esquema de la Heltec WiFi LoRa 32 V3

- **Esquema oficial (V3.2):** https://resource.heltec.cn/download/WiFi_LoRa_32_V3/WiFi_LoRa_32_V3.2_Schematic_Diagram.pdf
- **Fecha de consulta:** 2026-11-14
- El PDF no se incluye en el repositorio porque el copyright es de Heltec.

> **Aviso:** nuestras placas son de la **revisión V3.4**, que no tiene esquema publicado.
> Los datos de abajo están verificados en el esquema de la **V3.2**.

## Datos verificados que usa `firmware/validacion_v3`

| Elemento | Dato (esquema V3.2) | Uso en el firmware |
|---|---|---|
| SX1262 NSS / SCK / MOSI / MISO | GPIO 8 / 9 / 10 / 11 | SPI de la radio |
| SX1262 RST / BUSY / DIO1 | GPIO 12 / 13 / 14 | `Module(...)` de RadioLib |
| SX1262 DIO2 | Controla el conmutador de antena (red ANT_SW_CTRL) | RadioLib lo activa en `begin()` (`SX126x.cpp:57`, RadioLib 7.8.1) |
| SX1262 DIO3 | Alimenta el TCXO de 32 MHz (salida a XTA, XTB sin conectar); **sin tensión nominal indicada** | `TCXO_VOLTAGE_V = 1.8f` (valor de MeshCore para heltec_v3), **pendiente de confirmar con Heltec para la V3.4** |
| OLED SDA / SCL / RST | GPIO 17 / 18 / 21 | `Wire.begin(17, 18)` y pulso de reset |
| Vext | GPIO 36, **activo a nivel bajo** | Se pone a nivel bajo antes de iniciar el OLED |
| LED | GPIO 35 | Se conmuta en cada TX/RX |
| Botón PRG | La red USER_Key **no está trazada** hasta el GPIO 0 en el esquema | Se usa GPIO 0. **Verificado** (2026-12-23): lo dice el datasheet de Heltec de la V3.2 («GPIO0, connect to PRG switch», `HTIT-WB32LA_V3.2.pdf`, tabla 2.2-1) y en nuestras cuatro V3.4 los logs de fase B registran las pulsaciones leídas en GPIO 0 |
| Batería: ADC_Ctrl | GPIO 37, activo a nivel **alto** (NPN S9013 → PMOS AO3401) | **No se usa** (batería desactivada) |
| Batería: divisor | 390 k / 100 k → V_BAT = 4,9 × V_ADC | **No se usa** |
| Batería: ADC_IN | GPIO no trazado en el esquema (ESPHome indica GPIO 1) | **No se usa** |
