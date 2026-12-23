# 2026-12-23_barrido_v1 — Barrido v1 de enlace_v1

Logs en bruto de `tools/barrido_enlace.py` con el firmware `firmware/enlace_v1` (cada línea con la hora
del PC, `HH:MM:SS.mmm > `). **No se editan.** La placa sale de la MAC (`ID?` / `EFUSE MAC:`).
Plan: `barrido_v1.csv` (copia en esta carpeta), SHA-256 `c938b26c5ce7159902b2bd498ac8b4c776c79f5a88541c80a0a5c8f2bd6bfa35`. Resumen por punto en `sesion.csv`.

| Fichero | Placa (MAC) | COM | Primera hora | Última hora | Uso | SHA-256 |
|---|---|---|---|---|---|---|
| `enlace-N1-261223-110055.log` | N1 (AC:A7:04:3C:73:90) | COM4 | 11:00:55.310 | 11:38:04.793 | Barrido v1, iniciador | `bdce134940a05778dca94c40f8e070003e7dedcf12b42a226902614b42885a54` |
| `enlace-N2-261223-110055.log` | N2 (AC:A7:04:3C:73:F8) | COM3 | 11:00:55.294 | 11:38:05.133 | Barrido v1, respondedor | `106592099875ac2b3e2deb4111f94426c5dd89602706333bfca13466e6ffbe31` |

Puntos: 18; fallidos: ninguno.

## Montaje

- Distancia entre antenas: 2,04 m (medida con metro).
- Interior.
- Las dos placas conectadas al mismo portátil.
