# 2026-12-06 — Validación, fase B (par N3/N4)

Logs del monitor serie de PlatformIO (filtro `time`, horas del PC) con el firmware `firmware/validacion_v3`.

- Los `device-monitor-*.log` son **copias sin editar** de `firmware/validacion_v3/logs/`. Se comprobó con SHA-256 que
  cada copia es idéntica a su original.
- La placa sale de la línea `EFUSE MAC:` del propio log (tabla de MAC en `tools/analiza_fase_b.py`).
- `tramos.csv` contiene las ventanas de cada sentido (`sentido,inicio,fin`), **anotadas a mano durante la prueba**
  con la hora del PC. Es la entrada de `tools/analiza_fase_b.py`.

| Fichero | Placa (MAC) | COM | Primera hora | Última hora | Para qué es | SHA-256 |
|---|---|---|---|---|---|---|
| `device-monitor-261206-122308.log` | N4 (AC:A7:04:3C:66:64) | COM3 | 12:23:08.885 | 12:23:10.067 | Sesión interrumpida al reconectar la placa, que cambió de ubicación USB (1-3 → 1-4). Solo contiene el arranque y queda fuera de los tramos | `adb6570f94a2e7608871e59f5008026e41bf2f5371320e07a19ea00d48eb4244` |
| `device-monitor-261206-122622.log` | N3 (AC:A7:04:3C:77:40) | COM4 | 12:26:22.849 | 12:45:44.808 | Fase B, N3 en los tramos N3>N4 y N4>N3 | `8354ddd8dd1b7642e65244fd93bd4906165a9bd69346dc28b210e6cf0e6cd0ce` |
| `device-monitor-261206-122830.log` | N4 (AC:A7:04:3C:66:64) | COM3 | 12:28:30.855 | 12:45:46.555 | Fase B, N4 en los tramos N3>N4 y N4>N3: monitor reabierto tras la reconexión | `36cbcaf9529f88f888bb4380bab548b1f8057b20f766f9df78af4320e13316de` |
