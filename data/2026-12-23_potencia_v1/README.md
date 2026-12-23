# 2026-12-23_potencia_v1 — Repetición de potencia de enlace_v1 en orden aleatorio

Logs en bruto de `tools/barrido_enlace.py` con el firmware `firmware/enlace_v1` (cada línea con la hora
del PC, `HH:MM:SS.mmm > `). **No se editan.** La placa sale de la MAC (`ID?` / `EFUSE MAC:`).
Plan: `potencia_v1.csv` (copia en esta carpeta), SHA-256 `a79d91531f799a6188582bf0da23e10f5a6c4bc0f7070438c2601d7b68d85cf3`. Resumen por punto en `sesion.csv`.

| Fichero | Placa (MAC) | COM | Primera hora | Última hora | Uso | SHA-256 |
|---|---|---|---|---|---|---|
| `enlace-N1-261223-121021.log` | N1 (AC:A7:04:3C:73:90) | COM4 | 12:10:21.392 | 12:16:09.371 | Repetición de potencia, iniciador | `5bc6eae4a968da51504c11d880a54ee6a7cefb7bf02dbca0c0141e3ffd92310d` |
| `enlace-N2-261223-121021.log` | N2 (AC:A7:04:3C:73:F8) | COM3 | 12:10:21.375 | 12:16:09.708 | Repetición de potencia, respondedor | `977a51ee4b7da0efe15d35ce4a3a5ec03a5b7a75e09a11da6dacb9c2320328e3` |

Puntos: 12; fallidos: ninguno.

## Montaje

- Distancia entre antenas: 2,04 m.
- Interior, sala vacía.
