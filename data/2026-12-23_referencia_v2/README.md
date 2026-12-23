# 2026-12-23_referencia_v2 — Referencia de enlace_v2 a corta distancia

Datos en bruto de `tools/medir_alcance.py` con el firmware `firmware/enlace_v2`: N1 iniciador en el portátil,
N2 respondedor autónomo. **No se editan.** Cada línea del log lleva la hora del PC (`HH:MM:SS.mmm > `).
La PER no se guarda aquí: se calcula con `--analizar` y va a `analysis/`.

- Radio: 869,525 MHz, BW 125 kHz, CR 4/5, 32 B; SF y potencia configurada, en `bloques.csv`.
- **Modo de ganancia de recepción:** N1: Boosted (registro 0x08AC = 0x96); N2: Boosted.
- `puntos.csv`: distancias, alturas y notas. `bloques.csv`: parámetros, contadores y validez de cada bloque.
- Coordenadas: no se guardan.

| Fichero | Placa | Primera hora | Última hora | SHA-256 |
|---|---|---|---|---|
| `alcance-N1-261223-134848.log` | N1 | 13:48:48.190 | 13:50:22.985 | `b3a8deb744e9556f82d6101dbbebf49092445b46258e2a7809db6a6352d16b45` |
| `alcance-N2-261223-134840.log` | N2 | 13:48:45.170 | 13:50:24.283 | `6f29f39e0e3193f084c63543f2c03036619f4cc8edce2cdfd4792a985da03d24` |
| `puntos.csv` | - | - | - | `0e7ce46dc87eadde5d65198513419fed26d9f98c9a75d30bcbc52cce04330acc` |
| `bloques.csv` | - | - | - | `4d06da1d1173e0f6209f1bb7afe216554dde07b7faf3d0115c634c14976062c5` |

Puntos: 1; bloques: 4; no válidos o fallidos: 0.

## NO USAR COMO REFERENCIA
Entre las 13:49 y las 13:50 había **una persona en la habitación, moviéndose cerca de las placas**. La señal varió dentro de los bloques de
0 y 13 dBm (desviación de `SignalRssiPkt` de 0,93 a 1,99 dB; hasta 7 dB entre el mínimo y el máximo). Los datos se conservan sin cambios.
Se repitió en `data/2026-12-23_referencia_v2_r2/`. Solo tiene los bloques SF7.

El log de N2 se registró aparte por USB. Su fila y esta sección se añadieron después de la sesión.
