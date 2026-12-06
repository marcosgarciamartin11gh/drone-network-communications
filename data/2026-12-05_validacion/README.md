# 2026-12-05 — Validación, fase B (par N1/N2, ~2,10 m)

Logs del monitor serie de PlatformIO (filtro `time`, horas del PC) con el firmware `firmware/validacion_v3`.

- Los `device-monitor-*.log` son **copias sin editar** de `firmware/validacion_v3/logs/`. Se comprobó con SHA-256 que
  cada copia es idéntica a su original.
- La placa sale de la línea `EFUSE MAC:` del propio log (tabla de MAC en `tools/analiza_fase_b.py`).
- `tramos.csv` contiene las ventanas de cada sentido (`sentido,inicio,fin`), **anotadas a mano durante la prueba**
  con la hora del PC. Es la entrada de `tools/analiza_fase_b.py`.

| Fichero | Placa (MAC) | COM | Primera hora | Última hora | Para qué es | SHA-256 |
|---|---|---|---|---|---|---|
| `device-monitor-261205-122120.log` | N2 (AC:A7:04:3C:73:F8) | COM3 | 12:21:20.516 | 12:41:38.676 | Fase B, N2 en los tramos N1>N2 y N2>N1 | `156f0e1be9a6205340ed7a272e2bcb11b6fb8fea125ac85c9e9a66a42fdc3f7d` |
| `device-monitor-261205-122151.log` | N1 (AC:A7:04:3C:73:90) | COM4 | 12:21:51.091 | 12:41:27.967 | Fase B, N1 en los tramos N1>N2 y N2>N1 | `72cf52872c2cb112498b90e9074be81611ec3981259ed44b87bd1799cfcd8538` |
