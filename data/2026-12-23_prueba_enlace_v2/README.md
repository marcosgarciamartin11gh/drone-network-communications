# 2026-12-23_prueba_enlace_v2 — PRUEBA en casa de enlace_v2 (no es una medida)

Datos en bruto de `tools/medir_alcance.py` con el firmware `firmware/enlace_v2`: N1 iniciador en el portátil,
N2 respondedor autónomo. **No se editan.** Cada línea del log lleva la hora del PC (`HH:MM:SS.mmm > `).
La PER no se guarda aquí: se calcula con `--analizar` y va a `analysis/`.

- Radio: 869,525 MHz, BW 125 kHz, CR 4/5, 32 B; SF y potencia configurada, en `bloques.csv`.
- **Modo de ganancia de recepción:** N1: Boosted (registro 0x08AC = 0x96); N2: Boosted.
- `puntos.csv`: distancias, alturas y notas. `bloques.csv`: parámetros, contadores y validez de cada bloque.
- Coordenadas: no se guardan.

| Fichero | Placa | Primera hora | Última hora | SHA-256 |
|---|---|---|---|---|
| `alcance-N1-261223-133829.log` | N1 | 13:38:29.504 | 13:38:34.558 | `7379e295d9a1cabe8d73953c154182a75f7deeba36832b1697bd7d3d0d31feed` |
| `alcance-N1-261223-133955.log` | N1 | 13:39:55.688 | 13:40:24.358 | `fdc55af80dda717421bce478a5e0374f9d3dce2dfd4cf6419bae9823b84d1828` |
| `alcance-N1-261223-134217.log` | N1 | 13:42:17.542 | 13:44:13.579 | `d5ec1a9c8d7cb297bf361f419cc943c7d5059608206b0512d35f8b0fb683d121` |
| `alcance-N2-261223-133815.log` | N2 | 13:38:19.951 | 13:44:14.910 | `c052430e86ea9e7e7ed426968bc0925346fb969e9f4b273d539fc0e8a16e4b46` |
| `puntos.csv` | - | - | - | `dbdcc0e0000a60554ee1925fa5965e62aa4f32027d52163f7645f11c8d39ea27` |
| `bloques.csv` | - | - | - | `57501ebd780afeae4402af8cb46e97cb8eeace0dd294c17236b7398d4f2647f3` |

Puntos: 1; bloques: 3; no válidos o fallidos: 1.

## Prueba, no medida
Primeras transmisiones de `enlace_v2`: N1 (AC:A7:04:3C:73:90, COM4) y N2 (AC:A7:04:3C:73:F8, COM3) a unos 2 m, en interior y con el
mismo portátil. **No usar para alcance ni propagación.** La distancia es aproximada y las alturas (0) no están medidas.

| Bloque | Prueba |
|---|---|
| 29428 | SF7, n = 5 |
| 47338 | SF10, n = 5 |
| 62228 | SF7, n = 120, con RST de N2 a mitad a propósito: tiene que quedar `NO VALIDO` |

El log de N2 se registró aparte por USB durante los tres bloques. El título, su fila y esta sección se añadieron después de la sesión.
