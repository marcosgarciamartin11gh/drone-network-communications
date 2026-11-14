# Avisos de terceros

## LilyGo-LoRa-Series (LilyGO): licencia MIT

`src/main.cpp` deriva de `examples/T3S3Factory/T3S3Factory.ino` del repositorio
LilyGo-LoRa-Series (https://github.com/Xinyuan-LilyGO/LilyGo-LoRa-Series). Se ha partido de:
- `master` @ `1991b1ed70915d4f246b841f99f6027166ea7330`;
- la rama local `tfg-eu868` @ `c130bee42924a7359881b4b449957e26d2ed303f`, con la adaptación a EU868 hecha en este TFG.

`src/board_heltec_v3.h` es nuevo. Solo reescribe, de forma mínima, la impresión
de la MAC y la inicialización de Serial/SPI que había en `examples/T3S3Factory/LoRaBoards.cpp`.

El repositorio original no tiene fichero LICENSE en la raíz. La licencia aparece en la cabecera de cada fichero
(`@license MIT`, autor Lewis He):

- `T3S3Factory.ino`: Copyright (c) 2023 Shenzhen Xin Yuan Electronic Technology Co., Ltd
- `LoRaBoards.cpp`: Copyright (c) 2024 ShenZhen XinYuan Electronic Technology Co., Ltd

Texto de la licencia MIT:

```
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Librerías (descargadas por PlatformIO, no incluidas en el repo)

| Librería | Versión | Licencia |
|---|---|---|
| RadioLib (jgromes) | 7.8.1 | Ver la licencia en su repositorio |
| ESP8266 and ESP32 OLED driver for SSD1306 displays (ThingPulse) | 4.1.0 | Ver la licencia en su repositorio |
| AceButton (bxparks) | 1.3.3 | Ver la licencia en su repositorio |
