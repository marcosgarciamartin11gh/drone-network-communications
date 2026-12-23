# 2026-12-23_referencia_v2_r2 — Referencia de enlace_v2 a corta distancia

Datos en bruto de `tools/medir_alcance.py` con el firmware `firmware/enlace_v2`: N1 iniciador en el portátil,
N2 respondedor autónomo. **No se editan.** Cada línea del log lleva la hora del PC (`HH:MM:SS.mmm > `).
La PER no se guarda aquí: se calcula con `--analizar` y va a `analysis/`.

- Radio: 869,525 MHz, BW 125 kHz, CR 4/5, 32 B; SF y potencia configurada, en `bloques.csv`.
- **Modo de ganancia de recepción:** N1: Boosted (registro 0x08AC = 0x96); N2: Boosted.
- `puntos.csv`: distancias, alturas y notas. `bloques.csv`: parámetros, contadores y validez de cada bloque.
- Coordenadas: no se guardan.

| Fichero | Placa | Primera hora | Última hora | SHA-256 |
|---|---|---|---|---|
| `alcance-N1-261223-135318.log` | N1 | 13:53:18.705 | 13:54:53.501 | `6532e3f10de54812bbec66e463c3391b5f1aa30b4d84aa7c7a934482c18a1bf6` |
| `alcance-N1-261223-135755.log` | N1 | 13:57:55.922 | 14:01:16.114 | `b673a60544223994f561d4b721a4486b6981aec30fe602d17572b424010555b5` |
| `alcance-N2-261223-135219.log` | N2 | 13:52:23.399 | 14:01:17.523 | `d0528835f9020f2926369ca7a17916119f2d43609d43aa6421b0616eb137e828` |
| `puntos.csv` | - | - | - | `2ca84e543068e6fe7fdaa5acddd45c0f180a999a6bc3bc98f552bd9380dab5b2` |
| `bloques.csv` | - | - | - | `9a55315fdabcd1d86cf7739ed1c1be2bb7d7a6fe5efbc7c3e89d0be1baeb95b9` |

Puntos: 2; bloques: 6; no válidos o fallidos: 0.

## Referencia aceptada
Repetición de `data/2026-12-23_referencia_v2/`, que no se usa porque había una persona moviéndose cerca de las placas. N1 y N2 a 2,04 m, en
interior, con 60 s de espera antes de cada lanzamiento para dejar la habitación vacía. N2 se tocó (PRG) entre los bloques SF7 y el SF10.

**Criterio de estabilidad, cambiado después de ver los datos:**
- Inicial: desviación de `SignalRssiPkt` <= 0,5 dB en cada bloque y sentido. Un caso no lo cumplió: SF7 a -9 dBm, N1>N2, con 0,507 dB
  (desviación muestral; 16 paquetes a -43 dBm y 14 a -44 dBm). Los otros cinco casos de SF7 dieron 0,00 dB.
- Motivo del cambio: el valor se registra en pasos de 1 dB. Con 30 paquetes repartidos a medias entre dos valores contiguos, la desviación
  llega a 0,509 dB, así que el límite de 0,5 puede fallar aunque la señal varíe menos de 1 dB.
- Nuevo: **máximo menos mínimo <= 1 dB** en cada bloque y sentido. Se fijó antes de medir SF10. Lo cumplen los ocho casos (SF7 y SF10).

El log de N2 se registró aparte por USB. Su fila y esta sección se añadieron después de la sesión.
