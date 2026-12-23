# 2026-12-23_humo_enlace_v1 — Prueba de humo de enlace_v1

Logs en bruto de `tools/barrido_enlace.py` con el firmware `firmware/enlace_v1` (cada línea con la hora
del PC, `HH:MM:SS.mmm > `). **No se editan.** La placa sale de la MAC (`ID?` / `EFUSE MAC:`).
Plan: `humo_n3.csv` (copia en esta carpeta), SHA-256 `5b8e8716afd20d8849e4d192a811db6fa947380e3220b0d46f2dbc95ab0a2df9`. Resumen por punto en `sesion.csv`.

| Fichero | Placa (MAC) | COM | Primera hora | Última hora | Uso | SHA-256 |
|---|---|---|---|---|---|---|
| `enlace-N1-261223-105525.log` | N1 (AC:A7:04:3C:73:90) | COM4 | 10:55:25.202 | 10:56:24.386 | Prueba de humo, iniciador | `3a74c4217e261f46aad9bb96fe5f2d64d3e41110abf3d07c369b47e3d9976d90` |
| `enlace-N2-261223-105525.log` | N2 (AC:A7:04:3C:73:F8) | COM3 | 10:55:25.185 | 10:56:24.719 | Prueba de humo, respondedor | `06a4912d95d1e53eb7f7682f4db4d12b6ae01a1e6421c0e0978002c0650bea92` |

Puntos: 3; fallidos: ninguno.
