# tfg-masi

Repositorio del TFG sobre la red de drones del laboratorio MASI (UC3M).
El foco actual es el bloque 3: LoRa (EU868, 868 MHz) como red paralela o de respaldo de la mesh WiFi, para MAVLink de bajo caudal.
Funciona en LoRa punto a punto o mesh, **no** en LoRaWAN.

## Estructura

```
firmware/   proyectos PlatformIO propios
  validacion_v3/   firmware de validación para la Heltec WiFi LoRa 32 V3 (port de tfg-eu868)
tools/      scripts Python: lectura serie, logging, puente MAVLink
analysis/   procesado y gráficas
data/       medidas en bruto (CSV); nunca se editan a mano
docs/       notas, montajes, fotos, registro de decisiones
```

## Restricciones radio

Están aplicadas en el firmware mediante `static_assert` y control de duty cycle:
- Sub-banda 868,0–868,6 MHz, con f_c = 868,1 MHz y BW 125 kHz.
- 13 dBm conducidos.
- Periodo mínimo entre transmisiones = 120 × ToA (≈ 0,83 % de duty cycle).

## Licencia

Este repositorio aún no tiene licencia propia.
El código derivado de LilyGO conserva su licencia MIT: ver `firmware/validacion_v3/NOTICE.md`.
