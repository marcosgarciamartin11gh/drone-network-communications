# 2026-12-23_prueba_perdidas_v2 — PRUEBA de pérdidas provocadas de enlace_v2 (no es una medida)

Datos en bruto de `tools/medir_alcance.py` con el firmware `firmware/enlace_v2`: N1 iniciador en el portátil,
N2 respondedor autónomo. **No se editan.** Cada línea del log lleva la hora del PC (`HH:MM:SS.mmm > `).
La PER no se guarda aquí: se calcula con `--analizar` y va a `analysis/`.

- Radio: 869,525 MHz, BW 125 kHz, CR 4/5, 32 B; SF y potencia configurada, en `bloques.csv`.
- **Modo de ganancia de recepción:** N1: Boosted (registro 0x08AC = 0x96); N2: Boosted.
- `puntos.csv`: distancias, alturas y notas. `bloques.csv`: parámetros, contadores y validez de cada bloque.
- Coordenadas: no se guardan.

| Fichero | Placa | Primera hora | Última hora | SHA-256 |
|---|---|---|---|---|
| `alcance-N1-261223-140347.log` | N1 | 14:03:47.638 | 14:04:45.767 | `f71f4d396ed166df8b6257bbf8559b7559dfc5b2e7e90c1a1532486849069f23` |
| `alcance-N2-261223-140340.log` | N2 | 14:03:44.621 | 14:04:47.089 | `554e07b2eed7f87b30a5ed45fd15148229c6c9dbdf65ceab0765596be4bbdaa6` |
| `puntos.csv` | - | - | - | `56c5643471c93981592f77f6e1e92423d60558d7544e9f293bbd5e4693a8b6be` |
| `bloques.csv` | - | - | - | `3ce06dba18bdba79348dae7337272df4c7b67d9639a7d33493ae8c350a1cb1b3` |

Puntos: 1; bloques: 1; no válidos o fallidos: 0.

## Prueba, no medida
**No usar para alcance ni propagación.** N1 y N2 a 2,04 m, en interior. Durante el bloque se pasó N2 a SF10 con PRG y se volvió a SF7, a
propósito, para comprobar cómo cuenta las pérdidas `medir_alcance.py`. Las alturas (0) no están medidas.

Este método solo provoca pérdidas de **PING**: con otro SF, N2 no recibe nada y tampoco contesta. Las pérdidas reales de **PONG** quedan
**comprobadas solo en simulación** (`tools/pruebas/prueba_medir_alcance.py`).

El log de N2 se registró aparte por USB. El título, su fila y esta sección se añadieron después de la sesión.
