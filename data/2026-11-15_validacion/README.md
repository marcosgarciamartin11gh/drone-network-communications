# 2026-11-15 — Validación, fase A

Logs del monitor serie de PlatformIO (filtro `time`, horas del PC) con el firmware `firmware/validacion_v3`.

- Los `device-monitor-*.log` son **copias sin editar** de `firmware/validacion_v3/logs/`. Se comprobó con SHA-256 que
  cada copia es idéntica a su original.
- La placa sale de la línea `EFUSE MAC:` del propio log (tabla de MAC en `tools/analiza_fase_b.py`).

| Fichero | Placa (MAC) | COM | Primera hora | Última hora | Para qué es | SHA-256 |
|---|---|---|---|---|---|---|
| `device-monitor-261115-132139.log` | N1 (AC:A7:04:3C:73:90) | COM3 | 13:21:39.343 | 13:24:05.632 | Fase A de N1 | `b9eba5efac09ade58d3f0c39f911c2d33718945737ab6a9b2fe08da219c52a59` |
| `device-monitor-261115-134230.log` | N2 (AC:A7:04:3C:73:F8) | COM3 | 13:42:30.731 | 13:43:05.489 | Fase A de N2 | `120239de368a325279511bfc77429a414d4d38466092ca1b2fc1606fa89a4e01` |
| `device-monitor-261115-135700.log` | N3 (AC:A7:04:3C:77:40) | COM3 | 13:57:00.986 | 13:57:38.000 | Fase A de N3 | `6e2a3a32d7a6b3d223c4b9c0006e3928f34e0e73812b268e1cb0fc5700bb0063` |
| `device-monitor-261115-140218.log` | N4 (AC:A7:04:3C:66:64) | COM3 | 14:02:18.808 | 14:02:36.417 | Fase A de N4 | `6fbbc00177cc3b126e912afe15c28c5dd3e1b8ea4ecf72a5318b1eea0c1b927c` |
| `device-monitor-261115-140433.log` | N4 (AC:A7:04:3C:66:64) | COM3 | 14:04:33.806 | 14:04:34.992 | Sesión breve sin medida (solo arranque) | `c6d683f63ce5a5b5174c4ad2f5b97d8859ed22cc5658f6c70054894ff4885dce` |
